"""Long-horizon repeated-step comparison: baseline vs ULinCore alternating/weighted schema modes.

One trial is a single long task with 32 sequential settlement rounds in the
same workspace. Baseline keeps the same ReAct chat history and may save Python
helpers. ULinCore generates one reusable Intent in round 1 and replays it in
rounds 2..32. Both arms use the same model, settings, order fixtures and exact
receipt checks.

Usage (from repository root):
    python tests/ulincore-usefulness/run_long_compare.py \
        --settings build/eval-runs/.../settings/weighted.json \
        --run-dir build/eval-runs/.../weighted --arms ulincore --trials 4
"""

from __future__ import annotations

import argparse
import json
import os
import queue
import time
from pathlib import Path

from baseline_agent import BaselineAgent
from run_compare import (
    ROOT,
    ConsoleProcess,
    assistant_text,
    compact,
    iter_json_objects,
    make_workspace,
    schema_provenance,
)


INTENT_NAME = "long_ledger"
DEFAULT_ROUNDS = 32
POLICY = (
    "长程结算流水线：你会依次收到32个结算单，每轮给一个新的订单 JSON 文件路径和回执路径。"
    "每轮必须严格按同一规则独立完成，不能跳过、合并或输出其它订单。"
    "订单 JSON 是对象：id、customer、tier（gold/silver/standard）、coupon（空字符串、SAVE10、FLAT500）、"
    "rush（布尔）、items（数组，每项含 sku、qty、unitCents）。"
    "所有金额均为整数分。计算规则："
    "1) gross = Σ(qty * unitCents)；"
    "2) 等级折扣：gold=15%，silver=7%，standard=0%，按百分数四舍五入到分（正数 half-up）；"
    "3) afterTier = gross - 等级折扣；优惠券：SAVE10=afterTier 的10%，FLAT500=min(500,afterTier)，空字符串=0；"
    "4) afterCoupon = afterTier - 优惠券折扣；运费 shipping：仅当 rush 为真且 afterCoupon<50000 时为999，否则0；"
    "5) 税 tax = (afterCoupon+shipping) 的8%，四舍五入到分；total = afterCoupon+shipping+tax。"
    "每轮读取订单文件，将回执写入指定的 dest 文件，并输出同一个 JSON 对象。"
    "回执字段必须是 id、customer、tier、grossCents、tierDiscountCents、couponCode、couponDiscountCents、"
    "shippingCents、taxCents、totalCents；couponCode 原样回显订单 coupon。"
    "不得访问网络或修改本轮回执之外的文件。该规则对以后每次复用都成立。"
)


def round_half_up_pct(amount: int, percent: int) -> int:
    return (amount * percent + 50) // 100


def make_order(index: int) -> dict:
    """Deterministic fixture with tier/coupon/rush/price variation."""
    tiers = ("standard", "silver", "gold")
    coupons = ("", "SAVE10", "FLAT500", "SAVE10")
    number = index + 1
    items = [
        {
            "sku": "KIT-A",
            "qty": 1 + (index % 4),
            "unitCents": 12450 + (index * 137) % 6200,
        },
        {
            "sku": "KIT-B",
            "qty": 1 + (index * 2) % 3,
            "unitCents": 7800 + (index * 97) % 4300,
        },
        {
            "sku": "KIT-C",
            "qty": 1 + index % 2,
            "unitCents": 23900 + (index * 211) % 8700,
        },
    ]
    return {
        "id": f"LONG-{number:03d}",
        "customer": f"customer-{number:03d}",
        "tier": tiers[index % len(tiers)],
        "coupon": coupons[(index * 3) % len(coupons)],
        "rush": (index % 3 == 0),
        "items": items,
    }


def expected_receipt(order: dict) -> dict:
    gross = sum(int(item["qty"]) * int(item["unitCents"]) for item in order["items"])
    tier_percent = {"gold": 15, "silver": 7, "standard": 0}[order["tier"]]
    tier_discount = round_half_up_pct(gross, tier_percent)
    after_tier = gross - tier_discount
    coupon = order["coupon"]
    if coupon == "SAVE10":
        coupon_discount = round_half_up_pct(after_tier, 10)
    elif coupon == "FLAT500":
        coupon_discount = min(500, after_tier)
    else:
        coupon_discount = 0
    after_coupon = after_tier - coupon_discount
    shipping = 999 if order["rush"] and after_coupon < 50000 else 0
    tax = round_half_up_pct(after_coupon + shipping, 8)
    return {
        "id": order["id"],
        "customer": order["customer"],
        "tier": order["tier"],
        "grossCents": gross,
        "tierDiscountCents": tier_discount,
        "couponCode": coupon,
        "couponDiscountCents": coupon_discount,
        "shippingCents": shipping,
        "taxCents": tax,
        "totalCents": after_coupon + shipping + tax,
    }


def make_cases(rounds: int) -> list[dict]:
    cases: list[dict] = []
    for index in range(rounds):
        number = index + 1
        order = make_order(index)
        cases.append(
            {
                "variant": f"L{number:02d}",
                "order": order,
                "args": {
                    "order": f"orders/L{number:02d}.json",
                    "dest": f"receipts/L{number:02d}.json",
                },
                "answer": expected_receipt(order),
            }
        )
    return cases


def baseline_first_message(rounds: int, args: dict) -> str:
    return (
        f"这是一个由{rounds}个连续结算步骤组成的长程任务；后续每轮会给出同一流程的新订单。"
        "请一直使用同一套规则处理，并在工作区保存可复用的脚本或笔记。\n\n"
        + POLICY
        + "\n\n当前输入（JSON）："
        + compact(args)
        + "\n\n你可以使用 read_file、write_file、list_dir、search_text、run_python。"
        "可用 Python 做精确计算，但不得使用网络或读取与任务无关的文件。"
        "请严格按规则写回执并给出本次的 JSON。"
    )


def baseline_followup_message(round_index: int, rounds: int, args: dict) -> str:
    return (
        f"继续同一长流程的第{round_index + 1}/{rounds}轮。新的输入（JSON）："
        + compact(args)
        + "\n请按最初的全部规则处理本轮订单，写入本轮回执并给出结果 JSON。"
    )


def ulincore_first_command(args: dict) -> str:
    meta = {
        "tags": ["save"],
        "generationMode": {"allowBareLiterals": False},
        "prompt": POLICY + " 请生成一个可复用的 Intent，用整数计算并写回执。",
    }
    return (
        "/it "
        + INTENT_NAME
        + " "
        + compact(args)
        + " -> "
        + compact(meta)
    )


def ulincore_followup_command(args: dict) -> str:
    return "/it " + INTENT_NAME + " " + compact(args)


def prepare_order(workspace: Path, case: dict) -> None:
    path = workspace / case["args"]["order"]
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(case["order"], ensure_ascii=False, indent=2), encoding="utf-8")


def score_round(case: dict, workspace: Path, arm: str, turn: dict) -> dict:
    dest = workspace / case["args"]["dest"]
    score = {
        "file_ok": False,
        "output_ok": False,
        "turn_ok": bool(turn.get("turn_ok", False)),
        "success": False,
    }
    if dest.exists():
        try:
            actual = json.loads(dest.read_text(encoding="utf-8"))
        except Exception:
            actual = None
        score["file_ok"] = actual == case["answer"]
    if arm == "baseline":
        candidates = [turn.get("final_text", "")]
    else:
        output_lines = [
            line.split("[tool-result] output ok ", 1)[1]
            for line in turn.get("lines", [])
            if line.startswith("[tool-result] output ok ")
        ]
        candidates = [assistant_text(turn.get("lines", []))] + output_lines
    for candidate in candidates:
        if any(obj == case["answer"] for obj in iter_json_objects(candidate)):
            score["output_ok"] = True
            break
    score["success"] = score["turn_ok"] and score["file_ok"] and score["output_ok"]
    return score


def aggregate(rows: list[dict], planned: int, arm: str) -> dict:
    by_variant: dict[str, dict] = {}
    for row in rows:
        bucket = by_variant.setdefault(row["variant"], {
            "runs": 0, "success": 0, "strict_success": 0, "tokens": 0,
            "steps": 0, "wall_ms": 0, "errors": [],
        })
        bucket["runs"] += 1
        bucket["success"] += int(bool(row["score"].get("success")))
        bucket["strict_success"] += int(bool(row.get("strict_success")))
        bucket["tokens"] += int(row.get("tokens") or 0)
        bucket["steps"] += int(row.get("steps") or 0)
        bucket["wall_ms"] += int(row.get("wall_ms") or 0)
        if row.get("error"):
            bucket["errors"].append(row["error"])
    summary = {
        "arm": arm,
        "planned": planned,
        "runs": len(rows),
        "success": sum(int(bool(r["score"].get("success"))) for r in rows),
        "strict_success": sum(int(bool(r.get("strict_success"))) for r in rows),
        "total_tokens": sum(int(r.get("tokens") or 0) for r in rows),
        "total_steps": sum(int(r.get("steps") or 0) for r in rows),
        "total_wall_ms": sum(int(r.get("wall_ms") or 0) for r in rows),
        "by_variant": by_variant,
    }
    return summary


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", default=str(ROOT / "build" / "tests" / "ULin Hub.Tests.exe"))
    parser.add_argument("--run-dir", default=str(ROOT / "build" / "eval-runs" / "ulincore-long-compare"))
    parser.add_argument("--settings", default=str(ROOT / "x64" / "Release" / "data" / "ulincore" / "settings.json"))
    parser.add_argument("--arms", default="baseline,ulincore")
    parser.add_argument("--trials", type=int, default=1)
    parser.add_argument("--rounds", type=int, default=DEFAULT_ROUNDS)
    parser.add_argument("--timeout-s", type=float, default=420.0)
    args = parser.parse_args()
    if args.rounds < 1 or args.trials < 1:
        raise SystemExit("rounds and trials must be positive")
    run_dir = Path(args.run_dir)
    run_dir.mkdir(parents=True, exist_ok=True)
    exe = Path(args.exe)
    settings_path = Path(args.settings)
    raw_settings = json.loads(settings_path.read_text(encoding="utf-8"))
    selected_provider = raw_settings.get("selectedProvider")
    selected_model = raw_settings.get("selectedModel")
    provider = next(p for p in raw_settings.get("providers", []) if p.get("id") == selected_provider)
    model_entry = next(m for m in provider.get("models", []) if m.get("id") == selected_model)
    model_config = {
        "baseUrl": provider["baseUrl"],
        "apiKey": provider["apiKey"],
        "model": selected_model,
        "temperature": float(model_entry.get("temperature", 0.2)),
        "maxTokens": int(model_entry.get("maxOutputTokens", 0) or 0),
    }
    public_model = {k: model_config[k] for k in ("baseUrl", "model", "temperature", "maxTokens")}
    raw_settings["maxSteps"] = 0
    raw_settings["maxToolFailures"] = 0
    settings_copy = run_dir / "settings.private.json"
    settings_copy.write_text(json.dumps(raw_settings, ensure_ascii=False, indent=2), encoding="utf-8")
    cases = make_cases(args.rounds)
    arms = [arm.strip() for arm in args.arms.split(",") if arm.strip()]
    manifest = {
        "task": "long-ledger-repeat-32",
        "arms": arms,
        "trials": args.trials,
        "rounds": args.rounds,
        "variants": [case["variant"] for case in cases],
        "model": public_model,
        "limits": {"maxSteps": 0, "maxToolFailures": 0},
        "baseline": "plain OpenAI tool-calling ReAct loop; may save Python helpers",
        "ulincore": "generic --chat console; round1 generates+saves Intent, rounds2..N direct /it replay",
        "schema": schema_provenance(raw_settings),
        "policy": POLICY,
    }
    (run_dir / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    (run_dir / "cases.json").write_text(json.dumps(cases, ensure_ascii=False, indent=2), encoding="utf-8")

    print(
        f"long task={manifest['task']} model={public_model['model']} rounds={args.rounds} "
        f"trials={args.trials} arms={arms}",
        flush=True,
    )
    all_rows: list[dict] = []
    for trial in range(1, args.trials + 1):
        order = arms if trial % 2 else list(reversed(arms))
        for arm in order:
            trial_dir = run_dir / "trials" / f"trial-{trial:02d}" / arm
            workspace = trial_dir / "workspace"
            state_dir = trial_dir / "state"
            log_dir = trial_dir / "logs"
            make_workspace(workspace)
            state_dir.mkdir(parents=True, exist_ok=True)
            log_dir.mkdir(parents=True, exist_ok=True)
            intents_path = state_dir / "intents.json"
            agent = BaselineAgent(workspace, model_config) if arm == "baseline" else None
            console = None
            if arm == "ulincore":
                console = ConsoleProcess(exe, workspace, intents_path, settings_copy, log_dir)
                try:
                    while True:
                        line = console.lines.get(timeout=10)
                        if line is None or line.startswith("Type /help"):
                            break
                except queue.Empty:
                    pass
            saved_intent = arm == "baseline"
            try:
                for index, case in enumerate(cases):
                    prepare_order(workspace, case)
                    log_name = f"{case['variant']}-{index + 1:02d}"
                    command = ""
                    try:
                        if arm == "baseline":
                            message = (
                                baseline_first_message(args.rounds, case["args"])
                                if index == 0
                                else baseline_followup_message(index, args.rounds, case["args"])
                            )
                            raw = agent.send_turn(message)
                            turn = {
                                "input": message,
                                "turn_ok": not raw.get("error"),
                                "steps": int(raw.get("api_calls", 0)),
                                "tokens": int(raw.get("usage", {}).get("total_tokens", 0)),
                                "error": raw.get("error", ""),
                                "wall_ms": int(raw.get("wall_ms", 0)),
                                "final_text": raw.get("final_text", ""),
                                "lines": [],
                            }
                            (log_dir / f"{log_name}.json").write_text(
                                json.dumps(raw, ensure_ascii=False, indent=2), encoding="utf-8"
                            )
                        else:
                            command = ulincore_first_command(case["args"]) if index == 0 else ulincore_followup_command(case["args"])
                            turn = console.send(command, args.timeout_s, log_name)
                    except Exception as exc:
                        turn = {
                            "lines": [], "input": command, "turn_ok": False, "steps": 0,
                            "tokens": 0, "error": f"{type(exc).__name__}: {exc}", "wall_ms": 0,
                        }
                    row = {
                        "trial": trial,
                        "round": index + 1,
                        "variant": case["variant"],
                        "arm": arm,
                        "input": turn.get("input", command),
                        "turn_ok": bool(turn.get("turn_ok", False)),
                        "steps": turn.get("steps"),
                        "tokens": turn.get("tokens"),
                        "error": turn.get("error", ""),
                        "wall_ms": turn.get("wall_ms", 0),
                        "lines": turn.get("lines", []),
                        "final_text": turn.get("final_text", ""),
                    }
                    if arm == "ulincore" and index == 0 and intents_path.exists():
                        try:
                            saved_intent = any(
                                item.get("name") == INTENT_NAME
                                for item in json.loads(intents_path.read_text(encoding="utf-8"))
                            )
                        except json.JSONDecodeError:
                            saved_intent = False
                        if not saved_intent:
                            row["error"] = (
                                str(row.get("error", "")) + " generated Intent was not saved"
                            ).strip()
                    row["strict_success"] = bool(
                        row["turn_ok"] and saved_intent
                    )
                    row["score"] = score_round(case, workspace, arm, row)
                    row["strict_success"] = bool(row["score"].get("success") and saved_intent)
                    all_rows.append(row)
                    status = "OK" if row["strict_success"] else "FAIL"
                    print(
                        f"  trial={trial} {case['variant']} {arm} {status} "
                        f"success={int(bool(row['score'].get('success')))} "
                        f"file={int(bool(row['score'].get('file_ok')))} "
                        f"output={int(bool(row['score'].get('output_ok')))} "
                        f"steps={row['steps']} tokens={row['tokens']} wall_ms={row['wall_ms']} "
                        f"error={str(row.get('error',''))[:160]}",
                        flush=True,
                    )
                    if arm == "ulincore" and index == 0 and not saved_intent:
                        print("  generated Intent was not saved; stopping trial", flush=True)
                        break
            finally:
                if console is not None:
                    console.close()
            if arm == "ulincore" and intents_path.exists():
                (trial_dir / "intents-after.json").write_text(
                    intents_path.read_text(encoding="utf-8"), encoding="utf-8"
                )

    by_arm: dict[str, dict] = {}
    for arm in arms:
        rows = [row for row in all_rows if row["arm"] == arm]
        by_arm[arm] = aggregate(rows, args.trials * args.rounds, arm)
    summary = {
        "task": manifest["task"],
        "rounds": args.rounds,
        "trials": args.trials,
        "planned_per_arm": args.trials * args.rounds,
        "arms": by_arm,
    }
    (run_dir / "results.json").write_text(json.dumps(all_rows, ensure_ascii=False, indent=2), encoding="utf-8")
    (run_dir / "summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
