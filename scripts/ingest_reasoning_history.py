"""Import provenance-checked, review-only claims from a canonical history archive."""
from __future__ import annotations

import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import sqlite3

from moolbase_installer.reasoning import ReasoningStore


SENSITIVE = re.compile(
    r"password|api.?key|credential|secret|bearer|auth.token|cookie|session.key|"
    r"authorization|private.key|https?://|\S+@\S+|[a-zA-Z0-9_=-]{30,}|"
    r"(?:\+?\d[ .()-]?){10,}", re.I
)


def fragments(value):
    if isinstance(value, str):
        yield value
    elif isinstance(value, list):
        for item in value:
            yield from fragments(item)
    elif isinstance(value, dict) and value.get("type") not in {"image", "audio", "image_url", "document"}:
        if "text" in value:
            yield from fragments(value["text"])
        elif "content" in value:
            yield from fragments(value["content"])


def read_packets(archive: Path, family_prefix: str = "session"):
    counts = Counter()
    groups = defaultdict(dict)
    source = sqlite3.connect((archive / "canonical.sqlite").resolve().as_uri() + "?mode=ro", uri=True)
    candidates = sqlite3.connect((archive / "views" / "views.sqlite").resolve().as_uri() + "?mode=ro", uri=True)
    try:
        for turn, digest, blob, metadata in candidates.execute(
            "SELECT source_id,raw_sha256,text,metadata_json FROM claims ORDER BY claim_id"
        ):
            counts["candidates"] += 1
            row = source.execute(
                "SELECT raw_json,raw_sha256,session_id FROM turns WHERE turn_id=?", (turn,)
            ).fetchone()
            if not row or row[1] != digest or hashlib.sha256(row[0].encode()).hexdigest() != digest:
                counts["hash_mismatch"] += 1
                continue
            quote = blob.decode("utf-8")
            text = "\n".join(fragments(json.loads(row[0])))
            offsets = json.loads(metadata)
            # Existing candidate offsets are Python string positions.
            start, end = offsets["byte_start"], offsets["byte_end"]
            if text[start:end] != quote:
                counts["offset_mismatch"] += 1
                continue
            if SENSITIVE.search(quote):
                counts["filtered"] += 1
                continue
            # Keep the original turn hash and exact quote; avoid oversized inputs.
            context = text if len(text.encode()) <= 131072 else quote
            source_id = f"turn:{turn}:{digest}"
            groups[quote][source_id] = {
                "source_id": source_id, "family_id": f"{family_prefix}{row[2]}",
                "quote": quote, "source_text": context, "relation": "supports",
            }
            counts["verified_quotations"] += 1
    finally:
        source.close()
        candidates.close()
    packets = [
        {"claim_id": "archive-claim-" + hashlib.sha256(quote.encode()).hexdigest(),
         "claim": quote, "evidence": list(witnesses.values())}
        for quote, witnesses in groups.items()
    ]
    counts["distinct_claims"] = len(packets)
    counts["multi_session_exact_claims"] = sum(
        len({e["family_id"] for e in packet["evidence"]}) > 1 for packet in packets
    )
    return packets, counts


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("graph", type=Path)
    parser.add_argument("--family-prefix", default="session",
                        help="Match the family namespace already used by an adopted graph")
    parser.add_argument("--one-per-session", action="store_true", help="Diagnostic sample covering available sessions")
    args = parser.parse_args()
    packets, counts = read_packets(args.archive, args.family_prefix)
    if args.one_per_session:
        selected = []
        seen = set()
        for packet in packets:
            families = {e["family_id"] for e in packet["evidence"]}
            if families.difference(seen):
                selected.append(packet)
                seen.update(families)
        packets = selected
    store = ReasoningStore(args.graph)
    for packet in packets:
        # Each bounded packet is independently atomic/replay-safe. Split
        # additional witnesses using the same immutable claim ID.
        for start in range(0, len(packet["evidence"]), 4):
            part = {**packet, "evidence": packet["evidence"][start:start + 4]}
            result = store.ingest_claim(part)
            counts["packets"] += 1
            counts["nodes_inserted"] += int(result["nodes_inserted"])
            counts["edges_inserted"] += int(result["edges_inserted"])
    print(json.dumps(dict(counts), sort_keys=True))


if __name__ == "__main__":
    main()
