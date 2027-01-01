# Cactus semantic proofs

From the repository root, with Elan and Lean 4.37.1 installed, run

```sh
cd formal
lake build
```

The [toolchain pin](lean-toolchain) applies here. This package uses Lean's bundled
libraries. The C++ build and games run independently. If CMake finds `lake`,
`ctest -L formal` runs this build too.

[The build target](Cactus.lean) imports the proof modules and their examples.
Warnings fail the build. The target checks the transitive axiom dependencies
of every declaration in those modules. It allows only `propext`, `Quot.sound`
and `Classical.choice`. Put new laws and named examples under `Cactus/` and
import them from the target so the same check covers them.

## Semantic core for one pass

[§11](../spec/activation_semantics.md#11-one-rule-from-source-to-execution) follows one
unary rule from source to generated code. The table maps its argument to Lean. The names
are in `Cactus.Schedule`.

| Step in §11 | Declaration | Hypotheses the caller supplies |
|---|---|---|
| A row update changes only its own cells and reads only declared ones. | [`Respects`](Cactus/Access.lean) (`unchanged`, `depends`). [`Footprint.Change.sound`](Cactus/Footprint.lean) proves it for an update given by input and output lists. | The lists describe the real body. A refused `where:` keeps the old value, so the output is also an input. |
| Two distinct rows commute. | [`Footprint.ownRows`](Cactus/Footprint.lean), from [`separateCommute`](Cactus/Access.lean) | Each cell has one owner. Writes stay with the owner, the owners differ, and neither row reads a cell the other writes. |
| Neighbor swaps connect all traversals. | [`connected`, `swapLegal`, `localToGlobal`](Cactus/Schedule.lean) | `Legal`: the list is a permutation of the members and holds no member twice. |
| Every traversal gives the same world. | [`separateSchedules`](Cactus/Access.lean), or [`commutingFold`](Cactus/Schedule.lean) for a swap law proved another way | `Respects` for each member, `Separate` for each unordered pair. |
| A supplied handler order respects its edges and leaves only free pairs unordered. | [`checkOrder`, `checkedOrder`](Cactus/Order.lean) | The complete member list and correct pair decisions. |
| The plan of one linked program runs the handlers its source requires, in the required order. | [`Plans.accept`](Cactus/Plans.lean) with `coverage`, `sourceOrder`, `oneResult` and `direction`. [CheckPlans](checks/CheckPlans.lean) evaluates [`Program.accept`](Cactus/PlanCommands.lean), which adds commands and events, on exported facts. | The [assumptions of the plan check](#check-the-plan-of-a-linked-program). |
| A modeled plan with downstream work has one result. | [`Determinism.Plan.verified`](Cactus/Determinism.lean) | Complete members, graph, layers and accesses. |
| A contract covers each access of a modeled body. | [`Contracts.certified`, `Contracts.sound`](Cactus/Contracts.lean) | A `Program` that describes the real body, natives included, and an exhaustive list of values. |
| A contract covers each access of a real body in a small fragment. | [`Bodies.covers`](Cactus/Bodies.lean) with `footprint`, `coverage` and `reduction`. [CheckFootprints](checks/CheckFootprints.lean) evaluates `covers` on exported bodies. | The [assumptions of the contract check](#check-contracts-against-handler-bodies). |
| A contract names each command and event that a real body issues, and what they act on. | [`Bodies.declares`](Cactus/Issues.lean) with `issuesDepend`, `declared`, `promised` and `sureEnd`. [CheckFootprints](checks/CheckFootprints.lean) evaluates `declares` on exported bodies. | A covered contract and the [assumptions about commands](#commands-and-events). |
| A real pass in the same fragment gives one world for every order of its rows. | [`Bodies.anyOrder`](Cactus/Rows.lean) with `rowsCommute` and `acceptedVisit`. [CheckFootprints](checks/CheckFootprints.lean) decides `Contract.free`. | A covered contract and the [assumptions of the row order check](#check-the-order-of-rows). |
| A run over the changed rows gives the world of a full run. | [`Bodies.everyRun`](Cactus/Incremental.lean) with `settled` and `narrowedPass`. [CheckFootprints](checks/CheckFootprints.lean) decides `settles`. | A complete record of changes and the [assumptions of the skipped row check](#check-skipped-rows). |
| A pass over pairs may be skipped if nothing that it reads, writes or selects changed. | [`Bodies.allOrNothing`](Cactus/Passes.lean) with `samePasses`, `passTwice` and `quietPass`. [CheckFootprints](checks/CheckFootprints.lean) decides `quiet`. | A complete record of changes and the [assumptions of the skipped pass check](#skipped-passes-over-pairs). |
| A group of rules that write one field may run only for the entities that a change concerns. | [`Bodies.changedEqualsAll`](Cactus/Folds.lean) with `rowSees`, `wholeSees` and `clearCalm`. [CheckFootprints](checks/CheckFootprints.lean) decides `layered` and `clear`. | A complete record of changes and the [assumptions of the group check](#groups-of-rules-that-write-one-field). |

For the rows of a supported rule, use `anyOrder`. For another update, use `separateSchedules`
with the entities of the pass as members, `before` always false, and cells keyed by entity and
field. Its conclusion is then the claim of §11.4.

The three failures in §11.4 break these hypotheses.

* The read of A's velocity breaks `Separate`: A writes a cell that B reads.
* The list A, A, B is not `Legal`.
* `checkOrder` accepts a list that omits a handler, because it knows only the members it
  receives. The same holds for `Plan.verified`. `Plans.accept` also takes the required
  handlers and rejects the list.

**Missing work.** The plan check takes the member list from the merged AST, but only for the
field model. The contract and row order checks cover one pass in a small fragment. No theorem
joins the handlers of a plan into one result that starts from the bodies. The visits of four
generated passes are checked in one world. No declaration covers lowering, EnTT views in
general, the change feed of an incremental run, or the generated C++. The camera call in
[C5 and native writes to traits](#c5-and-native-writes-to-traits) shows a native write that
a contract omits. A result for such a contract does not apply to the real handlers.

**What a free order means.** These laws permit any sequential order. They do not prove
freedom from data races: `sharedJoin` lets two updates of one cell swap, and running them at
the same moment would still race. They say nothing about speed. The cost of row order is
[measured](#cost-of-row-order).

### Stages

Stage 1 is done, and it is documentation. Stage 2 is done for fields, commands and events, see
[the plan check](#check-the-plan-of-a-linked-program). Stage 3 is done for a small fragment, see
[the contract check](#check-contracts-against-handler-bodies), and stage 4 for the same fragment,
see [the row order check](#check-the-order-of-rows). In stage 5, runs that skip unchanged rows
are done for simple rules, see [the skipped row check](#check-skipped-rows). None of them needs CIR: a private export of
the resolved body was enough. The other stages are proposed. The names are possible OpenSpec changes, and each needs its own proposal.

| Stage | Scope | Acceptance example |
|---|---|---|
| 1. `define-verified-semantic-core` | The model, the trust boundary, the comparison of two forms and the worked cases in §11. | A reader can say which premise fails in each case of §11.4. |
| 2. `verify-linked-execution-plans` | Check one real linked schedule against independently listed work and required order. Supplied contracts stay explicit assumptions. A test adapter exports the linked data, and its format is private. | For `ApplyRequest` before `Integrate`, accept the linked order. Reject the plan without `Integrate` and the plan with the edge reversed. |
| 3. `verify-handler-footprints` | Derive coverage from the resolved body. The first change left out pairs, commands and events, and later ones added them. | Accept `CopyFromA` with its read of `A[Motion].velocity`. Reject the same contract without that read. Report a call to an unknown native as unsupported. |
| 4. `verify-free-row-iteration` | Connect a real rule to a checked freedom to omit sorting. Measure the cost. Parallel rows need separate evidence. | Accept `ApplyRequest` in storage order and compare it with creation order. Refuse that freedom to `CopyFromA`. Reject a traversal changed to repeat or drop a row. |
| 5. One transformation at a time | Keep, fusion, index completeness, storage representation. Reuse existing laws and state each new obligation. | Fusion: when the source of a fused projection changes, its reader runs again. Reject a plan whose reader does not follow the source ([F11](../spec/activation_semantics.md#f11-an-incremental-reader-of-a-fused-projection-missed-changes-of-its-source)). Keep: reject a run that skips a recipient whose input changed. Skipped rows (`verify-incremental-rows`, done for simple rules): reject a rule that does not follow a field it reads. Index: reject an index that misses a matching row. Storage: reject a layout that loses a field value when a row moves. |

If a check does not support an optimization, the compiler may keep a reference traversal
that is already justified. The source must be free of unordered conflicts on its own: a plan
that picks an order does not resolve one.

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
handlers spawn on load. One tick handler reads the first item of
`query.hierarchy_preorder[Pickup]()`. The other copies the kind of each item
into its own field, keeping the last. Both handlers have no row bindings.
The [analyzer](../src/frontend/archetype_reachability.cpp) looked for
order observers in row domains only and missed these two queries (F18). It now
also checks the filter of each query that sees creation order, and rejects the pair.

| Load order | First kind | Last kind |
|---|---|---|
| Coin then Gem | 1 | 2 |
| Gem then Coin | 2 | 1 |
| Gems after Coins, declared | 1 | 2 |
| Coins after Gems, declared | 2 | 1 |

These are integer fields, so no change of entity names can equate the
two unordered results. World queries lie outside the reference fragment
in §1. To reproduce from `formal/` with the Windows build after `lake build`, run

```powershell
lake env lean --run checks/CheckSpawn.lean
lake env lean --run checks/CheckOrders.lean spawn_query
```

The [comparison](checks/CheckSpawn.lean) isolates 20 readers with three
order choices each. All 60 decisions agree. The [headless probe](checks/spawn_query.cpp)
runs both queries together and checks both entity counts and results.

Twelve of the readers are pairs, global counts and kept rows (F25). `pairs` lists the
rows of a pass over two bindings, left binding first.

| Declaration | Statement |
|---|---|
| `limitLeft`, `limitRight` | `limit: n per a` chooses the same rows for every order of `a`. |
| `fixedRight` | If the left binding fixes the right one, the whole row list does not depend on the order of the right one. |
| `fixedLeft` | If the right binding fixes the left one, the choice per right row does not depend on the order of the left one. |
| `Examples.Partners.leftUnits` | Two units with one bar each. Units on the left give two different row lists, so `fixedLeft` does not extend to the whole pass. |

Three of the readers call `older(a, b)` (F26). `crosses p q X Y` says that one binding
meets block `X` and the other block `Y`.

| Declaration in [SpawnOlder.lean](Cactus/SpawnOlder.lean) | Statement |
|---|---|
| `olderStays` | If no pair of bindings crosses two adjacent blocks, swapping the blocks keeps every result of `older`. |
| `olderIff` | The bindings cross the blocks exactly when some pair of entities gets a different answer after the swap. |
| `Examples.olderTwoTraits` | The bindings need different traits, so neither of them meets both blocks, yet the answer changes. |
| `Examples.olderOneSpawner` | Both bindings meet only one block, so the order stays hidden. |

`Spawn.Examples.Repeated` covers one spawning handler that two senders reach (F22).
`counterexample` gives a different oldest coin in each order, and `orderedSenders`
shows that an order of the senders fixes it.

### Counterexample to C2 with a hierarchy

The original [scheduler](../src/frontend/execution_graph_scheduler.cpp) treated
`destroy` as commuting with every command. [R8](../spec/activation_semantics.md#66-commit-rounds)
deletes the descendants present when the command takes effect. In
[hierarchy.cactus](checks/hierarchy.cactus), C initially belongs to R.
Two handlers run on the same Sweep event. The original compiler accepted both orders.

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
`build-clang-o3-release`. It now checks that the compiler rejects the
unordered program for this conflict, then builds each explicitly ordered
version under `.lake/`.
The [headless test](checks/hierarchy.cpp) checks the two outcomes above
and verifies that the generated dispatcher offers no swap.

```powershell
lake env lean --run checks/CheckOrders.lean hierarchy
```

### C2 rule for hierarchies

[Hierarchy.lean](Cactus/Hierarchy.lean) gives a sufficient rule for a
commit. Treat a handler's issued commands as one ordered block. Compare
every command in one block with every command in the other. If any pair
requires an order, the handlers need a defined order and a matching
schedule edge. Reject the pair if its direction is unresolved. The
frontend implements every row below. For `destroy` against a link command
it requires a single common named recipient on both sides, as justified by
`Hierarchy.namedCommute`.

| Commands | May remain unordered in this model |
|---|---|
| Two `destroy` commands | Yes, even for nested subtrees. |
| Two `remove Parent` commands | Yes. |
| `destroy R` and `remove Parent from A` | Yes if A is provably R. A stronger analysis can also prove that A is never a strict descendant of R at the swap. |
| `destroy R` and `add Parent to A` | Yes if A is provably R. |
| `add Parent` and `add Parent` or `remove Parent` | No, even for different targets. The cycle check reads the links. |
| `spawn` without a parent and any other command | Yes. |
| `spawn` attached to an existing entity and `destroy` | No. |
| `spawn` attached to an existing entity and `add Parent`, `remove Parent` or another `spawn` | Yes. |
| An ordinary trait edit and a hierarchy command | Yes. |
| Two ordinary trait edits | Use the flat command table above. |

Use the resolved hierarchy trait (`std.core.Parent` or the local fallback). A compiler must cover all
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

`attachDestroy` extends the same exemption to `add Parent`: paths into a
root never use the root's own link. `spawnDestroy`, `spawnAttach` and
`spawnDetach` free the spawn rows. They need `Fresh w x`: no live entity is
x or stores it. `Hierarchy.Examples.staleSpawnRace` shows a race without it.
The rows for `spawn` also assume that the other handler does not name the new
entity, so `Hierarchy.conflict` still orders a pair that shares its identity.
`State` keeps every identity that a command created or stored, and all others
stay fresh. The compiler reserves a new identity for each spawn, so the
model's guard against spawning a known one never applies to it.

`Hierarchy.commute` proves equality of the resulting worlds for every
pair the rule leaves unordered. `Hierarchy.checkedSchedules` lifts this
to fixed blocks and all legal orders of one complete group using
[the shared order check](Cactus/Order.lean). [Examples](Cactus/HierarchyExamples.lean)
reject the original missing edge, accept the explicit order, and show
why attaching or spawning a child can race with deleting its parent. They
also show that two opposite attachments race (`attachmentsRace`).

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

The original [scheduler](../src/frontend/execution_graph_scheduler.cpp) followed each
producer separately. `Loop → OnMark` is delayed because OnMark emits Pulse.
`Paint → OnBlue` is immediate. The two paths therefore missed each other.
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

**The check now in the compiler.** For a delayed lifecycle edge, also explore
the immediate route when another handler has an immediate edge to the same consumer. Keep ordinary delayed event edges unchanged.
`mergedRoute` covers the route selected by any list of additional causes
when the first touch is itself a cause of the net change. `preservesRaces`
proves that every conflict in the isolated model remains a conflict.
The check rejects the unordered example and accepts the explicit
order. It can overestimate conflicts. A merged edge can lie on a cycle, so the search
needs a bound. [MergedRoutes](Cactus/MergedRoutes.lean) proves that an immediate run ends a
chain of immediate edges (`immediateChain`), so its position is at most its handler's
rank (`bounded`), and that a search with this bound finds every run (`missesNothing`).
`caughtBounded` applies it to the example with its cycle. Handling first touches that are not
causes, deriving complete contracts and proving full activation determinism remain open.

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

F17 was a native editor call, `camera_enter`, that declared an action on
`editor` and also disabled active viewports. No contract named that write, so
a reader of the viewport stayed unordered. The editor is now written in Cactus and
the native call is gone. In [effects.cactus](checks/effects.cactus), `Enter`
writes `Scene[vp.Viewport].active` and `Sample` copies it into
`Scene[Log].was_active`. The contract names both accesses, so the compiler puts
the writer first.

| Order on Inspect | Final active | Logged was_active |
|---|---|---|
| No `after:`, swap requested | false | false |
| Sample declares `after: Enter`, swap requested | false | false |
| Enter declares `after: Sample`, swap requested | false | true |

The [headless probe](checks/effects.cpp) starts each run with an active
scene viewport. Run it from `formal/` with the Windows build described above.

```powershell
lake env lean --run checks/CheckOrders.lean effects
```

[ContractExamples.lean](Cactus/ContractExamples.lean) models the removed editor
action and two boolean fields. `violatesFrame` proves that its contract
allowed too few writes. Adding only a read would pass for an inactive
viewport and miss the write for an active one (`readAloneInsufficient`).
Adding both accesses covers this model and exposes the conflict.
`Camera.ordered` verifies the explicit edge. Under the field policy,
the writer goes first ([Viewport.withField](Cactus/EffectExamples.lean)).
`directComplete`, `directMustOrder` and `directOrdered` show the same for the
plain write of the new fixture.

Run both checks below from `formal/` after `lake build`.

```powershell
lake env lean --run checks/CheckContracts.lean
lake env lean --run checks/CheckOrders.lean effects-audit
```

The [first check](checks/CheckContracts.lean) reads literal audit tables
from C++ generated with `--contract-audit`. It compares 11 handlers against
selected operations from three fixtures. The two viewport contracts must
match the Lean declarations up to permutation. No handler may have a gap.
This samples the compiler
and depends on the audit table format.

The [second check](checks/CheckOrders.lean) runs the audited C++ in all
three cases above and expects no storage diagnostic. The storage audit
identifies traits only.

### Compare conflict decisions with the scheduler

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
edge, including rejections. It also checks 3 × 3 own-row pairs, 4 × 4
projection pairs and 11 × 11 row-command pairs in both modes. A further
31 × 31 pairs compare destroy, attach, detach and spawn summaries in both
modes, including mixed, missing and unknown targets, disjoint selections, and
free, attached and unknown templates. This gives 17,702 decisions. Each effect case
combines unused, observe, act or both for `input`, `editor` and `external`.
Chains use emitted events, marker additions and removals, and self-emission
cycles. Each ends in a write to the same field. No chain has a second cause, so
merged routes do not occur here. Command cases include empty
and mixed blocks, marker and valued traits, two target traits with the same
fields, named patches and all-field patches. For accepted cases Lean checks
the edges and topological order. These comparisons use synthetic contracts.
The new suites cover unary exclusion and a nonlocal access, named targets
with two projection fields, and row commands against changes of an end trait and of a
range container, with sure and unsure ends. The comparison reports F19 and F20
separately and checks that both now need an order. Any unexpected difference fails the check. Contract inference,
general reachability, group rules, float accumulation and downstream effects
remain outside this comparison.

### Check the plan of a linked program

[CheckPlans](checks/CheckPlans.lean) decides whether the linked order of a real program
agrees with its source. A [C++ probe](checks/plan.cpp) links the program and prints facts.
Lean makes the decision.

If CMake finds `lake`, `ctest` runs it on the fixtures and on `cactus-dungeon` after `lake build`.
Build `cactus_tests` first, then select these tests with `ctest -L formal`. Without Lean they
are not registered, and Cactus builds as before. To run the check by hand, use these commands
in PowerShell from `formal/` after `lake build`, with libraries built from the source revision
you want to test.

```powershell
clang++ -std=c++23 -O2 -DNDEBUG -D_DLL -D_MT -Xclang --dependent-lib=msvcrt `
  -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers `
  -I../src checks/plan.cpp ../build-clang-o3-release/cactus_frontend.lib `
  ../build-clang-o3-release/cactus_common.lib -o .lake/plan.exe
if ($LASTEXITCODE -ne 0) { throw 'Probe build failed' }
lake env lean --run checks/CheckPlans.lean .lake/plan.exe
```

To check another program, add its path and module directories to the last command. It
prints a verdict for each group and fails if one is rejected.

A group is all handlers with one trigger. The required handlers and the rule-level `after:`
and `before:` orderings come from the merged AST, never from the plan or the linked handler
list. The direction of each conflict comes from the contracts and those orderings. The names
below are in `Cactus.Schedule.Plans`.

| Declaration | What it proves for an accepted plan |
|---|---|
| `coverage` | The order holds each required handler once and respects the edges. |
| `sourceOrder` | Every legal order keeps each source ordering, even between handlers that share no data. |
| `oneResult` | All legal orders of the required handlers give the same modeled store. |
| `direction` | If the source and contracts put `a` before `b`, the plan has that edge. |

For [plan.cactus](checks/plan.cactus) the check accepts the linked order. It then damages
copies of the plan and rejects each one: a missing, repeated or unknown handler, a reversed
list, a list reversed together with its edge, a lost conflict edge and a lost `after:` or
`before:`. [PlanExamples](Cactus/PlanExamples.lean) proves the same kinds of damage for a
model with three handlers.
`conflictCheckIsNotEnough` shows that `Fields.check` alone misses the lost handler and the
lost `after:`.

#### Commands and started handlers

Two handlers without an order must not conflict in their fields, their commands or the events
that the runtime itself consumes. The same must hold for all handlers that they start, directly
or through others. One handler that both sides start counts as a pair with itself.

| Two entries of the contracts | Need an order |
|---|---|
| `destroy`, and a change of `Parent` or a `spawn` with a parent from outside the template | unless both list only one and the same named entity; with a `spawn`, always |
| two changes of one trait | unless both remove it, both add it and it has no fields, or both use `set` on different fields |
| two attachments, or an attachment and a detachment | always |
| two `spawn` | not decided |
| a relation row, an `in range` value or a `single` trait, and any other command | not decided |
| any other two | never |

A handler starts the handlers of each event that it emits, of `on added T` if it adds `T` or
spawns a template with `T`, and of `on removed T` if it removes `T`. Lean finds them from the
contracts and triggers. The probe does not export the delivery edges of the compiler, so a lost
edge cannot hide a conflict. The direction of an order comes from the source or from a one-way
conflict of fields. A conflict without a direction rejects the plan.

The names below are in `Cactus.Schedule.Plans`, in [PlanCommands](Cactus/PlanCommands.lean).

| Declaration | What it proves |
|---|---|
| `entriesEnough` | If two entries need no order, all commands that they allow commute. |
| `jobsCommute` | Two handlers without a conflict commute, although the data of a command may depend on fields. |
| `startsAll` | The list of started handlers holds every handler that a chain of deliveries reaches. |
| `oneState` | All legal orders of an accepted plan give the same fields, entities, traits, values and parents, also after each later stage of started work. |
| `onlyFields` | Without commands and events the decision is that of `accept` for fields. |

[PlanCommandExamples](Cactus/PlanCommandExamples.lean) shows different results for the refused
orders. [plan_commands.cactus](checks/plan_commands.cactus) holds linked cases of the table. The
check damages its accepted plans, and also removes orderings from the source and adds a command
or an event to a contract.

On 2026-12-31 the 349 linked programs of `examples/` and `tests/fixtures/` had 522 groups of two
or more handlers. The check accepts 150 and rejects none. Before commands and events it accepted
54. In the other 372 groups it names a part from the list below.

**Assumptions.** An accepted plan is conditional on

* the parser, name resolution and resolved rule ids;
* contracts that cover the real handler bodies, which [the next check](#check-contracts-against-handler-bodies) decides for some handlers ([F17](../spec/activation_semantics.md#f17-a-native-camera-action-also-writes-viewport-state) was a counterexample);
* the exported facts, which the check compares with the source only for `plan.cactus`;
* associative and commutative reductions;
* the exported traits of each template, and the list of events that the runtime consumes;
* new entities that no other handler of the same stage can name.

The claim leaves out the order of new entities, entities in the `children:` of a template,
relation rows, range checks and `single` traits. An unordered pair may have one of them on one side only, next to no
command on the other.

It says nothing about the generated C++ or the order of rows inside a handler. A handler that
the backend skips during emission stays invisible here.

**Unsupported groups.** The check names the reason and does not count the group as accepted.
It still rejects a missing, repeated or unknown handler there. The reasons are

* effects, projections, native spawns or an unknown template;
* storage writes, relation access, a keep rule, a drawing rule or an external handler;
* a rule group, `after:` or `before:` on a group, or an `after:` inside a handler;
* a conflict without an order between handlers whose domains the compiler proved disjoint, because the model
  has one key per field for all entities ([plan_domains.cactus](checks/plan_domains.cactus));
* two `+=` without an order to one `float`, `vec2`, `vec3` or clamped field. The runtime defers these sums and
  the model has no pending sum ([plan_sums.cactus](checks/plan_sums.cactus));
* for two handlers without an order: two that both create entities, a relation row, an `in range`
  value or a `single` trait next to commands, and started handlers that conflict or have one of
  the parts above.

Started handlers may be reported although they never run at the same stage, because the check
ignores stages.

### Check contracts against handler bodies

[CheckFootprints](checks/CheckFootprints.lean) decides whether the contract of a handler names
every access of its body. A [C++ probe](checks/footprint.cpp) copies the resolved body as a tree
of reads, writes, local values, conditions and operations. Lean finds the accesses in the tree
and compares them with the contract. The probe does not read the marks that contract inference
leaves in the program, such as `field_read`: a read that inference misses has no mark either.

`ctest -L formal` runs it on [footprint.cactus](checks/footprint.cactus) and `cactus-dungeon`,
under the same conditions as the plan check. To run it by hand, use these commands in
PowerShell from `formal/` after `lake build`.

```powershell
cmake --build ../build-clang-o3-release --target footprint_probe
if ($LASTEXITCODE -ne 0) { throw 'Probe build failed' }
lake env lean --run checks/CheckFootprints.lean ../build-clang-o3-release/tests/footprint_probe.exe
```

To check another program, add its path and module directories to the last command. It prints a
verdict for each handler and fails if a contract misses an access.

An access is a field of the handler's own row or a field of a named entity. The two are
different: `CopyFromA` writes its own `Motion.velocity`, so the field alone would hide the loss
of its read of A. The names below are in `Cactus.Schedule.Bodies`. The first three are theorems.

| Declaration | What it says |
|---|---|
| `footprint` | A body changes only the places it writes in the tree, and the values depend only on the places in the tree. This holds for any meaning of the operations. |
| `coverage` | The same bounds hold for the places that a covering contract allows. |
| `reduction` | If the contract calls a write a sum, `max`, `min`, `or` or `and`, the final value is the old value followed by steps of that operation. The operands do not depend on the field. |
| `covers` | The decision that the check evaluates and the last two theorems assume. |

A `match` on a value or on the traits of `self` becomes nested conditions, one for each arm. Only
the first matching arm runs, even if it writes the matched field. An arm that names a trait reads
one more place, whether the row has the trait. A contract that reads the whole trait allows it.

**Pairs.** A rule with `pairs:` reads and writes the entities of its bindings. Each binding is a
name in the tree, so `t.aim` of a tower and `f.threat` of a foe are different places. The clauses
`where:`, `order by:`, `limit:` and `reduce:` choose the pairs, and the choice reads fields too.
The probe exports what they read, and Lean puts it in front of the body (`guarded`). A relation
is one place for all its rows, in rules without pairs too. The contract of the compiler names fields without a binding, so
the check gives a field to each binding that requires its trait. It finds a field that the
contract lost. It can't find a contract that means the other binding.

#### Commands and events

A command or an event takes effect after the pass, so the running handler sees no change. In the
tree it is a step that adds an entry to a list, the outbox. The names below are in
[Issues.lean](Cactus/Issues.lean). The first seven are theorems and hold for any meaning of the
operations.

| Declaration | What it says |
|---|---|
| `erased` | The body without these steps gives the same fields. So all results about fields stay true. |
| `issuesDepend` | What a covered body issues, with its entities, its data and its order, depends only on what the contract lets it read. |
| `declared` | Every issued command and event has an entry in the contract with its kind, its target and the fields it assigns. |
| `promised` | If the entry says that the command acts only on the own row, on one binding or on one named entity, it does. |
| `sureEnd` | An end of an added relation row that the contract calls sure is an entity of which the rule requires the end trait. |
| `outboxOrder` | In a pass with a free order of fields, each row issues the same in every order of the rows. |
| `ownAnyOrder` | If each command adds or removes a trait of the own row, all orders of the rows give the same traits and values. |
| `declares` | The decision that the check evaluates and the theorems assume. |

Lean finds in the tree which entity a command acts on: `self`, a binding, a named entity or an
entity that the body spawned. Anything else, such as an entity read from a field, is open. The
contract may leave the entity open too, but it may not promise more than the body keeps. The
scheduler relies on these promises when it leaves two handlers unordered.

A state change also changes the whole state, and a `spawn` that names a `Parent` also changes
the hierarchy. The check treats both as one more assigned field.

The check damages each entry of [issues.cactus](checks/issues.cactus): it removes the entry and
each of its fields, narrows it to another entity, and calls each open end sure. It rejects each
copy and names the loss. [IssueExamples](Cactus/IssueExamples.lean) shows what goes wrong without
each condition.

**Limits.** The result covers what a handler issues. It does not cover what the commit does with
it, or whether two handlers conflict. In addition

* the contract names an event only by its type, so the check finds a lost event but not a lost
  recipient. It does not check the shape of what one run can deliver, or from which variants a
  state change can start;
* the export says which input holds which entity. For an entity that the body spawned, the check
  compares the template, but no theorem covers it, and no decision of the scheduler uses it;
* `load` is in no contract. No program uses it now.

#### Damaged contracts

The check removes each access of the fixture from its contract and gives each write every wrong
reduction. It rejects each copy and names the access.
[BodyExamples](Cactus/BodyExamples.lean) proves the same kinds of damage for small bodies.
`observedSumDepends` shows a body for which a false sum would hide a dependence on the order.

**Assumptions.** A covered contract is conditional on

* the parser and name resolution;
* the exported body, which the check compares with the source only for `footprint.cactus` and
  `issues.cactus`;
* functions that only compute a value, as operations. For native ones this is an assumption about
  `std.math` with its submodules, `std.random` and `std.text.format`: they keep no state and
  touch no entity. No check would notice a change, so put a function with state in another module;
* for `reduction`, an operation that is commutative, with `x or true` equal to `true` and
  `x and false` equal to `false`.

It describes one row of one handler. The next section adds the order of rows. It says nothing
about when a deferred sum commits, the backend or the generated C++. In an accepted plan, a covered handler no longer
needs the assumption that its contract covers its body. The other handlers still do.

**Unsupported handlers.** The check names every reason it finds and does not count the handler
as covered. The reasons are

* a call to any other native function;
* projections, world queries and loops;
* `load` and a `spawn` in a part of an expression that may not run;
* a `match` on a state or on the traits of another entity;
* a binding over the rows of a relation, trait cells, links and states;
* keep, drawing and external rules, `repeat:`, `limit:` and `order by:` without pairs, and
  `on added`, `on removed` and `on lost`;
* a trait passed to a function or used as a whole, and a name that the probe cannot resolve;
* a reduction on one component of a value.

On 2026-12-30 the check ran on 349 programs, the examples and the test fixtures. Of their 2,188
distinct handlers, 1,198 have a covered contract. No contract was rejected, and every row order
that the check decided was the compiler's. The most common reasons for the others are keep rules,
native calls, lifecycle triggers and loops. A bare name of an asset, as in `texture = Yellow`, is
one of the names that the probe cannot resolve.

### Check the order of rows

The compiler lets some rules visit their rows in any order. The others run in creation order.
CheckFootprints decides this again for each covered handler with an `each:` selection. The
order is free if the contract names no read by entity of a field that the pass writes, and if
the order of its commands and events cannot be seen. The check compares its answer with the
compiler's and never uses the compiler's answer as evidence. A free order without this reason is
an error. An order that the contract does not need is only reported.

**Rules with commands.** A rule that only adds or removes traits of its own row can be free, by
`ownAnyOrder`. The traits and values are then the same, but the order itself can still be seen: a
handler `on added` or `on removed` runs in the order of the commands, a second `single` carrier
faults in that order, and `Parent` keeps the children in the order of attachment. So the check
also requires that no lifecycle handler watches the trait or its state, and that the trait is
neither `single` nor `Parent`. The probe reads these facts from the source. A rule that emits an
event or issues any other command needs creation order.

`ApplyRequest` is free. `CopyFromA` is not: it writes `Motion.velocity` and reads it from A.
A write to a named entity is never free, because a covering contract also lists it as a read.
The names below are in `Cactus.Schedule.Bodies`. The first four are theorems.

| Declaration | What it says |
|---|---|
| `rowsCommute` | Two rows of a free pass with a covering contract commute. |
| `anyOrder` | All orders of the same rows give the same world. This holds for any meaning of the operations, so also for `float`. Each row has its own inputs, since `self` differs between rows. |
| `acceptedVisit` | A visit that `accepts` allows gives the result of creation order. |
| `noNamedWrite` | A free pass with a covering contract writes no named entity. |
| `Contract.free` | The decision that the check evaluates and the theorems assume. |

[RowExamples](Cactus/RowExamples.lean) shows two orders of a copy from A with different results,
and the traces that a repeated or dropped row leaves.

**A real visit.** A second test runs the generated code of [rows.cactus](checks/rows.cactus) on a
world whose storage order differs from creation order. A [probe](checks/rows.cpp) calls the
emitted function of each pass and reads the rows it wrote from the change feed. It lists the
required rows separately, by testing the traits of every entity. Lean accepts the visit only if
it holds each required row once and no other row. It also requires creation order for
`CopyFromA`, and the final values must equal those of the model, both in the visited order and
in creation order. Then it repeats, drops, adds and reorders rows of the recording and expects
a rejection.

`ctest -L formal` runs both. To run the visit check by hand, build the probes and then use
these commands in PowerShell from `formal/` after `lake build`.

```powershell
$tests = '../build-clang-o3-release/tests'
lake env lean --run checks/CheckFootprints.lean $tests/footprint_probe.exe --rows $tests/rows_probe.exe
```

**Limits.** The result needs the assumptions of the contract check. In addition

* the rows of the pass do not change while it runs. This holds because commands wait until after
  the pass;
* a run with commands does not fault. Which fault comes first, such as a value out of its range,
  can depend on the order of the rows;
* the visit check covers the recorded runs, not every world. EnTT views stay an assumption;
* the feed lists writes, so every visited row of the fixture changes a value;
* a run that visits only changed rows needs [another argument](#check-skipped-rows);
* the order is sequential. To run rows at the same moment, also show that the emitted code
  shares nothing else between rows, such as the change feed, and that the split covers each row
  once.

#### Cost of row order

`rows_probe.exe --time` compares three loops with the body `visits += push`. They copy the forms
that the backend emits: a view in storage order, a walk of a storage kept in creation order, and
a sorted list. Between passes it can replace 1% of the rows. The table gives the range of the
median time in microseconds over three runs of the release build with `-O3`, on one Windows
machine.

| Rows | Replaced | Free order | Storage walk | Sorted list |
|---|---|---|---|---|
| 1,000 | 0 | 3.2–3.8 | 4.4–5.1 | 30–35 |
| 1,000 | 10 | 3.4–6.3 | 37–62 | 69–82 |
| 10,000 | 0 | 33–38 | 44–51 | 444–513 |
| 10,000 | 100 | 37–68 | 538–618 | 949–1,140 |
| 100,000 | 0 | 319–380 | 465–487 | 4,790–6,680 |
| 100,000 | 1,000 | 549–1,680 | 8,240–21,600 | 11,900–13,200 |

In a stable world the walk costs about a third more than a free order. After a removal it sorts
its storage again and costs about ten times as much. The body here is minimal, so a rule that
does more work gains less.

### Folds over older matches

`older(other, item)` in a `reduce per item` asks each item for a fold over the matches
created before it. [PrefixFold.lean](Cactus/PrefixFold.lean) proves that one walk answers
all items: it goes through the matches and the items of one key in creation order,
keeps one state, and gives each item the state at that moment.

| Declaration | Statement |
|---|---|
| `onePass` | The walk equals the separate folds when an item that misses a match misses all later ones, and a later item sees all that an earlier one sees. |
| `older` | This holds for matches in creation order and a filter that reads only the match, for every step function. So a rounded `product` and a tie in `best` keep their exact value. |
| `newer` | For the matches created after the item, the walk runs from the newest to the oldest. It equals the separate folds when the steps commute. |
| `itemFilter` ([examples](Cactus/PrefixFoldExamples.lean)) | A filter that reads the item: two items need different states, so no single walk gives both. |
| `newerNeedsCommuting` | Steps that do not commute give another state in the walk from the newest match. |

The proofs cover lists with an abstract birth number. They assume that the index returns
the matches of a key in creation order. Tests and the interpreter cover the emitted code.

### Rules that walk the tree

A rule may read what it projects one `Parent` step away: from the parent of its target, or from
the children. [TreeWalk.lean](Cactus/TreeWalk.lean) proves what such rules mean. A table is a
solution when each entry is the one that the rules give for it.

| Declaration | Statement |
|---|---|
| `solvable`, `unique` | There is exactly one solution when no chain of reads is endless. |
| `walkSolves`, `walksAgree` | Every walk that runs each target once, after the entities it reads, computes the solution. |
| `levelByRule` | At a level whose targets do not read each other, running rule by rule is running target by target. |
| `directed` | The group of rules that `direction` accepts reads only in that direction. |
| `rankOrder`, `raisedOrder` | Increasing depth is a legal order for a walk down, decreasing depth for a walk up. |
| `creationDown`, `creationUp` | When every parent is older than its children, so are creation order and its reverse. |
| `ownRead` ([examples](Cactus/TreeWalkExamples.lean)) | A read of the target itself: one rule has no solution, another has many. |
| `bothDirections` | A child that reads its parent and a parent that reads its child have no solution. |
| `creationAfterReparent` | After a reparent to a younger entity, creation order gives a wrong value. |
| `oneLevel` | With rows fixed at the start, a chain of three entities gets only two entries. |

The proofs assume the depth, which exists because `Parent` is a finite forest. They also assume
that a rule reads the table only where the compiler says. Tests and the interpreter cover the
emitted code.

[CheckWalks](checks/CheckWalks.lean) compiles one small program for each condition of a walk. It
compares the report of the compiler with `direction` on the reads that the program states, and the
errors for what a walk cannot have. `ctest -L formal` runs it as `TreeWalkCheck`. The check of
linked plans reports a handler of a walk as unsupported, `a tree walk`.

### Check skipped rows

The backend runs some phase rules only for the rows that changed since the last run. A skipped
row is safe if running it again would change nothing. This needs two things: the body gives the
same result when it runs twice, and every change that matters is recorded.

The names below are in `Cactus.Schedule.Bodies`. The first five are theorems.

| Declaration | What it says |
|---|---|
| `settled` | A row that ran once does not change when it runs again. |
| `staysSettled` | This stays true while the fields that the contract names keep their values, in that row and in the named entities that the body reads. |
| `narrowedPass` | If every row outside the record is settled, the run over the record equals the full run. |
| `allSettled` | After a full run every row is settled. |
| `everyRun` | With complete records, every sequence of activations and outside changes gives the world of the full runs. An activation may have a closed gate. |
| `settles` | The decision that the check evaluates and the theorems assume. The body reads no field that it writes, neither of its own row nor of a named entity, and uses no input that varies between runs, such as `tick.dt`. |
| `Step.complete` | The record holds each row that entered the selection, and each row whose read or written field was changed by anything but the rule. A change of a named field that the body reads puts every row in the record. |
| `Contract.within` | The contract of the body alone, without the named places that it does not touch: those that only the gate reads, and a write that the probe lists for the wrong binding. |

The theorems hold for any meaning of the operations, so also for `float`. Another rule is an
outside change like a host edit. [IncrementalExamples](Cactus/IncrementalExamples.lean) shows a
different world for each condition that is dropped.

**Commands and events.** A rule that issues them is never accepted here. A second run changes no
field, but it issues them again (`settledRowStillEmits`). A body without them issues nothing
(`silent`), so the fields are all that a skipped row could miss.

**What a rule follows.** For each rule that the compiler runs by changes, CheckFootprints lists
the fields of the checked contract, the traits under `each:` and `without:`, and the traits that
a `match self` tests. The rule must follow each of them. A `let` field needs only its trait. A
missing entry is an error. The check removes each entry of `ApplyRequest` and `Shelter` in turn
and expects a rejection that names it.

**Named entities.** A read of a named entity can stand in two places, and the compiler treats
them in different ways.

* In the body or in `where:`, as in `shown.most = A[Limit].most`. One change concerns every row.
  The rule must follow the field and its trait, and its exported level must be `full`: it runs all
  rows after a change and none otherwise. The level `delta` is an error.
* In `when:`, as in `A[Gate].level >= 1`. The generated code tests the gate once, before it takes
  the record. A closed gate runs nothing and keeps the changed rows. An open one runs only them,
  so the level may be `delta`. The probe exports the gate apart from the body.

**A real run.** The rows probe takes a world through 28 steps: the first run, no change, host
edits of a read and of a written field, a spawn, a removal, and a row that leaves the selection,
changes outside it and enters it. Then a field of A changes that `Show` reads, a row changes
while the gate of `Hold` is closed, and the gate opens. At the end a row loses and regains the
trait that `Name` tests. Four more steps concern
[pairs](#skipped-passes-over-pairs), and nine a [group](#groups-of-rules-that-write-one-field). `Tell`
compares `self` with A. `Reader` runs after `ApplyRequest` and reads what it writes. After each
step Lean compares the world with full runs of the rules. It also checks the number of visited
rows: the change at A runs all rows of `Show`, the opening gate only the changed rows of `Hold`,
and the lost trait only one row of `Name`. It rejects the step of the lost trait if the model
does not see the loss, and a model in which every row has the `self` of A. In three more runs the
probe changes a request or the field of A without reporting it. Lean must reject the run and name
the row.

`ctest -L formal` runs both checks. To run them by hand, build the probes and then use these
commands in PowerShell from `formal/` after `lake build`.

```powershell
$tests = '../build-clang-o3-release/tests'
lake env lean --run checks/CheckFootprints.lean $tests/footprint_probe.exe --steps $tests/rows_probe.exe
```

#### Skipped passes over pairs

A rule with pairs has no rows of its own to skip. Without a key that finds the pairs, the compiler
runs such a pass whole or not at all (level `full`), so the proof is about the whole pass. Rules with a
key are [below](#rules-that-run-only-changed-pairs). The names below are in
[Passes.lean](Cactus/Passes.lean). The first four are theorems.

| Declaration | What it says |
|---|---|
| `samePasses` | Two worlds that agree on what the contract reads and on the members choose the same pairs, and the pass gives them the same results. |
| `passTwice` | A quiet pass that runs twice changes nothing the second time. |
| `quietPass` | This stays true while the places that the contract names and the members keep their values. |
| `allOrNothing` | With complete records, running the pass only after a recorded change gives the world of running it always. |
| `quiet` | The decision that the check evaluates and the theorems assume. The contract covers the body together with its clauses, neither reads a field that the pass writes, and no input varies between runs. |

The choice of pairs is any function of the members and of the places that the contract reads.
The theorems don't need to know how `limit:` or a reducer works.
[PassExamples](Cactus/PassExamples.lean) shows a different world for each condition that is
dropped, such as a choice that reads an unrecorded field or a partner that enters unseen.

The rule must follow the traits under each binding and its `without:`, the fields of the clauses
and the relations that it tests. A derived relation such as `closure(Door)` is not stored, so the rule
follows it by following `Door`. The recorded steps include two such rules. `Watch` takes the
oldest guard whose reach is large enough, and `Collect` adds up all apples. A partner stops
passing `where:`, is spawned and is removed, and a host edits a result. Each pass must run after
exactly the steps that concern it. In one more run the reach of a guard changes without a
report, and Lean must reject the run.

#### Groups of rules that write one field

Several rules may write one field in turn, and the last one that takes the entity wins. The
compiler finds the entities that a change concerns for any of these rules, and runs every rule for
these entities only. It calls such a group a field fold, and here each rule is a layer. The names
below are in [Folds.lean](Cactus/Folds.lean). The first four are theorems.

| Declaration | What it says |
|---|---|
| `changedEqualsAll` | With complete records, running the layers for the changed entities gives the world of running them for all. More entities than the record holds do no harm. |
| `rowSees` | A rule over single entities can be a layer. A change of its own fields concerns the row, and a change of a named entity or of the gate concerns every row. |
| `wholeSees` | A rule over pairs that runs whole can be a layer. Each change concerns every entity. |
| `clearCalm` | A rule that keeps to its contract and passes `clear` may run between two layers. |
| `layered` | The decision about the layers. Each contract covers its body, a run writes only its row or one binding of the pair, no layer reads a field that the group writes, and no input varies. |
| `clear` | The decision about a rule between two layers. It touches no field of the group, except on entities outside the group, and writes nothing that a later layer reads. |

The proof needs no laws about the operations. No layer reads what the group writes, so for one
entity the layers are a fixed list of writes, and the same list gives the same result.
[FoldExamples](Cactus/FoldExamples.lean) shows a different world for each condition that is dropped.

The check accepts or refuses a group as a whole, and the reason names the layer or the rule in
between. That the compiler formed the group is not evidence. The fields that the group writes are
followed by the group, and everything else by the layer that needs it.

In the recorded run `Plain`, `Bold`, `Stain` and `Print` write the color of a slab. `Bold` has a gate, and
`Stain` is a rule over pairs. The steps change an input of each layer, take a slab out of a layer,
close and open the gate and edit the color from the host. After a change of one slab `Plain` must
visit only this slab. In one more run an input of `Plain` changes without a report, and Lean must
reject the run.

This check has four more assumptions:

* the generated code runs the handlers of a phase in the planned order;
* the contract of a rule between two layers is right if its body is outside the model. Its commands
  and events take effect after the phase. A rule with projections, native spawns, external effects
  or an external body makes the group not covered;
* two sets of entities are disjoint if the compiler's reachable trait sets say so. The report names the
  rule in between when an answer uses this. On 2026-12-30 two fixtures did, `Dye` here and `LitFlags` in the tests;
* a sum that the runtime writes later reports its change when it is added. The recorded run has no
  such sum in front of a group.

#### Rules that run only changed pairs

If `where:` compares a key of one side with a key of the other, the compiler can find the partners
of a target by the key (level `delta`). After a change it runs the changed targets, and the targets
under the old and the new key of each changed partner. Such a rule runs alone or as a layer of a
group. The names below are in [Lookups.lean](Cactus/Lookups.lean), except `comparedEqualsAll`, which is
in [Folds.lean](Cactus/Folds.lean). The first seven are theorems.

| Declaration | What it says |
|---|---|
| `oldAndNewKeys` | A target that is not found this way keeps its partners, their order and their values. |
| `lookupSees` | A rule that finds pairs by a key can be a layer. |
| `comparedEqualsAll` | It is enough to compare the starts of two activations. A partner that moves from key 1 to 2 and to 3 in between does not concern the targets of key 2. |
| `changedPairs` | With complete records, running only the found targets gives the world of running all pairs. |
| `keyHolds` | A pair that passes `where:` has equal keys, so the key loses no pair. |
| `sideAlone` | One side of a key has the same value whatever the other entity is. |
| `keyOnly` | The pairs under the key that pass `where:` are all pairs that pass, in the same order. |
| `keyed` | The decision about a key. It is an `==` that `where:` demands, and each side reads one entity of the pair. |
| `Layer.looks` | The decision about the reads. The body and its clauses read only the two entities. |

The check does not trust the compiler's key. It looks for the same equality in the exported `where:`, also
inside an `and`, but not inside an `or`. It accepts a rule without a limit or with one row for each
written entity. A rule that reads a named entity or a relation is an error at this level, because
no key leads from there to the targets.

[LookupExamples](Cactus/LookupExamples.lean) shows a different world without the old key and without
the new key. It also shows what goes wrong with a key that is not the test, with a limit for each partner
and with a read of a third entity.

In the recorded run a cord finds the forks of its lane (`Tune`), a needle its track (`Hear`), and the
layer `Print` the rollers of a slab. Partners change their key once and twice, leave, come back as the
younger one and are replaced. All of them change at once, also behind a closed gate, after which the
compiler has to collect the keys again. The check compares the end values with full runs and
the targets that wrote with a list made by hand. In one more run a fork changes its lane without a
report, and Lean must reject the run.

This check needs two laws about operations: if `==` gives true, its two sides are the same value, and if
`and` gives true, so do both sides. The first holds because both sides of a key have one type and no key
is a `float`. That the runtime's index holds the keys of the last run is an assumption, tested only by the
recorded steps.

**Not covered.** The check reports these rules with a reason and does not count them:

* groups with a layer that is itself in this list;
* readers of a fused projection;
* rules that run only changed pairs and have another limit, a reducer, or no key that `where:` demands;
* rules that read a field they write, also by `or`, `max` or a write to one component. A second
  run can be harmless there, but that needs laws about the operations;
* rules outside the [contract check](#check-contracts-against-handler-bodies).

On 2026-12-30 the check ran on 356 programs: the examples, the test fixtures and the fixtures of
`formal/checks`. Of the 257 distinct handlers that run by changes, 203 may skip rows, pairs or whole
passes by this proof, 51 of them in `formal/checks`. 38 are outside the contract check, and 6 are in a
group with a layer outside it. 5 read a fused projection and 5 read a field that they write. No
handler missed an entry.

**Limits.** The result needs the assumptions of the contract check. In addition

* the record is complete. The check covers what a rule follows. That every write in the runtime,
  in a native or in host code reaches the record is an assumption, tested only by the recorded
  steps and by the runtime's own check mode;
* the gate is tested once, before the rows, and a name stands for the same entity in all runs. The
  recorded steps show this for one gate. The test that a named entity is alive counts as a gate;
* the probe marks which inputs are constant. Functions that only compute a value give the same
  result for the same arguments;
* the choice of pairs depends only on the members, the traits and relations that the rule follows, and
  the fields that its clauses read. The export of the clauses and the order of members are not proved;
* the recorded steps cover one small world, not every world.

## Conflict table

Use this table when an edge is absent. The numbers follow the 17 cases in
`prove-conflict-table`. Add a row and a checked argument for any new exemption.
[S](../src/frontend/execution_graph_scheduler.cpp) is the scheduler.
[A](../src/frontend/archetype_reachability.cpp) checks spawn order.
Function names locate each decision even when lines move.

**Proved** means a legal swap preserves the stated observation under the
listed assumptions. **Fixed** means the model proves the pair cannot swap
in that dispatch or commit. **Refuted** means a checked example breaks the
rule. The last column gives the condition or correction to use. All proofs
are about the model. The [compiled witnesses in §10](../spec/activation_semantics.md#10-findings)
are separate evidence for F15–F21. A narrower model example alone makes no
claim about an accepted program.

The names below are in `Cactus.Schedule` unless qualified. New proofs are in
[Footprint](Cactus/Footprint.lean), [ConflictLaws](Cactus/ConflictLaws.lean),
[RowOrder](Cactus/RowOrder.lean) and [ConflictSchedule](Cactus/ConflictSchedule.lean).
Their [command](Cactus/ConflictExamples.lean), [law](Cactus/ConflictLawExamples.lean)
and [schedule](Cactus/ConflictScheduleExamples.lean) examples build by default.

### Fields, projections and commands

| Case and source | Decision and observation | Proof, assumptions and correction |
|---|---|---|
| 1a S `produced_overlap`, `observed_overlap`, `pair_conflict` | **Proved** for disjoint field accesses or shared reads. | `separateCommute`, `Fields.freeCommutes`. Cover membership, defaults and every operand read. A projection also conflicts with a membership observer. |
| 1b S `observed_overlap`, `writes_commute` | **Proved** for matching reductions on the stored value. | `sharedJoin`, `Fields.freeCommutes`, `ConflictLaws.exactInterval` and `clampedRead`. Require independent operands, one associative and commutative operator and a common interval. A separate read of the target invalidates the shortcut. |
| 2 S `domains_exclude`, `domains_meet`, `domains_disjoint`, `pair_conflict` | **Proved** for own-row fields on disjoint unary selections. | `Footprint.ownRows` and `ConflictLaws.Examples.heroesAndEnemies`. A stable exclusion, exclusive variants of one state or complete reachable sets must rule out a common entity. No cross-read of a changed fact. |
| 3 S `command_conflicts`, `own_row_command` | **Proved** for actual own-row changes. **Refuted** for own targets alone by F15 and F21 (both fixed), even on disjoint selections. | `Footprint.ownRows` applies to every affected fact. `Hierarchy.Examples.detachRace` changes the child's liveness, and `attachmentsRace` the links. Use 7a for the subtree and 6b for implicit reads. |
| 4 S `co_projected_overlap` | **Proved** for disjoint fields on one entry, including creation. | `ConflictLaws.patchIff` needs common defaults and agreement on shared stored fields. `guarded` requires stable effective patches or skips. See `Examples.defaults`, `agree`, `clash` and `effectiveValues` in that namespace. |
| 5 S `meeting_targets`, `target_domain` | **Proved** for distinct named targets or disjoint self and pair binding domains. | `ConflictLaws.projectors`. Check every possible target pair, stable target resolution and the guards in 4. An unknown domain may meet any entity. |
| 6a S `commands_conflict` | **Proved** for independent plain traits, two removes, two marker adds or disjoint sets of fields. | `Commands.editCommutes`, `actionCommutes`, `commute` preserve the flat world with fixed values. An absent target in a contract needs a separate proof of no relevant effect. For states and rows use 8–9. |
| 6b S `commands_conflict`, different targets | **Fixed** for F20. A changed end trait enables an insertion, and loss of a range container blocks an add, so both pairs need an order. | `ConflictExamples.endTrait` and `containerLoss` show both outcomes and detect the overlap. `SureEnds.anyPosition` proves the exemption for ends that surely carry the trait. Use `Footprint.commute` with all commit inputs, including old outputs. |
| 7a S `commands_conflict`, destroy | **Fixed** for F15, F20 and F21. Different targets do not protect descendants or guards. | `Hierarchy.detachDestroyIff`, `attachDestroy`, `spawnDestroy`, `Hierarchy.Examples.blockConflict` and `rejectsOldSchedule`. Use `Hierarchy.commute` for the hierarchy fragment and 6b, 8c for other dependencies. Two destroys commute by `Hierarchy.destroysCommute`. |
| 7b S `commands_conflict`, spawn | **Proved** for a fresh, inaccessible slot in the flat world. **Fixed** for creation order seen by queries (F18). | `Commands.commute` requires compatible targets. `Hierarchy.Examples.spawnRace` shows why an attached spawn needs an order against `destroy` (F21, fixed). `Hierarchy.spawnCommutes` frees the other pairs. Check the remaining tree guards, single claims and creation readers separately under 6b, 10 and 14–15. |
| 8a S `commands_conflict`, row contents | **Proved** for distinct valid pairs with fixed values and stable ends, or two fixed removals. | `RowOrder.contents` compares maps. `RowOrder.updateExisting` also proves identical sequences if one pair is present. `RowOrder.removals` covers two filters, including fixed wildcard removals, and preserves survivor order. Keep add/remove conflicts. |
| 8b S `commands_conflict`, empty patches | **Fixed** for new fieldless rows (F19). A first-row reader distinguishes their order. | `ConflictLaws.Examples.firstRow` checks the result and rejection. `RowOrder.order` and `readers` protect every listed reader. The compiler orders every two adds to one relation, whichever readers exist. |
| 8c S `commands_conflict`, row and destroy | **Proved** for final rows with an independent destroyed set. | `RowOrder.eraseAdd` filters both keys and values. Initially valid ends either survive unchanged or invalidate the add. Include row order and incident rows on end loss. `SureEnds.loseTrait` and `loseLife` extend it to the loss of an end trait or life with rows, values and order. Gains of an end trait belong to 6b. |
| 9 S `commands_conflict`, state slot | **Proved** for commuting replacements on the same slot or changes to independent slots. | `ConflictLaws.stateIff` tests both compositions on an empty slot. An initial final state stays locked. `Examples.unequalFinal` shows why two different final payloads need an order. Group variants by state and carrier before using `Commands.modifyCommutes`. |
| 10 S `single_gives_by_handler`, `pair_conflict` | **Proved** for disjoint sets of single claims. | `ConflictLaws.distinctClaims`, `claimIff`, `Examples.twoGivers`. Fix surviving carriers after all departures. Count every giver, including template children and native spawns. An unknown tree can give any single trait. Same-owner writes still need 6a. |

### Deliveries, readers and fixed orders

| Case and source | Decision and observation | Proof, assumptions and correction |
|---|---|---|
| 11a S `OccurrenceReach::reach`, `race` | **Fixed** across distinct layers. **Proved** for commuting jobs at one position. | `Occurrences.exactClosure`, `detection`, `acrossLayers`. Cover each job and route. Group delayed runs together. A cached visit may stand for the same handler and position only if it has the same successors and access summary. Preserve every invocation in the layer. |
| 11b S `OccurrenceReach::race`, merged routes | **Fixed** for F16. First touch changes the log even though F1 routing is fixed, so the search follows both routes. | `Occurrences.Examples.Merged.counterexample`, `caught`, `mergedRejected` and `orderedAccepted`. `Occurrences.missesNothing` proves that the bounded search is complete. Use `Occurrences.checkedSchedules` on covered layers. |
| 12 S `RunConflicts::compute`, `executions_conflict` | **Proved** for repeated runs with the same complete, self-compatible contract. | `ConflictSchedule.repeated` allows different field operands, as in `ConflictSchedule.Examples.twoRuns`. Use `foldsCommute` for all cross-command pairs and `Effects.commute` for observations. Require no acting effect, named projection write or single grant. Check even empty projections for membership changes and apply 6–8 and 14 to each run. Two runs that create entities do not commute (F22): `Spawn.Examples.Repeated.counterexample` and `orderedSenders`. |
| 13 S `pair_conflict`, effects | **Proved** for separate domains or two observations. **Fixed** for F17: no native call writes a trait outside its contract. | `Effects.commute` preserves host state and the trace up to observation swaps. `Contracts.Examples.Camera.uncovered`, `enterComplete`, `sampleComplete`, `mustOrder` and `ordered` check the added read and write of `Viewport.active`; `directComplete` and `directOrdered` check the plain write that replaced them. |
| 14a A `order_observer`, `domain_meets`, `compares_ages` | **Proved** for unreachable readers, no shared matching domain or commuting folds. | `Spawn.swap`, `olderIff`, `commutingReader`, `ConflictSchedule.countMatches`. Require complete reachability, stable matches and reader coverage. An order-free iteration must preserve the whole result, including effects. |
| 14b A `row_domains`, `order_observer` | **Fixed** for F18. A selectionless query can see both blocks, so its filter counts as a domain. | `Spawn.Examples.queryResults`, `queryRejected` and `ConflictSchedule.Examples.queries`. The contract records each native call that sees creation order. Apply `Spawn.conflictIff` to distinct labels. |
| 15a A `spawn_order_conflicts`, `activations` | **Fixed** across separate activations. An unreachable handler or an empty spawn block contributes no pair. | `ConflictSchedule.separateRoots` assumes the root sets cover every actual run, including delayed work. `Spawn.swap` covers empty blocks. Two runs of one handler belong to 12. Keep the external input order fixed. |
| 15b A `orderings` | **Fixed** along a forward path of actual jobs. | `ConflictSchedule.orderedPath` requires each schedule or event edge on the path to increase the job's execution rank. Check either direction for every relevant run. A static handler path alone supplies no such proof across missing, delayed or repeated runs. Otherwise use 14. |
| 15c A `commit_ordered`, `starts_activation` | **Fixed** for a starter followed by lifecycle work of that activation. | `ConflictSchedule.laterCommit`, `roundOrder` and `List.foldl_append`. R5–R8 finish the starting dispatch before a lifecycle delivery in a later round. Check the actual invocation of phase, stage or external/boundary event. |
| 16 S `record_keep_rounds`, `command_conflicts` | **Proved** for independent keep blocks on different tables. | `ConflictSchedule.keepTables` covers `Keep.run` with stable inputs. `ConflictSchedule.keepBlocks` checks all pairs of R2k commands, preserving each block's internal order. Respect same-phase read dependencies and a unique keeper per table. Include guards, ranges, end loss and row order. `Examples.commitInputs` tests the additional dependency in the model. |
| 17 S `compute_handler_schedule`, trigger comparison | **Fixed** for one dispatch and a fixed queue. | `ConflictSchedule.differentTriggers`, `List.foldl_append`. R5 and R6 select and drain deliveries, R8 may enqueue more. If unordered producers change the queue, apply 11 to the resulting jobs, even across triggers (F16). |

### Applying the proofs

**T1 and T3.** `Footprint.Change.sound` limits reads to a declared view
and preserves unmodified facts. A skipped write keeps the previous output,
so `Change.access` also reads each output. `ConflictExamples.failedGuardReadsOld`
checks the failure if that dependency is dropped. Use the same bounds on both
intermediate stores. `Footprint.destroyFootprint` conservatively reads the
whole hierarchy and covers every descendant that can be affected. A smaller
bound needs an invariant on parent paths. Check every possible incident row
and its order separately. Disjointness must hold across both runs. A projection
can invalidate an exclusion. With derived facts the scheduler checks reachable
sets and live domains. A missing facts pointer defers the decision to final link.

**T2.** `exactInterval` represents finite binary inputs as integers in a common
power-of-two unit, sums exactly and applies one deterministic finish function.
It assumes a single accumulation interval, with no reset or overflow. It does
not verify a floating-point implementation or special values. `earlyRounding`
uses the binary32 tie at 2²⁴ + 1. Adding 1 and −2²⁴ to 2²⁴ with intermediate
rounding gives 0 or 1. With fixed integer bounds [0, 4], starting at 4 and
settling after +1 and −1 gives 4 in either order. Settling each step gives
3 or 4. Reading after +1 returns 4 and retains 5 for the next delta. A reader
between writes can distinguish the orders and needs its own conflict check.

**T4–T6.** A skipped patch leaves even an absent entry unchanged. Accepted
inputs 5 and 6 can both store 4. Check guards on the whole record before
applying the patch law. For rows, keep a list of distinct pairs consistent
with the value map. Updating a pair keeps its position. Two fresh inserts
exchange two appended keys. `Spawn.Same` preserves the filtered sequence for
each listed reader. A prior match can hide a change to the first result.
The conservative test still protects that reader. A last-value fold also
needs protection, while counting matches is invariant under permutation.
The full world of §3.6 includes the ordered sequence `Rows`. For that
observation include the all-rows reader. `Spawn.fullOrder` then requires
literal equality of the keys after renaming. A smaller reader list proves
only the corresponding restricted observation.

**T7.** At the empty-conflict exit of S `compute_handler_schedule`, all
applicable rows must hold together. Explicit, group and writer-first
orientations fix an order. An unorientable conflict is a diagnostic.
Excluding edges outside a dispatch requires 17. `checkedOrder` checks a legal
order and every free pair. `independentIff` lifts legal adjacent swaps that
preserve the complete observation, including the continuation.
`Determinism.Plan.verified` also checks the listed downstream jobs against the
merged graph. `ConflictSchedule.Examples.orderChecks` rejects a cycle and a
partial fix. `remainingConflict` proves that after ordering 0 before 1, the
legal orders [0, 1, 2] and [0, 2, 1] still store 2 and 1 respectively.
`ConflictSchedule.restriction` permits further restrictions of an independent
schedule when a legal order remains.

The compiler still owes coverage of contracts, roots, jobs, layers, routes,
guards and observations. In particular, a proof about final slots, row
contents or the single owner omits notification order, faults and effects.
Combine proofs only for independent components or prove the joint swap.
A plan check cannot discover an omitted job. O1 remains open.

### Reproduce the additional cases

Use the same Windows build and headless libraries as for the hierarchy
example. From `formal/` run

```powershell
lake env lean --run checks/CheckOrders.lean hierarchy-own
lake env lean --run checks/CheckOrders.lean row_order
lake env lean --run checks/CheckOrders.lean end_trait
lake env lean --run checks/CheckOrders.lean range_loss
lake env lean --run checks/CheckOrders.lean repeated_spawn
```

[CheckOrders](checks/CheckOrders.lean) changes the two targets in the
hierarchy fixture to `self` on Child and Root for `hierarchy-own`. Each probe
requires a rejection of the program without an order, with a message that names both
rules and the reason, and then runs both explicit orders. The pair in `effects` needs no
declared order, because its data gives one. That probe also runs the program without `after:`.

| Finding | Observation | First, then second | Second, then first |
|---|---|---|---|
| F15, own rows | child alive | yes | no |
| F19 | first label with two rows | 1 | 2 |
| F20, end trait | number of rows | 1 | 0 |
| F20, range container | surviving token's Spot | x = 3 | absent |
| F22 | kind of the oldest coin | 1 | 2 |

The range check reports the missing container when destruction runs first.
The F19 fixture uses a fieldless relation. A field on the relation gives the same rejection.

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
