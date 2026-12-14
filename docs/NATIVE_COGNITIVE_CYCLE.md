# Native cognitive cycle (experimental L01)

This opt-in research surface extends the existing ModelWorldScheduler,
HypoKoshEngine, FiberBundleBuilder and DialecticEngine. It explores the
closure of typed, conditional product equations, with no target query
or external model. It does not claim consciousness, autonomous semantic
extraction, or general-purpose learning.

Use a dedicated database with exclusive access, no concurrent
readers/writers, and lattice requirements disabled. For example:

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

run_cognitive is a bounded synchronous native loop, not a daemon or a
background worker. It stops at a fixed point within its supported grammar
and factor cap, or reports a budget/error stop explicitly. The pair,
record, epoch, factor and new-rule limits bound exploration; metadata
lookup itself is not a constant-memory streaming index. An exhausted pair
budget can require a larger subsequent budget, as no cursor is retained.
The existing empirical reasoning path and ABI are not replaced.
A later integration must address concurrent atomic publication, durable
work queues, proof alternatives, resource scheduling, typed dimensional
semantics and a held-out comparison against ordinary symbolic closure.

Run the native test:
~~~sh
cmake -S . -B build -DGRAPHENEDB_BUILD_TESTS=ON
cmake --build build --target graphenedb_native_cognitive_cycle_tests
ctest --test-dir build -R '^graphenedb_native_cognitive_cycle_tests$' --output-on-failure
~~~
