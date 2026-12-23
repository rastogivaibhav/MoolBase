# O0 semantic integrity protocol

Freeze [21 native checks](../../bench/ontology_cases.hpp) before O1 on source 4b47a5a (#187). Use the existing GenericRelationIngestor, core vocabulary, edge provenance assessor and Fibre Bundle path contract. No model, network or new facts. Release C++20 with optional cognition, dimension 16 and fsync. Each case has a fresh database. Outcomes are deterministic contract checks, not statistical accuracy.

- Five positive cases cover canonical direction, inverse direction, reuse, homonyms and namespaces. The last two require explicit identity, unavailable in the original API.
- Eleven rejection cases cover conflicting identity, absent or mismatched types, invalid confidence and time, unknown predicates, missing IDs and atomicity on late failure. Require rejection and unchanged visible state. Reopen fresh rejection cases to catch replay of partial writes.
- Five bridge controls use permissive ingestion in both versions. Reopen and measure the relation validity bit from a single-edge path populated with actual edge provenance. Require one valid path and four invalid. This isolates the finding handoff. It does not measure overall answer correctness.

O0 reports gaps under the original reject_unknown_relations option. A gap may mean unsupported functionality. O1 supplies explicit identity through a separate adapter and must pass all 21 checks, including all previous positives. Both retain the default quarantine for unverified sources. Historical metadata and archived results remain unchanged.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DGRAPHENEDB_BUILD_TESTS=ON -DGRAPHENEDB_BUILD_SERVER=ON -DGRAPHENEDB_ENABLE_COGNITION=ON
cmake --build build -j4
ctest --test-dir build -j2 --output-on-failure
g++ -O2 -std=c++20 -pthread -DGRAPHENEDB_ENABLE_COGNITION=1 -Iinclude bench/ontology_baseline.cpp build/libgraphenedb.a -o build/ontology_baseline
build/ontology_baseline
```
