# Frozen ontology checks

Run on opt-in cognition builds. All cases must agree exactly. Report counts separately from the historical integrity controls. No timing threshold.

O2 requires two ordered revisions in one scope and independent numbering in another. Check historical and current resolution across checkpoint and WAL-only recovery. Reject stale writes, hierarchy cycles, unknown references, inherited disjoint conflicts, alias collisions, asymmetric signatures for symmetric properties, malformed dimensions and mixed invalid batches. A parent reader must reopen and preserve the augmented store. A new reader must accept the parent store without inventing schemas.

O3 compares all distinct ordered pairs on a six-vertex directed graph (0→1, 1→2, 2→0, 2→3, 4→3, 4→5) against Boolean matrix closure for declared transitivity, transpose for inverse, union with transpose for symmetry and adjacency otherwise. Check inheritance and reject unrelated types. Reject expired, retired, wrong-scope, superseded, altered and oversized evidence. Verify a multiplicative identity with matching units and refuse wrong dimension or decimal scale. No writes during queries, no one-scope skill promotion. These are bounded synthetic tests, not open-world completeness or learned reasoning.
