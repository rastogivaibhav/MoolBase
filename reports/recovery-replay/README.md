# 100K recovery measurements

Each step adds one change to the preceding row. Medians from five alternating
pairs per step using the [unchanged phase 1 workload](../sqlite-phase1/README.md)
on the same WSL2 host. Each write process exits without closing the database
after 3,000 durable commits. Time ends after the first successful read in a
fresh process. Peak recovery RSS includes subsequent full verification.

| Build | MoolBase ready | SQLite ready | MoolBase peak RSS | MoolBase insert rows/s |
|---|---:|---:|---:|---:|
| [Original #168](../sqlite-phase1/merged.json) | 8,016 ms | 94 ms | 666 MiB | 5,197 |
| [1. Float parsing](step1.json) · 37a1fbe | 3,921 ms | 102 ms | 618 MiB | 5,183 |
| [2. Streaming replay](step2.json) · 3838215 | 2,319 ms | 87 ms | 323 MiB | 5,178 |
| [3. Frame validation](step3.json) · 5860511 | 2,182 ms | 97 ms | 323 MiB | 5,225 |

All 30 new recoveries checked 101,000 IDs, live payloads and integrity.
The final median was 73% lower than the historical baseline and still about
22 times the paired SQLite median. The WAL remains about 443 MiB. Neither
the writer nor the versioned format, sync policy or checksum algorithm changed.
These are warm-cache process restarts on one host, not power-loss tests.

## Same-WAL control

The [control](identical.json) used fresh copies of a single original seed
4200 store, hashed before each replay. Four rounds rotated the starting
binary. Baseline through step 3 medians were 7,925, 3,823, 2,553 and 2,425 ms.
The first two improvements dominate. Step 3 was slower than step 2 in two
of four rounds, so its small median gain may reflect run variability.

Build each revision as in phase 1 with the same compiler and SQLite library.
For this control the step 1 replay object was rebuilt from its commit and
linked to the unchanged benchmark and library objects. Use a fresh directory
and pass absolute paths to the four executables.

```bash
"$BASELINE" moolbase seed-store 100000 4200 write
python3 scripts/compare_recovery_replay.py seed-store "$BASELINE" "$STEP1" "$STEP2" "$STEP3"
```

The original binary also verified a 1K WAL written by step 3, and step 3
verified a compacted original 100K checkpoint. The reader now rejects
trailing junk in numeric frame headers. Legacy vector syntax still uses the
previous parser when direct conversion cannot consume the full field.
