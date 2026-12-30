"""Exchange closed local databases between release runners. Use the installed wheel."""
from pathlib import Path
import hashlib
import json
import os
import shutil
import sys

from moolbase_installer.local import LocalMemory
from moolbase_installer.reasoning import ReasoningStore

NOTE = "Iris pickup\r\nSecond line\n\u2603"
ATTRS = {"active": True, "region": "Oslo", "count": 7}
CLAIM = "Service connection failed."


def fixture_embedding(text):
    return [float(x + 1) for x in hashlib.sha256(text.encode()).digest()[:8]]


def reasoning_store(home):
    os.environ["MOOLBASE_EMBEDDER"] = "__main__:fixture_embedding"
    os.environ["MOOLBASE_EMBEDDING_ID"] = "portability-fixture-v1"
    return ReasoningStore(home)


def claim_packet(source, quote):
    return {"claim_id": "service-failure", "claim": CLAIM, "evidence": [
        {"source_id": source, "family_id": source, "source_text": quote, "quote": quote}
    ]}


def create(root):
    root.mkdir(parents=True)
    db = LocalMemory(root / "canonical")
    assert db.remember(NOTE, attributes=ATTRS)["id"] == 0
    assert db.remember("Order R43", collection="orders")["id"] == 1
    db.link(1, 0, "supports")
    db.save_view("current", attributes={"active": False})
    db.revise(0, 1, text="Iris delivery", attributes={"active": False})
    db.remember("Separate record", workspace="other")
    # Simulate pre-0.4.1 Windows text streams without touching checksums or WAL.
    legacy = root / "legacy"
    shutil.copytree(root / "canonical", legacy)
    for manifest in legacy.rglob("MANIFEST"):
        data = manifest.read_bytes()
        assert data.startswith(b"graphenedb_manifest_v1\n") and b"\r" not in data
        manifest.write_bytes(data.replace(b"\n", b"\r\n"))
    reasoning = reasoning_store(root / "reasoning")
    reasoning.configure()
    reasoning.ingest_claim(claim_packet("source-a", CLAIM))
    receipt = reasoning.reason(CLAIM)
    (root / "reasoning-receipt.json").write_text(json.dumps(receipt), encoding="utf-8")
    # Exercise legacy Windows ModelWorld record endings as well as canonical LF.
    ledger = root / "reasoning/model-world.mwv"
    raw = ledger.read_bytes()
    assert raw.startswith(b"MWV1\n") and b"\r" not in raw
    ledger.write_bytes(raw.replace(b"\n", b"\r\n"))


def verify(root):
    sources = sorted(root.glob("fixture-*"))
    assert len(sources) == 3, sources
    for source in sources:
        for variant in ("canonical", "legacy"):
            home = source / variant
            assert (home / "notes/graphene.wal").stat().st_size
            db = LocalMemory(home)
            current, = db.recall(view="current")["results"]
            assert current["id"] == 0 and current["content"] == "Iris delivery"
            assert db.get_memory(0)["relationships"][0]["status"] == "needs_review"
            old = db.history(0)["revisions"][1]
            assert old["content"] == NOTE and old["attributes"] == ATTRS
            assert db.get_memory(0, "other")["content"] == "Separate record"
            # An unchanged note replays. Text that was revised away saves again.
            assert db.remember("Order R43", collection="orders")["replayed"]
            again = db.remember(NOTE, attributes=ATTRS)
            assert again["id"] > 1 and not again["replayed"]
            assert db.remember(NOTE, attributes=ATTRS)["replayed"]
            new = db.remember("Destination note")
            assert new["id"] > 1 and not new["replayed"]
            assert db.get_memory(new["id"])["content"] == "Destination note"
            assert b"\r" not in (home / "notes/MANIFEST").read_bytes()
            print("PASS", source.name, variant, "on", sys.platform)
        reasoning = reasoning_store(source / "reasoning")
        prior = json.loads((source / "reasoning-receipt.json").read_text(encoding="utf-8"))
        repeat = reasoning.reason(CLAIM)
        assert repeat["resumed"] and not repeat["prior_applied"]
        assert repeat["world_events_before"] == prior["world_events_after"]
        assert repeat["snapshot"] == prior["snapshot"]
        reasoning.ingest_claim(claim_packet("source-b", "The connection failed again."))
        after = reasoning.reason(CLAIM)
        assert after["prior_applied"] and after["snapshot"] > repeat["snapshot"]
        assert after["status"] != "resolved"
        assert b"\r" not in (source / "reasoning/model-world.mwv").read_bytes()
        print("PASS", source.name, "reasoning ledger exchange on", sys.platform)


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Run with Python assertions enabled")
    {"create": create, "verify": verify}[sys.argv[1]](Path(sys.argv[2]).resolve())
