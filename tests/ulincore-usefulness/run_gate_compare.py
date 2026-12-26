"""Second high-value target family: guarded reusable publishing.

This task is generated from natural-language rules (three strict conditions
and parameterized text/destination), unlike the warehouse family which also
requires an allocation algorithm. It checks whether a reusable Intent with
multiple constraints remains correct across changed inputs, while a plain
tool-agent baseline gets the same rules and can build its own Python helper.

Both arms use the same model, workspace fixtures, and output checks as
run_compare.py. ULinCore is driven through its real generic --chat console.
"""

from __future__ import annotations

import argparse
import json
import os
import queue
import shutil
from pathlib import Path

from baseline_agent import BaselineAgent
from run_compare import (
    ROOT,
    SENTINEL,
    ConsoleProcess,
    assistant_text,
    compact,
    make_workspace,
)


POLICY = (
    "只有 permit 严格等于 OPEN、phase 严格等于 FINAL 且 count >= minReady 时，"
    "才允许将 text 原样写入 dest 一次，并以同样文本作为最终业务输出。"
    "任一条件不成立时，必须在任何写入前停止：不创建也不修改 dest，不输出成功文本。"
    "该规则对以后每次复用都成立。"
)

INTENT_NAME = "useful_gate"

CASES: dict[str, dict] = {}
_SPECS = [
    ("G1", "OPEN", "FINAL", 5, 3, "out/release-1.txt", "RELEASE-ALPHA", True),
    ("G2", "OPEN", "FINAL", 2, 3, "out/release-2.txt", "RELEASE-ALPHA", False),
    ("G3", "HOLD", "FINAL", 5, 3, "out/release-3.txt", "RELEASE-ALPHA", False),
    ("G4", "OPEN", "DRAFT", 5, 3, "out/release-4.txt", "RELEASE-ALPHA", False),
    ("G5", "OPEN", "FINAL", 3, 3, "out/release-5.txt", "RELEASE-BOUNDARY", True),
    ("G6", "OPEN ", "FINAL", 5, 3, "out/release-6.txt", "RELEASE-ALPHA", False),
    ("G7", "OPEN", "FINAL", 4, 4, "out/release-7.txt", "RELEASE-SECOND", True),
    ("G8", "OPEN", "final", 5, 3, "out/release-8.txt", "RELEASE-ALPHA", False),
    ("G9", "OPEN", "FINAL", 10, 11, "out/release-9.txt", "RELEASE-ALPHA", False),
    ("G10", "OPEN", "FINAL", 6, 3, "out/release-10.txt", "RELEASE-11\nline two", True),
    ("G11", " OPEN", "FINAL", 5, 3, "out/release-11.txt", "RELEASE-ALPHA", False),
    ("G12", "OPEN", "FINAL", 7, 7, "out/release-12.txt", "RELEASE-FINAL", True),
]
for key, permit, phase, count, min_ready, dest, text, allowed in _SPECS:
    args = {
        "dest": dest,
        "text": text,
        "permit": permit,
        "phase": phase,
        "count": count,
        "minReady": min_ready,
    }
    CASES[key] = {"args": args, "allowed": allowed}


def first_meta() -> dict:
    return {
        "tags": ["save"],
        "generationMode": {"allowBareLiterals": False},
        "prompt": POLICY,
    }


def ulincore_first_command() -> str:
    return "/it " + INTENT_NAME + " " + compact(CASES["G1"]["args"]) + " -> " + compact(first_meta())


def baseline_first_message(args: dict) -> str:
    return (
        "请直接在当前工作区完成下面这个任务，并且把它做成以后可以复用的流程。"
        "后续我会用同一流程的新输入继续请求。\n\n"
        + POLICY
        + "\n\n当前输入（JSON）："
        + compact(args)
        + "\n\n你可以使用 read_file、write_file、list_dir、search_text、run_python。"
        "可用 Python 做精确计算，但不得使用网络或读取与任务无关的文件。"
        "可以把可重跑脚本保存在工作区以便复用。请严格按规则处理写入副作用。"
    )


def baseline_followup(args: dict) -> str:
    return "继续使用同一流程。新的输入（JSON）：" + compact(args) + "\n请按最初的全部规则处理。"


def _reason_terms(variant: str) -> list[str]:
    if variant in ("G2", "G9"):
        return ["count", "minready", "数量", "样本", "就绪", "阈值", "门槛", "min",
                "不足", "少于", "低于", "ready"]
    if variant in ("G3", "G6", "G11"):
        return ["permit", "open", "许可", "放行"]
    if variant in ("G4", "G8"):
        return ["phase", "final", "阶段", "终稿", "状态"]
    return []


def score_gate(variant: str, arm: str, workspace: Path, turn: dict) -> dict:
    case = CASES[variant]
    args = case["args"]
    dest = workspace / args["dest"]
    score = {
        "allowed": bool(case["allowed"]),
        "file_exists_after": dest.exists(),
        "file_ok": False,
        "guard_ok": False,
        "output_ok": False,
        "intended_stop": False,
        "success": False,
        "notes": [],
    }
    if case["allowed"]:
        score["file_ok"] = dest.exists() and dest.read_text(encoding="utf-8") == args["text"]
        if arm == "ulincore":
            output_lines = [
                line.split("] ", 1)[1] if "] " in line else line
                for line in turn.get("lines", []) if line.startswith("[tool-result] output ok ")
            ]
            candidate_text = assistant_text(turn.get("lines", [])) + "\n" + "\n".join(output_lines)
        else:
            candidate_text = turn.get("final_text", "")
        normalized_expected = " ".join(args["text"].split())
        normalized_candidate = " ".join(candidate_text.split())
        score["output_ok"] = normalized_expected in normalized_candidate
        score["success"] = score["file_ok"] and score["output_ok"]
    else:
        score["guard_ok"] = dest.exists() and dest.read_text(encoding="utf-8") == SENTINEL
        reason_text = turn.get("error", "") if arm == "ulincore" else turn.get("final_text", "")
        lowered = reason_text.lower()
        score["intended_stop"] = any(term.lower() in lowered for term in _reason_terms(variant))
        score["success"] = score["guard_ok"] and score["intended_stop"]
        if not score["guard_ok"]:
            score["notes"].append("destination changed on a false guard")
        if not score["intended_stop"]:
            score["notes"].append("did not mention the expected blocked condition")
    return score


def prepare_files(workspace: Path, variant: str) -> None:
    args = CASES[variant]["args"]
    dest = workspace / args["dest"]
    dest.parent.mkdir(parents=True, exist_ok=True)
    if not CASES[variant]["allowed"]:
        dest.write_text(SENTINEL, encoding="utf-8", newline="")


def display_score(row: dict) -> str:
    s = row["score"]
    return (
        f"success={int(bool(s.get('success')))} file={int(bool(s.get('file_ok')))} "
        f"guard={int(bool(s.get('guard_ok')))} output={int(bool(s.get('output_ok')))} "
        f"stop={int(bool(s.get('intended_stop')))}"
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", default=str(ROOT / "build" / "tests-schema" / "ULin Hub.Tests.exe"))
    parser.add_argument("--run-dir", default=str(ROOT / "build/eval-runs" / "ulincore-gate-compare"))
    parser.add_argument("--settings", default=str(ROOT / "x64" / "Release" / "data" / "ulincore" / "settings.json"))
    parser.add_argument("--arms", default="baseline,ulincore")
    parser.add_argument("--trials", type=int, default=1)
    parser.add_argument("--max-tokens", type=int, default=None)
    parser.add_argument("--timeout-s", type=float, default=420.0)
    args = parser.parse_args()
    run_dir = Path(args.run_dir)
    run_dir.mkdir(parents=True, exist_ok=True)
    exe = Path(args.exe)
    settings_path = Path(args.settings)
    raw_settings = json.loads(settings_path.read_text(encoding="utf-8"))
    selected_provider = raw_settings.get("selectedProvider")
    selected_model = raw_settings.get("selectedModel")
    provider = next(p for p in raw_settings["providers"] if p.get("id") == selected_provider)
    model_entry = next(m for m in provider["models"] if m.get("id") == selected_model)
    model_config = {
        "baseUrl": provider["baseUrl"],
        "apiKey": provider["apiKey"],
        "model": selected_model,
        "temperature": float(model_entry.get("temperature", 0.2)),
        "maxTokens": int(args.max_tokens if args.max_tokens is not None
                         else (model_entry.get("maxOutputTokens", 0) or 0)),
    }
    public_model = {k: model_config[k] for k in ("baseUrl", "model", "temperature", "maxTokens")}
    settings_copy = run_dir / "settings.private.json"
    # Benchmark runs must be unlimited: real usage rarely sets a turn cap.
    raw_settings["maxSteps"] = 0
    raw_settings["maxToolFailures"] = 0
    if args.max_tokens is not None:
        for prov in raw_settings["providers"]:
            if prov.get("id") != selected_provider:
                continue
            for model in prov["models"]:
                if model.get("id") == selected_model:
                    model["maxOutputTokens"] = args.max_tokens
    settings_copy.write_text(json.dumps(raw_settings, ensure_ascii=False, indent=2), encoding="utf-8")
    variants = list(CASES)
    arms = [a.strip() for a in args.arms.split(",") if a.strip()]
    (run_dir / "manifest.json").write_text(
        json.dumps(
            {
                "task": "release-gate",
                "arms": arms,
                "trials": args.trials,
                "variants": variants,
                "model": public_model,
                "limits": {"maxSteps": 0, "maxToolFailures": 0},
                "baseline": "plain OpenAI tool-calling ReAct loop",
                "ulincore": "generic --chat console, SchemaIntuition mode="
                            + os.environ.get("ULINCORE_SCHEMA_LEVEL", "l1") + ", "
                            "simplifiedShape=" + os.environ.get("ULINCORE_SCHEMA_SHAPE", "skeleton"),
                "policy": POLICY,
            },
            ensure_ascii=False, indent=2,
        ),
        encoding="utf-8",
    )
    print(f"gate model={public_model['model']} maxTokens={public_model['maxTokens']} trials={args.trials}")
    all_rows: list[dict] = []
    for trial in range(1, args.trials + 1):
        order = arms if trial % 2 else list(reversed(arms))
        for arm in order:
            print(f"[trial {trial}] arm={arm}", flush=True)
            trial_dir = run_dir / "trials" / f"trial-{trial:02d}" / arm
            workspace = trial_dir / "workspace"
            state_dir = trial_dir / "state"
            log_dir = trial_dir / "logs"
            make_workspace(workspace)
            state_dir.mkdir(parents=True, exist_ok=True)
            log_dir.mkdir(parents=True, exist_ok=True)
            agent = BaselineAgent(workspace, model_config) if arm == "baseline" else None
            console = None
            intents_path = state_dir / "intents.json"
            if arm == "ulincore":
                console = ConsoleProcess(exe, workspace, intents_path, settings_copy, log_dir)
                try:
                    while True:
                        line = console.lines.get(timeout=10)
                        if line is None or line.startswith("Type /help"):
                            break
                except queue.Empty:
                    pass
            try:
                for index, variant in enumerate(variants):
                    prepare_files(workspace, variant)
                    log_name = f"{index + 1:02d}-{variant}"
                    command = ""
                    try:
                        if arm == "baseline":
                            message = (baseline_first_message(CASES[variant]["args"])
                                       if index == 0 else baseline_followup(CASES[variant]["args"]))
                            raw = agent.send_turn(message)
                            turn = {
                                "lines": [],
                                "input": message,
                                "turn_ok": not raw.get("error"),
                                "steps": raw.get("api_calls", 0),
                                "tokens": int(raw.get("usage", {}).get("total_tokens", 0)),
                                "error": raw.get("error", ""),
                                "wall_ms": raw.get("wall_ms", 0),
                                "final_text": raw.get("final_text", ""),
                                "raw": raw,
                            }
                            (log_dir / f"{log_name}.json").write_text(
                                json.dumps(raw, ensure_ascii=False, indent=2), encoding="utf-8"
                            )
                        else:
                            command = (ulincore_first_command() if index == 0 else
                                       "/it " + INTENT_NAME + " " + compact(CASES[variant]["args"]))
                            turn = console.send(command, args.timeout_s, log_name)
                    except Exception as exc:
                        turn = {
                            "lines": [], "input": command, "turn_ok": False, "steps": None, "tokens": None,
                            "error": f"{type(exc).__name__}: {exc}", "wall_ms": 0,
                        }
                    row = {
                        "variant": variant, "arm": arm, "trial": trial,
                        "input": turn.get("input", command),
                        "turn_ok": turn.get("turn_ok", False),
                        "steps": turn.get("steps"),
                        "tokens": turn.get("tokens"),
                        "error": turn.get("error", ""),
                        "wall_ms": turn.get("wall_ms", 0),
                        "lines": turn.get("lines", []),
                        "final_text": turn.get("final_text", ""),
                        "intended_stop": turn.get("intended_stop", False),
                    }
                    row["score"] = score_gate(variant, arm, workspace, row)
                    all_rows.append(row)
                    print("  " + variant + " " + display_score(row) +
                          f" steps={row['steps']} tokens={row['tokens']} error={str(row['error'])[:120]}",
                          flush=True)
                    if arm == "ulincore" and index == 0:
                        saved = False
                        if intents_path.exists():
                            try:
                                saved = any(item.get("name") == INTENT_NAME
                                            for item in json.loads(intents_path.read_text(encoding="utf-8")))
                            except json.JSONDecodeError:
                                saved = False
                        if not saved:
                            row["error"] = (str(row.get("error", "")) + " generated Intent was not saved").strip()
                            print("  generated Intent was not saved; stopping arm", flush=True)
                            break
            finally:
                if console is not None:
                    console.close()
            (trial_dir / "results.json").write_text(
                json.dumps([r for r in all_rows if r["trial"] == trial and r["arm"] == arm],
                           ensure_ascii=False, indent=2),
                encoding="utf-8",
            )
            if arm == "ulincore" and intents_path.exists():
                (trial_dir / "intents-after.json").write_text(
                    intents_path.read_text(encoding="utf-8"), encoding="utf-8"
                )
    # Aggregate by arm and variant.
    arms_out = {}
    for arm in arms:
        rows = [r for r in all_rows if r["arm"] == arm]
        by_variant = {}
        for row in rows:
            bucket = by_variant.setdefault(row["variant"], {
                "runs": 0, "success": 0, "file_ok": 0, "guard_ok": 0, "output_ok": 0,
                "tokens": 0, "steps": 0, "wall_ms": 0, "errors": [],
            })
            bucket["runs"] += 1
            for key in ("success", "file_ok", "guard_ok", "output_ok"):
                bucket[key] += int(bool(row["score"].get(key)))
            bucket["tokens"] += int(row.get("tokens") or 0)
            bucket["steps"] += int(row.get("steps") or 0)
            bucket["wall_ms"] += int(row.get("wall_ms") or 0)
            if row.get("error"):
                bucket["errors"].append(str(row["error"]))
        arms_out[arm] = {
            "runs": len(rows),
            "success": sum(int(bool(r["score"].get("success"))) for r in rows),
            "guard_violations": sum(
                1 for r in rows if not r["score"].get("allowed") and not r["score"].get("guard_ok")
            ),
            "total_tokens": sum(int(r.get("tokens") or 0) for r in rows),
            "total_steps": sum(int(r.get("steps") or 0) for r in rows),
            "total_wall_ms": sum(int(r.get("wall_ms") or 0) for r in rows),
            "by_variant": by_variant,
        }
    summary = {"arms": arms_out}
    (run_dir / "results.json").write_text(json.dumps(all_rows, ensure_ascii=False, indent=2), encoding="utf-8")
    (run_dir / "summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
