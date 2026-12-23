# Proof-verified local products

Parent ea4be58. This is an opt-in host API in the experimental cognition build. No new worker, changes to the skill gate, persistent records or automatic fallback. The improvement comes from making an existing derivation usable at query time.

## Paired test

[Raw measurements](paired.jsonl) from the [frozen worlds](../idle-baseline/PROTOCOL.md). The same closed database was scored with established skill lookup, local deduction, then both again after reopening. Each question batch contains 32 signed input pairs. Coverage counts tasks, not numeric rows.

| Condition | Skill lookup | Scoped deduction | Unsupported refusals per route |
|---|---:|---:|---:|
| Static | 0/50 | 0/50 | 70/70 |
| Idle to quiescence | 40/50 | 50/50 | 70/70 |
| Synchronous to quiescence | 40/50 | 50/50 | 70/70 |

All 1,600 values per active deduction arm matched the independent exponent oracle. Direct symbolic evaluation can already answer all 50 tasks. The extra ten tasks have a unique exponent-seven shape. In five additional paired worlds, an unrelated second scope with exponent six yielded 0/5 skills and 5/5 deductions. Changing that exponent to seven yielded 5/5 for both. The matching shape enables a reusable abstraction. It supplies no independent evidence for the underlying premise.

Median time for a successful batch was 0.130 ms after idle learning and 0.131 ms after synchronous learning. These are API-only measurements from a shared WSL host during other builds, excluding open, close and serialization. No comparative speed claim. The datasets use trusted conditional equations with two recurring exponents and one singleton. No gain in open-ended learning, natural language understanding or factual accuracy is established.

## Contract

```cpp
// Given a stored proof of r = x*x*y in scope a, derived from p = x*x and r = p*y.
graphene::CognitiveDeduction answer;
auto status = graphene::FiberBundleBuilder{}.deduce_cognitive_product(
    db, "a", "r", {{{"x", -3}, {"y", 5}}}, 128, &answer);
if (status && answer.derived_rule) {
  // answer.values.at(0) == 45. Cite answer.snapshot and answer.seed_ancestors.
}
```

A successful empty result means abstention. Errors discard the whole batch. The caller supplies exact scoped leaf symbols, never a rule ID, grant or executable. A stored composition must have active lineage and pass independent primitive expansion within one million verification steps. Direct seed and teacher-only matches do not qualify. Inputs must match across rows. The database must remain at the same snapshot. Every call revalidates. A returned answer confers no authorization and cannot substitute for a skill request. Trusted hosts must still enforce their own access controls.

As in skill execution, the record cap is database-wide (at most 4,096 cognitive rule records), and batches hold at most 4,096 rows. Replaying active records per batch may become expensive. Do not cache proof IDs as durable authority. See [regression tests](../../tests/test_scoped_deduction.cpp) for scope isolation, integer extremes, partial batch rejection, cycles, retirement and restart.

## Ontology exploration

The existing [relation ontology](../../include/graphene/relation_ontology.hpp) can normalize aliases, reverse inverse endpoints and check domain and range. The test registers a temporary Product → Variable relation, accepts its inverse in the correct orientation, rejects collisions and wrong direction, and explicitly rejects missing types. The underlying validator skips empty type fields, so require both in a strict adapter. No mapping was enabled in the database.

1. Start with a versioned, read-only vocabulary for scoped variables, dimensions and units. Reject ambiguous names, missing units and cross-scope substitutions. Never count two aliases as two witnesses.
2. Represent each equation as an identified object with a result, factor occurrences, multiplicities, scope, premise IDs and validity interval. A set of binary edges alone loses the distinction between x and x².
3. Check units and factor multiplicity before proposing a candidate. Replay the original scoped proof independently. Invalidate on premise retirement or vocabulary revision. Test inverse aliases, unit mismatch, cycles and false corroboration against an unchanged exact-name control before enabling any adapter.

## Reproduction

Use the [existing Release build and replay steps](../idle-baseline/README.md#replay) including the [idle probe](../idle-baseline/PROTOCOL.md#reproduction-on-linux). From the checkout root on Linux run the following with fresh output paths.

```bash
g++ -std=c++20 -O2 -pthread -DGRAPHENEDB_ENABLE_COGNITION=1 -Iinclude bench/scoped_probe.cpp build/libgraphenedb.a -o build/scoped_probe
python3 scripts/scoped_baseline.py build/idle_probe build/scoped_probe > paired.jsonl
python3 scripts/idle_baseline.py build/idle_probe worlds.jsonl
python3 scripts/idle_witness_check.py build/idle_probe > witness.jsonl
```

The [unchanged idle protocol](worlds.jsonl) reproduced all ten original seed hashes and scores, including its ten-minute quiet hold. The [witness replay](witness.jsonl) matched the original artifact. [L09](l09.txt) passed 4,608 held-out calculations across the six archived seeds. [L13](l13.json) retained 800/1,200 native skill answers and 1,200/1,200 with symbolic fallback. [L14](l14.tsv) retained 6/7 skill coverage, seven derived rules and three abstractions across the five-minute hold. These existing benchmarks do not call the new API.
