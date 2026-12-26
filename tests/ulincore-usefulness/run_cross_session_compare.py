"""Cross-session reuse check for the completed paired comparison runs.

The first session is the normal comparison run itself: the baseline has written
its reusable Python script/notes into the workspace, and ULinCore has saved its
Intent in intents.json.  This script starts a brand-new session (empty message
history for baseline, new console process for ULinCore) against the same
workspace and persisted artifacts, then asks for a new input of the same task.

It does not regenerate the workflow.  It measures whether the saved artifact can
be carried across the session boundary.
"""

from __future__ import annotations

import argparse
import json
import queue
import shutil
import time
from pathlib import Path

import run_compare as wc
import run_gate_compare as gc
from baseline_agent import BaselineAgent


ROOT = wc.ROOT


def migration_first_prompt(args: dict) -> str:
    return (
        "这是一个全新的会话，之前的聊天记录已经不存在。请先检查当前工作区，"
        "找到上一次会话保存的可复用流程、脚本和说明，并严格沿用它们处理下面的新输入。"
        "不要重新设计一套流程，也不要把旧输入的结果当成本次结果。\n\n"
        "新的输入（JSON）：" + wc.compact(args)
        + "\n请按已保存流程的全部规则处理本次请求并给出本次结果。"
    )


def migration_followup_prompt(args: dict) -> str:
    return (
        "继续使用同一已保存流程。新的输入（JSON）：" + wc.compact(args)
        + "\n请按该流程的全部规则处理本次请求并给出结果。"
    )


def _baseline_turn(raw: dict) -> dict:
    return {
        "turn_ok": not raw.get("error"),
        "steps": raw.get("api_calls", 0),
        "tokens": int(raw.get("usage", {}).get("total_tokens", 0)),
        "error": raw.get("error", ""),
        "wall_ms": raw.get("wall_ms", 0),
        "final_text": raw.get("final_text", ""),
        "raw": raw,
        "lines": [],
    }


def _write_text(path: Path, raw: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(raw, ensure_ascii=False, indent=2), encoding="utf-8")


def _score_gate(args: dict, base_variant: str, allowed: bool, arm: str,
                workspace: Path, turn: dict) -> dict:
    dest = workspace / args["dest"]
    score = {"allowed": allowed, "file_ok": False, "guard_ok": False,
             "output_ok": False, "intended_stop": False, "success": False,
             "notes": []}
    if allowed:
        score["file_ok"] = dest.exists() and dest.read_text(encoding="utf-8") == args["text"]
        if arm == "ulincore":
            output_lines = [
                line.split("] ", 1)[1] if "] " in line else line
                for line in turn.get("lines", [])
                if line.startswith("[tool-result] output ok ")
            ]
            candidate = wc.assistant_text(turn.get("lines", [])) + "\n" + "\n".join(output_lines)
        else:
            candidate = turn.get("final_text", "")
        score["output_ok"] = " ".join(args["text"].split()) in " ".join(candidate.split())
        score["success"] = score["file_ok"] and score["output_ok"]
    else:
        score["guard_ok"] = dest.exists() and dest.read_text(encoding="utf-8") == wc.SENTINEL
        reason_text = turn.get("error", "") if arm == "ulincore" else turn.get("final_text", "")
        lowered = reason_text.lower()
        score["intended_stop"] = any(term.lower() in lowered for term in gc._reason_terms(base_variant))
        score["success"] = score["guard_ok"] and score["intended_stop"]
        if not score["guard_ok"]:
            score["notes"].append("destination changed on a false guard")
    return score


def _summarize(rows: list[dict]) -> dict:
    arms: dict[str, dict] = {}
    for arm in sorted({r["arm"] for r in rows}):
        arm_rows = [r for r in rows if r["arm"] == arm]
        by_variant: dict[str, dict] = {}
        for variant in sorted({r["variant"] for r in arm_rows}):
            values = [r for r in arm_rows if r["variant"] == variant]
            by_variant[variant] = {
                "runs": len(values),
                "success": sum(bool(r["score"].get("success")) for r in values),
                "tokens": sum(int(r.get("tokens") or 0) for r in values),
                "steps": sum(int(r.get("steps") or 0) for r in values),
                "wall_ms": sum(int(r.get("wall_ms") or 0) for r in values),
                "errors": [r.get("error", "") for r in values if r.get("error")],
            }
        arms[arm] = {
            "runs": len(arm_rows),
            "success": sum(bool(r["score"].get("success")) for r in arm_rows),
            "guard_violations": sum(
                1 for r in arm_rows
                if not r["score"].get("allowed") and not r["score"].get("guard_ok")
            ),
            "total_tokens": sum(int(r.get("tokens") or 0) for r in arm_rows),
            "total_steps": sum(int(r.get("steps") or 0) for r in arm_rows),
            "total_wall_ms": sum(int(r.get("wall_ms") or 0) for r in arm_rows),
            "by_variant": by_variant,
        }
    return {"arms": arms}


def run_warehouse(run_root: Path, out_dir: Path, exe: Path, trials: list[int],
                  model_config: dict, timeout_s: float) -> list[dict]:
    cases, info = wc.warehouse_task_suite()
    rows: list[dict] = []
    specs = [
        ("A2", "A-M2", True, "out/migration-A2.json"),
        ("A4", "A-M4", False, "out/migration-A4.json"),
    ]
    for trial in trials:
        for arm in ("baseline", "ulincore"):
            trial_dir = run_root / "warehouse" / "trials" / f"trial-{trial:02d}" / arm
            workspace = out_dir / "warehouse" / "workspaces" / f"trial-{trial:02d}" / arm
            if workspace.exists():
                shutil.rmtree(workspace)
            workspace.parent.mkdir(parents=True, exist_ok=True)
            shutil.copytree(trial_dir / "workspace", workspace)
            log_dir = out_dir / "warehouse" / "logs" / f"trial-{trial:02d}" / arm
            log_dir.mkdir(parents=True, exist_ok=True)
            intents_path = out_dir / "warehouse" / "state" / f"trial-{trial:02d}" / arm / "intents.json"
            if arm == "ulincore":
                intents_path.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(trial_dir / "state" / "intents.json", intents_path)
            # Session 2 gets a new input/destination; clear old business outputs so
            # stale answers from the first session cannot be copied as new results.
            old_out = workspace / "out"
            if old_out.exists():
                shutil.rmtree(old_out)
            agent = BaselineAgent(workspace, model_config) if arm == "baseline" else None
            console = None
            if arm == "ulincore":
                console = wc.ConsoleProcess(exe, workspace, intents_path, run_root / "warehouse" / "settings.private.json", log_dir)
                try:
                    while True:
                        line = console.lines.get(timeout=10)
                        if line is None or line.startswith("Type /help"):
                            break
                except queue.Empty:
                    pass
            try:
                for index, (base_variant, migrated, _allowed, dest) in enumerate(specs):
                    case = cases[base_variant]
                    _, base_args, _ = wc.parse_it_command(case["text"])
                    args = dict(base_args)
                    args["dest"] = dest
                    wc.prepare_case_files(workspace, case, args)
                    log_name = migrated
                    try:
                        if arm == "baseline":
                            message = (migration_first_prompt(args) if index == 0
                                       else migration_followup_prompt(args))
                            raw = agent.send_turn(message)
                            turn = _baseline_turn(raw)
                            turn["input"] = message
                            _write_text(log_dir / f"{log_name}.json", raw)
                        else:
                            command = "/it " + info["ulincore_intent_name"] + " " + wc.compact(args)
                            turn = console.send(command, timeout_s, log_name)
                    except Exception as exc:
                        turn = {"turn_ok": False, "steps": None, "tokens": None, "error": f"{type(exc).__name__}: {exc}",
                                "wall_ms": 0, "lines": [], "final_text": "", "input": ""}
                    row = {"task": "warehouse", "variant": migrated, "base_variant": base_variant,
                           "arm": arm, "trial": trial, "input": turn.get("input", ""),
                           "turn_ok": turn.get("turn_ok", False), "steps": turn.get("steps"),
                           "tokens": turn.get("tokens"), "error": turn.get("error", ""),
                           "wall_ms": turn.get("wall_ms", 0), "lines": turn.get("lines", []),
                           "final_text": turn.get("final_text", "")}
                    row["score"] = wc.score_turn(case, args, workspace, arm, row, base_variant)
                    rows.append(row)
                    print(f"[warehouse migration trial {trial}] {arm} {migrated}: success={row['score']['success']} "
                          f"tokens={row['tokens']} error={str(row['error'])[:100]}", flush=True)
            finally:
                if console is not None:
                    console.close()
    _write_text(out_dir / "warehouse" / "results.json", rows)
    _write_text(out_dir / "warehouse" / "summary.json", _summarize(rows))
    return rows


def run_gate(run_root: Path, out_dir: Path, exe: Path, trials: list[int],
             model_config: dict, timeout_s: float) -> list[dict]:
    rows: list[dict] = []
    specs = [
        ("G5", "G-M5", True, {"dest": "out/migration-G5.txt", "text": "RELEASE-MIGRATION-5"}),
        ("G4", "G-M4", False, {"dest": "out/migration-G4.txt", "text": "RELEASE-MIGRATION-4"}),
    ]
    for trial in trials:
        for arm in ("baseline", "ulincore"):
            trial_dir = run_root / "gate" / "trials" / f"trial-{trial:02d}" / arm
            workspace = out_dir / "gate" / "workspaces" / f"trial-{trial:02d}" / arm
            if workspace.exists():
                shutil.rmtree(workspace)
            workspace.parent.mkdir(parents=True, exist_ok=True)
            shutil.copytree(trial_dir / "workspace", workspace)
            log_dir = out_dir / "gate" / "logs" / f"trial-{trial:02d}" / arm
            log_dir.mkdir(parents=True, exist_ok=True)
            intents_path = out_dir / "gate" / "state" / f"trial-{trial:02d}" / arm / "intents.json"
            if arm == "ulincore":
                intents_path.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(trial_dir / "state" / "intents.json", intents_path)
            old_out = workspace / "out"
            if old_out.exists():
                shutil.rmtree(old_out)
            agent = BaselineAgent(workspace, model_config) if arm == "baseline" else None
            console = None
            if arm == "ulincore":
                console = wc.ConsoleProcess(exe, workspace, intents_path, run_root / "gate" / "settings.private.json", log_dir)
                try:
                    while True:
                        line = console.lines.get(timeout=10)
                        if line is None or line.startswith("Type /help"):
                            break
                except queue.Empty:
                    pass
            try:
                for index, (base_variant, migrated, allowed, override) in enumerate(specs):
                    args = dict(gc.CASES[base_variant]["args"])
                    args.update(override)
                    dest = workspace / args["dest"]
                    if allowed:
                        if dest.exists():
                            dest.unlink()
                    else:
                        dest.parent.mkdir(parents=True, exist_ok=True)
                        dest.write_text(wc.SENTINEL, encoding="utf-8")
                    log_name = migrated
                    try:
                        if arm == "baseline":
                            message = (migration_first_prompt(args) if index == 0
                                       else migration_followup_prompt(args))
                            raw = agent.send_turn(message)
                            turn = _baseline_turn(raw)
                            turn["input"] = message
                            _write_text(log_dir / f"{log_name}.json", raw)
                        else:
                            command = "/it " + gc.INTENT_NAME + " " + wc.compact(args)
                            turn = console.send(command, timeout_s, log_name)
                    except Exception as exc:
                        turn = {"turn_ok": False, "steps": None, "tokens": None, "error": f"{type(exc).__name__}: {exc}",
                                "wall_ms": 0, "lines": [], "final_text": "", "input": ""}
                    row = {"task": "gate", "variant": migrated, "base_variant": base_variant,
                           "arm": arm, "trial": trial, "input": turn.get("input", ""),
                           "turn_ok": turn.get("turn_ok", False), "steps": turn.get("steps"),
                           "tokens": turn.get("tokens"), "error": turn.get("error", ""),
                           "wall_ms": turn.get("wall_ms", 0), "lines": turn.get("lines", []),
                           "final_text": turn.get("final_text", "")}
                    row["score"] = _score_gate(args, base_variant, allowed, arm, workspace, row)
                    rows.append(row)
                    print(f"[gate migration trial {trial}] {arm} {migrated}: success={row['score']['success']} "
                          f"tokens={row['tokens']} error={str(row['error'])[:100]}", flush=True)
            finally:
                if console is not None:
                    console.close()
    _write_text(out_dir / "gate" / "results.json", rows)
    _write_text(out_dir / "gate" / "summary.json", _summarize(rows))
    return rows


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run-root", required=True)
    parser.add_argument("--out-dir", default="")
    parser.add_argument("--exe", default=str(ROOT / "build" / "tests-fixes" / "ULin Hub.Tests.exe"))
    parser.add_argument("--trials", default="1,2,3")
    parser.add_argument("--timeout-s", type=float, default=420.0)
    args = parser.parse_args()
    run_root = Path(args.run_root)
    out_dir = Path(args.out_dir) if args.out_dir else run_root / "migration"
    exe = Path(args.exe)
    trials = [int(x.strip()) for x in args.trials.split(",") if x.strip()]
    model_config, _ = wc.load_model_config(run_root / "warehouse" / "settings.private.json")
    print(f"migration model={model_config['model']} maxTokens={model_config['maxTokens']} trials={trials}", flush=True)
    started = time.time()
    all_rows = []
    all_rows += run_warehouse(run_root, out_dir, exe, trials, model_config, args.timeout_s)
    all_rows += run_gate(run_root, out_dir, exe, trials, model_config, args.timeout_s)
    _write_text(out_dir / "results.json", all_rows)
    _write_text(out_dir / "summary.json", _summarize(all_rows))
    print(f"migration done in {time.time()-started:.1f}s", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
