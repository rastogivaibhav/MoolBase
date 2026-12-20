"""Offline synthetic contracts. Never read benchmark questions, models or labels."""
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import gate_eval as gate
from staged_graph import windows

GRAPH, DENSE = sys.argv[1:3]
del sys.argv[1:3]


def fixture():
    corpus = {"doc": "Ada leads Blue. Blue owns Red."}
    spans = windows(["doc"], corpus)
    sid = next(iter(spans))
    names = ["Ada", "Blue", "Red"]
    plan = {"anchor": "Ada", "relations": ["leads", "owns"]}
    audit = []
    for i, verb in enumerate(plan["relations"]):
        audit.append(dict(stage=i, subject=names[i], surface=names[i], object=names[i+1],
                          claim=f"{names[i]} {verb} {names[i+1]}.", span=sid,
                          verdict="support", probabilities=dict(entailment=.9, neutral=.1, contradiction=0)))
    graph = dict(names=names, retrieved=["doc"], edges=[[0,1,0,"S",0],[1,2,1,"S",1]],
                 spans=spans, audit=audit, paths=[["Red","supported",[0,1]]],
                 status="resolved", answer="Red", candidates=["Red"])
    predictions = {gate.PRIMARY: "Red", **dict.fromkeys(gate.BASELINES, "No answer")}
    costs = {k: dict.fromkeys(gate.transfer.COSTS, 1) for k in predictions}
    return dict(id="example", question="What does the company Ada leads own?", plan=plan,
                graph=graph, predictions=predictions, costs=costs), corpus


class Contracts(unittest.TestCase):
    def test_dense(self):
        with tempfile.TemporaryDirectory() as tmp:
            vectors = Path(tmp) / "vectors"
            vectors.write_text("3 2 2 1\n1 0\n0 1\n-1 0\n1 0\n0 1\n")
            hits = subprocess.check_output([DENSE, Path(tmp)/"db", vectors], text=True)
            self.assertEqual(hits.split(), ["0", "1"])

    def test_split_substitution(self):
        f = dict(seed=gate.SEED, manifest=gate.MANIFEST, population=gate.POPULATION,
                 development=sorted(gate.DEVELOPMENT), quota=gate.QUOTA)
        for part in gate.DIGESTS:
            ids = sorted(f"{k}__{part}{i}" for k,n in gate.QUOTA.items() for i in range(n))
            f[part] = ids
            f[part+"_sha256"] = gate.hash_ids(ids)
        with self.assertRaises(ValueError):
            gate.check_split(f)
        with patch.object(gate, "DIGESTS", {p:f[p+"_sha256"] for p in gate.DIGESTS}) as pins:
            gate.check_split(f)
            for replacement in (f["heldout"][0], min(gate.DEVELOPMENT), f["confirmation"][1]):
                bad = copy.deepcopy(f)
                bad["confirmation"][0] = replacement
                bad["confirmation"].sort()
                pins["confirmation"] = bad["confirmation_sha256"] = gate.hash_ids(bad["confirmation"])
                with self.assertRaises(ValueError):
                    gate.check_split(bad)

    def test_provenance(self):
        row, corpus = fixture()
        self.assertEqual(gate.verify_graph(row, corpus, GRAPH)["accepted_answer_paths"], 1)
        for field, value in (("edges", []), ("paths", []), ("retrieved", []),
                             ("answer", "Blue"), ("spans", {}), ("status", "ambiguous")):
            bad = copy.deepcopy(row)
            bad["graph"][field] = value
            with self.assertRaises(ValueError):
                gate.verify_graph(bad, corpus, GRAPH)
        with self.assertRaises(ValueError):
            gate.verify_graph(row, {"doc":"wrong text"}, GRAPH)
        row["graph"]["audit"][0]["probabilities"]["entailment"] = 42
        with self.assertRaises(ValueError):
            gate.verify_graph(row, corpus, GRAPH)

    def test_frozen_inputs(self):
        row, corpus = fixture()
        with tempfile.TemporaryDirectory() as tmp:
            def save(name, data):
                path = Path(tmp)/name
                path.write_text(json.dumps(data))
                return path, gate.transfer.sha(path.read_bytes())
            corpus.update({str(i): "filler" for i in range(5295)})
            questions = {str(i): "other" for i in range(999)}
            questions[row["id"]] = row["question"]
            a = SimpleNamespace(part="heldout", binary=Path(GRAPH))
            a.corpus, ch = save("corpus", corpus)
            a.questions, qh = save("questions", questions)
            a.split, _ = save("split", {"heldout": [row["id"]]})
            a.predictions, _ = save("prediction", row)
            config = {k+"_sha256": gate.transfer.sha(k.encode()) for k in
                      ("dataset","tokenizer","model","quantization","decoding","budgets")}
            config.update(source_commit="1"*40, corpus_sha256=ch, questions_sha256=qh,
                          native_binary_sha256=gate.transfer.sha(a.binary.read_bytes()))
            a.config, a.config_sha256 = save("config", config)
            # Only the synthetic fixture substitutes registration. The public CLI has no override.
            with patch.object(gate,"check_split",lambda f:f), patch.object(
                    gate,"POPULATION",gate.hash_ids(questions)):
                _, manifest = gate.freeze(a)
                a.manifest, a.manifest_sha256 = save("manifest",manifest)
                a.gold, a.gold_sha256 = save("gold",dict(id=row["id"],aliases=["Red"]))
                result = gate.analyse(a)
                self.assertEqual(result["arms"][gate.PRIMARY]["accuracy"],1)
                save("gold",dict(id=row["id"],aliases=["Blue"]))
                with self.assertRaisesRegex(ValueError,"gold digest"):
                    gate.analyse(a)
                save("prediction",dict(row,aliases=["Red"]))
                with self.assertRaises(ValueError):
                    gate.freeze(a)
                save("prediction",dict(row, predictions={**row["predictions"],"B_memo":"Blue"}))
                with self.assertRaisesRegex(ValueError,"freeze"):
                    gate.analyse(a)

    def test_protocol_separation(self):
        self.assertEqual(gate.DEVELOPMENT, gate.transfer.DEVELOPMENT)
        self.assertFalse(gate.correct("The UK", ["UK"]))
        self.assertEqual(gate.transfer.exact("The UK", ["UK"]), 1)
        self.assertTrue(gate.is_abstain("No answer"))


if __name__ == "__main__":
    unittest.main()
