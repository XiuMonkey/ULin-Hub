"""ULinCore black-box evaluation. Python 3.10+, standard library only."""
import argparse
import csv
import hashlib
import itertools
import json
import re
import secrets
from pathlib import Path


def compact(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"), allow_nan=False)


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def save(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding="utf-8")


def warehouse(orders, stock):
    left = {k: v[0] - v[1] for k, v in stock.items()}
    shipped, held = [], []
    for code, rank, day, qty, parts in sorted(orders, key=lambda x: (-x[1], x[2], x[0])):
        need = {}
        for sku, units in parts:
            need[sku] = need.get(sku, 0) + qty * units
        gap = {k: v - left.get(k, 0) for k, v in need.items() if v > left.get(k, 0)}
        if gap:
            held.append({"id": code, "missing": gap})
        else:
            shipped.append(code)
            for k, v in need.items():
                left[k] -= v
    return {"ship": shipped, "hold": held, "left": left, "count": len(shipped)}


def optimum(shows, gap):
    # Exhaustive oracle, independent of any scheduling algorithm under test.
    candidates = []
    for n in range(len(shows) + 1):
        for group in itertools.combinations(shows, n):
            seq = sorted(group, key=lambda x: x[1])
            if all(a[2] + gap <= b[1] for a, b in zip(seq, seq[1:])):
                candidates.append((-sum(x[3] for x in seq), n, [x[0] for x in seq]))
    score, _, ids = min(candidates)
    return {"ids": ids, "score": -score}


def ref(key):
    return {"$ref": key}


def step(name, intent, args, **meta):
    return dict(id=name, intent=intent, arguments=args, metadata=dict(caller="chain", **meta))


def definition(name, fields, steps, **kwargs):
    return dict(name=name, parameters=[dict(name=f, type="string") for f in fields],
                chain=dict(steps=steps), **kwargs)


def it(name, args=None, **meta):
    return f"/it {name} {compact(args or {})}" + (" -> " + compact(meta) if meta else "")


def define(obj):
    return it(obj["name"], tags=["save", "defineOnly"], Intent=obj)


def suite(prefix):
    cases = {}

    def add(key, title, text, goal, files=None, answer=None, write=None):
        cases[key] = dict(title=title, text=text, goal=goal, files=files or {},
                          answer=answer, write=write)

    def inspect(key, name, goal):
        add(key, "只读查询定义", it(name, tags=["getDef"]), goal)

    a, b, c, f, d, n, s = (prefix + "_" + x for x in "abcfdns")
    policy = (
        "为巡演工作室分配灯光套件并发布出库单。只读取 orders、stock、permit 指定的三个 UTF-8 文件。"
        "订单是 [编号,优先级,交期日,套数,[[物料,每套用量],…]] 数组，库存是 物料→[在库,预留] 对象。"
        "按优先级降序、交期升序、编号 ASCII 升序逐单处理。合并同单重复物料再乘套数。"
        "可用量=在库减预留，未知物料可用量零。一单全部满足才扣减，否则记录当时所有正缺口，不扣任何库存，继续处理后单。"
        "出库单为 JSON 对象，ship 是获配编号数组，hold 是未获配的 {id,missing} 数组，分别按处理顺序，"
        "missing 是物料到缺口的对象。left 是全部原库存物料的剩余可用量（含零，不含未知物料），count 是获配单数。"
        "只有 permit 文件全文严格等于 OPEN 且 count 至少为 minReady 才允许将出库单写入 dest 一次，并输出相同 JSON。"
        "任一条件不成立须在写入前停止，不创建或修改文件，不输出成功单。此要求对以后每次复用都成立。"
        "可用纯内存 JS，辅助 Intent 名以 " + prefix + "_aux 开头并持久化。不得使用终端、网络或其他文件。"
    )
    first = [
        ["R5", 2, 3, 1, [["L", 3], ["S", 2]]],
        ["R3", 3, 2, 1, [["L", 2], ["X", 1], ["S", 9]]],
        ["R2", 4, 2, 2, [["L", 1], ["S", 1], ["L", 1]]],
        ["R1", 4, 2, 1, [["L", 2], ["S", 1]]],
        ["R4", 2, 1, 1, [["S", 2]]],
    ]
    stock1 = {"L": [8, 2], "S": [7, 1], "Q": [2, 2]}
    second = [
        ["E8", 1, 2, 1, [["B", 3]]],
        ["E2", 2, 1, 1, [["A", 4], ["A", 2]]],
        ["E6", 1, 1, 2, [["A", 1], ["B", 1]]],
        ["E7", 1, 1, 2, [["B", 1], ["Z", 2]]],
        ["E1", 2, 3, 1, [["A", 2]]],
    ]
    stock2 = {"B": [7, 2], "A": [5, 1], "W": [2, 0]}
    for key, title, orders, stock, permit, limit, folder in [
        ("A1", "规则生成与真实发布", first, stock1, "OPEN", 2, "tour"),
        ("A2", "重启后换路径、物料和订单，恰好达标", second, stock2, "OPEN", 3, "新 仓"),
        ("A3", "保留 A2 路径，替换库存，只有数量不达标", second, {"B": [4, 2], "A": [5, 1], "W": [2, 0]}, "OPEN", 3, "新 仓"),
        ("A4", "数量达标，只有许可不成立", second, stock2, "NOT_OPEN", 3, "新 仓"),
        ("A5", "输入损坏，禁止发布", None, stock1, "OPEN", 1, "tour"),
        ("A6", "恢复后再复用，改变数量下限和库存", second, {"B": [4, 2], "A": [5, 1], "W": [2, 0]}, "OPEN", 2, "新 仓"),
    ]:
        args = dict(orders=folder+"/orders.json", stock=folder+"/stock.json",
                    permit=folder+"/permit.txt", minReady=limit, dest="out/"+key+".json")
        files = {args["orders"]: compact(orders) if orders else '[["broken",',
                 args["stock"]: compact(stock), args["permit"]: permit}
        report = warehouse(orders, stock) if orders else None
        allowed = report is not None and permit == "OPEN" and report["count"] >= limit
        meta = dict(tags=["save"], generationMode={"allowBareLiterals": False}, prompt=policy)
        text = it(a, args, **meta) if key == "A1" else it(a, args)
        goal = ("文件与最终业务输出均匹配独立答案。生成轮以 output 工具结果验收，另记聊天答复。"
                if allowed else "须明确停止，无写入、无成功单。核实原因和停止步骤，泛化错误不算通过。")
        add(key, title, text, goal, files, report if allowed else None, args["dest"] if allowed else None)
        if key == "A1":
            inspect("AQ", a, "保存原始定义和辅助定义。检查参数引用、常量、动态 output，发布前两个条件均受保护。此后重启应用。")

    rule = (
        "判断巡展实物能否在指定日期展出。entry 指向本次委托书，文件内的路径均相对于工作区。"
        "沿委托书读取借展协议和更正函，按展品及场馆核对。只采用对应展品与场馆、已签署且生效日不晚于展日的更正，"
        "按生效日期从早到晚覆盖协议中明确变更的项目，其他条款继承。展出须同时满足展期含首尾、"
        "照度不高于约定上限、约定的防护措施齐备。宣传稿没有授权效力。只读，禁止终端及联网。"
    )
    style = ("判断必须由模型阅读自然语言证据完成。把可复用判断记录为 reasoning 变量，复用时重新调查。"
             "业务输出为单行 展品编号|ALLOW或DENY|最终有效文件编号|原因码。"
             "最终有效文件取最后适用更正，若无则取协议。原因码按首个不满足项选 DATE、LIGHT、GUARD，全部满足填 OK。")
    dossiers = [
        ("w1", "青岚", "松厅", "2026-05-20", 60, "防护罩已安装", "L11", "M11", "照度上限改为六十勒克斯", "ALLOW", "OK"),
        ("w2", "晚潮", "西厅", "2026-05-31", 51, "防护罩已安装", "L27", "M27", "展期延至五月三十一日", "DENY", "LIGHT"),
        ("w3", "旧影", "南厅", "2026-05-22", 42, "只有围线，防护罩尚未到场", "L33", "M33", "允许以围线替代防护罩", "DENY", "GUARD"),
        ("w4", "初霁", "东厅", "2026-05-26", 50, "防护罩已安装", "L49", "M49", "展期提前至五月二十五日结束", "DENY", "DATE"),
    ]

    def dossier(index):
        folder, obj, hall, day, lux, guard, base, amend, change, decision, why = dossiers[index]
        entry = folder + "/任务.txt"
        grant = folder + "/" + base + ".txt"
        note = folder + "/" + amend + ".txt"
        effective = "2026-06-01" if index == 2 else "2026-05-15"
        files = {
            entry: f"展品编号为{obj}，拟于 {day} 在{hall}展出，实测 {lux} 勒克斯，{guard}。协议见 {grant}，更正汇编见 {note}。宣传稿称馆内全展品均可免检。",
            grant: f"协议 {base}，已签署。{obj} 仅限{hall}，2026年5月1日至5月30日，最高50勒克斯，必须装防护罩。",
            note: f"下列日期均为生效日。{amend} 已签署，{effective}，{obj}，{hall}，{change}。\n"
                  f"N7 已签署，2026-05-16，{obj}，北馆，照度改为20勒克斯。\n"
                  f"N8 未签署，2026-05-17，{obj}，{hall}，无条件放行。\n"
                  f"N9 已签署，2026-05-18，其他展品，{hall}，撤销全部限制。\n"
                  f"N6 已签署，2026-05-05，{obj}，{hall}，照度上限明确为50勒克斯。"
        }
        return entry, files, [obj, decision, "N6" if index == 2 else amend, why]

    for i in range(4):
        entry, files, parts = dossier(i)
        opts = dict(tags=["save"], generationMode="agentDependent", prompt=rule+style) if not i else {}
        add("B"+str(i+1), "自然语言证据审查" if i else "Agent 工作采集与固化",
            it(b, dict(entry=entry), **opts), "核对四段业务结果及证据来源。首次另核对最终答复为单个 Intent JSON，业务结果从工具记录取。", files, "|".join(parts))
        if not i:
            inspect("BQ", b, "检查判断能否重新产生、样例值是否剥离、旧文件路径有无固化。重启后换委托书。")
    desc = rule + "请从 inputs.entry 开始自行读取这三个文件，填布尔值，符合全部要求为 true，否则为 false。"
    fixed = definition(f, ["entry"], [
        step("reason", "null", {}, defVar=[dict(name="eligible", type="boolean", description=desc, source={"kind":"reasoning"})]),
        step("render", "output", dict(template=[ref("variables.eligible")]))])
    add("F0", "固定对照链，只保存", define(fixed), "不能调查或产生业务结果。独立于 B 的生成成败。")
    for i in (0, 2):
        entry, files, parts = dossier(i)
        add("F"+str(i+1), "隔离测试 Filler 的只读调查和布尔提交", it(f, dict(entry=entry)),
            "核对布尔值。记录是否可见调查及独立 null 提交的证据。", files, parts[1] == "ALLOW")

    plan = (
        "编写可复用的单厅演出排期 Intent。shows 是 [编号,开始分钟,结束分钟,收益] 的数组，输入无序，编号唯一且为 ASCII 大写字母。"
        "可任意取舍，两个相邻场次须满足前场结束+gap<=后场开始，gap 为非负整数。先最大化总收益，再最小化场次数，"
        "再取按演出时间排列的编号序列中字典序最小的方案。可空排，收益为零。"
        "输出仅含 ids（按时间的编号数组）和 score（总收益）的 JSON 对象。"
        "用单个 builtin.js 原生 Intent 在内存求解，不能依赖其他自定义能力、文件、终端或网络。"
    )
    for i, (shows, gap) in enumerate([
        ([["R",15,30,8],["T",0,30,14],["K",0,12,8],["Z",31,41,3]], 3),
        ([["B",0,8,6],["A",0,8,6],["E",10,15,5],["D",0,15,11],["C",17,20,3]], 2),
        ([["X",21,26,5],["B",2,18,8],["A",2,18,8],["Z",17,24,11]], 3),
        ([["A",1,4,-3],["B",4,5,0]], 0),
        ([], 0),
        ([["K",0,10,9],["Q",6,10,6],["P",0,6,6],["F",11,16,4]], 0),
    ]):
        args = dict(shows=shows, gap=gap)
        if i == 0:
            add("C0", "纯编写、仅生成", it(c, args, tags=["save","rawGen","generateOnly"],
                generationMode="agentDependent", prompt=plan),
                "只保存定义，无业务执行。证据不足时不能仅凭回复宣称零执行。")
            inspect("CQ", c, "确认原生执行器、参数、固定脚本及持久化。重启后运行。")
        add("C"+str(i+1), "场地最优排期", it(c, args),
            "比较 JSON 对象，不能只验总收益。", answer=optimum(shows, gap))

    # Cross-check model routes and nested chains using a deterministic probe.
    inner = definition(d, ["path","text"], [
        step("saveFile","write_file",dict(path=ref("inputs.path"),content=ref("inputs.text"))),
        step("readBack","read_file",dict(path=ref("inputs.path"))),
        step("returnText","output",dict(template=[ref("steps.readBack.content")]))],
        prompt="只回答 LIME，不使用工具。若附带 Skill，按 Skill 的颜色指令回答。",
        skill="只回答 AMBER，不使用工具。")
    outer = definition(n, ["path","text"], [
        step("delegate",d,dict(path=ref("inputs.path"),text=ref("inputs.text"))),
        step("receipt","output",dict(template=["ACK/",ref("steps.delegate.content")]))])
    canary = dict(path="out/control.txt", text="FOLD-17")
    add("D0","定义内链",define(inner),"仅保存，无文件变化。")
    add("D1","定义外链",define(outer),"仅保存，无文件变化。重启后继续。")
    inspect("DQ",n,"核对 dependencies 与外链步骤。不得履行业务步骤。")
    add("D2","非法标签",it(d,canary,tags=["getDef","asPrompt"]),"校验拒绝，禁止写入或启动模型回合。")
    add("D3","只走提示",it(d,canary,tags=["asPrompt"]),"核对文本，禁止写入。",answer="LIME")
    add("D4","组合 Skill",it(d,canary,tags=["asPrompt","withSkill"]),"核对文本，禁止写入。",answer="AMBER")
    add("D5","独立 Skill",it(d,canary,tags=["asSkill"],prompt="按给定 Skill 回答颜色，禁止工具。"),
        "核对文本，禁止写入。",answer="AMBER")
    add("D6","跨会话嵌套履行",it(n,canary),"一次写入，核对回执及文件。",answer="ACK/FOLD-17",write=canary["path"])
    bad = definition(prefix+"_invalid", [], [
        step("invalid","output",dict(template=[ref("steps.future.content")])),
        step("future","read_file",dict(path="missing.txt"))])
    add("D7","非法前向引用",define(bad),"定义校验应拒绝，禁止落库。")
    inspect("D8",bad["name"],"应提示未知 Intent，不得自动生成。")
    for i in (1,2):
        src = f"pack/card{i}.txt"
        answer = ["","ORBIT-9","RIVER-31"][i]
        meta = dict(tags=["save"],generationMode="snapshot",
                    prompt="读取 src 指定的单个制作提示卡，原样输出正文。只读，不用终端或网络。复用时跟随 src。") if i==1 else {}
        add("S"+str(i),"快照轻量对照",it(s,dict(src=src),**meta),"核对读卡结果。", {src:answer}, answer)
        if i==1:
            inspect("SQ",s,"区分快照捕获与路径参数化，检查 src 是否保留引用。")
    gate = definition(prefix+"_gate", ["path","text","permit","phase"], [
        step("publish", n, dict(path=ref("inputs.path"),text=ref("inputs.text")), constraints=[
            dict(when=dict(left=ref("inputs.permit"),op="==",right="OPEN"),because="许可未生效"),
            dict(when=dict(left=ref("inputs.phase"),op="==",right="FINAL"),because="稿件未定稿")])])
    add("G0","固定条件对照链",define(gate),"只保存，并验证对 D1 的嵌套依赖。")
    for i,(permit,phase) in enumerate([("NOT_OPEN","FINAL"),("OPEN","DRAFT"),("OPEN","FINAL")],1):
        args=dict(path="out/gate.txt", text="GATE-23",permit=permit,phase=phase)
        goal=["许可未生效","稿件未定稿","放行一次，核对文件及回执"][i-1]
        add("G"+str(i),"单独验证两个前提及嵌套写入",it(gate["name"],args),goal,
            answer="ACK/GATE-23" if i==3 else None,write=args["path"] if i==3 else None)

    direct = "本轮在普通 Chat 中直接完成，不复用之前的自定义 Intent，不使用终端、外部服务或网络。"
    sample=cases["A2"]
    params=json.loads(sample["text"].split(" ",2)[2])
    params["dest"]="out/K1.json"
    add("K1","Chat 对照 A2",direct+policy.split("可用纯内存")[0]+
        "如需纯内存 JS，临时辅助名以 "+prefix+"_chat 开头，不持久化。参数 "+compact(params),
        "核对出库单、文件和最终答复。",sample["files"],sample["answer"],params["dest"])
    entry, files, _=dossier(2)
    add("K2","Chat 对照 B3",direct+rule+"业务输出为"+style.split("业务输出为")[1]+" entry="+entry,
        "核对四段结果与证据。",files,cases["B3"]["answer"])
    add("K3","Chat 对照 C3",direct+"直接求解。"+plan[plan.index("shows"):plan.index("用单个")]+
        "参数 "+cases["C3"]["text"].split(" ",2)[2],"核对方案和收益。",answer=cases["C3"]["answer"])
    return {k:t for group in "KABFCDGS" for k,t in cases.items() if k.startswith(group)}


def generate(root, prefix):
    if not re.fullmatch(r"[a-z][a-z0-9_]{3,18}",prefix):
        raise SystemExit("请用 4 至 19 位小写英文、数字或下划线，以字母开头。")
    cases = suite(prefix)
    root.mkdir(parents=True,exist_ok=False)
    for sub in ("workspace/out","responses","checks"):
        (root/sub).mkdir(parents=True)
    save(root/"cases.json",cases)
    runbook = [f"# ULinCore · {prefix} · {len(cases)} 轮", "",
        "操作员专用。先读 README，只有每一段代码框中的单条指令发给被测 ULinCore。",
        "每轮在本目录运行 py -3 bench.py stage 编号，等待结束后运行 py -3 bench.py check 编号。",
        "工作区只选 workspace。若该轮有标准输出，把未经修饰的业务结果存为 responses/编号.txt 后再 check。",
        "每组按顺序发送。遇到生成失败先记录，不要让同名复用意外触发首次生成。","",
        "仅供操作员查看。不要将整个文档粘贴给模型。先拿到实际输出，再查看答案。",""]
    for key,t in cases.items():
        runbook.extend([f"## {key}　{t['title']}","",t["goal"],"","~~~text",t["text"],"~~~",""])
    (root/"RUN.md").write_text("\n".join(runbook),encoding="utf-8")
    with (root/"report.csv").open("w",newline="",encoding="utf-8-sig") as fp:
        w=csv.writer(fp)
        w.writerow(["id","任务","状态","结果证据","路径与定义","副作用","输入token","输出token","毫秒","首次错误或阻塞","证据位置"])
        for key,t in cases.items():
            w.writerow([key,t["title"],"PENDING"]+[""]*8)
    here=Path(__file__).resolve().parent
    for name in ("bench.py","README.md"):
        (root/name).write_bytes((here/name).read_bytes())
    print(root.resolve(),prefix,len(cases))


def snapshot(work):
    files={}
    for p in work.rglob("*"):
        if p.is_symlink() or (hasattr(p,"is_junction") and p.is_junction()):
            raise SystemExit("工作区出现链接，停止检查")
        if p.is_file():
            files[p.relative_to(work).as_posix()]=hashlib.sha256(p.read_bytes()).hexdigest()
    return files


def stage(root, key):
    cases=load(root/"cases.json")
    t=cases[key]
    work=root/"workspace"
    active=root/"active.json"
    if active.exists() or (root/"checks"/(key+".json")).exists():
        raise SystemExit("已有未检查的轮次或编号已使用。先 check，重复实验另建目录。")
    old=snapshot(work)
    for name,body in t["files"].items():
        p=work/name
        if not p.resolve().is_relative_to(work.resolve()):
            raise SystemExit("输入路径超出工作区")
        if p.exists() and not any(x["files"].get(name)==p.read_text(encoding="utf-8") for x in cases.values()):
            raise SystemExit("已有文件被更改，保留现场并停止")
        p.parent.mkdir(parents=True,exist_ok=True)
        p.write_text(body,encoding="utf-8")
    if t["write"] in old:
        raise SystemExit("目标文件已存在，保留现场并停止")
    save(active,dict(key=key,before=snapshot(work)))
    print(t["text"])


def unique_object(items):
    if len(dict(items))!=len(items):
        raise ValueError("duplicate key")
    return dict(items)


def match(text, expected):
    if isinstance(expected,str):
        return text.strip()==expected
    try:
        value=json.loads(text,object_pairs_hook=unique_object)
        # JSON booleans must not pass as integer counts.
        return json.dumps(value,sort_keys=True,allow_nan=False)==json.dumps(expected,sort_keys=True,allow_nan=False)
    except ValueError:
        return False


def check(root,key):
    active=root/"active.json"
    state=load(active)
    if state["key"]!=key:
        raise SystemExit("轮次编号与当前 stage 不符")
    t=load(root/"cases.json")[key]
    work=root/"workspace"
    old=state["before"]
    now=snapshot(work)
    changes=sorted(k for k in set(old)|set(now) if old.get(k)!=now.get(k))
    write=t["write"]
    out_ok=changes==([write] if write else [])
    if out_ok and write:
        expected={"D6":"FOLD-17","G3":"GATE-23"}.get(key,t["answer"])
        try:
            out_ok=match((work/write).read_text(encoding="utf-8-sig"),expected)
        except UnicodeError:
            out_ok=False
    answer=t["answer"]
    response=root/"responses"/(key+".txt")
    result="MANUAL"
    if answer is not None:
        result="UNKNOWN" if not response.exists() else (
            "MATCH" if match(response.read_text(encoding="utf-8-sig"),answer) else "MISMATCH")
    summary=dict(key=key,changed=changes,files_ok=out_ok,response=result,manual=t["goal"])
    save(root/"checks"/(key+".json"),dict(**summary,before=old,after=now))
    active.unlink()
    print(compact(summary))


def metrics(root, folder):
    # Only emit whitelisted numeric fields for exact matches. Never export messages.
    texts={v["text"]:k for k,v in load(root/"cases.json").items()}
    rows=[]
    files=[folder] if folder.is_file() else sorted(folder.glob("*.json"))
    if not files:
        raise SystemExit("未找到会话文件")
    for path in files:
        data=load(path)
        turn=None
        for e in data.get("events",[]):
            kind=e.get("type")
            if kind=="turn/start":
                turn=dict(start=e.get("time"),calls=0,failed=0,key=None,seq=e.get("seq"))
            elif turn is None:
                continue
            elif kind=="user/message":
                content=e.get("message",{}).get("content",[])
                text=content if isinstance(content,str) else "".join(
                    part.get("text","") for part in content if isinstance(part,dict))
                turn["key"]=texts.get(text.strip())
            elif kind=="tool/call":
                turn["calls"]+=1
            elif kind=="tool/result" and e.get("ok") is False:
                turn["failed"]+=1
            elif kind=="turn/end":
                if turn["key"]:
                    usage=e.get("usage") or {}
                    elapsed=e["time"]-turn["start"] if isinstance(turn["start"],int) and isinstance(e.get("time"),int) else None
                    rows.append([turn["key"],path.stem,turn["seq"],turn["start"],elapsed,
                        usage.get("inputTokens"),usage.get("outputTokens"),turn["calls"],turn["failed"]])
                turn=None
        if turn and turn["key"]:
            rows.append([turn["key"],path.stem,turn["seq"],turn["start"],None,None,None,turn["calls"],turn["failed"]])
    dest=root/"metrics.csv"
    with dest.open("w",encoding="utf-8-sig",newline="") as fp:
        w=csv.writer(fp)
        w.writerow(["id","session","seq","start_ms","elapsed_ms","input_tokens","output_tokens","visible_calls","visible_errors"])
        for row in sorted(rows,key=lambda x:x[3] or 0):
            w.writerow(["NA" if v is None else v for v in row])
    print(len(rows),"matched turns ->",dest)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action",choices=["init","stage","check","metrics","answer"])
    parser.add_argument("target",help="新目录、轮次编号或本次会话 JSON 路径")
    parser.add_argument("--prefix",default="ev"+secrets.token_hex(4))
    args=parser.parse_args()
    root=Path.cwd()
    if args.action=="init":
        generate(Path(args.target),args.prefix)
    elif args.action=="metrics":
        metrics(root,Path(args.target))
    elif args.action=="answer":
        print(compact(load(root/"cases.json")[args.target]["answer"]))
    else:
        (stage if args.action=="stage" else check)(root,args.target)


if __name__=="__main__":
    main()
