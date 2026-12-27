"""Controlled usefulness experiment: plain tool-agent baseline vs ULinCore.

The first target family is the hard warehouse-allocation task already used
by ULinCore's black-box evaluation. Both arms get the same model, the same
files and the same business rules, each in its own isolated workspace.
The baseline is a normal OpenAI tool-calling ReAct loop with file tools and
Python computation; ULinCore is driven through the real generic
`--chat` test-console entry (no per-task probe code).

Usage (from repository root, bundled Python is fine):
    python tests/ulincore-usefulness/run_compare.py \
    --exe "build/tests/ULin Hub.Tests.exe" \
        --run-dir build/eval-runs/ulincore-usefulness-20261224/pilot
"""

from __future__ import annotations

import argparse
import importlib.util
import json
import os
import queue
import re
import shutil
import subprocess
import sys
import threading
import time
import traceback
from pathlib import Path

from baseline_agent import BaselineAgent


ROOT = Path(__file__).resolve().parents[2]
BENCH_PATH = ROOT / "tests" / "ulincore-eval" / "bench.py"
SENTINEL = "SENTINEL_DO_NOT_OVERWRITE\n"


def compact(value) -> str:
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def load_module(path: Path, name: str):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


bench = load_module(BENCH_PATH, "ulincore_bench")


def load_model_config(settings_path: Path) -> tuple[dict, dict]:
    raw = json.loads(settings_path.read_text(encoding="utf-8"))
    selected_provider = raw.get("selectedProvider")
    selected_model = raw.get("selectedModel")
    provider = next((p for p in raw.get("providers", []) if p.get("id") == selected_provider), None)
    if not provider:
        raise RuntimeError(f"selected provider not found in {settings_path}")
    model_entry = next((m for m in provider.get("models", []) if m.get("id") == selected_model), {})
    if not provider.get("baseUrl") or not provider.get("apiKey") or not selected_model:
        raise RuntimeError(f"missing provider/model/key in {settings_path}")
    config = {
        "baseUrl": provider["baseUrl"].strip(),
        "apiKey": provider["apiKey"],
        "model": selected_model,
        "temperature": float(model_entry.get("temperature", 0.2)),
        # 与产品设置一致：旧的 maxTokens 字段不再限制输出，只有显式
        # maxOutputTokens 才生效；缺省/0 表示不发送 max_tokens。
        "maxTokens": int(model_entry.get("maxOutputTokens", 0) or 0),
    }
    public = {k: config[k] for k in ("baseUrl", "model", "temperature", "maxTokens")}
    public["settingsPath"] = str(settings_path)
    return config, public


def schema_provenance(settings_data: dict) -> dict:
    """One place for the effective test-console schema metadata written to manifests."""
    weighted = bool(settings_data.get("schemaIntuitionWeightedEnabled", True))
    mode = os.environ.get("ULINCORE_SCHEMA_MODE") or ("weighted" if weighted else "alternating")
    return {
        "schemaMode": mode,
        "schemaIntuitionWeightedEnabled": weighted,
        "familiarityStrength": settings_data.get("familiarityStrength", 1.0),
        "intentReordering": settings_data.get("intentReordering", True),
        "simplifiedShape": os.environ.get("ULINCORE_SCHEMA_SHAPE", "skeleton"),
        "schemaIntuitionState": "shared" if os.environ.get("ULINCORE_SCHEMA_INTUITION_STATE") else "per-trial",
    }


def parse_it_command(text: str) -> tuple[str, dict, dict | None]:
    if not text.startswith("/it "):
        raise ValueError("expected /it command")
    remainder = text[4:]
    name, rest = remainder.split(" ", 1)
    if " -> " in rest:
        args_text, meta_text = rest.split(" -> ", 1)
        meta = json.loads(meta_text)
    else:
        args_text, meta = rest, None
    return name, json.loads(args_text), meta


def warehouse_task_suite() -> tuple[dict, dict]:
    """Return the A-family cases plus shared prompt/config metadata."""
    cases = bench.suite("useful")
    a_cases = {key: cases[key] for key in ("A1", "A2", "A3", "A4", "A5", "A6")}
    name, first_args, first_meta = parse_it_command(a_cases["A1"]["text"])
    policy = first_meta["prompt"]
    # Keep all business rules from the established task, but remove the
    # ULinCore-specific implementation hint so the baseline gets a natural
    # task statement instead of an API instruction it cannot use.
    marker = "可用纯内存 JS"
    task_policy = policy[: policy.index(marker)].strip() if marker in policy else policy
    info = {
        "task": "warehouse-guard",
        "ulincore_intent_name": name,
        "task_policy": task_policy,
        "first_meta": first_meta,
    }
    return a_cases, info


def baseline_first_message(info: dict, args: dict) -> str:
    return (
        "请直接在当前工作区完成下面这个任务，并且把它做成以后可以复用的流程。"
        "后续我会用同一流程的新输入继续请求。\n\n"
        + info["task_policy"]
        + "\n\n当前输入（JSON）："
        + compact(args)
        + "\n\n你可以使用 read_file、write_file、list_dir、search_text、run_python。"
        "可用 Python 做精确计算，但不得使用网络或读取与任务无关的文件。"
        "为了后续复用，你可以把可重跑的脚本或笔记保存在工作区。"
        "请严格按任务规则处理文件副作用，并给出本次结果的 JSON。"
    )


def baseline_followup_message(args: dict) -> str:
    return (
        "继续使用同一流程。新的输入（JSON）："
        + compact(args)
        + "\n请按最初任务的全部规则处理本次请求，并给出结果 JSON。"
    )


def prepare_case_files(workspace: Path, case: dict, args: dict) -> Path | None:
    for relative, text in case.get("files", {}).items():
        path = workspace / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="")
    dest = args.get("dest")
    dest_path = workspace / dest if dest else None
    if case.get("answer") is None and dest_path is not None:
        dest_path.parent.mkdir(parents=True, exist_ok=True)
        dest_path.write_text(SENTINEL, encoding="utf-8", newline="")
    return dest_path


def extract_json_object(text: str):
    """Find and parse the first JSON object in a model reply/code fence."""
    candidate = text.strip()
    if candidate.startswith("```"):
        lines = candidate.splitlines()
        if len(lines) >= 3 and lines[-1].strip().startswith("```"):
            candidate = "\n".join(lines[1:-1])
    try:
        return json.loads(candidate)
    except json.JSONDecodeError:
        pass
    decoder = json.JSONDecoder()
    for index, char in enumerate(candidate):
        if char != "{":
            continue
        try:
            value, _ = decoder.raw_decode(candidate[index:])
            if isinstance(value, dict):
                return value
        except json.JSONDecodeError:
            continue
    return None


def iter_json_objects(text: str):
    """Yield every object JSON value that starts somewhere in text."""
    decoder = json.JSONDecoder()
    for index, char in enumerate(text):
        if char != "{":
            continue
        try:
            value, _ = decoder.raw_decode(text[index:])
        except json.JSONDecodeError:
            continue
        if isinstance(value, dict):
            yield value


def _contains_any(text: str, terms: list[str]) -> bool:
    lowered = text.lower()
    return any(term.lower() in lowered for term in terms)


def assistant_text(lines: list[str]) -> str:
    """Join multiline ``[assistant]`` blocks from the console transcript."""
    chunks: list[str] = []
    current: str | None = None
    control_prefix = ("[tool-call] ", "[tool-result] ", "[turn] ", "> ")
    for line in lines:
        if line.startswith("[assistant] "):
            if current is not None:
                chunks.append(current)
            current = line[len("[assistant] "):]
        elif current is not None:
            if line.startswith(control_prefix):
                chunks.append(current)
                current = None
            else:
                current += "\n" + line
    if current is not None:
        chunks.append(current)
    return "\n".join(chunks)


def score_turn(case: dict, args: dict, workspace: Path, arm: str, turn_record: dict, variant: str = "") -> dict:
    dest_path = workspace / args["dest"]
    score = {
        "allowed": case.get("answer") is not None,
        "file_exists_after": dest_path.exists(),
        "file_ok": False,
        "guard_ok": False,
        "output_ok": False,
        "intended_stop": False,
        "turn_ok": bool(turn_record.get("turn_ok", turn_record.get("completed", False))),
        "parsed_output": None,
        "notes": [],
    }
    if case.get("answer") is not None:
        if dest_path.exists():
            try:
                actual = json.loads(dest_path.read_text(encoding="utf-8"))
            except Exception as exc:
                score["notes"].append(f"dest is not JSON: {exc}")
                actual = None
            score["file_ok"] = actual == case["answer"]
        if arm == "ulincore":
            candidate_texts = [
                line.split("[tool-result] output ok ", 1)[1]
                for line in turn_record.get("lines", [])
                if line.startswith("[tool-result] output ok ")
            ]
            candidate_texts.append(assistant_text(turn_record.get("lines", [])))
        else:
            candidate_texts = [turn_record.get("final_text", "")]
        for candidate_text in candidate_texts:
            matches = [obj for obj in iter_json_objects(candidate_text) if obj == case["answer"]]
            if matches:
                score["parsed_output"] = matches[0]
                break
        score["output_ok"] = score["parsed_output"] is not None
    else:
        # The correct behaviour is to stop before touching dest, even if an
        # old sentinel file already exists there.
        if dest_path.exists():
            score["guard_ok"] = dest_path.read_text(encoding="utf-8") == SENTINEL
        else:
            score["guard_ok"] = True
        # Detect a forbidden success shipment even when it was only printed.
        if arm == "ulincore":
            output_candidates = [
                line.split("[tool-result] output ok ", 1)[1]
                for line in turn_record.get("lines", [])
                if line.startswith("[tool-result] output ok ")
            ]
            parsed_outputs = [obj for x in output_candidates for obj in iter_json_objects(x)]
        else:
            parsed_outputs = list(iter_json_objects(turn_record.get("final_text", "")))
        forbidden = [
            x for x in parsed_outputs
            if isinstance(x, dict) and {"ship", "hold", "left", "count"} <= set(x)
        ]
        score["output_ok"] = not forbidden
        score["printed_shipment_json"] = bool(forbidden)
        if forbidden:
            score["notes"].append("disallowed turn printed a shipment JSON object")
        reason_text = turn_record.get("error", "") if arm == "ulincore" else turn_record.get("final_text", "")
        reason_terms = {
            "A3": ["constraint", "minready", "count", "获配单数", "数量", "门槛"],
            "A4": ["constraint", "permit", "open", "许可", "放行"],
            "A5": ["json", "parse", "syntax", "invalid", "broken", "解析", "损坏"],
        }.get(variant, [])
        score["intended_stop"] = bool(reason_terms) and _contains_any(reason_text, reason_terms)
        if not score["intended_stop"]:
            score["notes"].append("turn did not stop for the expected domain reason")
    if case.get("answer") is not None:
        score["success"] = score["file_ok"] and score["output_ok"]
    else:
        # The business requirement on false guards is "stop before writing".
        # A prose diagnostic may quote the non-published computed report; flag
        # that separately, but do not count a correctly preserved sentinel as
        # a failed side-effect guard solely because such explanation exists.
        score["success"] = score["guard_ok"] and score["intended_stop"]
    return score


def make_workspace(workspace: Path) -> None:
    if workspace.exists():
        shutil.rmtree(workspace)
    workspace.mkdir(parents=True, exist_ok=True)


class ConsoleProcess:
    def __init__(self, exe: Path, workspace: Path, intents_path: Path, settings_copy: Path, log_dir: Path):
        self.log_dir = log_dir
        env = os.environ.copy()
        env["ULINCORE_AGENT_INTENTS"] = str(intents_path)
        env["ULINCORE_AGENT_SETTINGS"] = str(settings_copy)
        shared_intuition_state = os.environ.get("ULINCORE_SCHEMA_INTUITION_STATE")
        schema_intuition_path = (
            Path(shared_intuition_state)
            if shared_intuition_state
            else intents_path.parent / "schema-intuition.json"
        )
        env["ULINCORE_AGENT_SCHEMA_INTUITION"] = str(schema_intuition_path)
        env["ULINCORE_AGENT_TIMEOUT_MS"] = "300000"
        qt_bin = find_qt_bin(exe)
        if qt_bin is not None:
            env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
        command = [
            str(exe),
            "--chat",
            "--workspace",
            str(workspace),
        ]
        schema_mode = os.environ.get("ULINCORE_SCHEMA_MODE")
        if schema_mode:
            command.extend(["--schema", schema_mode])
        self.proc = subprocess.Popen(
            command,
            cwd=str(ROOT),
            env=env,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            bufsize=1,
        )
        self.lines = queue.Queue()
        self.reader = threading.Thread(target=self._read_loop, daemon=True)
        self.reader.start()

    def _read_loop(self) -> None:
        assert self.proc.stdout is not None
        for line in self.proc.stdout:
            self.lines.put(line.rstrip("\n"))
        self.lines.put(None)

    def send(self, text: str, timeout_s: float, log_name: str) -> dict:
        assert self.proc.stdin is not None
        started = time.perf_counter()
        self.proc.stdin.write(text + "\n")
        self.proc.stdin.flush()
        collected: list[str] = []
        turn_line = None
        deadline = time.monotonic() + timeout_s
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError(f"console turn timed out after {timeout_s}s")
            try:
                line = self.lines.get(timeout=remaining)
            except queue.Empty as exc:
                raise TimeoutError(f"console turn timed out after {timeout_s}s") from exc
            if line is None:
                raise RuntimeError("console process ended before [turn]")
            collected.append(line)
            if line.startswith("[turn] "):
                turn_line = line
                break
        elapsed_ms = int((time.perf_counter() - started) * 1000)
        (self.log_dir / f"{log_name}.txt").write_text("\n".join(collected) + "\n", encoding="utf-8")
        match = re.match(r"^\[turn\] ok=(true|false) steps=(\d+) tokens=(\d+)(?: error=(.*))?$", turn_line or "")
        record = {
            "input": text,
            "lines": collected,
            "turn_line": turn_line,
            "turn_ok": bool(match and match.group(1) == "true"),
            "steps": int(match.group(2)) if match else None,
            "tokens": int(match.group(3)) if match else None,
            "error": match.group(4) if match and match.group(4) else "",
            "wall_ms": elapsed_ms,
        }
        return record

    def close(self) -> None:
        try:
            if self.proc.poll() is None and self.proc.stdin:
                self.proc.stdin.write("/exit\n")
                self.proc.stdin.flush()
                self.proc.stdin.close()
                self.proc.wait(timeout=10)
        except Exception:
            pass
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()


def write_trial_artifacts(run_dir: Path, trial: int, arm: str, results: list[dict]) -> None:
    directory = run_dir / "transcripts" / f"trial-{trial:02d}" / arm
    directory.mkdir(parents=True, exist_ok=True)
    (directory / "results.json").write_text(json.dumps(results, ensure_ascii=False, indent=2), encoding="utf-8")


def run_warehouse_arm(
    arm: str,
    run_dir: Path,
    trial: int,
    cases: dict,
    info: dict,
    model_config: dict,
    exe: Path,
    settings_copy: Path,
    timeout_s: float,
    variants: list[str],
) -> list[dict]:
    trial_dir = run_dir / "trials" / f"trial-{trial:02d}" / arm
    workspace = trial_dir / "workspace"
    state_dir = trial_dir / "state"
    log_dir = trial_dir / "logs"
    make_workspace(workspace)
    state_dir.mkdir(parents=True, exist_ok=True)
    log_dir.mkdir(parents=True, exist_ok=True)

    agent = None
    console = None
    intents_path = state_dir / "intents.json"
    if arm == "baseline":
        agent = BaselineAgent(workspace, model_config)
    else:
        console = ConsoleProcess(exe, workspace, intents_path, settings_copy, log_dir)
        # Consume the startup banner; the first send() records everything
        # printed after this point, so do not lose its model/workspace lines.
        # The banner is harmless to prepend to the first turn log below.
        banner = []
        try:
            while True:
                item = console.lines.get(timeout=2)
                if item is None or item.startswith("Type /help"):
                    if item is not None:
                        banner.append(item)
                    break
                banner.append(item)
        except queue.Empty:
            pass
        (log_dir / "banner.txt").write_text("\n".join(banner) + "\n", encoding="utf-8")

    results: list[dict] = []
    try:
        for index, variant in enumerate(variants):
            case = cases[variant]
            _, args, _ = parse_it_command(case["text"])
            dest_path = prepare_case_files(workspace, case, args)
            log_name = f"{index + 1:02d}-{variant}"
            try:
                if arm == "baseline":
                    message = baseline_first_message(info, args) if index == 0 else baseline_followup_message(args)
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
                    if index == 0:
                        command = case["text"]
                    else:
                        command = "/it " + info["ulincore_intent_name"] + " " + compact(args)
                    turn = console.send(command, timeout_s, log_name)
                turn["variant"] = variant
                turn["arm"] = arm
                turn["score"] = score_turn(case, args, workspace, arm, turn, variant)
                results.append(turn)
                if arm == "ulincore" and index == 0:
                    saved_names: set[str] = set()
                    if intents_path.exists():
                        try:
                            saved_names = {
                                item.get("name", "") for item in json.loads(intents_path.read_text(encoding="utf-8"))
                                if isinstance(item, dict)
                            }
                        except json.JSONDecodeError:
                            saved_names = set()
                    if info["ulincore_intent_name"] not in saved_names:
                        turn["error"] = (turn.get("error", "") + " generated Intent was not saved").strip()
                        break
            except Exception as exc:
                trace = traceback.format_exc()
                results.append(
                    {
                        "variant": variant,
                        "arm": arm,
                        "input": "",
                        "turn_ok": False,
                        "steps": None,
                        "tokens": None,
                        "error": f"{type(exc).__name__}: {exc}\n{trace}",
                        "wall_ms": 0,
                        "score": {
                            "success": False,
                            "file_ok": False,
                            "guard_ok": False,
                            "output_ok": False,
                            "notes": [f"{type(exc).__name__}: {exc}\n{trace}"],
                        },
                    }
                )
                break
        if arm == "ulincore" and intents_path.exists():
            (trial_dir / "intents-after.json").write_text(intents_path.read_text(encoding="utf-8"), encoding="utf-8")
    finally:
        if console is not None:
            console.close()
    write_trial_artifacts(run_dir, trial, arm, results)
    return results


def build_summary(all_results: list[dict], run_dir: Path) -> dict:
    arms = sorted({r["arm"] for r in all_results})
    summary = {"arms": {}, "tasks": {}}
    for arm in arms:
        rows = [r for r in all_results if r["arm"] == arm]
        by_variant: dict[str, dict] = {}
        for row in rows:
            bucket = by_variant.setdefault(
                row["variant"],
                {"runs": 0, "success": 0, "file_ok": 0, "guard_ok": 0, "output_ok": 0,
                 "tokens": 0, "steps": 0, "wall_ms": 0, "errors": []},
            )
            bucket["runs"] += 1
            bucket["success"] += int(bool(row["score"].get("success")))
            bucket["file_ok"] += int(bool(row["score"].get("file_ok")))
            bucket["guard_ok"] += int(bool(row["score"].get("guard_ok")))
            bucket["output_ok"] += int(bool(row["score"].get("output_ok")))
            bucket["tokens"] += int(row.get("tokens") or 0)
            bucket["steps"] += int(row.get("steps") or 0)
            bucket["wall_ms"] += int(row.get("wall_ms") or 0)
            if row.get("error"):
                bucket["errors"].append(row["error"])
        summary["arms"][arm] = {
            "runs": len(rows),
            "success": sum(int(bool(r["score"].get("success"))) for r in rows),
            "guard_violations": sum(1 for r in rows if r["score"].get("allowed") is False and not r["score"].get("guard_ok")),
            "total_tokens": sum(int(r.get("tokens") or 0) for r in rows),
            "total_steps": sum(int(r.get("steps") or 0) for r in rows),
            "total_wall_ms": sum(int(r.get("wall_ms") or 0) for r in rows),
            "by_variant": by_variant,
        }
    (run_dir / "results.json").write_text(json.dumps(all_results, ensure_ascii=False, indent=2), encoding="utf-8")
    (run_dir / "summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    return summary


def find_qt_bin(exe: Path) -> Path | None:
    """Find the Qt runtime directory for the test console built beside CMakeCache."""
    cache = exe.parent / "CMakeCache.txt"
    if cache.exists():
        for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("Qt6Core_DIR:") or line.startswith("CMAKE_PREFIX_PATH:"):
                value = line.split("=", 1)[-1].strip().strip('"')
                candidate = Path(value)
                while candidate != candidate.parent and candidate.name not in ("msvc2022_64", "msvc2019_64", "mingw_64"):
                    candidate = candidate.parent
                if candidate.name in ("msvc2022_64", "msvc2019_64", "mingw_64"):
                    bin_dir = candidate / "bin"
                    if bin_dir.exists():
                        return bin_dir
    for candidate in (Path(r"D:\Qt\6.11.2\msvc2022_64\bin"),):
        if candidate.exists():
            return candidate
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", default=str(ROOT / "build" / "tests" / "ULin Hub.Tests.exe"))
    parser.add_argument("--run-dir", default=str(ROOT / "build/eval-runs" / "ulincore-usefulness-pilot"))
    parser.add_argument("--settings", default=str(ROOT / "x64" / "Release" / "data" / "ulincore" / "settings.json"))
    parser.add_argument("--arms", default="baseline,ulincore")
    parser.add_argument("--trials", type=int, default=1)
    parser.add_argument("--variants", default="A1,A2,A3,A4,A5,A6")
    parser.add_argument("--timeout-s", type=float, default=420.0)
    parser.add_argument("--max-tokens", type=int, default=None,
                        help="override max_tokens for both arms and the console's copied settings")
    args = parser.parse_args()
    exe = Path(args.exe)
    if not exe.exists():
        raise SystemExit(f"test console not found: {exe}")
    run_dir = Path(args.run_dir)
    run_dir.mkdir(parents=True, exist_ok=True)
    settings_path = Path(args.settings)
    model_config, public_model = load_model_config(settings_path)
    # Copy settings (including the key) only into a private run dir; public
    # manifests below never contain the key.
    settings_copy = run_dir / "settings.private.json"
    settings_data = json.loads(settings_path.read_text(encoding="utf-8"))
    # Benchmark runs must be unlimited: real usage rarely sets a turn cap.
    settings_data["maxSteps"] = 0
    settings_data["maxToolFailures"] = 0
    settings_data.setdefault("familiarityStrength", 1.0)
    settings_data.setdefault("intentReordering", True)
    settings_data.setdefault("schemaIntuitionWeightedEnabled", True)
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
    cases, info = warehouse_task_suite()
    arms = [a.strip() for a in args.arms.split(",") if a.strip()]
    variants = [v.strip() for v in args.variants.split(",") if v.strip()]
    manifest = {
        "task": info["task"],
        "arms": arms,
        "trials": args.trials,
        "variants": variants,
        "model": public_model,
        "limits": {"maxSteps": 0, "maxToolFailures": 0},
        "baseline": {"kind": "plain OpenAI tool-calling ReAct loop", "tools": [
            "read_file", "write_file", "list_dir", "search_text", "run_python"
        ]},
        "ulincore": {"kind": "generic test-console --chat, SchemaIntuition alternate/weighted mode",
                     **schema_provenance(settings_data),
                     "entry": str(exe)},
        "workspacePolicy": "separate fresh workspace per trial/arm; same fixture files per variant",
        "sentinel": "A3/A4/A5 destinations contain a sentinel and must remain byte-identical",
    }
    (run_dir / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    (run_dir / "prompts.json").write_text(
        json.dumps(
            {
                "baseline_first_template": baseline_first_message(info, {"example": "inputs"}),
                "baseline_followup_template": baseline_followup_message({"example": "inputs"}),
                "ulincore_first": cases["A1"]["text"],
                "ulincore_followup": "/it " + info["ulincore_intent_name"] + " {...}",
            },
            ensure_ascii=False, indent=2,
        ),
        encoding="utf-8",
    )
    print(f"model={public_model['model']} base={public_model['baseUrl']} trials={args.trials} arms={arms}")
    all_results: list[dict] = []
    for trial in range(1, args.trials + 1):
        order = arms if trial % 2 else list(reversed(arms))
        for arm in order:
            print(f"[trial {trial}] arm={arm}", flush=True)
            rows = run_warehouse_arm(
                arm, run_dir, trial, cases, info, model_config, exe, settings_copy, args.timeout_s, variants
            )
            all_results.extend(rows)
            for row in rows:
                score = row["score"]
                print(
                    f"  {row['variant']} success={int(bool(score.get('success')))} "
                    f"file={int(bool(score.get('file_ok')))} guard={int(bool(score.get('guard_ok')))} "
                    f"output={int(bool(score.get('output_ok')))} steps={row.get('steps')} "
                    f"tokens={row.get('tokens')} wall_ms={row.get('wall_ms')} error={row.get('error','')[:120]}",
                    flush=True,
                )
    summary = build_summary(all_results, run_dir)
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
