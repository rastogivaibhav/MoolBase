# SQLite and MoolBase at 100K records

## Observed results

Medians across [five paired runs](merged.json). SQLite led on ingest and
restart in every pair. MoolBase led on warm point reads in every pair.
Replacement and delete rankings varied across runs.

| Operation | SQLite rows/s | MoolBase rows/s | SQLite p99 | MoolBase p99 |
|---|---:|---:|---:|---:|
| Insert, 100 rows per commit | 13,887 | 5,197 | 16.71 ms | 28.13 ms |
| Warm point read | 201,481 | 784,543 | 11.57 µs | 1.94 µs |
| Atomic replacement | 160.58 | 160.57 | 16.16 ms | 14.56 ms |
| Delete | 159.08 | 172.16 | 16.53 ms | 17.52 ms |

| Resource or recovery metric | SQLite | MoolBase |
|---|---:|---:|
| Restart to first read | 94.36 ms | 8,015.85 ms |
| Pre-recovery file size | 226.8 MiB | 443.4 MiB |
| Writer peak RSS | 218.1 MiB | 339.4 MiB |
| Recovery peak RSS | 218.3 MiB | 665.6 MiB |
| Writer CPU time | 1.87 s | 13.42 s |
| Recovery CPU time | 1.21 s | 8.14 s |

Each engine passed all five full-state checks after 3,000 commits per run.
Recovery to first read was about 85 times slower for MoolBase. Profile WAL
replay and index reconstruction separately before attributing the difference.

Measured on Intel Core Ultra 7 155H, WSL2 Linux 6.6.87.2, ext4, 22 logical
CPUs visible, 15.4 GiB guest RAM, GCC 13.3.0 Release (-O3), MoolBase core
`fefc9ed` and SQLite 3.45.1 (Ubuntu libsqlite3-dev 3.45.1-1ubuntu2.12,
static library). Binary SHA-256
`391c19c913060d02acba557e1ecd6f71a9543b3e26ed88c405b33fcf93c3eb34`.

## Reproduction

Use a Linux host with CMake, a C++20 compiler, SQLite development files,
Python 3.10+ and GNU time. Choose an unused output directory on local storage.
Run from the repository root.

```bash
cmake -S . -B build-sqlite -DCMAKE_BUILD_TYPE=Release \
  -DGRAPHENEDB_BUILD_BENCH=ON -DGRAPHENEDB_BENCH_SQLITE=ON
cmake --build build-sqlite --target graphenedb_sqlite_bench -j 4
python3 scripts/run_sqlite_baseline.py build-sqlite/graphenedb_sqlite_bench /tmp/paired-100k
```

Use `--smoke` with a separate directory for a single 1K pair. The default
run uses the existing benchmark shard runner. Each completed shard covers
both engines. Repeat an interrupted command with the same binary and runner
to reuse complete pairs. A successful run writes `merged.json` and prints
medians. Databases are temporary. Keep the task and result files.

## Protocol

One embedded client, five sequential pairs with seeds 4200–4204. SQLite
runs first on even seeds. Both engines use the same Release binary, filesystem,
RC5 synthetic 384-float vectors, short incident strings and shuffled integer
IDs. No vector search, secondary SQL indexes, graph edges or network calls.
SQLite stores vectors as raw float blobs with an integer primary key, uses
prepared statements and a 512 MiB page-cache target. MoolBase uses its default
native node representation and indexes. SQLite uses WAL and synchronous FULL.
MoolBase uses fsync_on_commit. Both defer automatic checkpoints to expose
recovery from the entire log.

1. Insert 100,000 records in 1,000 committed batches of 100.
2. Read and materialize 10,000 distinct records immediately after ingestion.
3. Atomically retire and insert a new ID for each of 1,000 records, one
   transaction per replacement. This matches MoolBase semantics and does
   not measure SQLite in-place UPDATE.
4. Delete 1,000 other records individually. Both mutation sets come from
   the preceding read set.
5. Exit without closing either database after the last acknowledged commit.
   A fresh process opens the database and reads one surviving record. Then
   verify the visibility of 101,000 IDs, every live payload, 99,000 live
   records and each engine's integrity check.

Throughput divides rows by summed native call time. Generation, orchestration
and read verification are excluded. Percentiles use the RC5 floor convention
and measure individual calls, including commits for writes. Ingest latency
is per batch. Recovery measures open through first read with warm OS caches,
excluding process launch, full validation and close. File size sums logical
file lengths including WAL and sidecars before recovery. GNU time measures
whole-process CPU and peak RSS, including validation in the recovery process.

This tests a process exit between transactions. It cannot establish hardware
power-loss safety, steady-state checkpoint costs, concurrent scalability or
performance on real embeddings.
