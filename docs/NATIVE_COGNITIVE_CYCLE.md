# Native cognitive cycle (experimental L01)

This opt-in research surface extends the existing ModelWorldScheduler,
HypoKoshEngine, FiberBundleBuilder and DialecticEngine. It explores the
closure of typed, conditional product equations, with no target query
or external model. It does not claim consciousness, autonomous semantic
extraction, or general-purpose learning.

Use a trusted database with lattice requirements disabled. Do not race
explicit scheduler calls with open/close or directly write cognition metadata.
L02 checks the expected snapshot under the same write lock as WAL publication;
LockBusy means retry rather than publishing a stale proof. For example:

~~~cpp
GrapheneDB db;
DBOptions options; options.dimension = 3;
auto status = db.open("cognition", options);
if (!status) return 1;
ModelWorldScheduler scheduler;
status = scheduler.add_cognitive_seed(db,
    {"rack-v1", "rack.power:W", {"rack.voltage:V", "rack.current:A"}},
    "electrical");
if (!status) return 1;
// Add further trusted, scoped seed equations here.
CognitiveReport report;
status = scheduler.run_cognitive(db, {}, &report);
if (!status) return 1;
~~~

Each epoch reads active rule records at a snapshot, reconstructs proof
lineage, enumerates new substitutions through HypoKosh, applies an exact
multiplicity challenge through DWM, and persists accepted conditional
derivations. New derivations become candidates in the next epoch. The
scope, output and factor identifiers must be exact matches; unit equality
does not authorise a connection. Units and asset identifiers are supplied
by the trusted caller; there is no automatic dimensional or empirical
validation. Equations use commutative associative multiplication, with
no division, arbitrary code, approximate matching or external I/O.

Derived records contain parent IDs, not invented observations. The active
view independently replays proof ancestry in node-ID order, excludes
retired/malformed parents and their descendants, and rejects conflicting
primitive definitions. Rejected/inactive records may remain in storage for
inspection. Read operational rules only through
FiberBundleBuilder::cognitive_rules, not arbitrary metadata search.
The first version retains one proof per canonical equation, not all
alternative derivations; a different surviving proof can be rediscovered.
Direct metadata writes are not a trusted rule-ingestion boundary.

run_cognitive remains a bounded synchronous native loop. L02 additionally
provides an opt-in database-owned background worker, described below. It stops at a fixed point within its supported grammar
and factor cap, or reports a budget/error stop explicitly. The pair,
record, epoch, factor and new-rule limits bound exploration; metadata
lookup itself is not a constant-memory streaming index. An exhausted pair
budget can require a larger subsequent budget, as no cursor is retained.
The existing empirical reasoning path and ABI are not replaced.
A later integration must address durable work queues, proof alternatives,
strict resource scheduling, typed dimensional semantics and a held-out
comparison against ordinary symbolic closure.

Run the native test:
~~~sh
cmake -S . -B build -DGRAPHENEDB_BUILD_TESTS=ON
cmake --build build --target graphenedb_native_cognitive_cycle_tests
ctest --test-dir build -R '^graphenedb_native_cognitive_cycle_tests$' --output-on-failure
~~~

## L02: database-owned idle cognition

After opening and adding trusted seeds, call `db.start_cognition()` once.
No subsequent query or scheduler call is needed. Read counters and the last
slice report through `db.cognition_status()`. `db.stop_cognition()` is
idempotent; close/destruction signal and join the worker before closing
storage. Reopen is opt-in again. Start rejects closed databases, duplicate
workers, invalid limits and physical/required lattice modes in this gate.

The worker waits for a configurable quiet interval since the last observed
snapshot change, performs one bounded L01 epoch (at most four new records),
then yields. It polls the version at a low configurable frequency. At a
fixed point, it parks on the examined snapshot: it does not rerun discovery
until a version change. Exhausted no-progress budgets park separately as
BudgetLimited. Lock contention or stale publication is retried after an
idle interval; fatal errors stop the worker and remain observable.
Publication uses the existing WAL transaction under the database mutex,
with a nonblocking acquisition and exact snapshot comparison. The worker
does not claim an OS-level idle detector, hard CPU quota, reader fairness
or a hard latency bound; its small read operations still use shared locks
and a successful write can hold the ordinary WAL lock. Polling detects
writes, not read traffic. Stop may wait for the current bounded slice.

Cognition records remain conditional proofs, never observed evidence.
Use the active FiberBundle rule view to revalidate retired dependencies.
The new worker is not enabled by default and does not change the empirical
reasoning loop. This is a narrow C++ experimental capability, not yet
autonomous goal generation or general reasoning.

## L03: endogenous investigation priorities

HypoKosh now builds an exact (scope, output) producer index from the active
FiberBundle proof view and enumerates only compatible substitutions.
Investigations are generated without a user query, target output, or model.
The scheduler ranks candidates lexicographically by:

1. Number of distinct primitive downstream outputs consuming the proposed output
   (a structural proxy for possible reuse, not observed workload demand).
2. Number of distinct declared seed domains in the proof ancestry.
3. Number of distinct seed ancestors (not independent evidence).
4. Smaller factor count, followed by canonical expression and parent IDs.

The top-K collection is bounded and deduplicated by canonical expression.
Ranking cannot modify proof validity or empirical confidence. Exact DWM
substitution checks and snapshot-guarded WAL publication remain mandatory.
The cycle report exposes eligible proof count, pair checks, completeness
of the priority scan and the first successfully published goal with its
priority components. Counters reflect compatible producer/consumer checks,
not the cost of index construction or all CPU operations.

If the pair budget interrupts enumeration, no candidate from that epoch is
published: the worker parks as BudgetLimited if no progress was made.
Increase the budget and restart to explore the remainder. If only the
publication budget is exhausted, the top-ranked subset can be committed;
later slices rebuild the active view and consider the remainder.
This is a deterministic heuristic within the typed product grammar.
There is no learned curiosity policy, counterexample search, contradiction
prioritization, persistent frontier, or demonstrated inference-cost saving
yet. Domain and semantic identifiers remain caller-provided.

The L03 fixture compares indexed candidate enumeration to an exhaustive
reference, verifies a reusable bridge outranks an earlier unrelated candidate,
and checks bounded publication, order invariance, persistence and closure.
