"""C-family usefulness comparison: reusable optimal scheduling.

C0 is authoring-only for both arms: ULinCore saves a rawGen builtin.js
Intent, while the baseline saves a reusable Python script without solving
the example.  C1-C6 then supply fresh inputs; ULinCore calls the saved
Intent, while the baseline continues the same conversation and reuses its
script.  Answers are exact JSON objects ``{"ids": [...], "score": N}``.
"""

from __future__ import annotations

import argparse
import json
import traceback
from pathlib import Path

from baseline_agent import BaselineAgent
import run_compare as wc


ROOT = wc.ROOT


def schedule_task_suite() -> tuple[dict, dict]:
    cases = wc.bench.suite("useful")
    selected = {key: cases[key] for key in ("C0", "C1", "C2", "C3", "C4", "C5", "C6")}
    name, first_args, first_meta = wc.parse_it_command(selected["C0"]["text"])
    plan = first_meta["prompt"]
    marker = "用单个 builtin.js"
    policy = plan[:plan.index(marker)].strip() if marker in plan else plan
    policy = policy.replace("编写可复用的单厅演出排期 Intent。", "").strip()
    return selected, {
        "task": "optimal-schedule",
        "ulincore_intent_name": name,
        "first_args": first_args,
        "task_policy": policy,
    }


def baseline_author_message(info: dict) -> str:
    return (
        "请把下面这个排期任务做成以后可以复用的流程，并在当前工作区保存一个可重跑的 "
        "Python 脚本（例如 solve_schedule.py）。本轮只编写并保存脚本，不要用示例输入"
        "求解，也不要给出 ids/score 排期结果；后续我会给新输入，让你继续使用同一流程。\n\n"
        + info["task_policy"]
        + "\n\n示例输入（仅用于理解命令行/函数接口，本轮不要执行求解）："
        + wc.compact(info["first_args"])
        + "\n\n你可以使用 read_file、write_file、list_dir、search_text、run_python。"
        "可以使用 Python 做精确计算或自测，但不得使用网络或读取与任务无关的文件。"
        "保存可重跑脚本后请简短说明脚本路径和用法，不要交付本轮排期答案。"
    )


def _candidate_texts(arm: str, turn: dict) -> list[str]:
    if arm == "ulincore":
        texts = [
            line.split("[tool-result] output ok ", 1)[1]
            for line in turn.get("lines", [])
            if line.startswith("[tool-result] output ok ")
        ]
        texts.append(wc.assistant_text(turn.get("lines", [])))
        return texts
    return [turn.get("final_text", "")]


def score_turn(arm: str, variant: str, case: dict, turn: dict, workspace: Path, intent_name: str) -> dict:
    expected = case.get("answer")
    score = {
        "success": False,
        "output_ok": False,
        "parsed_output": None,
        "notes": [],
    }
    if variant == "C0":
        if arm == "ulincore":
            saved = False
            store = workspace.parent / "state" / "intents.json"
            if store.exists():
                try:
                    saved = any(
                        isinstance(item, dict) and item.get("name") == intent_name
                        for item in json.loads(store.read_text(encoding="utf-8"))
                    )
                except json.JSONDecodeError as exc:
                    score["notes"].append(f"invalid intents.json: {exc}")
            score["generation_saved"] = saved
        else:
            scripts = sorted(p.relative_to(workspace).as_posix() for p in workspace.rglob("*.py"))
            score["generation_saved"] = bool(scripts)
            score["saved_python_scripts"] = scripts
        score["success"] = bool(score["generation_saved"])
        return score

    for text in _candidate_texts(arm, turn):
        for obj in wc.iter_json_objects(text):
            if obj == expected:
                score["parsed_output"] = obj
                break
        if score["parsed_output"] is not None:
            break
    score["output_ok"] = score["parsed_output"] is not None
    score["success"] = score["output_ok"]
    return score


def run_schedule_arm(
    arm: str,
    run_dir: Path,
    trial: int,
    cases: dict,
    info: dict,
    model_config: dict,
    exe: Path,
    settings_copy: Path,
    timeout_s: float,
) -> list[dict]:
    trial_dir = run_dir / "trials" / f"trial-{trial:02d}" / arm
    workspace = trial_dir / "workspace"
    state_dir = trial_dir / "state"
    log_dir = trial_dir / "logs"
    workspace.mkdir(parents=True, exist_ok=True)
    state_dir.mkdir(parents=True, exist_ok=True)
    log_dir.mkdir(parents=True, exist_ok=True)
    intents_path = state_dir / "intents.json"

    agent = None
    console = None
    if arm == "baseline":
        agent = BaselineAgent(workspace, model_config)
    else:
        console = wc.ConsoleProcess(exe, workspace, intents_path, settings_copy, log_dir)
        banner = []
        try:
            while True:
                item = console.lines.get(timeout=2)
                if item is None or item.startswith("Type /help"):
                    if item is not None:
                        banner.append(item)
                    break
                banner.append(item)
        except Exception:
            pass
        (log_dir / "banner.txt").write_text("\n".join(banner) + "\n", encoding="utf-8")

    results: list[dict] = []
    try:
        for index, variant in enumerate(("C0", "C1", "C2", "C3", "C4", "C5", "C6")):
            case = cases[variant]
            _, args, _ = wc.parse_it_command(case["text"])
            log_name = f"{index + 1:02d}-{variant}"
            try:
                if arm == "baseline":
                    message = (
                        baseline_author_message(info)
                        if variant == "C0"
                        else wc.baseline_followup_message(args)
                    )
                    raw = agent.send_turn(message)
                    turn = {
                        "input": message,
                        "turn_ok": not raw.get("error"),
                        "steps": raw.get("api_calls", 0),
                        "tokens": int(raw.get("usage", {}).get("total_tokens", 0)),
                        "error": raw.get("error", ""),
                        "wall_ms": raw.get("wall_ms", 0),
                        "final_text": raw.get("final_text", ""),
                        "raw": raw,
                        "lines": [],
                    }
                    (log_dir / f"{log_name}.json").write_text(
                        json.dumps(raw, ensure_ascii=False, indent=2), encoding="utf-8"
                    )
                else:
                    command = (
                        case["text"]
                        if variant == "C0"
                        else "/it " + info["ulincore_intent_name"] + " " + wc.compact(args)
                    )
                    turn = console.send(command, timeout_s, log_name)
                turn["variant"] = variant
                turn["arm"] = arm
                turn["score"] = score_turn(arm, variant, case, turn, workspace, info["ulincore_intent_name"])
                results.append(turn)
                if variant == "C0":
                    if arm == "ulincore":
                        saved = turn["score"].get("generation_saved", False)
                        if not saved:
                            turn["error"] = (turn.get("error", "") + " generated Intent was not saved").strip()
                    elif not turn["score"].get("generation_saved", False):
                        turn["error"] = (turn.get("error", "") + " no reusable Python script saved").strip()
                if variant == "C0" and not turn["score"].get("generation_saved", False):
                    break
            except Exception as exc:
                trace = traceback.format_exc()
                results.append({
                    "variant": variant,
                    "arm": arm,
                    "input": "",
                    "turn_ok": False,
                    "steps": None,
                    "tokens": None,
                    "error": f"{type(exc).__name__}: {exc}\n{trace}",
                    "wall_ms": 0,
                    "score": {"success": False, "notes": [trace]},
                })
                break
        if arm == "ulincore" and intents_path.exists():
            (trial_dir / "intents-after.json").write_text(
                intents_path.read_text(encoding="utf-8"), encoding="utf-8"
            )
    finally:
        if console is not None:
            console.close()
    wc.write_trial_artifacts(run_dir, trial, arm, results)
    return results


def build_summary(all_results: list[dict], run_dir: Path) -> dict:
    summary: dict = {"arms": {}, "tasks": {}}
    for arm in sorted({r["arm"] for r in all_results}):
        rows = [r for r in all_results if r["arm"] == arm]
        by_variant: dict[str, dict] = {}
        for row in rows:
            bucket = by_variant.setdefault(
                row["variant"],
                {"runs": 0, "success": 0, "tokens": 0, "steps": 0, "wall_ms": 0, "errors": []},
            )
            bucket["runs"] += 1
            bucket["success"] += int(bool(row["score"].get("success")))
            bucket["tokens"] += int(row.get("tokens") or 0)
            bucket["steps"] += int(row.get("steps") or 0)
            bucket["wall_ms"] += int(row.get("wall_ms") or 0)
            if row.get("error"):
                bucket["errors"].append(row["error"])
        summary["arms"][arm] = {
            "runs": len(rows),
            "success": sum(int(bool(r["score"].get("success"))) for r in rows),
            "total_tokens": sum(int(r.get("tokens") or 0) for r in rows),
            "total_steps": sum(int(r.get("steps") or 0) for r in rows),
            "total_wall_ms": sum(int(r.get("wall_ms") or 0) for r in rows),
            "by_variant": by_variant,
        }
    (run_dir / "results.json").write_text(json.dumps(all_results, ensure_ascii=False, indent=2), encoding="utf-8")
    (run_dir / "summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    return summary


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", default=str(ROOT / "build" / "tests" / "ULin Hub.Tests.exe"))
    parser.add_argument("--run-dir", default=str(ROOT / "build/eval-runs" / "ulincore-schedule-compare"))
    parser.add_argument("--settings", default=str(ROOT / "x64" / "Release" / "data" / "ulincore" / "settings.json"))
    parser.add_argument("--arms", default="baseline,ulincore")
    parser.add_argument("--trials", type=int, default=1)
    parser.add_argument("--timeout-s", type=float, default=420.0)
    parser.add_argument("--max-tokens", type=int, default=None)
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
    if args.max_tokens is not None:
        model_config["maxTokens"] = args.max_tokens
        public_model["maxTokens"] = args.max_tokens
        public_model["maxTokensOverride"] = args.max_tokens
        for provider in settings_data.get("providers", []):
            if provider.get("id") != settings_data.get("selectedProvider"):
                continue
            for model in provider.get("models", []):
                if model.get("id") == settings_data.get("selectedModel"):
                    model["maxOutputTokens"] = args.max_tokens
    settings_copy.write_text(json.dumps(settings_data, ensure_ascii=False, indent=2), encoding="utf-8")

    cases, info = schedule_task_suite()
    arms = [a.strip() for a in args.arms.split(",") if a.strip()]
    manifest = {
        "task": info["task"],
        "arms": arms,
        "trials": args.trials,
        "model": public_model,
        "limits": {"maxSteps": 0, "maxToolFailures": 0},
        "baseline": {"kind": "plain OpenAI tool-calling ReAct loop; reusable Python script"},
        "ulincore": {"kind": "generic test-console --chat; rawGen builtin.js Intent"},
        "schema": wc.schema_provenance(settings_data),
        "workspacePolicy": "separate fresh workspace per trial/arm",
        "c0": "authoring only; no current answer is required",
    }
    (run_dir / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    (run_dir / "prompts.json").write_text(
        json.dumps(
            {
                "baseline_first": baseline_author_message(info),
                "baseline_followup_template": wc.baseline_followup_message({"shows": "example", "gap": 0}),
                "ulincore_first": cases["C0"]["text"],
                "ulincore_followup": "/it " + info["ulincore_intent_name"] + " {...}",
            },
            ensure_ascii=False,
            indent=2,
        ),
        encoding="utf-8",
    )
    print(f"model={public_model['model']} base={public_model['baseUrl']} trials={args.trials} arms={arms}", flush=True)
    all_results: list[dict] = []
    for trial in range(1, args.trials + 1):
        order = arms if trial % 2 else list(reversed(arms))
        for arm in order:
            print(f"[trial {trial}] arm={arm}", flush=True)
            rows = run_schedule_arm(
                arm, run_dir, trial, cases, info, model_config, exe, settings_copy, args.timeout_s
            )
            all_results.extend(rows)
            for row in rows:
                print(
                    f"  {row['variant']} success={int(bool(row['score'].get('success')))} "
                    f"steps={row.get('steps')} tokens={row.get('tokens')} "
                    f"wall_ms={row.get('wall_ms')} error={row.get('error', '')[:120]}",
                    flush=True,
                )
    summary = build_summary(all_results, run_dir)
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
