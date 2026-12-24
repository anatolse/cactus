# Cactus semantic proofs

From the repository root, with Elan and Lean 4.37.1 installed, run

```sh
cd formal
lake build
```

The [toolchain pin](lean-toolchain) applies here. This package uses Lean's bundled
libraries. The C++ build and games run independently.

[The build target](Cactus.lean) imports the proof modules and their examples.
Warnings fail the build. The target checks the transitive axiom dependencies
of every declaration in those modules. It allows only `propext`, `Quot.sound`
and `Classical.choice`. Put new laws and named examples under `Cactus/` and
import them from the target so the same check covers them.

## Schedule independence

[Schedule.lean](Cactus/Schedule.lean) checks the argument in
[§7.3](../spec/activation_semantics.md#73-schedule-independence). A dispatch
lists its handlers once and supplies the strict precedence relation within
that group. A legal order runs every member once and respects precedence.

* `connected` and `swapLegal` connect any two legal orders by swapping
  adjacent unordered handlers. Each intermediate order stays legal.
* `independentIff` reduces independence to checking these swaps. Keep the
  prefix and suffix fixed and compare final observations, including the
  consequences of any queued work.
* `Execution.determinateIff` extends the result to a terminating tree of
  dispatches from one starting configuration. Each order can lead to a
  different next group. For each local check, finish both branches using
  one designated legal order per later node. The checks at all reachable
  nodes hold exactly when all possible outcomes are equivalent.

[Access.lean](Cactus/Access.lean) proves a sufficient condition for handlers
whose entire state is a store of cells. Each handler must leave other cells
unchanged and compute its writes from declared reads. For every unordered
pair, neither may write a cell the other reads or writes. Shared reads are
safe. `sharedJoin` also proves the swap law for two fixed operands of one
associative, commutative operator. Order independence alone does not justify
simultaneous writes.

[Examples](Cactus/ScheduleExamples.lean) check all six orders of Burn,
Poison and Flash (§8.2). Health drops from 10 to 9.25 using exact quarter
points. Two counterexamples show how order can matter even with separate
writes. One handler reads a cell the other writes. In §8.6, the order of
Hit and Heal determines whether the consumers leave health at 10 or 0.

The tree assumes termination and that scheduling is the only choice.
The caller defines observations and proves their equivalence relation.

### A joint determinism theorem for C1–C5

[Machine.determinate](Cactus/Determinism.lean) connects the termination
argument in §7.2 to a sufficient schedule check for §7.3. Given a valid
initial state and a finite list covering the handler type, it proves three
claims about the model.

1. A completed execution exists.
2. Every completed execution from that state has the same result.
3. Every path that takes a legal step whenever work remains reaches that
   result in finitely many steps.

The proof uses one rule for all resources. If the check leaves two passes
unordered, their state changes must commute. `Passes.product` combines
passes on independent parts of the state. A conflict on either part
requires an edge. The file supplies the following proofs of the rule.

| Condition | How the proof uses it |
|---|---|
| C1 | `fields` uses the full key list, the operand dependency proof and the reduction algebra. |
| C2 | `commands` folds fixed command blocks using the conservative hierarchy conflict table. |
| C3 | `Plan.verified` checks both the producers and conflicts reachable at the same delivery position. Each listed job must be reachable from its producer at that position. |
| C4 | `programs` preserves host values and per-domain traces up to adjacent observation swaps. `observeIff` states exactly what equality means here. |
| C5 | `programs` requires a proof of contract coverage on every path. Field passes carry their own dependency proofs. The command check uses the actual lists. |

`Plan.check` verifies the supplied order and edges. Either direction can
resolve a conflict. The check uses the merged lifecycle policy and rejects
an incomplete pair search. Each layer runs fixed blocks of jobs in producer
order. `Plan.verified` proves that every legal order gives the listed
order's result, including those blocks.

The next plan can depend on that result. For each unfinished state in the
invariant, `Machine.Valid` requires the plan check to succeed. Only the
listed order needs a proof that the next work state follows an
`Activation.Step` and preserves the invariant. All other legal orders
reach the same next state. Well-founded induction on work then gives the
three claims above. This avoids checking every schedule separately.

In the [worked example](Cactus/DeterminismExamples.lean), Red and Blue
add 1 and 2, detach different entities and copy the input bit to separate
fields. Their event consumers add 4 and 8 and use the flags to control
host actions. `bothOrders` compares the whole modeled state. `finalScore`
proves that every completed run starting at zero scores 15. Other examples
reject a missing route, conflicting producers, immediate and delayed
consumer races, a hierarchy conflict and two input actions. The incomplete
camera contract cannot supply the C5 proof.

**Scope.** This is a sufficient test for the supplied model. Components
of a product cannot read one another during a plan. Coupled accesses
must share a state model, as the camera example does. The example folds
the detach commands on a separate hierarchy that no other pass reads.
The work projection tracks pending producers through a final commit.
The proof assumes the projection, fixed jobs and routes describe the
intended execution. Checking a listed job's reachability cannot discover
an omitted job. A delayed layer models the relative order of future work.
It does not construct the runtime queue. The spawn model below handles
fresh identities and order for fixed creation blocks. Translating arbitrary
generated code into these models remains open.
In particular, this theorem does not establish compiler obligation O1.

### O1 for field conflicts

[FieldConflicts.lean](Cactus/FieldConflicts.lean) models the data edges for
one group of handlers with a common trigger. `decidePair` checks the fields in
both directions. Every write counts as a read for conflict detection. Matching
Accum writes and matching Join operators can share a field. A separate read of
the target makes its write General. A one-way conflict gives a writer-first
edge. A two-way conflict needs an explicit order in this model.

`Cactus.Schedule.Fields.checkedSchedules` proves that if `check` succeeds,
the supplied handler list is a legal order and every legal order gives the
same store. It assumes that the list names the whole group, the keys cover
the store, and each pass can be expressed as updates computed from its input
snapshot. `Pass.sound` requires the operands to depend only on declared reads.
Each Accum or Join operator must be associative and commutative.
[FieldExamples.lean](Cactus/FieldExamples.lean) proves the result for wrapping
`Int32` addition. It also shows why `x += v` needs an edge when another pass
sets `v` to zero and adds one to `x`.

### O1 for command conflicts

[Commands.lean](Cactus/Commands.lean) models the command table in
[Channel conflicts](../openspec/specs/handler-execution-graph/spec.md#requirement-channel-conflicts).
It compares ordinary traits by identity. Two marker adds, two removes and
two sets of disjoint fields commute. A valued add replaces the entire record.
A set needs a present trait. Stale targets ignore edits and destruction.

`Commands.checkedSchedules` uses the same [order check](Cactus/Order.lean)
as the field model. Given fixed blocks of commands, the complete list of
handlers and fields, and a passing check, the order is legal and all legal
orders give the same **flat world**. Each block keeps its internal order.
The model uses distinct, preassigned spawn identities that other unordered
blocks cannot target. It observes liveness, membership and values. It omits
creation ordinals, range guards, special state transitions, relation rows,
lifecycle delivery and recursive destruction.

### C2, fresh identities and spawn order

[Spawn.lean](Cactus/Spawn.lean) gives each creation a stable label, such as
an invocation, a local index and a child path. Two copies of the same
template must get distinct labels. A slot in the creation list represents
the new handle. The old handle space includes stale handles.

* `certify` checks the schedule and uniqueness of labels in the listed
  order, including jobs in delivery layers. `allocation` transfers uniqueness
  to every legal order.
* `checkedWorlds` constructs a bijection between any two legal orders. It
  fixes old handles, matches new handles by label and carries each row's
  references along with it. Data and references are fixed by label.
  `preservesOrdinals` shows that this matching preserves every creation
  position exactly when the two lists agree.
* Supply one predicate for each order-sensitive reader. `Same` requires
  the same labels up to permutation and the same ordered list for each
  predicate. `conflictIff` proves that two disjoint blocks conflict exactly
  when swapping them changes the first matching label for some listed
  reader on those blocks alone. A prior match can hide this difference.
* `narrow` proves that a conservative domain also protects every fixed
  subfilter of that domain. `commutingReader` covers a fold whose steps
  commute. Listing the universal predicate forces full order by `fullOrder`.

[Examples](Cactus/SpawnExamples.lean) cover a child pointing to its
renumbered parent, duplicate labels and a full activation. In `mixed`,
the event consumers in the score example also create a coin and a gem.
An order-sensitive reader selecting coins alone is safe. A reader
selecting both pickups introduces a conflict even though the spawns occur
downstream.

The model uses one fixed block per handler and assumes a complete set
of readers. It does not derive successful creations from range guards,
simulate the backend allocator, or track intervening destruction.
Successive plans need distinct labels across the whole activation.
The order of successful creations can differ from handle reservation
order in the runtime. Equivalence for the listed readers is weaker than
preserving every ordinal in §3.6.

### Spawn order observed by world queries

In [spawn_query.cactus](checks/spawn_query.cactus), both templates have
`KeepOnLoad` so scene cleanup does not already impose an order. Two
handlers spawn on load. One tick handler reads `query.first[Pickup]()`.
The other copies the kind of each item in `query.all[Pickup]()` into
the same field, keeping the last. Both handlers have no row bindings.
The [analyzer](../src/frontend/archetype_reachability.cpp) looks for
order observers in row domains. It misses these two query domains.

| Load order | First kind | Last kind |
|---|---|---|
| Coin then Gem | 1 | 2 |
| Gem then Coin | 2 | 1 |
| Gems after Coins, swap requested | 1 | 2 |

These are integer fields, so no change of entity names can equate the
two unordered results. World queries lie outside the reference fragment
in §1. To reproduce from `formal/` with the Windows build after `lake build`, run

```powershell
lake env lean --run checks/CheckSpawn.lean
lake env lean --run checks/CheckOrders.lean spawn_query
```

The [comparison](checks/CheckSpawn.lean) isolates six readers with three
order choices each. The two expected discrepancies are unordered
`query.first` and order-sensitive `query.all`. The other 16 decisions
agree, including `limit: 1` and `query.count`. The [headless probe](checks/spawn_query.cpp)
runs both queries together and checks both entity counts and results.
Update these expectations if the compiler starts rejecting or ordering
the pair.

### Counterexample to C2 with a hierarchy

The [scheduler](../src/frontend/execution_graph_scheduler.cpp) treats
`destroy` as commuting with every command. [R8](../spec/activation_semantics.md#66-commit-rounds)
deletes the descendants present when the command takes effect. In
[hierarchy.cactus](checks/hierarchy.cactus), C initially belongs to R.
Two handlers run on the same Sweep event. No edge orders them.

| First command | Second command | Is C alive after commit? |
|---|---|---|
| `remove Parent from C` | `destroy R` | Yes, C became a root. |
| `destroy R` | `remove Parent from C` | No, destruction already reached C. |

[Hierarchy.counterexample](Cactus/CommandExamples.lean) proves that the
table admits both orders and that they differ on child survival in this
two-entity model. This refutes the unrestricted C2 claim in §7.3. The
general theorem about swaps still holds. Its local premise fails here.
Different command targets alone cannot rule out this conflict.

To keep C alive in this example, put the following clause in `DeleteRoot`
before `on Sweep`. `Hierarchy.explicitOrderSavesChild` proves that this
leaves a legal order and that C survives every legal order.

```cactus
    after:
        Detach
```

Run the [reproduction](checks/CheckOrders.lean) from `formal/` on Windows
with Clang, the release compiler and the headless libraries from
`build-clang-o3-release`. It builds both versions under `.lake/`. The
[headless test](checks/hierarchy.cpp) uses the generated dispatcher's
linearization harness to try both orders, then requests the swap again
with the explicit edge. It expects the two different outcomes above and
a surviving child with the edge. A future compiler fix may reject the
unordered program, in which case this reproduction should be updated.

```powershell
lake env lean --run checks/CheckOrders.lean hierarchy
```

### Proposed C2 rule for hierarchies

[Hierarchy.lean](Cactus/Hierarchy.lean) gives a sufficient rule for a
commit. Treat a handler's issued commands as one ordered block. Compare
every command in one block with every command in the other. If any pair
requires an order, the handlers need a defined order and a matching
schedule edge. Reject the pair if its direction is unresolved. The
current C++ scheduler still uses the original table.

| Commands | May remain unordered in this model |
|---|---|
| Two `destroy` commands | Yes, even for nested subtrees. |
| Two `remove Parent` commands | Yes. |
| `destroy R` and `remove Parent from A` | Yes if A is provably R. A stronger analysis can also prove that A is never a strict descendant of R at the swap. |
| Any other pair among `destroy`, `remove Parent`, `add Parent` and `spawn` | Require an order conservatively. |
| An ordinary trait edit and a hierarchy command | Yes, except that an edit and a spawn must target distinct identities. |
| Two ordinary trait edits | Use the flat command table above. |

Use the canonical `std.core.Parent` identity. A compiler must cover all
possible targets and commands, including those from native handlers.
Unknown target relations give no exemption. Disjoint handler domains alone
cannot justify dropping a hierarchy conflict.

**Why the rule works.** `Below w r x` means x is r or has a path of live
parent links to r. A stale parent handle ends the path. Deleting r leaves
every surviving node's upward paths intact. Thus `destroyUnion` shows
that two deletes remove exactly the union of their original subtrees.

`detachDestroyIff` gives the exact test in the world immediately before
the swap. Detaching a strict descendant saves it from deletion. Detaching
any other node leaves the deletion set unchanged. If all we know is the
two identities, `detachDestroyAll` proves that equality is the only
unconditional exemption. For any distinct identities a two-node tree
with A directly under R witnesses the conflict. Earlier commands can
change the tree, so checking the initial world alone would be unsound.

`Hierarchy.commute` proves equality of the resulting worlds for every
pair the rule leaves unordered. `Hierarchy.checkedSchedules` lifts this
to fixed blocks and all legal orders of one complete group using
[the shared order check](Cactus/Order.lean). [Examples](Cactus/HierarchyExamples.lean)
reject the original missing edge, accept the explicit order, and show
why attaching or spawning a child can race with deleting its parent.

The checker is executable. The proof models reachability as a proposition.
The result covers liveness, stored parent handles and ordinary traits.
It assumes complete field lists, evaluated command arguments and reserved
spawn identities. A spawn models one node. Represent a template tree by
its nodes in preorder within one block. The cycle guard on `add Parent`
uses the current world. Creation ordinals, range checks, special state
transitions, relation rows, lifecycle delivery and effects need separate
proofs. This establishes a conditional rule for C2, leaving O1 open.

### C3 and event delivery

[Occurrences.lean](Cactus/Occurrences.lean) models the occurrence rule in
[Channel conflicts](../openspec/specs/handler-execution-graph/spec.md#requirement-channel-conflicts).
An event advances the generation. A lifecycle delivery starts generation
zero of the next commit round. Crossing a delayed edge places that run and
all later runs on the path into one shared delayed category. Two producers
conflict if they can reach conflicting runs at the same position, including
two occurrences of the same handler.

`exactClosure` proves that a search closed under all outgoing edges contains
exactly the runs reachable by nonempty paths. `detection` proves that a
completed search reports a conflict exactly when such paths witness one.
The search keeps separate positions for the same handler. If the expansion
budget runs out before closure, `detect` returns `none` and `decision` rejects
the pair. The budget limits this Lean checker only.

`Occurrences.checkedSchedules` proves order independence for a finite
sequence of positions with fixed blocks of jobs per producer. The blocks
may include repeated jobs and payloads. Every job must be covered by the
delivery graph at its position, and jobs classified as compatible must
commute on the observed state. The proof does not derive these blocks from
arbitrary program executions or establish the validity of run contracts.

### Counterexample to C3 with merged lifecycle notifications

In [occurrences.cactus](checks/occurrences.cactus), `Start` emits `Pulse`
then `Extra` to the same entity. On `Pulse`, `Loop` adds Mark and `Paint`
adds Blue. On `Extra`, `Other` also adds Mark. The entity starts with neither
marker. The commit produces one addition notification per marker.

The [scheduler](../src/frontend/execution_graph_scheduler.cpp) follows each
producer separately. `Loop → OnMark` is delayed because OnMark emits Pulse.
`Paint → OnBlue` is immediate. The two paths therefore miss each other.
But [R8](../spec/activation_semantics.md#66-commit-rounds) takes the first
touch for ordering and **all** causes for routing. The immediate edge from
Other brings OnMark into the same round as OnBlue. Both write `Log.last`.

| Commands on the same entity | Immediate notifications | Final `Log.last` |
|---|---|---|
| Mark, Blue, Mark | OnMark, OnBlue | 2 |
| Blue, Mark, Mark | OnBlue, OnMark | 1 |

[OccurrenceExamples.lean](Cactus/OccurrenceExamples.lean) proves that the
isolated search accepts the unordered pair and that the two observable
results differ. The example models the first commit and its writes.
The [headless reproduction](checks/occurrences.cpp) checks the result after
the full activation, including the feedback emission. It also checks that
both markers are present. An explicit `after:` clause in Paint naming Loop
forces the first order. From `formal/`, using the Windows build above, run

```powershell
lake env lean --run checks/CheckOrders.lean occurrences
```

**Proposed conservative check.** For a delayed lifecycle edge, also explore
the immediate route. Keep ordinary delayed event edges unchanged.
`mergedRoute` covers the route selected by any list of additional causes
when the first touch is itself a cause of the net change. `preservesRaces`
proves that every conflict in the isolated model remains a conflict.
The proposed check rejects the unordered example and accepts the explicit
order. It can overestimate conflicts or expand indefinitely through
lifecycle cycles, in which case the bounded checker refuses to certify
safety. Handling first touches that are not causes, deriving complete
contracts and proving full activation determinism remain open.

### C4 and host effects

[Effects.lean](Cactus/Effects.lean) models a terminating handler as a
function of host state. It returns new state and a list of calls per
domain. A record carries an action flag and an arbitrary payload for the
handler, operation, arguments and response. The model assumes fixed
identities and inputs. Handlers cannot inspect earlier trace records.

Two handlers conflict when they use the same domain and at least one
acts on it. `checkedSchedules` proves that every legal order of a checked
dispatch gives the same final host state and equivalent traces, assuming
each handler satisfies `Sound`. Within one domain, only adjacent observations
may swap. This keeps every response attached to its call and prevents
observations from moving across actions, as required by §3.6.

The proof needs three facts about each handler.

* Only domains declared as acted on can change.
* The updated values in those domains and the full trace depend only on
  the initial values of declared domains. An action can read its own domain.
* Every call uses a declared domain. Every action is covered by an action
  declaration.

Determinism given the whole host state in [§3.4](../spec/activation_semantics.md#34-effects)
alone does not imply the second fact. In [hiddenRead](Cactus/EffectExamples.lean),
one handler enables the editor. An observation labeled `input` silently
reads the editor bit. Both orders end with the editor enabled, but the
response differs. `missingDependency` proves this observer cannot satisfy
its contract. This is a mathematical example, independent of the runtime.

### C5 and contract coverage

[Contracts.lean](Cactus/Contracts.lean) models a terminating handler as a
tree of individual accesses. Each step sees one cell. Its old value can
determine the next operation. A native call must expose all its accesses
as steps too. `execute` returns the path taken, the final store and a trace
per resource. A contract covers a path when it permits every operation on
it. `Complete` requires this for every initial store.

* `checked` proves that `missing` returns an empty list exactly when the
  contract covers the supplied path. `permuted` permits reordering contract
  entries. Write kinds must match or the contract must say `General`.
* `combined` joins paths. `compose` lets a caller use a native summary if
  the caller covers the summary and the summary covers the native's accesses.
* `certified` checks all possible continuations when the list of cell values
  is exhaustive. This sufficient check can include unreachable branches.
* `sound` derives the three C4 properties from completeness. Two stores that
  agree on declared resources take the same steps and produce the same trace.
  A step cannot change an undeclared resource. `checkedSchedules` then
  proves order independence for a dispatch that passes the conflict check.

This check is conservative. Each field has one key across all entities.
Writes can also read that key. Events and commands share one ordered output
stream. The proof covers their issue, leaving delivery and commit to the
separate models. It assumes accurate operation labels and concrete field
names. It does not infer a write kind from arithmetic, expand wildcard fields,
or prove that the compiler translated a handler or native body faithfully.

### C5 and native writes to traits

In [effects.cactus](checks/effects.cactus), `Enter` calls
`editor.camera_enter(false)`. The [analyzer](../src/frontend/semantic_analyzer.cpp)
classifies it as an action on `editor`. The [generated callback](../src/backends/cpp-entt/cpp_entt_codegen.cpp)
also disables active viewports. `Sample` copies `Scene[vp.Viewport].active`
into `Scene[Log].was_active`. The generated graph leaves this pair unordered.

| Order on Inspect | Final active | Logged was_active |
|---|---|---|
| Enter then Sample | false | false |
| Sample then Enter | false | true |
| Sample declares `after: Enter`, swap requested | false | false |

The [headless probe](checks/effects.cpp) starts each run with an active
scene viewport. Run it from `formal/` with the Windows build described above.

```powershell
lake env lean --run checks/CheckOrders.lean effects
```

[ContractExamples.lean](Cactus/ContractExamples.lean) models the editor
action and two boolean fields. `violatesFrame` proves the current contract
allows too few writes. Adding only a read would pass for an inactive
viewport and miss the write for an active one (`readAloneInsufficient`).
Adding both accesses covers this model and exposes the conflict.
`Camera.ordered` verifies the explicit edge. Under the field policy,
the writer would automatically go first ([Viewport.withField](Cactus/EffectExamples.lean)).

Run both checks below from `formal/` after `lake build`.

```powershell
lake env lean --run checks/CheckContracts.lean
lake env lean --run checks/CheckOrders.lean effects-audit
```

The [first check](checks/CheckContracts.lean) reads literal audit tables
from C++ generated with `--contract-audit`. It compares 11 handlers against
selected operations from three fixtures. The two camera contracts must
match the Lean declarations up to permutation. The expected gaps are the
read and assignment of `std.camera.viewport.Viewport.active` in `Enter`.
The other ten cover the operations checked. This samples the compiler
and depends on the audit table format.

The [second check](checks/CheckOrders.lean) runs the audited C++ in all
three cases above. It expects the audit to fail and checks the exact set
of storage diagnostics. `Enter` accesses `std.camera.viewport.Viewport`,
`std.editor.EditorCamera2D` and `std.camera.flat.Camera` outside its
contract. The explicit edge fixes the observed order but leaves these
diagnostics unchanged. The storage audit identifies traits only. The
two-field model omits camera rig creation and other native accesses.
This editor call is outside the reference fragment in §1. Update these
reproductions when the compiler changes how it handles the pair.

### Compare field, command, occurrence and effect decisions with the scheduler

The optional [comparison](checks/CheckScheduler.lean) runs a [C++ probe](checks/scheduler.cpp)
against existing Clang release libraries. Run these commands in PowerShell
from `formal/` after `lake build`, with libraries built from the source revision
you want to test.

```powershell
clang++ -std=c++23 -O2 -DNDEBUG -D_DLL -D_MT -Xclang --dependent-lib=msvcrt `
  -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers `
  -I../src checks/scheduler.cpp ../build-clang-o3-release/cactus_frontend.lib `
  ../build-clang-o3-release/cactus_common.lib -o .lake/scheduler.exe
if ($LASTEXITCODE -ne 0) { throw 'Probe build failed' }
lake env lean --run checks/CheckScheduler.lean .lake/scheduler.exe
```

The probe calls `record_read`, `record_write` and `finalize_write_kinds` in the
[analyzer](../src/frontend/semantic_analyzer.cpp), then `compute_handler_schedule`
in the [scheduler](../src/frontend/execution_graph_scheduler.cpp). It combines
eight access patterns for an integer and seven for a boolean. Lean compares
all 56 × 56 field pairs, 16 × 16 command pairs, 16 × 16 delivery chain
pairs and 64 × 64 effect pairs with and without an explicit left-first
edge, including rejections. This gives 15,488 decisions. Each effect case
combines unused, observe, act or both for `input`, `editor` and `external`.
Chains use emitted events, marker additions and removals, and self-emission
cycles. Each ends in a write to the same field. This comparison uses the
isolated policy implemented by the scheduler. Command cases include empty
and mixed blocks, marker and valued traits, two target traits with the same
fields, named patches and all-field patches. For accepted cases Lean checks
the edges and topological order. These comparisons use synthetic contracts.
Agreement with the table alone cannot establish semantic correctness, as
the hierarchy and lifecycle examples show. Contract inference, domain exclusions, projection
and group rules, float accumulation and downstream effects remain outside
this comparison.

## Activation termination

[Activation.lean](Cactus/Activation.lean) checks the control-flow argument in
[§7.2](../spec/activation_semantics.md#72-activation-termination). The main theorem
`Cactus.Activation.eventuallyFinished` says that on a finite delivery graph
every execution that takes a step while work remains reaches an empty queue,
empty command buffer and zero remaining keep depths.

One step processes a whole generation or commits a round. A generation can
produce any finite number of immediate consumers and commands. Previously
delayed consumers join once, ahead of new emissions. New delays belong to a
later activation. A commit can also spend one keep depth and issue commands
even if its input buffer was empty. Finite passes, command application and
flushes are assumptions. A flush belongs to its enclosing step.

| Claim | Checked declarations | Argument |
|---|---|---|
| Immediate edges form a DAG | `Delivery.finiteRanking`, `Ranking.acyclic` | On an edge with no return path, the consumer reaches strictly fewer handlers than the producer. Each handler reaches itself. |
| Merged lifecycle delivery | `Delivery.orderIndependent`, `Activation.fromCauses` | Each immediate consumer has at least one immediate producer among the committed commands. |
| Termination | `Activation.decreases`, `finiteGraphTermination`, `terminal` | Each step lowers the pair of remaining round and generation bounds in lexicographic order. Only the finished state has no successor. |
| Depth bounds | `Activation.traceBounds` | With positive ranks bounded by H and D remaining keep depths, any trace contains at most H + D commits. A segment with no commit contains at most H + 1 generations. |

**Correction to the argument in §7.2, step 4.** The first command touching a
trait orders the notification. [R8](../spec/activation_semantics.md#66-commit-rounds)
uses all causes in the direction of the net change to route it. In the
[Loop and Other fixture](../tests/fixtures/lifecycle_route/ping_first/lifecycle_route.cactus),
Loop can issue its command first and have a delayed edge to React. Other
supplies the immediate edge. The proof uses that witness and compares the
maximum ranks of whole generations. It never needs a decrease from Loop.

[Examples](Cactus/ActivationExamples.lean) check both producer orders, arbitrary
finite fan-out, a generation with old delays and a keep that refills an empty
buffer. These are traces of the abstract model. It drops payloads, world state
and intra-generation ordering. It admits extra traces, including arbitrary
finite initial work and discarded deliveries.

The compiler must still report all possible event and lifecycle edges, classify
cycles correctly, and supply a finite keep schedule. The generic ranking counts
reachable handlers. The bounds also apply to a tighter height function once
its positivity, upper bound and strict decrease have been established. This
does not verify the C++ height calculation or bound frame time.

## State commands

[State.lean](Cactus/State.lean) models one surviving entity. A present slot holds
a variant and a payload of that variant's type. All commands have passed their
checks. The source claims are [§7.8 of the activation model](../spec/activation_semantics.md#78-states-ranged-values-and-match).

| Claim | Theorems in `Cactus.State` | Observation |
|---|---|---|
| T1 | `identity`, `idempotent`, `associative`, `closure` | Two ordered actions compose to one. Removing a state differs from doing nothing. |
| T1, finite lists | `normalForm` | A left fold agrees with searching for the first final variant, falling back to the last command. An initially final slot or an empty list leaves the input intact. |
| T2 | `uniqueVariant` | A present slot has exactly one tag. |

[State examples](Cactus/StateExamples.lean) include the Orc in §8.14. Entering
`Dying` preserves elapsed time 5 and cause 9 through a later `Attacking` command.
The proof compares the final slot only. It excludes lifecycle delivery, field
patches, destruction and the compiler's checks on permitted transitions.

## Guarded trait writes

[Keep.lean](Cactus/Keep.lean) models the range check of a keep run, T7 of
[§7.8](../spec/activation_semantics.md#78-states-ranged-values-and-match). It resolved
[finding F13](../spec/activation_semantics.md#f13-a-kept-value-with-a-range-is-not-checked)
and [finding F14](../spec/activation_semantics.md#f14-a-kept-value-of-a-clamped-field-is-not-clamped).
The model observes the slots of surviving entities. K1 to K5 take one slot, and K6 takes
one slot for each entity. These are proofs about a model. They do not establish that the
C++ code follows it, that a backend finds every recipient whose action changed, or
anything about diagnostic counts and lifecycle delivery order. Tests and the comparison
with the reference interpreter cover the first two.

Each checked field selects a key and an integer from the candidate. Its key
looks up bounds in the world at commit. A constant range uses a key that always
returns the same bounds. The model takes evaluated values and bounds as inputs.
It assumes a stable identity for each key throughout the run.

| Design claim | Theorems in `Cactus.Keep` | Assumptions and result |
|---|---|---|
| K1 | `validStep`, `validRun`, `failed` | From a consistent history, each present value passed its checks when written. Failure preserves the old slot. The history is a proof witness only. |
| K2 | `Ref.stable`, `laterSuccess` | After settlement each reference can stay unchanged or lose its bounds. For a fixed candidate, later success implies earlier success for every checked field. |
| K3 | `Ref.settledAtKeep` | Given spawn issue < publication ≤ read ≤ keep issue, a commit that preserves issue order settles the spawn before the keep. Real command ordering remains a backend obligation. |
| K4 | `skipIff`, `skipSettled` | For the same candidate with no intervening slot change, skipping preserves **every** starting slot exactly when later success implies earlier success. K2 supplies this condition for settled references. |
| K5 | `accepted`, `unrestricted` | A passing candidate replaces the value. With no checked fields every candidate passes. |
| K6 | `Repeats`, `repeated`, `narrowedRun` | If every entity outside the evaluated set repeats its last action (the same candidate with settled references, a removal, or none), the narrowed run and the full run give the same slots. |
| Keeps that name no field | `defaultsKept` | When every write is the default value, a present trait already holds it, so the check matters only for a new carrier. |
| Check mode | `quietCheck` | A candidate that passes now is the value its last run stored. So a missing or different value is an error only when the candidate passes. |
| Clamped values | `projectBounds`, `projectInside`, `projectTwice` | When the bounds do not cross, a projected value is inside them, and projecting again changes nothing. |
| Clamped keeps | `crossingChecks`, `keptInside` | Crossed bounds are a failed check whose key is the value's own upper bound. A passing keep stores a value inside its bounds. |

[Keep examples](Cactus/KeepExamples.lean) use the half-open range [0, 4).
If a container appears between checks, a candidate of 2 can fail first and
pass later. Starting empty, skipping leaves the slot empty while a full run
stores 2. Changing the candidate or removing the trait between writes can
also make a skip observable. With two recipients, `narrowedAgrees` skips one
whose board is gone, and `skippedChangeDiffers` skips one whose candidate changed.
`rawEscapes` stores 7 under the bounds 0 and 4 when the keep does not project.

The clamped model has one integer field. It does not cover floats, NaN (which goes to a
bound) or a value with several clamped fields; the tests do.

### Ranged keeps after renaming new entities

[SpawnKeep.lean](Cactus/SpawnKeep.lean) applies the handle matching of
[C2 in §7.3](../spec/activation_semantics.md#73-schedule-independence) to
[ranged keeps in §7.8](../spec/activation_semantics.md#78-states-ranged-values-and-match).
The two creation lists must contain the same distinct labels.
[`Spawn.rename`](Cactus/Spawn.lean) matches fresh handles by label and
fixes old handles. Each container keeps its availability and bounds.
`Preserves` requires each checked integer to stay the same and each
checked reference to follow its container.

| Law in `Cactus.Schedule.Spawn.Ranged` | What the proof establishes |
|---|---|
| `sameCheck` | Each lookup reaches the same bounds, so the guard gives the same answer. |
| `sameStep` | Renaming a slot before a translated write, removal or skip gives the same result as renaming it afterwards. |
| `sameRun` | The step law holds for the whole table when the slots and commands follow their recipients. |

`sameNarrowed` applies K6 to two consecutive runs. The first run is full.
For the second, the evaluation mask follows each recipient to its new
handle. Only omitted recipients need `Repeats`. Each repeats a removal,
a skip or a write of the same candidate with settled references whose
bounds can stay fixed or disappear. With no intervening slot change,
the final slots equal the renamed result of two full runs.

The [examples](Cactus/SpawnKeepExamples.lean) swap two containers.
In `boardMoves`, 3 passes for [0, 4). Keeping the old handle would check
3 against [0, 2) and fail. In `upperBound`, 4 still fails for [0, 4).
In `slotsAfterLoss`, the removal empties slot 0 and slot 1 keeps 3 with
a reference to container 1. `skipAfterLoss` checks the whole table for
every starting state.

The proofs compare stored slots only. They assume the same settlement
and loss history up to renaming. They leave diagnostic counts, delivery
order and backend conformance outside the model.
