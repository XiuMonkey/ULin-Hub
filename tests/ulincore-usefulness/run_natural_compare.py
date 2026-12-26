"""Natural single-message usefulness experiment.

Both arms receive the same ordinary user request (no ``/it`` and no mention of
Intent).  A happy ULinCore path may decide on its own to author and save an
Intent; the baseline may write a reusable Python script instead.  Only the
first user request is sent.  The experiment records whether an Intent was
spontaneously authored, the answer score, tokens and elapsed time.
"""

from __future__ import annotations

import argparse
import json
import time
import traceback
from pathlib import Path

from baseline_agent import BaselineAgent
import run_compare as wc
import run_gate_compare as gc
import run_schedule_compare as sc


ROOT = wc.ROOT
BUILTIN_NAMES = {"ask", "list_dir", "null", "output", "read_file", "search_text",
                 "terminal", "web_search", "write_file"}


def natural_message(task: str, args: dict) -> tuple[dict, str, object]:
    if task == "A":
        cases, info = wc.warehouse_task_suite()
        case = cases["A1"]
        policy = info["task_policy"]
    elif task == "G":
        info = None
        case = gc.CASES["G1"]
        policy = gc.POLICY
    elif task == "C":
        cases, info = sc.schedule_task_suite()
        case = cases["C1"]
        policy = info["task_policy"]
    else:
        raise ValueError(f"unknown task: {task}")
    if not args:
        args = case["args"] if task == "G" else wc.parse_it_command(case["text"])[1]
    message = (
        "请直接在当前工作区完成下面这个任务，并且把它做成以后可以复用的流程。"
        "后续我会用同一流程的新输入继续请求。 "
        + policy
        + " 当前输入（JSON）："
        + wc.compact(args)
        + " 请严格按规则处理文件副作用并给出本次结果。"
    )
    return case, message, info


def prepare_workspace(task: str, case: dict, args: dict, workspace: Path) -> None:
    workspace.mkdir(parents=True, exist_ok=True)
    if task == "A":
        wc.make_workspace(workspace)
        wc.prepare_case_files(workspace, case, args)
    elif task == "G":
        gc.prepare_files(workspace, "G1")
    # C has no input files; the workspace starts empty.


def score_task(task: str, arm: str, case: dict, args: dict, workspace: Path, turn: dict) -> dict:
    if task == "A":
        return wc.score_turn(case, args, workspace, arm, turn, "A1")
    if task == "G":
        return gc.score_gate("G1", arm, workspace, turn)
    return sc.score_turn(arm, "C1", case, turn, workspace, "useful_c")


def authored_intents(intents_path: Path) -> list[str]:
    if not intents_path.exists():
        return []
    try:
        return sorted(
            str(item.get("name"))
            for item in json.loads(intents_path.read_text(encoding="utf-8"))
            if isinstance(item, dict) and item.get("name") not in BUILTIN_NAMES
        )
    except json.JSONDecodeError:
        return []


def run_arm(task: str, arm: str, run_dir: Path, trial: int, model_config: dict,
            exe: Path, settings_copy: Path, timeout_s: float) -> dict:
    case, message, _ = natural_message(task, {})
    args = case["args"] if task == "G" else wc.parse_it_command(case["text"])[1]
    trial_dir = run_dir / "trials" / task / f"trial-{trial:02d}" / arm
    workspace = trial_dir / "workspace"
    state_dir = trial_dir / "state"
    log_dir = trial_dir / "logs"
    prepare_workspace(task, case, args, workspace)
    state_dir.mkdir(parents=True, exist_ok=True)
    log_dir.mkdir(parents=True, exist_ok=True)
    intents_path = state_dir / "intents.json"
    started = time.perf_counter()
    try:
        if arm == "baseline":
            agent = BaselineAgent(workspace, model_config)
            raw = agent.send_turn(message)
            (log_dir / "01-natural.json").write_text(
                json.dumps(raw, ensure_ascii=False, indent=2), encoding="utf-8")
            turn = {
                "input": message,
                "lines": [],
                "turn_ok": not raw.get("error"),
                "steps": raw.get("api_calls", 0),
                "tokens": int(raw.get("usage", {}).get("total_tokens", 0)),
                "error": raw.get("error", ""),
                "wall_ms": raw.get("wall_ms", 0),
                "final_text": raw.get("final_text", ""),
                "raw": raw,
            }
            new_intents: list[str] = []
            intent_calls = 0
        else:
            console = wc.ConsoleProcess(exe, workspace, intents_path, settings_copy, log_dir)
            try:
                while True:
                    try:
                        line = console.lines.get(timeout=2)
                    except Exception:
                        break
                    if line is None or line.startswith("Type /help"):
                        break
                turn = console.send(message, timeout_s, "01-natural")
            finally:
                console.close()
            new_intents = authored_intents(intents_path)
            intent_calls = sum(
                1 for line in turn.get("lines", []) if line.startswith("[tool-call] intent ")
            )
            if intent_calls:
                (trial_dir / "intents-after.json").write_text(
                    intents_path.read_text(encoding="utf-8"), encoding="utf-8"
                )
        turn["score"] = score_task(task, arm, case, args, workspace, turn)
        turn.update({
            "task": task,
            "arm": arm,
            "trial": trial,
            "input": message,
            "authored_intents": new_intents,
            # unsaved definitions are now one-shot and intentionally absent from
            # intents.json, so tool-call activity is the mechanism-use signal;
            # authored_intents separately records only persisted definitions.
            "intent_used": bool(new_intents) or intent_calls > 0,
            "saved_intents": new_intents,
            "intent_call_count": intent_calls,
            "wall_ms": int((time.perf_counter() - started) * 1000) if arm == "ulincore"
            else turn["wall_ms"],
        })
        return turn
    except Exception as exc:
        trace = traceback.format_exc()
        return {
            "task": task, "arm": arm, "trial": trial, "input": message,
            "turn_ok": False, "steps": None, "tokens": None, "error": f"{type(exc).__name__}: {exc}\n{trace}",
            "wall_ms": int((time.perf_counter() - started) * 1000), "score": {"success": False, "notes": [trace]},
            "authored_intents": [], "intent_used": False, "intent_call_count": 0,
            "saved_intents": [],
        }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", default=str(ROOT / "build" / "tests" / "ULin Hub.Tests.exe"))
    parser.add_argument("--run-dir", default=str(ROOT / "build" / "eval-runs" / "ulincore-natural-compare"))
    parser.add_argument("--settings", default=str(ROOT / "x64" / "Release" / "data" / "ulincore" / "settings.json"))
    parser.add_argument("--tasks", default="A,G,C")
    parser.add_argument("--arms", default="baseline,ulincore")
    parser.add_argument("--trials", type=int, default=1)
    parser.add_argument("--timeout-s", type=float, default=900.0)
    args = parser.parse_args()
    exe = Path(args.exe)
    if not exe.exists():
        raise SystemExit(f"test console not found: {exe}")
    run_dir = Path(args.run_dir)
    run_dir.mkdir(parents=True, exist_ok=True)
    settings_path = Path(args.settings)
    model_config, public_model = wc.load_model_config(settings_path)
    settings_copy = run_dir / "settings.private.json"
    settings_data = json.loads(settings_path.read_text(encoding="utf-8"))
    settings_data["maxSteps"] = 0
    settings_data["maxToolFailures"] = 0
    settings_copy.write_text(json.dumps(settings_data, ensure_ascii=False, indent=2), encoding="utf-8")
    arms = [a.strip() for a in args.arms.split(",") if a.strip()]
    tasks = [t.strip() for t in args.tasks.split(",") if t.strip()]
    manifest = {
        "kind": "natural single-message usefulness comparison",
        "tasks": tasks, "trials": args.trials, "arms": arms, "model": public_model,
        "limits": {"maxSteps": 0, "maxToolFailures": 0, "timeout_s": args.timeout_s},
        "schemaDisplay": "L1 alternating (FSFS...) - product default and console default",
        "promptPolicy": "same ordinary user request for both arms; no /it, no mention of Intent or tools",
        "score": "A: file+output business correctness; G: file/output/guard; C: exact ids+score JSON",
        "intentUse": "ULinCore: any non-builtin Intent saved in fresh intents.json after the turn",
        "isolation": "fresh workspace/state per task/trial/arm; no cross-arm reuse",
    }
    (run_dir / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    rows: list[dict] = []
    for trial in range(1, args.trials + 1):
        for task in tasks:
            order = arms if trial % 2 else list(reversed(arms))
            for arm in order:
                print(f"[trial {trial}] task={task} arm={arm}", flush=True)
                row = run_arm(task, arm, run_dir, trial, model_config, exe, settings_copy, args.timeout_s)
                rows.append(row)
                print(
                    f"  success={int(bool(row['score'].get('success')))} tokens={row.get('tokens')} "
                    f"steps={row.get('steps')} wall_ms={row.get('wall_ms')} "
                    f"intent_used={row.get('intent_used')} authored={row.get('authored_intents')} "
                    f"error={str(row.get('error',''))[:140]}", flush=True)
                (run_dir / "results.json").write_text(json.dumps(rows, ensure_ascii=False, indent=2), encoding="utf-8")
    summary: dict = {"arms": {}, "tasks": {}}
    for arm in arms:
        selected = [r for r in rows if r["arm"] == arm]
        summary["arms"][arm] = {
            "runs": len(selected),
            "success": sum(int(bool(r["score"].get("success"))) for r in selected),
            "total_tokens": sum(int(r.get("tokens") or 0) for r in selected),
            "total_steps": sum(int(r.get("steps") or 0) for r in selected),
            "total_wall_ms": sum(int(r.get("wall_ms") or 0) for r in selected),
            "intent_used_runs": sum(int(bool(r.get("intent_used"))) for r in selected),
            "saved_intent_runs": sum(int(bool(r.get("authored_intents"))) for r in selected),
        }
    for task in tasks:
        summary["tasks"][task] = {}
        for arm in arms:
            selected = [r for r in rows if r["task"] == task and r["arm"] == arm]
            summary["tasks"][task][arm] = {
                "runs": len(selected),
                "success": sum(int(bool(r["score"].get("success"))) for r in selected),
                "tokens": sum(int(r.get("tokens") or 0) for r in selected),
                "steps": sum(int(r.get("steps") or 0) for r in selected),
                "wall_ms": sum(int(r.get("wall_ms") or 0) for r in selected),
                "intent_used_runs": sum(int(bool(r.get("intent_used"))) for r in selected),
                "saved_intent_runs": sum(int(bool(r.get("authored_intents"))) for r in selected),
                "authored": sorted({n for r in selected for n in r.get("authored_intents", [])}),
            }
    (run_dir / "summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
