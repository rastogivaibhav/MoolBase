# L15 — Research programme closure and integration decision
Date: 2026-12-14. Scope freeze: L00–L14 only. No L16+ development is authorized by this gate.

## Decision and release boundary

### Integration update, 2026-12-20

The draft now incorporates master `7f74948126d29173efa71698d027818d672a54b6`
(#144 and #145). The earlier base and counts below describe the frozen
research run. Qualify the current PR head separately. No merge or publication
is implied. Enable cognition explicitly with `-DGRAPHENEDB_ENABLE_COGNITION=ON`.
See [integration constraints](NATIVE_COGNITIVE_CYCLE.md#integration-constraints)
for storage modes, reserved metadata, and qualification commands.

### Original research decision

Candidate: the complete L14 stack at 0b0cd73956cd9803b1ba7f829f3cd7c57cc800a4,
plus L15 qualification, packaging tests and documentation. Original master:
9a6f8266e650867133d9fc9b424923274adcbc6c. The L14 stack is 97 commits ahead and
zero behind master. One consolidated PR against master preserves all the
research commits without intermediate public merges. The separate R-series
storage/lattice work is outside this gate. Do not close the intermediate
PRs until the complete integrated history is confirmed on master.

The code is an opt-in experimental C++20 cognitive subsystem within
GrapheneDB. The existing published 0.6.0-audit.3 build is unchanged.
No new release tag, public binary or Docker image is implied by this
candidate. Keep Apache-2.0. No third-party model weights are included;
model evidence consists of recorded benchmark results. Publication
requires an approved merged candidate, fresh package checksums and provenance.
L15 does not assert GA/production readiness.

## Milestone evidence baseline

| Gate | PR | Exact-head workflows passing |
|---|---:|---:|
| L01 | 146 | 14/14 |
| L02 | 147 | 11/11 |
| L03 | 148 | 11/11 |
| L04 | 149 | 12/12 |
| L05 | 150 | 11/11 |
| L06 | 151 | 11/11 |
| L07 | 154 | 11/11 |
| L08 | 155 | 11/11 |
| L09 | 156 | 11/11 |
| L10 | 157 | 11/11 |
| L11 | 158 | 12/12 |
| L12 | 159 | 11/11 |
| L13 | 160 | 11/11 |
| L14 | 161 | 11/11 |

Verified on 2026-12-14 from exact-head workflow results. The counts are
workflow executions, not distinct test cases. L14 GrapheneDB CI run
49271418480 also passed all eight jobs, including Linux, macOS and Windows
release tests and installed consumer checks, existing sanitizer/fuzz
smoke, GA readiness smoke, preview hardware and candidate bundle smoke.
The existing sanitizer suite did not specifically exercise the new
cognitive lifecycle; L15 extends that qualification rather than adding
research capability. L15 adds an installed consumer test for the actual
new API. Final candidate qualification is separate from the L14 baseline.

## Research retrospective — what was demonstrated?

- L00–L04: bounded conditional product-rule discovery, persistent
  autonomous consolidation, prioritized investigations and exact
  counterexample-based verification.
- L05–L07: recurring pattern acquisition, checked int64 skill execution
  and host-mediated durable sharing.
- L08: a constructed 12-task live 1.5B-model comparison reduced model
  calls 12 to 4, reported tokens 610 to 193, and scored 12/12 versus 11/12.
- L09: 4,608/4,608 exact held-out numerical evaluations from generated
  product-rule workloads. Not a third-party blind challenge.
- L10: a real 3B model supplied a correct procedure after three failed
  smaller-model attempts; 100/100 native student computations followed
  with model server stopped. Second witness fixture-provided.
- L11: six of six structurally inferred symbol correspondences in one
  anonymized fixture; ambiguity and non-isomorphism rejected.
- L12: learned-skill coverage 0/7 to 6/7 under unchanged primitive axioms.
- L13: 800/800 answered native queries per run, 400 deliberate
  abstentions; deterministic fallback 1200/1200. Median native route
  100.857 ms versus compiled reference 0.166 ms for 1200 requests.
  Live hybrid 10/12, 4 model calls, 319 reported tokens; successful
  calculator-assisted model 12/12, 12 calls, 1536 tokens. Not equal-accuracy savings.
- L14: background learning 0/7 to 6/7 with 14 unchanged primitive
  equations, seven new rules and three abstractions. Fixed point after
  about 1.5 seconds; no further reasoning cycles in a five-minute hold.
  Graceful interruption and restart passed.

## Scope and trust review

The accepted research hypothesis is bounded operational skill acquisition
without new external observations. The stronger hypothesis of open-ended
cognitive improvement was NOT established. Finite closure is a legitimate
negative experimental outcome, not a new feature obligation.

The feature uses scoped, trusted host-provided product axioms, exact
monomial verification, checked arithmetic, bounded records/work and
snapshot-guarded writes. Raw database access and source attribution are
trusted; no untrusted agent may access the raw handle, mutate cognition
metadata or claim its own authenticated principal. Grants are not a
network authentication mechanism, cryptographic capabilities, tenant
isolation or tamper-proof storage. Conditional formulas presume inputs
consistent with the supplied axioms. Untrusted metadata may not be used
as an authority boundary. Open/close must not race API calls. Background
cognition is opt-in and supports non-lattice storage; the core lattice,
WAL and historical storage guarantees are unchanged. No general semantic
understanding, arbitrary programme learning, production-grade security
certification, throughput advantage over compiled algebra or independently
validated commercial value is claimed.

Known limitations (recorded, not additional milestones): finite product
grammar and fixed point, recurring-witness policy, repeated verification
overhead, bounded factorial analogy enumeration, single trusted host,
limited workloads and lack of production resource qualification.

## Completion gate

1. Freeze functionality and integrate the existing stack.
2. Verify installed native C++ API with learn/reopen/select/grant/execute,
   wrong-principal rejection and retired-witness rejection.
3. Run full regression and cognitive sanitizer qualification; record
   failures rather than weakening gates. Prepare an installable Linux
   preview candidate without publication.
4. Submit one integration PR directly against master. Revalidate exact
   head and unchanged base; owner approves merge and publication separately.
5. After approval, verify merged master and publication artifacts before
   closing intermediate PRs as superseded. No additional research chapters.

The retrospective is complete for the existing experiments. The final
integration and distribution decision remains with the repository owner.
No follow-on research programme is authorized.
