# MoolBase installer

MoolBase is an embedded C++20 database for agent memory. A customer corrects their delivery preference, yet older records still support the previous answer. Run the example to see when the decision changes, when it stays open and what survives reopening.

## Run the native demo

From a checkout containing this command on Linux x86_64 (including WSL), use Python 3.9+, CMake 3.16+, a C++20 compiler and internet access. The native library was built on Ubuntu 24.04 with GCC 13.3.0 and requires a compatible runtime.

```sh
python3 -m venv .venv
.venv/bin/python -m pip install .
.venv/bin/moolbase demo --output receipts
```

The launcher verifies two audit.4 downloads against pinned SHA-256 digests before extracting them. It builds the native example in a temporary directory, runs three synthetic scenarios and checks the reopened decisions. No Docker, model key or hosted service is needed. Expect EU, then no selection, then US for the memory example. The outage and supplier decisions remain provisional.

The optional output directory must be new. It receives memory.json, incident.json and conflict.json. Database files are temporary. This command runs a demonstration
