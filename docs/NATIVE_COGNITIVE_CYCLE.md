# Native cognitive cycle (experimental L01)

This opt-in research surface extends the existing ModelWorldScheduler,
HypoKoshEngine, FiberBundleBuilder and DialecticEngine. It explores the
closure of typed, conditional product equations, with no target query
or external model. It does not claim consciousness, autonomous semantic
extraction, or general-purpose learning.

## Integration constraints

Build with `-DGRAPHENEDB_ENABLE_COGNITION=ON` and link the exported CMake
target `GrapheneDB::graphenedb` to inherit its public compile definition.
The default library and customer WASM showcase omit the experimental worker.
An enabled build still requires an explicit call to start background learning.
Stopping retains the session report. A successful open starts with an empty report.

Both synchronous and background cognition require optional coordinates with
physical storage and physical primary disabled. Ordinary sparse coordinates
remain available. Mandatory coordinates or either physical mode return
`UnsupportedMode` for cognition. These restrictions leave ordinary lattice
queries and the on-disk format unchanged.

Both builds reserve the case-sensitive node metadata prefixes `cognition.`
and `grant.`. Single writes, batches and extractions reject these keys before
publication. Applications using those prefixes for unrelated data must rename
the keys on new writes. Existing records are preserved. Before enabling cognition
on a database from a previous build, verify its origin and the provenance of
all existing reserved records. Use a fresh trusted database if that provenance
is unknown. The host controls scheduler access, raw files and principal identity.
The pilot HTTP service does not expose cognitive execution or grant issuance.

Indexed lookups retain at most the requested limit plus one ID to detect overflow,
with a hard ceiling of 4,097 IDs per lookup. Retired entries can still increase
scan time. This is a memory bound, with no guaranteed foreground latency or
shutdown deadline. The background regression covers churn, checkpoint, backup,
restore and reopening a different database on the same handle.

Run these gates sequentially from the source root on Linux. The showcase
checks require Emscripten and Node.js.

~~~sh
GRAPHENEDB_ENABLE_COGNITION=OFF bash scripts/run_pilot_rc1_gate.sh
GRAPHENEDB_ENABLE_COGNITION=ON bash scripts/run_pilot_rc1_gate.sh
bash scripts/run_sanitizers.sh
bash examples/customer_showcase/build_wasm.sh "$PWD/build-showcase"
node examples/customer_showcase/smoke_wasm.cjs "$PWD/build-showcase"
~~~

## Native usage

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
cmake -S . -B build -DGRAPHENEDB_BUILD_TESTS=ON -DGRAPHENEDB_ENABLE_COGNITION=ON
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

## L04: bounded dialectical self-play

DWM adds a second verifier for scoped commutative product equations. The
original exact parent-substitution check is still mandatory. The independent
verifier uses only active primitive definitions and expands both sides into
maps of free symbols to nonnegative integer exponents. A mismatch is an
exact counterexample within the reachable acyclic seed model: set the first
differing free symbol to 2 and the remaining free symbols to 1. The two
outputs are represented as powers of 2; no floating-point comparison or
potentially overflowing evaluation is needed.

For every equivalent candidate, DWM automatically generates two rival
expressions: omit the first canonical factor, and repeat that factor. It
tests both rivals by the same independent normalization. This probes lost
and duplicated dependencies. Rival counterexamples are mathematical
witnesses, never empirical observations or independent evidence families.
The witness identifies the opponent expression and whether it was generated.
The search is deliberately narrow: it does not synthesize arbitrary rival
programs or prove arbitrary real-world assertions.

At the start of each cognitive epoch, previously acquired active derivations
are re-reviewed from the current primitive definitions. A failed or
inconclusive prior review blocks further publication in that epoch. It
does not rewrite history or automatically quarantine stored records; the
existing FiberBundle view retains its L01 proof-replay semantics.
Candidate batches are challenged before publication, and every accepted
write still uses the L02 atomic snapshot guard. A budget exhausted or
inconclusive preflight commits none of that batch. Earlier completed
epochs are not rolled back. A refuted candidate is not promoted.

Work is bounded by max_self_play_steps (up to 1,000,000 per synchronous
cycle/slice), reachable depth (64), distinct free symbols (4096) and
exponent size (1,000,000). Cycles, conflicting reachable seed definitions,
missing output definitions or complexity limits produce Inconclusive,
not a proof. A witness concerns the reachable acyclic definitions, not
satisfiability of all unrelated seed axioms. The idle worker parks on an
inconclusive no-progress slice and exposes the stop reason. Its
BudgetLimited state covers other blocked no-progress conditions as well.
The current conservative whole-batch preflight can delay unrelated valid
discoveries if one investigation is inconclusive.

CognitiveReport exposes review count, self-play steps, rival counts,
refuted and inconclusive counts and a first counterexample. These
diagnostics are in the cycle report, not a new durable certificate format;
accepted derivations retain their existing persisted parent references.
No new observation edges are introduced. No LLM calls or network services
are used by this mechanism.

The L04 acceptance fixture covers repeated factors, wrong multiplicity,
cross-scope substitutions, independently generated rivals, exact witnesses,
re-review after restart, budget exhaustion and cyclic abstention.

## L05: structural abstraction discovery

At the fixed point of product-rule composition, HypoKosh groups active
derived rules by the sorted multiplicities of their distinct factors.
For example, x*x*y and m*v*v share the canonical exponent shape [1,2].
A shape requires two verified derived witnesses in distinct semantic
scopes. It is a computational pattern, not evidence that the scopes
or quantities are interchangeable. Primitive assertions alone cannot
establish a learned pattern.

Patterns have their own metadata schema and durable witness IDs.
They share the existing record and publication budgets, including the
four-write background slice bound. They are never premises for L01
composition and do not create observation edges. The worker tracks
abstractions separately from derived rules. The scheduler's existing
independent L04 review qualifies the witnesses before publication.

FiberBundleBuilder::cognitive_abstractions reconstructs the active
pattern view from a pinned rule snapshot, validates canonical shapes,
witness identities and scope distinction, then independently rechecks
the witnesses with a bounded L04 verifier. Forged, retired or duplicate
records are excluded. The read fails closed on verification budget
exhaustion. A surviving pair of scopes may rediscover a retired pattern
under a new record identity. This does not delete the retired record.

bind_cognitive_abstraction requires a matching active *derived* rule,
even in a previously unseen scope, and independently verifies its local
proof. It produces local symbol slots ordered by multiplicity and then
symbol name. It never asserts an equation from a template alone.
A pattern can be bound to a new locally proven expression but is not yet
an executable skill; L06 must qualify safe execution and measure benefit.

The abstraction grammar is limited to explicit product multiplicities:
no arbitrary algebraic anti-unification, dimensional inference, semantic
discovery, measured inference savings or cryptographic proof of witness
authenticity. Cross-scope recurrence is not statistical independence.
L05 tests automatic background discovery, held-out local binding,
same-arity rejection, forged metadata, persistence, retirement and
relearning. The existing empirical runtime is unchanged.

## L06: native executable skills

The database's verified abstraction and a separately verified local
derived rule can now be executed via
`FiberBundleBuilder::execute_cognitive_skill`. The request names the
abstraction ID, rule ID, exact scope and output, and a bounded record
limit. Inputs are exact named signed 64-bit integers. No caller-supplied
program, arbitrary code, external model or network service is executed.

The method pins the current snapshot, replays the active abstraction
witnesses and the local proof, validates their applicability, and compiles
a multiply-only register plan from the verified exponents. Binary
exponentiation reduces repeated multiplications. A plan is compiled once
per batch of at most 4096 rows. Every row requires exactly the local
symbol names; extra/missing names, incompatible scope/output, absent
proofs and retired witnesses fail closed. The operation is read-only.

Arithmetic is exact within signed int64. It computes checked unsigned
magnitudes with a bound of 2^63, tracks sign parity separately, and
handles zero factors before multiplication. This permits INT64_MIN when
the final sign is negative and rejects positive 2^63. An overflow or
invalid input in any row returns no partial result. A concurrent snapshot
change during verification or execution causes a retryable LockBusy
result. A successful result identifies its snapshot, not a lease on
future knowledge; callers must not race open/close.

The plan is transient, regenerated from persisted verified knowledge;
there is no persistent executable bytecode or cross-batch handle.
A future caller must revalidate. The API is experimental C++ only.
It does not parse natural language or infer missing input values.

The controlled acceptance fixture learns a repeated-factor pattern
from two scopes, restarts, supplies a third scope with a verified local
derivation, and executes 1000 held-out input rows. It compares arithmetic
operation counts against both repeated multiplication and a conventional
optimized squaring reference. Verification, retrieval, plan compilation,
input validation and all other overhead are excluded from those counts.
Equal optimized operation counts do not establish a database-specific
performance gain. No inference-cost or wall-clock speedup claim is made.
Additional tests exercise int64 boundaries, zero factors, all-or-nothing
failure, applicability, retirement, restart and relearning.

## L07: host-mediated collective skill inheritance

A trusted application host can grant an authenticated principal permission
to invoke a specific active abstraction/local proof/scope/output tuple.
ModelWorldScheduler::grant_cognitive_skill validates applicability and
publishes the grant through the snapshot-guarded write path. Agents
invoke FiberBundleBuilder::execute_shared_skill using the grant ID.
The host, not agent-supplied text, supplies the authenticated principal.
No grant, wrong principal, retired grant, or retired proof fails closed.
Retiring the grant node via delete_node revokes that grant without
revoking other principals' grants. Grants persist across reopen and
never automatically transfer to a newly relearned abstraction identity.

The shared call validates authorization and native execution against
the same snapshot, returns the grant ID/principal and the snapshot-bound
skill result, and does not mutate the database. This is an explicit
host-mediated capability mechanism inside one trusted database, NOT an
authentication protocol, tenant isolation boundary, network API or
tamper-proof grant store. The host exclusively controls direct database
access, metadata mutation, principal authentication and grant issuance.
An agent must never get a raw GrapheneDB handle, arbitrary read access,
or the unrestricted L06 API. The caller must not race open/close.
Grants are bounded separately (4096 visible grant records); no expiry,
delegation, federation, cryptographic signature or automatic trust
between separate deployments is introduced. Execution is limited to
the verified product grammar and cannot learn from unverified agent text.

The acceptance test covers two distinct principals using the same skill,
wrong-principal rejection, default denial, durable authorization,
individual revocation and invalidated dependencies.

## L08: inference displacement benchmark

The native fixture creates an isolated database, learns a square-product
pattern from two scopes, grants the same verified skill to two principals,
reopens storage, and runs 12 held-out tasks. Eight tasks have an authorized
native skill and four public addition tasks have no supported skill.
A wrong-principal control must be denied. Native failures abort; a denial
is not a reason to send information to a model. Routing is explicit trusted
host task classification, not automatic natural-language interpretation.

Build and run:
~~~sh
cmake --build build --target graphenedb_cognitive_displacement_fixture
python3 scripts/cognitive_displacement_benchmark.py --fixture build/graphenedb_cognitive_displacement_fixture --mode oracle
~~~

Oracle mode is a synthetic routing/control test, not measured LLM inference.
For actual model inference, start your own OpenAI-compatible local model
server on loopback and run:
~~~sh
python3 scripts/cognitive_displacement_benchmark.py --fixture build/graphenedb_cognitive_displacement_fixture --mode model --model YOUR_LOCAL_MODEL --output displacement.json
~~~

The same 12 tasks are sent to the baseline model (temperature 0, seed 42,
max 24 output tokens, identical integer-only prompts). The hybrid sends
only the four public unsupported tasks; native answers are generated by
the C++ fixture and not hardcoded. Both use an independent exact reference
to score raw answers, including invalid answer format. The report records
each task, model identity, answer, correctness, usage as reported by the
server and per-request elapsed time. Missing token usage is null; failed
HTTP requests abort rather than fabricate results. Native setup and proof
qualification are separately measured; model startup and server
provisioning are excluded. Model results are not imported as observations
or used to train the database in this benchmark.

The small fixture is intentionally transparent and deterministic. The 8/12
coverage is constructed by the fixture and not representative of an
application's production workload. Oracle mode does not measure actual
LLM savings. Model mode measures this model and these prompts, not general
intelligence, a cost saving in currency, or superiority over an ordinary
symbolic router. A conventional program with known formulas can solve the
entire fixture without an LLM. A follow-up must test independently curated
workloads, natural-language routing, model/tool baselines, training costs,
latency distribution, and sustained safe coverage before commercial claims.

## L09: seeded held-out qualification

This qualification uses a committed generator with independently seeded
structure and numerical-input streams. Twelve isolated databases per run
receive shuffled primitive equations with randomized scope and symbol names,
variable multiplicities, two recurring witness scopes, a deeper target
scope and a nonrecurring decoy. No composite answers or numerical test
inputs are inserted. All axioms, including the deeper target topology,
are supplied before learning; this is sealed learning, not a claim of
unseen-domain zero-shot generalization.

After native autonomous closure and restart, a trusted host identifies
an applicable derived skill using only the active records, requested
scope/output and available input names, then grants it to one principal.
Sixty-four numeric rows per trial are generated after learning and binding.
An independent recursive evaluator with memoization uses only original
axioms and supplied inputs; it never consumes acquired rules, compiled
plans or abstraction metadata. The native batch must agree exactly.
Nonrecurring decoys must remain uncovered; wrong-principal and revoked
grant attempts must be rejected. Denials never trigger model fallback.

Run the deterministic CI fixture or supply a new reproducible seed:
~~~sh
cmake --build build --target graphenedb_cognitive_blind_qualification_tests
ctest --test-dir build -R '^graphenedb_cognitive_blind_qualification_tests$' --output-on-failure
./build/graphenedb_cognitive_blind_qualification_tests 20261214
~~~

Reported operation counts are actual multiplication counts for the
recursive reference and native plan; the native implementation avoids
multiplication on zero inputs. Timings are cumulative per run: native
learning, recursive evaluation, and native shared execution (including
authorization, proof replay and plan compilation). Database initialization,
restart, skill selection, grant creation and fixture generation are not
included. These are small illustrative timings, not production latency
or a claim of comparable end-to-end throughput.

This is generator-held-out arithmetic, not an externally curated blind
scientific challenge. The family remains the restricted product grammar,
with a deliberately recurring shape in every trial. The unsupported
decoy can be solved by the independent evaluator. There is no LLM call
or token-savings measurement in this gate. The benchmark is intended
to expose correctness, coverage limitations and overhead, including
cases where a conventional symbolic implementation wins.

## L10: learning explicit teacher procedures

The trusted host can pass an untrusted model's explicit product expression
to ModelWorldScheduler::import_teacher_procedure. The proposed output,
scope, factors and source label are data, not executable code. The native
DWM verifier independently expands scoped primitive axioms to exact
monomial normal forms, generates rivals and rejects refuted/inconclusive
proposals before publication. The teacher cannot add axioms or empirical
evidence through this API. Existing equivalent canonical records are
returned without counting a new acquisition.

The accepted shortcut is one conditional rule, persisted with its
attribution and the complete sorted scoped primitive ID set. This can
skip the intermediate composition search; it cannot prove anything beyond
the trusted axioms. FiberBundle replay rechecks the exact expression and
seed set with a shared bounded verification budget. A changed seed set,
including a newly added unrelated seed in the same scope, conservatively
invalidates the teacher shortcut and its derived descendants. Conflicting
scoped primitive definitions block import. Source labels are not
authenticated model identities. Raw database write access remains trusted.

Once recurring shapes are established across scopes, the ordinary L05-L07
pipeline can bind, compile and share a teacher shortcut. The test imports
two shortcuts before the autonomous closure, rejects wrong multiplicity,
cross-scope factors, budget exhaustion and forged expressions, and checks
100 held-out rows, restart and retirement. The test binary optionally
accepts a teacher's explicit factor list as command-line arguments;
other fixture axioms and the second witness remain host-provided.

This is a restricted multiplicative procedure, not a general code-learning
engine or extraction of hidden model reasoning. Teacher proposals are
verified using already available knowledge; the native scheduler could
derive the same expression without a teacher. The benefit of the teacher
as search guidance must be compared against that baseline. No general
model-training or inference-cost claim follows from this gate.

## L11: unsupervised structural correspondence discovery

Enable CognitiveOptions::discover_analogies (default false), or set it
in CognitiveBackgroundOptions::slice, to explore analogies after ordinary
rule and abstraction closure. The trusted host supplies scoped primitive
equations, not concept mappings. HypoKosh enumerates bijections over
anonymous symbol sets from two scopes; symbol spelling, units and
declared domain labels are not matching evidence. DWM checks the entire
directed equation multiset, including output direction and repeated
factors. A second valid bijection is sufficient to abstain. A complete
search with exactly one valid bijection admits a conditional structural
correspondence. A complete search with no valid bijection refutes the
structural match. No partial or budget-exhausted scan publishes a map.

This is whole-graph isomorphism in the existing product grammar, not
natural-language semantic understanding or a learned embedding model.
The graph must have at most eight symbols per scope, unique output
definitions and no cycles. At most 32 scopes and 1,000,000 candidate
bijection checks per cycle are supported. Unsupported pairs are counted;
quiescence means no additional supported mappings, not exhaustive
discovery over arbitrary knowledge. The enumeration is factorial in the
worst case. It is deliberately small, not a scalable graph matcher.
Lattice and CorrectiveEscape are not changed by this gate.

An admitted record preserves the complete sorted seed IDs of both scopes,
canonical mapping and scope pair, and shares the existing publication and
record budgets. FiberBundleBuilder::cognitive_analogies reconstructs
uniqueness from current primitive records, checks exact metadata, and
excludes duplicates, retired witnesses and forged mappings. Changes to
either seed set invalidate its prior record conservatively. Replay is
bounded and fails closed on incomplete search. Analogies are not rules,
do not assert semantic equivalence, and cannot authorize cross-scope
substitution or skill execution. A proposed transfer must still be
independently verified in the target scope through DWM.

The acceptance fixture uses differently named, differently ordered
primitive graphs, a same-size non-isomorphic decoy and symmetric scopes
with multiple valid mappings. It checks six inferred correspondences,
budget abstention, background discovery, independent local verification
of a mapped formula, persistence, forged metadata and retirement.
This tests structural roles, not physical meaning, new empirical facts,
or increased native problem-solving coverage. All target equations
were supplied before learning.

## L12: adaptive executable coverage under sealed inputs

The trusted host can now select an already acquired native skill using
only the exact scope, output and set of input identifiers, without
knowing the learned rule ID or abstraction ID. The new
FiberBundleBuilder::select_cognitive_skill API reads a pinned snapshot,
reconstructs active abstractions and rules, matches exact input sets and
independently verifies eligible local expressions. It returns Available
with a request, Unavailable without a request, or Ambiguous without a
request when distinct qualified factor multisets match. Identical
expressions are deduplicated deterministically. Verification failures,
invalid requests and snapshot changes are explicit errors. Selection is
read-only and confers no permissions; the host must still authorize
execution. This API must not be exposed as an agent authorization
boundary or interpreted as permission to send data to an external model.

The sealed-knowledge test creates two databases from the same fourteen
primitive equations across seven scopes. Three exponent patterns recur
in pairs of scopes; a fourth pattern occurs only once. The learner runs
one bounded native scheduler epoch with at most one publication between
checkpoints. The static control never runs the scheduler. The independent
symbolic evaluator computes all seven task families from the original
axioms at every checkpoint. Probes use only exact task identifiers and
numeric inputs; they perform no writes, do not enter training, and
cannot influence investigation priorities. A coverage point requires a
qualified skill selection and 32 exactly correct held-out numerical
evaluations per available task family. Primitive IDs and content,
absence of observation edges, static snapshot stability and read-only
probes are checked at every checkpoint.

Expected distinct coverage stages are 0, 2, 4 and 6 of seven task
families; the singleton deliberately remains unavailable under the
two-witness abstraction policy. The test additionally checks fixed-point
termination, restart retention, wrong input names and retirement of an
original witness. It uses controlled synchronous scheduler slices, not
a long-duration background experiment. The scheduler already supports
autonomous background operation, but elapsed-time sealed background
learning is reserved for L14. No external model is called here.

This measures operational availability of previously acquired native
skills, not an increase in the mathematical information content of the
database. The conventional evaluator can answer every task immediately;
a learning system that compiles these same formulas could also achieve
coverage. No language understanding, new scientific facts, performance
superiority or LLM token-saving claim follows from this fixture.

## L13: comparative intelligence benchmark

A fixed product-grammar workload compares the learned native skill route,
memoized recursive symbolic evaluation, independently compiled register
plans, versioned exact answer caching and native plus symbolic fallback.
Two scopes share a recurring pattern and one has a singleton pattern.
All methods receive the same primitive axioms. The 1200-query workload
contains 900 unique scoped input pairs and 300 exact repeats; the
native route may abstain on the singleton. The native route selects
and revalidates a skill per query; the compiled reference can solve
all scopes from the original axioms. Timings use one process, sequential
arms per task, a monotonic clock, and small exact integer inputs.
Native setup (ingestion, learning, reopen) and reference setup are
reported separately. No per-arm memory attribution or resource
isolation is claimed. On retirement the symbolic baselines explicitly
invalidate their revision-keyed cache and affected compiled plan.
Native execution also rejects the stale learned request. This is a
trusted host test, not an authorization benchmark.

Run:
~~~sh
cmake --build build --target graphenedb_cognitive_comparative_fixture
python3 scripts/cognitive_comparative_benchmark.py --fixture build/graphenedb_cognitive_comparative_fixture --mode native
~~~

Optional actual model mode uses a local OpenAI-compatible HTTP server
on loopback, a separate 12-task subset, and five measured arms:
full context, exact-scope retrieval (not vector RAG), model-selected
calculator invocation, retrieval with exact answer cache, and native
plus retrieval fallback on unavailable skills. Each model arm makes
its own requests with temperature zero, seed 42, and structured output.
The calculator arm validates the model's selected scope and output
then evaluates the primitive equations directly, without a second
model call or answer synthesis. The exact cache admits parseable
answers without consulting the answer key; errors may propagate.
The hybrid only falls back on explicit unavailability, not proof
errors or denied access. Raw answers and prompts, reported token
counts, correctness and request time are recorded. Model startup
is excluded and native learning/setup is separate; no dollar savings
or production latency claims. No synthetic token results.
~~~sh
python3 scripts/cognitive_comparative_benchmark.py --fixture build/graphenedb_cognitive_comparative_fixture --mode model --model YOUR_LOCAL_MODEL --output comparative.json
~~~

The workload is constructed, small, symbolic and not independently
curated. The reference compiler is deliberately generic, not a
maximally optimized compiler, and no third-party solver, vector index,
semantic similarity cache or real-world agent orchestration is benchmarked.
Native skill coverage must not be confused with mathematical solvability.

## L14: sealed background learning and fixed-point observation

The native worker exposes cumulative compatible pair checks, self-play
steps and prior-rule reviews since start_cognition, including work on
retryable slices. These counters reset on worker restart and are not
durable history. The experiment aggregates sessions explicitly.

The acceptance executable initializes two databases with the same 14
primitive equations. After sealing, the harness performs no application
writes, teacher imports or explicit scheduler calls. Only the existing
background worker may publish derived rules and abstractions. A static
control never starts cognition. Snapshot-consistent read-only probes
check the unchanged primitive content, absence of observation edges,
and numerical execution against direct independent evaluation. Probes
that race a changing snapshot retry; correctness counts refer to
successful snapshot-consistent execution probes, including any discarded
telemetry samples. Telemetry samples are observational, not atomic
multi-field transactions, and file sizes are best-effort snapshots.

The host stops the worker after at least three of seven derived rules,
holds it stopped, closes/reopens the database and starts it again.
After six of seven task families are executable, it checks quiescence,
then holds the unchanged database with no probes or external inputs.
During the hold, no new cycles, pair checks, self-play steps or database
versions may occur. A final reopen and worker restart must reach
quiescence without duplicate publication. The seven-family symbolic
reference could compute all tasks immediately; singleton abstention is
an existing policy limitation.

Build and run:
~~~sh
cmake --build build --target graphenedb_cognitive_sealed_background_tests
ctest --test-dir build -R '^graphenedb_cognitive_sealed_background_tests$' --output-on-failure
./build/graphenedb_cognitive_sealed_background_tests 60
~~~

The optional argument selects a 1–3600 second quiet hold (CI default
2 seconds). Output records actual steady-clock elapsed milliseconds,
coverage, process CPU time and database file bytes. CPU includes all
threads, not per-worker attribution; file bytes are not process RAM
or allocated disk blocks. No live models are used. The fixture has
no network client, but is not an OS-enforced sealed sandbox. It proves
bounded autonomous background consolidation and recovery, and tests
whether the system continues reasoning at an unchanged fixed point.
It cannot prove open-ended improvement; the expected current behavior
is a parked worker after finite closure. Longer holds test stability,
not additional learning. This is graceful interruption, not crash
or power-loss fault injection.
