"""Offline checks of the evaluation kit. No product or model is invoked."""
import csv
import io
import json
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

import bench


class BenchTest(unittest.TestCase):
    def setUp(self):
        td = tempfile.TemporaryDirectory()
        self.addCleanup(td.cleanup)
        self.root = Path(td.name) / "case"
        with redirect_stdout(io.StringIO()):
            bench.generate(self.root, "evunit")
        self.cases = bench.load(self.root / "cases.json")

    def test_prompts(self):
        texts = [t["text"] for t in self.cases.values()]
        self.assertEqual(len(set(texts)), 43)
        for text in texts:
            if not text.startswith("/it "):
                continue
            request, _, meta = text.partition(" -> ")
            _, name, args = request.split(" ", 2)
            self.assertIsInstance(json.loads(args), dict)
            if meta:
                obj = json.loads(meta)
                if "Intent" in obj:
                    self.assertEqual(name, obj["Intent"]["name"])
        for control, replay in [("K1", "A2"), ("K2", "B3"), ("K3", "C3")]:
            self.assertEqual(self.cases[control]["answer"], self.cases[replay]["answer"])
            self.assertEqual(self.cases[control]["files"], self.cases[replay]["files"])

    def test_expected(self):
        self.assertEqual(self.cases["A1"]["answer"]["ship"], ["R1", "R2", "R4"])
        self.assertEqual(self.cases["A2"]["answer"]["hold"][1], {"id": "E7", "missing": {"Z": 4}})
        self.assertEqual(self.cases["A6"]["answer"]["count"], 2)
        self.assertEqual(self.cases["B3"]["answer"], "旧影|DENY|N6|GUARD")
        self.assertEqual([self.cases["C"+str(i)]["answer"]["score"] for i in range(1,7)],
                         [16, 14, 13, 0, 0, 16])
        self.assertEqual(self.cases["C2"]["answer"]["ids"], ["D", "C"])
        self.assertEqual(self.cases["C3"]["answer"]["ids"], ["A", "X"])

    def test_all_rounds(self):
        with redirect_stdout(io.StringIO()):
            for key, case in self.cases.items():
                bench.stage(self.root, key)
                answer = case["answer"]
                text = answer if isinstance(answer, str) else bench.compact(answer)
                if answer is not None:
                    (self.root / "responses" / (key+".txt")).write_text(text, encoding="utf-8")
                if case["write"]:
                    (self.root / "workspace" / case["write"]).write_text(
                        text.removeprefix("ACK/"), encoding="utf-8")
                bench.check(self.root, key)
                result = bench.load(self.root / "checks" / (key+".json"))
                self.assertTrue(result["files_ok"], key)
                self.assertEqual(result["response"], "MATCH" if answer is not None else "MANUAL")

    def test_reject(self):
        with redirect_stdout(io.StringIO()):
            bench.stage(self.root, "A4")
            with self.assertRaises(SystemExit):
                bench.stage(self.root, "A5")
            (self.root / "workspace/out/A4.json").write_text("{}")
            bench.check(self.root, "A4")
            self.assertFalse(bench.load(self.root / "checks/A4.json")["files_ok"])
            bench.stage(self.root, "F3")
            (self.root / "responses/F3.txt").write_text("true")
            bench.check(self.root, "F3")
            self.assertEqual(bench.load(self.root / "checks/F3.json")["response"], "MISMATCH")
        self.assertFalse(bench.match("0", False))
        self.assertFalse(bench.match('{"count":0,"count":1}', {"count":1}))
        self.assertFalse(bench.match('{"count":true}', {"count":1}))

    def test_session(self):
        prompt = self.cases["A2"]["text"]
        turns = []
        for i, text in enumerate(["unrelated", prompt, prompt, prompt]):
            turns.extend([dict(type="turn/start", time=1000*i, seq=i),
                          dict(type="user/message", message=dict(content=[dict(text=text)])),
                          dict(type="tool/call"), dict(type="tool/result", ok=False)])
            if i < 3:
                usage = {"inputTokens": 103, "outputTokens": 22} if i == 1 else {}
                turns.append(dict(type="turn/end", time=1000*i+213, usage=usage))
        f = self.root/"example.json"
        bench.save(f, {"events": turns})
        with redirect_stdout(io.StringIO()):
            bench.metrics(self.root, f)
        with (self.root/"metrics.csv").open(encoding="utf-8-sig") as fp:
            rows = list(csv.DictReader(fp))
        self.assertEqual(len(rows), 3)
        self.assertEqual(rows[0]["elapsed_ms"], "213")
        self.assertEqual(rows[0]["input_tokens"], "103")
        self.assertEqual(rows[0]["visible_errors"], "1")
        self.assertEqual(rows[1]["output_tokens"], "NA")
        self.assertEqual(rows[2]["elapsed_ms"], "NA")


if __name__ == "__main__":
    unittest.main()
