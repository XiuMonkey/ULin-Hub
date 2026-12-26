"""Export readable transcripts from any completed usefulness benchmark run.

Pass one or more completed warehouse/gate run directories.  With no paths the
script looks for ``warehouse/`` and ``gate/`` below ``--run-root``.  Exported
Markdown is a derived review artifact, not part of the raw benchmark output.
"""

from __future__ import annotations

import json
import argparse
from pathlib import Path

from baseline_agent import SYSTEM_PROMPT


ROOT = Path(__file__).resolve().parents[2]


def code_block(text: str, lang: str = "text") -> list[str]:
    return ["```" + lang, text.rstrip(), "```", ""]


def render_baseline_turn(index: int, row: dict, raw: dict | None = None) -> list[str]:
    raw = raw or row.get("raw") or {}
    lines = [f"## turn {index} — {row.get('variant', '')}", ""]
    lines += ["### 用户消息（原文）", ""] + code_block(row.get("input", ""))
    lines += ["### 结果", "", f"turn_ok={row.get('turn_ok')} steps={row.get('steps')} "
              f"tokens={row.get('tokens')} error={row.get('error', '')}", ""]
    texts = raw.get("assistant_texts", [])
    if texts:
        lines += ["### 模型文本（按返回顺序，原文）", ""]
        for i, text in enumerate(texts, 1):
            lines += [f"**[{i}]**", ""] + code_block(text, "markdown")
    calls = raw.get("tool_calls", [])
    if calls:
        lines += ["### 工具调用与结果（按调用顺序，原文）", ""]
        for i, call in enumerate(calls, 1):
            lines += [f"**[{i}] {call.get('name')}**", ""]
            lines += ["arguments:", ""] + code_block(json.dumps(call.get("arguments", {}),
                                                                ensure_ascii=False, indent=2), "json")
            lines += ["result:", ""] + code_block(str(call.get("result", "")))
    return lines


def render_ulincore_turn(index: int, row: dict) -> list[str]:
    lines = [f"## turn {index} — {row.get('variant', '')}", ""]
    lines += ["### 用户输入 / `/it` 原文", ""] + code_block(row.get("input", ""))
    lines += ["### 控制台原始输出（stdout 原文）", ""]
    lines += code_block("\n".join(row.get("lines", [])))
    lines += ["### 结果", "", f"turn_ok={row.get('turn_ok')} steps={row.get('steps')} "
              f"tokens={row.get('tokens')} error={row.get('error', '')}", ""]
    return lines


def export_warehouse(run: Path, out: Path, title: str = "") -> list[tuple[str, list[str]]]:
    run_name = run.name
    outputs: list[tuple[str, list[str]]] = []
    for transcript in sorted((run / "transcripts").glob("trial-*/**/results.json")):
        rows = json.loads(transcript.read_text(encoding="utf-8"))
        if not rows:
            continue
        arm = rows[0]["arm"]
        trial = transcript.parent.parent.name
        doc = [f"# {title} — {arm} — {trial}", ""]
        if arm == "baseline":
            doc += ["## 系统提示（固定原文）", ""] + code_block(SYSTEM_PROMPT, "text")
        else:
            doc += ["ULinCore 的系统提示由 Kernel/PromptBuilder 按产品 generation 路径动态构造；"
                    "下面的用户命令和控制台原始输出是未加工的 stdin/stdout 记录。", ""]
        for index, row in enumerate(rows, 1):
            doc += render_baseline_turn(index, row) if arm == "baseline" else render_ulincore_turn(index, row)
        filename = f"{run_name}-{trial}-{arm}.md"
        (out / filename).write_text("\n".join(doc), encoding="utf-8")
        outputs.append((filename, [f"{run_name}/{trial}/{arm}"]))
    return outputs


def export_gate(run: Path, out: Path, title: str = "") -> list[tuple[str, list[str]]]:
    run_name = run.name
    rows = json.loads((run / "results.json").read_text(encoding="utf-8"))
    logs = run / "trials"
    outputs: list[tuple[str, list[str]]] = []
    for trial in sorted({r["trial"] for r in rows}):
        for arm in ("baseline", "ulincore"):
            selected = [r for r in rows if r["trial"] == trial and r["arm"] == arm]
            doc = [f"# {title} — {arm} — trial-{trial:02d}", ""]
            if arm == "baseline":
                doc += ["## 系统提示（固定原文）", ""] + code_block(SYSTEM_PROMPT, "text")
            else:
                doc += ["ULinCore 的系统提示由 Kernel/PromptBuilder 按产品 generation 路径动态构造；"
                        "下面的用户命令和控制台原始输出是未加工的 stdin/stdout 记录。", ""]
            for index, row in enumerate(selected, 1):
                if arm == "baseline":
                    variant = row["variant"]
                    log_path = logs / f"trial-{trial:02d}" / arm / "logs" / f"{index:02d}-{variant}.json"
                    raw = json.loads(log_path.read_text(encoding="utf-8")) if log_path.exists() else {}
                    doc += render_baseline_turn(index, row, raw)
                else:
                    doc += render_ulincore_turn(index, row)
            filename = f"{run_name}-trial-{trial:02d}-{arm}.md"
            (out / filename).write_text("\n".join(doc), encoding="utf-8")
            outputs.append((filename, [f"{run_name}/trial-{trial:02d}/{arm}"]))
    return outputs


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="*", help="completed warehouse/gate run directories")
    parser.add_argument("--run-root", default="", help="default parent containing warehouse/ and gate/")
    parser.add_argument("--out-dir", default="", help="output directory (default: <run-root>/dialogue-export)")
    args = parser.parse_args()
    run_root = Path(args.run_root) if args.run_root else ROOT / "build/eval-runs"
    out = Path(args.out_dir) if args.out_dir else run_root / "dialogue-export"
    runs = [Path(p) for p in args.runs]
    if not runs:
        runs = [run_root / name for name in ("warehouse", "gate") if (run_root / name).exists()]
    if not runs:
        raise SystemExit("no completed run directories found")
    out.mkdir(parents=True, exist_ok=True)
    files: list[tuple[str, list[str]]] = []
    for run in runs:
        if (run / "transcripts").is_dir():
            files += export_warehouse(run, out, "库存分配对照")
        elif (run / "results.json").exists() and (run / "trials").is_dir():
            files += export_gate(run, out, "门控发布对照")
        else:
            raise SystemExit(f"not a completed warehouse/gate run: {run}")
    index = ["# 对照实验对话原文索引", "",
             "这些文件由 `tests/ulincore-usefulness/export_review.py` 从原始结果导出。",
             "基线文件包含固定系统提示、每轮用户消息、按返回顺序的模型文本、工具调用参数和结果。",
             "ULinCore 文件包含每轮 `/it` 命令原文和控制台 stdout 原文。", ""]
    for filename, sources in files:
        index += [f"- [{filename}]({filename}) — {', '.join(sources)}"]
    index += ["", "说明：基线后面的变体仍使用同一会话；用户消息是简短的“继续使用同一流程”",
              "或“继续使用你之前保存的同一流程”的原文，完整首轮业务规则在每份文件的第一个",
              "用户消息里。所有路径与 JSON 均按原始记录展示。", ""]
    (out / "INDEX.md").write_text("\n".join(index), encoding="utf-8")
    print(f"exported {len(files)} transcript files and INDEX.md to {out}")


if __name__ == "__main__":
    main()
