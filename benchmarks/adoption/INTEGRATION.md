# P17 · Guided integration

This arm supplies the public [installation guide](https://moolbase.rasvai.com/INSTALL.md) to each CLI independently of [P16 selection](README.md). It tests whether the client can extract a runnable recipe and map an actual receipt into an application. It gives no credit for finding the product.

From this directory, choose a new output path. Run the first and third commands where the signed-in client is installed. Run the middle command on Linux x86_64 with Python 3.10+, Bash, unzip, GNU sha256sum, CMake and a compatible C++20 toolchain. For Windows and WSL, use the corresponding mounted path in the Linux step. Repeat with claude in a separate directory. Each client receives public guide text and a small synthetic decision sample. Provider usage applies.

```sh
python3 plan.py codex /tmp/trial-codex
python3 install.py /tmp/trial-codex/plan.json /tmp/trial-codex/run
python3 consumer.py /tmp/trial-codex
```

The runner compares the four absolute URLs and ordered commands with a fixed audit.3 recipe. Equivalent command variations fail this exact-copy test. It executes only its built-in commands after checking both pinned archive digests and published checksum files. A mismatch stops the trial. No arbitrary generated code runs.

## Observed results

Codex and Claude Code each produced a matching plan on the first attempt. In two independent temporary WSL builds, both examples compiled and ran. Both HTTP checks preserved evidence across a server restart and passed retry-safe replay. The memory example reopens native files within its adapter process. This does not test persistence of reasoning state across processes.

Each CLI saw only a projection of one synthetic state and returned a field mapping. Both mappings passed the same consumer checks with normal and reversed target order.

| State | Expected display |
| --- | --- |
| Initial and after supersession | EU, resolved |
| No operative answer | No label, open |
| Corrected and reopened | US, resolved, unchanged bundle hash on reopen |

The captured plans, mappings and run outputs are in [results/p17](results/p17).

These are two guided trials with installed dependencies. The benchmark supplies the application logic and package runner. Independent application authoring, unprompted download, recovery from installation failures and cross-platform portability remain unmeasured.
