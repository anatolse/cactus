# semantic-proofs Specification

## Purpose

Give contributors a repeatable way to check mathematical claims about Cactus and see exactly which assumptions each proof needs.

## Requirements

### Requirement: Independent proof check

The repository SHALL provide a documented command that checks every published theorem and example with a pinned Lean toolchain. It SHALL fail on an incomplete proof or a theorem that depends directly or indirectly on an axiom outside the documented allowlist. Building Cactus and running games SHALL remain independent of Lean.

#### Scenario: Clean proof build

- **WHEN** a contributor with the pinned toolchain runs the check from a clean checkout
- **THEN** it checks the full proof set without building the compiler or fetching third-party proof libraries

#### Scenario: A helper hides a gap

- **WHEN** a published theorem depends on a helper proved using a placeholder or a new axiom
- **THEN** the check fails even if the theorem itself contains no placeholder

### Requirement: State commands have a normal form

The proofs SHALL establish the result of any finite ordered list of accepted state additions and whole-state removals on one surviving entity. An initially final slot stays unchanged. Otherwise the first addition of a final variant wins, including its payload. If none occurs, the last command wins. An empty list preserves its input. Every present result SHALL have exactly one variant.

#### Scenario: The first final payload survives

- **WHEN** the commands enter final Dying with payload 3, enter Dying with payload 9 and remove the state
- **THEN** the proof check confirms that an initially empty slot ends in Dying with payload 3

#### Scenario: Order matters without final variants

- **WHEN** an empty slot receives an ordinary addition and a removal
- **THEN** the proofs distinguish the empty result in that order from the present result in reverse order

### Requirement: Guarded writes preserve validity at creation

The proofs SHALL establish that a kept trait with a valid history retains it through a guarded replacement, removal or unchanged slot. Validity means that each stored value passed the check when written. A failed replacement preserves the entire old slot. A candidate that always passes SHALL reduce to ordinary replacement.

#### Scenario: Half-open upper bound

- **WHEN** the candidate is 4 for the range [0, 4)
- **THEN** an existing 3 stays 3 and an empty slot stays empty

#### Scenario: A container disappears

- **WHEN** the first write passes and the container disappears before a second check of the same value
- **THEN** the original value can remain valid at creation even though the second check fails

### Requirement: Exact condition for skipping a repeated write

For a fixed candidate and a surviving recipient with no intervening slot change, the proofs SHALL establish that skipping the second guarded write preserves the slot for every starting value if and only if second success implies first success. They SHALL derive this implication for fixed bounds and settled container handles whose immutable bounds can disappear but cannot appear or change.

#### Scenario: A failed check can become successful

- **WHEN** a pending handle first fails to resolve and then supplies valid bounds for the same candidate
- **THEN** a checked counterexample shows that an initially empty slot stays empty on a skip and becomes present on a full run

#### Scenario: A different candidate recovers

- **WHEN** 4 fails for [0, 4) and the next candidate is 2
- **THEN** the model stores 2 and the repeated-candidate theorem gives no permission to skip that write

### Requirement: Proof scope is traceable

Each published law SHALL identify its Lean declaration, source claim, observations and assumptions. The documentation SHALL separate facts checked in the model from obligations on the compiler and runtime. A proof about a proposed behavior SHALL identify that status until the behavior is independently established.

#### Scenario: Guarded keep is still proposed

- **WHEN** a contributor looks up the repeated-write theorem while F13 is open
- **THEN** its entry identifies the proposed guard and excludes backend conformance, diagnostic counts and delivery order from the claim

### Requirement: Range checks survive renaming of fresh handles

For two permutations of the same distinct creation labels, match fresh handles by label and fix old handles. The proofs SHALL establish that a ranged keep accepts the same candidates when each checked integer is preserved, each checked reference is renamed, and each container's availability and bounds follow its handle.

#### Scenario: Swapped containers have different ranges

- **WHEN** containers with ranges [0, 4) and [0, 2) exchange handles and a candidate of 3 follows the first container
- **THEN** the check passes in both orders

#### Scenario: A reference still uses the original handle

- **WHEN** the same containers exchange handles but the candidate of 3 still uses the original handle
- **THEN** a checked counterexample shows that the check changes from success to failure

### Requirement: A full ranged keep run commutes with renaming

Under the same renaming and field conditions, the proofs SHALL establish for every initial slot table that moving recipients, slot contents and commands before a full run gives the same slots as moving the result afterwards. This law SHALL cover accepted and rejected writes, removal and skipping.

#### Scenario: A rejected write preserves the renamed slot

- **WHEN** a candidate of 4 follows the container with range [0, 4) to a new handle
- **THEN** the write leaves any renamed slot unchanged, including an empty slot

### Requirement: A narrowed ranged keep run respects renamed recipients

Under the same renaming, the proofs SHALL equate a full first run and a masked second run on renamed inputs with two full runs followed by renaming of the result. The mask follows recipients. Each omitted recipient must repeat its previous action with no intervening slot change. A repeated write uses the same candidate and settled references whose bounds can disappear but cannot appear or change. Equality covers stored slots only.

#### Scenario: A selected removal and an omitted write after container loss

- **WHEN** two fresh recipients exchange handles, both first receive 3 in [0, 4), and the second run selects one for removal and omits the other's repeated write after its container disappears
- **THEN** the selected recipient's renamed slot is empty and the other retains its renamed value, exactly as in the renamed result of two full runs

### Requirement: Every rule that leaves handlers unordered is decided

The proof documentation SHALL map every reason the compiler omits an ordering edge to a table row. Each row SHALL name the code path and be *proved* or *refuted*. A proved row SHALL give the theorem, observations and assumptions that justify a swap or show why only one order can occur. A refuted row SHALL give a checked counterexample, a finding and a replacement. Evidence about the model and about compiled executions SHALL be labeled separately.

#### Scenario: A proved rule

- **WHEN** a contributor looks up two commuting writes of one field
- **THEN** the row names the theorem, and lists contract coverage as an assumption

#### Scenario: A refuted rule

- **WHEN** a contributor looks up `destroy` against `remove Parent`
- **THEN** the row names the counterexample, the finding and the replacement rule

#### Scenario: A new exemption is added

- **WHEN** a later change lets the compiler leave another kind of pair unordered
- **THEN** that change adds a row with a theorem

#### Scenario: An accepted program has no execution comparison yet

- **WHEN** a probe shows only that the compiler accepts a program
- **THEN** the record reports acceptance and leaves the difference between compiled executions unconfirmed

### Requirement: A refuted rule has a proved replacement

For each refuted rule the proofs SHALL justify a replacement for the modeled cases. For an omitted access, the entry SHALL identify it and check that the completed contract exposes the conflict. A claim of schedule independence SHALL require a legal schedule and preservation of the observation under every legal adjacent swap, including downstream work. The proof SHALL state assumptions about the completeness of contracts, jobs and routes.

#### Scenario: The replacement rejects the counterexample

- **WHEN** the replacement rule decides the pair from the counterexample with no explicit order
- **THEN** it requires an order

#### Scenario: An omitted native write

- **WHEN** the contract of the native camera call gains its read and write of the viewport's active field
- **THEN** the checked decision finds the conflict with the rule that reads that field

#### Scenario: A cycle removes every legal order

- **WHEN** the proposed ordering edges form a cycle within a dispatch
- **THEN** the check rejects the schedule even if no unordered pair remains

#### Scenario: An edge settles only one of two conflicts

- **WHEN** one conflict is ordered but a second legal swap still changes the observation
- **THEN** the proof cannot certify the schedule as independent

#### Scenario: Merged causes bring conflicting consumers together

- **WHEN** an immediate cause moves a notification into the same round as another notification and first touch can order their conflicting consumers either way
- **THEN** the replacement detects the conflict even when checking each producer in isolation would miss it

### Requirement: Own-row changes on disjoint entities commute

The proofs SHALL establish that two passes commute on the modeled store when their target sets stay disjoint, all their writes are confined to facts of their own entities and neither reads a fact the other changes. The proofs SHALL show how destroying a parent can change facts of a child outside that set.

#### Scenario: Two archetypes write one field

- **WHEN** one pass assigns a field on heroes, another assigns it on enemies, and no entity is both
- **THEN** both orders give the same world

#### Scenario: A parent and its child are in different sets

- **WHEN** one pass destroys its own row, another removes `Parent` from its own row, and the second entity is a child of the first
- **THEN** a checked counterexample shows that the child's survival depends on the order

### Requirement: Projection patches commute exactly when they agree where they meet

The proofs SHALL establish that two fixed, unconditional patches with common defaults commute from every state if and only if their stored values agree on each shared field of each shared target. Creation of an absent entry SHALL be modeled. Applying the law to a guarded or clamped projection SHALL require proof that each operation reduces to the same effective patch or skip in both orders.

#### Scenario: Different fields of one entry

- **WHEN** one patch names `shift` and another names `turn` on the same entity with no entry yet
- **THEN** both orders give one entry with both values

#### Scenario: One field with two values

- **WHEN** two unconditional patches store different values in one field of one entity
- **THEN** a checked counterexample shows two results

#### Scenario: Two raw values clamp to the same value

- **WHEN** two accepted patches assign 5 and 6 to the same field with a fixed maximum of 4 and have no other effect
- **THEN** both orders store 4 and the unequal inputs alone do not witness a conflict

### Requirement: Relation row commands are decided with row order

For stored rows keyed by distinct pairs, the proofs SHALL compare row contents and creation order separately. Adds to different pairs with fixed payloads and stable ends SHALL commute on contents. Swapping two new rows SHALL require an order or a proof that all relevant readers are insensitive to the swap. For fixed end guards and a destroyed set independent of the add, the proofs SHALL compare the surviving rows in both orders of add and destroy.

#### Scenario: A reader that takes the first row

- **WHEN** an empty relation receives valid rows `Link(A, A)` and `Link(B, B)` for distinct A and B, and a reader takes the first row in creation order using `limit: 1`
- **THEN** a checked counterexample shows that the reader sees a different row in each order

#### Scenario: An existing pair keeps its position

- **WHEN** one accepted add updates an existing pair and another appends a different pair with stable ends
- **THEN** both orders leave the same ordered rows and values

#### Scenario: An end dies in the same commit

- **WHEN** one handler destroys `A` and another adds `Link(A, B)`
- **THEN** both orders leave no row with `A`

### Requirement: Command conflicts follow from footprints

For every modeled command the proofs SHALL bound the facts it may read and change across both orders, including intermediate states, old values preserved by failed checks and indirect changes. They SHALL establish commutation when neither command changes a fact the other reads or changes.

#### Scenario: A row needs its end trait

- **WHEN** A and B are distinct live entities, only B carries `Node`, both ends of `Link` require `Node`, and the commands are `add Node to A` and `add Link(A, B)`
- **THEN** the footprints meet on `Node` of `A`, and a checked counterexample shows that the row exists in one order only

#### Scenario: A range check reads a different entity

- **WHEN** a valid ranged add targets an empty slot on a surviving entity and another command destroys its only range container
- **THEN** the model stores the value only if the add runs first, since container loss leaves an existing value intact

#### Scenario: Unrelated traits

- **WHEN** two commands add different plain traits to one entity and neither trait is read by the other command
- **THEN** the checked decision leaves them unordered

### Requirement: Exact accumulation preserves commuting writes

The proofs SHALL establish order independence of exact sums with independent deltas within one accumulation interval. For clamped cells with fixed bounds, reading a projected value SHALL leave the exact sum intact. The proof SHALL identify the interval and rounding assumptions.

#### Scenario: An intermediate read does not discard an excess

- **WHEN** a clamped integer starts at 4 in [0, 4], receives +1, is read and then receives −1 in the same interval
- **THEN** the read returns 4 and the final value is 4, as it is with the two deltas reversed

### Requirement: World queries count as readers of creation order

The proofs SHALL treat a query that returns the first match, and a fold over all matches whose steps do not commute, as readers of creation order. A count of matches SHALL NOT be such a reader.

#### Scenario: First match

- **WHEN** two unordered handlers spawn entities that both match the domain of a first-match query
- **THEN** the checked decision requires an order

#### Scenario: An order-sensitive fold over all matches

- **WHEN** two matching spawns have distinct values and a fold over all matches retains the last value
- **THEN** the checked decision requires an order for the spawns

#### Scenario: Count

- **WHEN** the only reader of both spawns counts the matches and there is no other conflict
- **THEN** the checked decision leaves the spawns unordered

### Requirement: Evidence connects each optimization to its semantic inputs

The semantic core account SHALL separate source meaning, derived facts, candidate plans and acceptance conditions. For each optimization claim it SHALL state the supported fragment, observations, trusted inputs, checked evidence and remaining obligations from source through backend execution. A claim about a specific program SHALL identify how the evidence is bound to that program and plan.

#### Scenario: An operation is missing from a contract

- **WHEN** a plan check uses a supplied contract that omits a native write
- **THEN** the result is conditional on contract coverage
- **AND** the account identifies the missing evidence needed to claim independence for the actual handlers

#### Scenario: An order omits a handler

- **WHEN** a plan is internally ordered but omits a handler from the linked program
- **THEN** checking the listed members alone cannot establish that the plan covers the program
- **AND** the account requires comparison with an independently established set of required handlers

#### Scenario: A row permutation preserves the result

- **WHEN** a proof permits any sequential permutation of a fixed selection
- **THEN** the account distinguishes that permission from evidence of race freedom, correct backend iteration and measured speedup

#### Scenario: A new expression reuses known operations

- **WHEN** a proposed expression lowers to existing semantic operations
- **THEN** the account identifies the obligation to preserve observable source behavior during lowering and the laws that can be reused

### Requirement: A linked plan is checked against its source

The repository SHALL provide a documented check that compares the linked plan of a real program with the handlers and rule orderings its source requires. The required handlers and orderings SHALL NOT be taken from the plan or from the linked handler list. The check SHALL decide each group of handlers with a common trigger separately. `ctest` SHALL run it when Lean is installed. Building Cactus SHALL NOT need Lean.

#### Scenario: The linked plan is accepted

- **WHEN** `ApplyRequest` assigns a field that `Integrate` reads on the same trigger, and `Integrate` is declared first
- **THEN** the check accepts the linked plan, which runs `ApplyRequest` before `Integrate`

#### Scenario: Lean is not installed

- **WHEN** CMake does not find Lean
- **THEN** Cactus and its other tests build and run without the check

#### Scenario: A handler is missing

- **WHEN** `Integrate` is removed from the order and edges of that plan
- **THEN** the check rejects the plan and names the missing handler

#### Scenario: A handler is repeated

- **WHEN** the plan lists `ApplyRequest` twice
- **THEN** the check rejects the plan

#### Scenario: A handler is not in the source

- **WHEN** the plan lists a handler that the source does not declare for that trigger
- **THEN** the check rejects the plan

### Requirement: Required order does not come from the plan

The check SHALL derive the direction of each field conflict from the contracts and the source orderings, never from the plan's own edges. A one-way conflict requires the writer first unless the source orders the pair. A two-way conflict without a source ordering SHALL be rejected. An extra edge that causes no cycle is allowed.

#### Scenario: Only the list is reversed

- **WHEN** the plan lists `Integrate` before `ApplyRequest` and keeps the original edge
- **THEN** the check rejects the plan

#### Scenario: The list and the edge are reversed together

- **WHEN** both the list and the edge run from `Integrate` to `ApplyRequest`, so the plan agrees with itself
- **THEN** the check still rejects the plan

#### Scenario: The conflict edge is lost

- **WHEN** the list is unchanged but the edge between the two handlers is removed
- **THEN** the check rejects the plan

### Requirement: Source orderings hold without a conflict

The check SHALL require every rule-level `after:` and `before:` between two handlers of the group to appear as an edge that the listed order respects, even when the handlers share no data.

#### Scenario: Ordered rules share no data

- **WHEN** a rule has `after: Integrate`, shares no field with it, and the plan drops the edge between them
- **THEN** the check rejects the plan although the two handlers commute

### Requirement: Unsupported groups are reported

The check SHALL report a group as unsupported when deciding it needs anything outside its model, and SHALL name the reason. An unsupported group SHALL NOT count as accepted. Missing, repeated and unknown handlers SHALL still be rejected in such a group.

#### Scenario: A handler issues commands

- **WHEN** two handlers have no order, one adds a relation row, and the other destroys entities
- **THEN** the group is reported as unsupported with that reason
- **AND** commands on plain traits alone do not make a group unsupported

#### Scenario: Two deferred sums share a field

- **WHEN** two handlers of a group add to the same `float` field
- **THEN** the group is reported as unsupported, since the store model has no pending sum

#### Scenario: An unsupported group loses a handler

- **WHEN** the plan omits a required handler from an unsupported group
- **THEN** the check rejects the plan

### Requirement: An accepted plan has a proved consequence

The proofs SHALL establish that an accepted order contains exactly the required handlers, each once, respects its edges and the source orderings, and that every legal order of those handlers gives the same modeled store. The program-specific decision SHALL use the same definition as the theorem.

#### Scenario: The result is conditional

- **WHEN** a contributor reads the entry for an accepted plan
- **THEN** it lists as assumptions the parser and name resolution, contract coverage, the exported facts and associative, commutative reductions
- **AND** it excludes the generated C++ and the row traversal from the claim

### Requirement: A contract is checked against its handler body

The repository SHALL provide a documented check that compares the contract of each supported handler of a linked program with the accesses of its body and of its `where:` and `when:` conditions. A contract that allows more than the body does SHALL be accepted. `ctest` SHALL run the check when Lean is installed. Building Cactus SHALL NOT need Lean.

#### Scenario: The contract covers the body

- **WHEN** a rule assigns its own `Motion.velocity` from its own `Request.velocity` under a `where:` condition
- **THEN** the check accepts the contract of the linked program

#### Scenario: A read is missing

- **WHEN** the read of `Request.velocity` is removed from that contract
- **THEN** the check rejects the contract and names the missing read

#### Scenario: A write is missing

- **WHEN** the write of `Motion.velocity` is removed from that contract
- **THEN** the check rejects the contract and names the missing write

#### Scenario: An access inside a branch

- **WHEN** a field is read in only one branch of a condition, and the contract omits it
- **THEN** the check rejects the contract

#### Scenario: Lean is not installed

- **WHEN** CMake does not find Lean
- **THEN** Cactus and its other tests build and run without the check

### Requirement: Body accesses are independent of the contract

The check SHALL derive the accesses from the resolved body. It SHALL NOT use the contract, or marks that contract inference leaves in the program, as evidence of an access.

#### Scenario: Inference misses a read

- **WHEN** contract inference records a field read neither in the contract nor as a mark on the expression
- **THEN** the check still finds the read in the body and rejects the contract

### Requirement: Access to a named entity is distinct from access to the own row

The check SHALL treat a field of the handler's own row and the same field of a named entity as different accesses.

#### Scenario: The named read is lost

- **WHEN** `CopyFromA` writes its own `Motion.velocity` from `A[Motion].velocity`, and its contract omits only the access to `A`
- **THEN** the check rejects the contract, although the contract still names the field for the own row

#### Scenario: The named read is present

- **WHEN** the contract of `CopyFromA` is the one the linked program holds
- **THEN** the check accepts it

### Requirement: A reduction kind matches the body

The check SHALL accept a contract that calls a write a reduction only if every write of that field in the body is a step of that reduction and the body does not otherwise read the field.

#### Scenario: A sum that is also read

- **WHEN** a body adds to a field and also reads it, and the contract calls the write a sum
- **THEN** the check rejects the contract

#### Scenario: A different reduction

- **WHEN** a body takes the maximum of a field and a value, and the contract calls the write a sum
- **THEN** the check rejects the contract

### Requirement: Unsupported handlers are reported

The check SHALL report a handler as unsupported when its rule or body needs anything outside the body model, and SHALL name each reason it found. A name or construct that the export cannot resolve SHALL also give *unsupported*. An unsupported handler SHALL NOT count as covered.

#### Scenario: Unknown native call

- **WHEN** a handler calls a native function outside `std.math`, its submodules and `std.random`, such as one of `std.input`
- **THEN** the handler is reported as unsupported with that reason

#### Scenario: A handler issues commands

- **WHEN** a handler destroys an entity and uses nothing outside the body model
- **THEN** the handler is supported, and the check decides its contract

#### Scenario: A handler loads a module

- **WHEN** a handler uses `load`, which its contract does not list
- **THEN** the handler is reported as unsupported with that reason

#### Scenario: A spawn that may not run

- **WHEN** a `spawn` stands in a part of an expression that is not always evaluated
- **THEN** the handler is reported as unsupported with that reason

#### Scenario: A pure function

- **WHEN** a handler calls a function that touches no entity and calls no unknown native function
- **THEN** the call counts as one operation on its arguments and the handler stays supported

### Requirement: A covered contract has a proved consequence

The proofs SHALL establish, for every meaning of the operations, that a body covered by a contract changes only what the contract lets it write, and that the values it writes depend only on what the contract lets it read. They SHALL also establish that a write with a reduction kind applies steps of that reduction whose operands do not depend on the field. The program-specific decision SHALL use the same definitions as the theorems.

#### Scenario: The result is conditional

- **WHEN** a contributor reads the entry for a covered contract
- **THEN** it lists as assumptions the parser, name resolution and the exported body
- **AND** it excludes unsupported handlers, the pass over many rows and the generated C++ from the claim

### Requirement: Free row order has a proved condition

The proofs SHALL establish, for every meaning of the operations, that all orders of the same rows give the same fields when the contract covers the body and names no read by entity of a field that the pass writes. They SHALL establish that such a pass writes no named entity, and that each row issues the same commands and events in every order. The program-specific decision SHALL use the same definitions as the theorem.

#### Scenario: Each row changes only itself

- **WHEN** a rule assigns its own `Motion.velocity` from its own `Request.velocity`
- **THEN** the proof covers every order of its rows

#### Scenario: A row reads what another row writes

- **WHEN** `CopyFromA` writes its own `Motion.velocity` from `A[Motion].velocity`
- **THEN** the condition fails
- **AND** an example shows two orders of the same rows with different results

#### Scenario: The claim is sequential

- **WHEN** a contributor reads the entry for free row order
- **THEN** it says that the result does not cover rows that run at the same moment or runs that skip rows

### Requirement: The compiler's row order decision is checked

For each supported rule over single entities, the documented check SHALL decide the condition from the contract it has checked against the body, and compare the result with the compiler's decision. It SHALL NOT use the compiler's decision as evidence. A free order without the condition SHALL be an error. A creation order that the condition does not need SHALL be reported without an error. Rules that the body model does not support SHALL be reported as unsupported.

#### Scenario: The decisions agree

- **WHEN** the check runs on `ApplyRequest` and `CopyFromA`
- **THEN** it reports a free order for the first and creation order for the second

#### Scenario: A freedom without justification

- **WHEN** the compiler's decision for `CopyFromA` is changed to a free order
- **THEN** the check fails and names the field that the pass writes and reads by name

#### Scenario: A lost named read

- **WHEN** the read of `A[Motion].velocity` is removed from the contract of `CopyFromA`
- **THEN** the rule is rejected and does not count as free

#### Scenario: An order that is not needed

- **WHEN** the compiler keeps creation order for a rule that satisfies the condition
- **THEN** the check reports the missed freedom and does not fail

### Requirement: A recorded visit holds each required row once

The check SHALL run generated code on a world whose storage order differs from creation order, and SHALL compare the rows that the pass visited with a list of required rows built without the pass's own row selection. It SHALL accept a visit with a free order only if it holds each required row exactly once and no other row. A pass in creation order SHALL also visit the rows in that order.

#### Scenario: Storage order

- **WHEN** the generated `ApplyRequest` visits its rows in an order other than creation order
- **THEN** the check accepts the visit
- **AND** the final values equal those of the model in the visited order and in creation order

#### Scenario: A repeated row

- **WHEN** one row of the recorded visit is repeated
- **THEN** the check rejects the visit and names the row

#### Scenario: A dropped row

- **WHEN** one row is removed from the recorded visit
- **THEN** the check rejects the visit and names the row

#### Scenario: Creation order is required

- **WHEN** the recorded visit of `CopyFromA` is replaced by another order of the same rows
- **THEN** the check rejects the visit

#### Scenario: The evidence is one run

- **WHEN** a contributor reads the entry for the visit check
- **THEN** it says that the result covers the recorded runs and not every world

### Requirement: The cost of row order is recorded

The proof guide SHALL state the measured time of a pass in free order and in creation order, for a world without removals and for a world where entities are removed between passes, together with the build and the number of rows. The measurement SHALL NOT be a pass or fail limit.

#### Scenario: Reading the cost

- **WHEN** a contributor asks what the freedom is worth
- **THEN** the guide gives the measured times and the command that reproduces them

### Requirement: Skipping unchanged rows has a proved condition

The proofs SHALL establish that running a rule for the recorded rows gives the same world as running it for all its rows, for every meaning of the operations and every sequence of activations and outside changes. The premises SHALL be a contract that covers the body, a body that reads no field it writes, neither of its own row nor of a named entity, and no input that varies between activations, and a complete record. The program-specific decision SHALL use the same definitions as the theorem.

#### Scenario: A row at its result

- **WHEN** a rule assigns its own `Motion.velocity` from its own `Request.velocity`, and neither field of a row changed since the rule's last run
- **THEN** the proof covers leaving that row out

#### Scenario: A body that reads what it writes

- **WHEN** a body assigns `x` from `y` and then assigns 1 to `y`
- **THEN** the condition fails
- **AND** an example shows that a second run gives a different `x`

#### Scenario: An input that varies

- **WHEN** a body assigns `tick.dt`
- **THEN** the condition fails
- **AND** an example shows that skipping the row gives a different world

#### Scenario: An incomplete record

- **WHEN** a row's `Request.velocity` changes and the row is not recorded
- **THEN** an example shows that the run over the recorded rows differs from the full run

#### Scenario: A body that reads a named entity

- **WHEN** a body assigns `Board[Limit].most` to its own field, and `most` changes
- **THEN** the proof covers a run in which that change records every row
- **AND** an example shows that a run over the changed entity alone gives a different world

### Requirement: A complete record is defined

The proofs SHALL call a record complete when it holds each row that entered the selection since the rule's last run, and each row whose read or written field was changed since then by anything but the rule itself. When a field of a named entity that the body reads was changed since then, a complete record SHALL hold every row.

#### Scenario: Another rule writes the result

- **WHEN** another rule changes the `Motion.velocity` that this rule wrote
- **THEN** a complete record holds that row

#### Scenario: A row enters the selection

- **WHEN** `Frozen` is removed from a row that the rule excluded
- **THEN** a complete record holds that row

#### Scenario: A named field changes

- **WHEN** `Board[Limit].most` changes and the body reads it
- **THEN** a complete record holds every row of the rule

### Requirement: What an incremental rule follows is checked

For each supported rule over single entities that the compiler runs by changes, the documented check SHALL compare the changes the rule follows with the fields its checked contract reads or writes and with the traits its selection requires or excludes. The selection SHALL come from the resolved rule and not from the list under test. A missing entry SHALL be an error that names the field or trait. An entry that is not needed SHALL NOT be an error.

#### Scenario: A complete list

- **WHEN** the check runs on `ApplyRequest`, which excludes `Frozen`
- **THEN** it finds `Request.velocity`, `Motion.velocity`, `Request`, `Motion` and `Frozen` in the list and accepts the rule

#### Scenario: A lost entry

- **WHEN** any one of these entries is removed from the list of `ApplyRequest`
- **THEN** the check fails and names that entry

#### Scenario: A field that never changes

- **WHEN** a rule reads a `let` field and follows its trait
- **THEN** the check does not require an entry for the field

### Requirement: Incremental rules outside the proof are reported

The compiler's decision to run a rule by changes SHALL NOT be used as evidence. A rule that it runs by changes and that does not meet the proved condition SHALL be reported as not covered, with the reason.

#### Scenario: A rule outside the proof

- **WHEN** a rule that runs by changes reads a fused projection, reads a field that it writes, or uses an input that varies
- **THEN** the check reports it as not covered with that reason, and does not count it as accepted

### Requirement: A recorded incremental run matches full runs

The check SHALL run generated code through a series of steps that each change the world and then activate the rules. After each activation, the recorded world SHALL equal the world that the model gives when each rule runs for all its rows, starting from the recorded world before the activation. At least one step SHALL visit fewer rows than the selection holds.

#### Scenario: Each kind of change

- **WHEN** the steps include a host edit of a read field and of a written field, a spawn, a removal, a row that enters the selection and one that leaves it, a write by another rule, and a step without a change
- **THEN** the check accepts the world after every activation

#### Scenario: A lost change in a real run

- **WHEN** the program changes a request without reporting the change
- **THEN** the check rejects the run and names the step, the row and the field
- **AND** this shows that the generated rule left the row out

#### Scenario: The evidence is one run

- **WHEN** a contributor reads the entry for the incremental run
- **THEN** it says that the result covers the recorded steps, and that a complete record for every write in the runtime stays an assumption

### Requirement: Proofs about a pass cover inputs that differ between rows

The proofs about the order of rows and about skipped rows SHALL hold when each row has its own inputs. The checks SHALL treat `self` as such an input: it differs between rows and is the same in every run of one row. A recorded run SHALL include a rule whose result depends on `self`, and its result SHALL equal that of the model.

#### Scenario: A rule compares itself with a named entity

- **WHEN** a rule writes its own field from the test `self == A`
- **THEN** the row order check reports a free order, and the skipped row check accepts the rule

#### Scenario: The model sees the difference

- **WHEN** the generated program runs this rule for A and for other rows
- **THEN** the recorded values differ between A and the other rows
- **AND** they equal the values of the model for each row
- **AND** a model that gives every row the `self` of A is rejected

#### Scenario: An input that varies between runs

- **WHEN** a body reads `tick.dt`
- **THEN** the skipped row check still reports the rule as not covered

### Requirement: A rule that reads a named entity runs all rows after a change

For a rule that runs by changes and reads a named entity in its body or `where:`, the check SHALL require that the rule follows the field and its trait, and that it runs all its rows after a change. Any other plan SHALL be an error that names the field and the entity.

#### Scenario: A plan that runs all rows

- **WHEN** the body reads `Board[Limit].most`, and the rule follows `Limit` and `Limit.most` and runs all rows after a change
- **THEN** the check accepts the rule

#### Scenario: A plan that runs only the changed rows

- **WHEN** the exported plan of the same rule says that it runs only the changed rows
- **THEN** the check fails and names the field and the entity

### Requirement: A closed gate keeps the record

The proofs SHALL cover a rule with a `when:` gate that is tested once per activation. A closed gate SHALL run no row and SHALL keep the recorded changes for the next open activation. The check SHALL read the gate apart from the body, so a named read in the gate alone SHALL NOT require a run of all rows.

#### Scenario: A gate opens

- **WHEN** a row changes while the gate is closed, and the gate then opens
- **THEN** the proof covers a run over the changed rows alone

#### Scenario: A record lost at a closed gate

- **WHEN** a closed activation clears the record
- **THEN** an example shows that the next run gives a different world than full runs

#### Scenario: A named read in the gate only

- **WHEN** a rule tests `A[Gate].open` in `when:`, reads only its own row in the body, and runs only the changed rows
- **THEN** the check accepts the rule

### Requirement: The recorded run covers named reads and gates

The recorded incremental run SHALL include a rule that reads a named entity in its body and a rule with a gate on a named entity. Its steps SHALL change the named field, change a row while the gate is closed, and open the gate.

#### Scenario: The named field changes

- **WHEN** the host changes the named field
- **THEN** the rule that reads it in its body visits every row of its selection
- **AND** the world equals that of the full runs

#### Scenario: The gate opens in a real run

- **WHEN** the gate opens after one row changed
- **THEN** the gated rule visits fewer rows than its selection holds
- **AND** the world equals that of the full runs

#### Scenario: A lost change of the named field

- **WHEN** the program changes the named field without reporting the change
- **THEN** the check rejects the run and names the step, the field and a row

### Requirement: The exemption for sure row ends is proved
The proofs SHALL show that an `add` of a row and an `add` of its end trait commute at every commit position when the end carries the trait at first and no command of the commit takes it away. A checked counterexample SHALL show that the second condition is needed.

#### Scenario: The trait is never taken away
- **WHEN** the end carries the trait at the start of the commit and no command removes it
- **THEN** both orders give the same rows, values and row order

#### Scenario: A third command takes it away
- **WHEN** the end carries the trait, one command removes it, one adds it again and one adds the row
- **THEN** a checked example shows that the row exists in one order only, although the add of the trait and the add of the row would commute at the start of the commit

### Requirement: Loss of an end trait commutes with a row add
The proofs SHALL show that an `add` of a row and the loss of the trait or life of one of its ends leave the same rows, values and row order in either order.

#### Scenario: The row was present before
- **WHEN** the pair already has a row with an older value
- **THEN** both orders leave no row for the pair and keep the order of the other rows

### Requirement: The merged route search is complete
The proofs SHALL show that every position a merged delivery can take is a position that immediate edges alone reach from a root of the activation. A search bounded by those positions SHALL be shown to miss no pair of runs.

#### Scenario: A merged edge lies on a cycle
- **WHEN** a merged delivery makes an edge of a delivery cycle immediate
- **THEN** the search ends and still contains every position that a run of the program can take

### Requirement: Repeated spawns are decided
The proofs SHALL show that two runs of one spawning handler with different inputs do not commute for a reader of creation order, and that ordering their senders fixes the order of the created entities.

#### Scenario: Two inputs
- **WHEN** two runs of one handler create entities labeled 1 and 2, and a reader takes the oldest
- **THEN** a checked example gives a different label in each order

### Requirement: A match statement is a chain of conditions

The check of handler bodies SHALL read a `match` statement on a value, and a `match self` on traits, as a chain of conditions in which only the first matching arm runs. Accesses of the subject, the patterns and every arm SHALL count as accesses of the body. A `match` on a state or on the traits of another entity SHALL be reported as unsupported with that reason.

#### Scenario: A match on a value

- **WHEN** a rule matches its own enum field and writes another field in two arms, and the contract lists all accesses
- **THEN** the check accepts the contract

#### Scenario: A read in one arm

- **WHEN** only one arm reads a field, and that read is removed from the contract
- **THEN** the check rejects the contract and names the missing read

#### Scenario: An arm writes the subject

- **WHEN** the first matching arm changes the matched field to the pattern of a later arm
- **THEN** the later arm does not run in the exported body

#### Scenario: A match on another entity

- **WHEN** a rule matches the traits of an entity that a field holds
- **THEN** the handler is reported as unsupported with that reason

### Requirement: A trait test is an access

A test whether the handler's own row has a trait SHALL count as an access to that trait. The check SHALL reject a contract that omits it. A rule that runs by changes and makes such a test SHALL follow the trait, and a rule that does not SHALL be an error.

#### Scenario: A lost trait test

- **WHEN** a rule tests a trait with `match self`, and the trait is removed from its contract
- **THEN** the check rejects the contract and names the trait

#### Scenario: A tested trait that is not followed

- **WHEN** such a rule runs by changes and the trait is removed from what it follows
- **THEN** the check rejects the rule and names the trait

#### Scenario: The recorded run loses a tested trait

- **WHEN** an entity loses a trait that a rule of the recorded run tests, and nothing else changes
- **THEN** the next activation visits that row and the world equals a full run

### Requirement: Calls that only compute a value are operations

The check SHALL read a call to a function of `std.math`, one of its submodules or `std.random`, and a call to `std.text.format`, as one operation on its arguments. The guide SHALL state as an assumption that these functions keep no state and touch no entity.

#### Scenario: A math call

- **WHEN** a rule writes `math.sin(pose.angle)` to its own field, and its contract lists both fields
- **THEN** the check accepts the contract

#### Scenario: A read inside a math call

- **WHEN** the read of `pose.angle` is removed from that contract
- **THEN** the check rejects the contract and names the missing read

### Requirement: Contracts of pair rules are checked

The check of handler bodies SHALL read a rule over pairs of entities. Accesses through either binding, and reads in `where:`, `limit:`, `order by:` and `reduce`, SHALL count as accesses of the handler. The guide SHALL state that the check finds a lost field but not a lost side of the pair. Rules over relation rows and `keep` rules SHALL be reported as unsupported with that reason.

#### Scenario: A limited pair rule

- **WHEN** a pair rule with `where:`, `order by:` and `limit: 1 per` one binding copies a field from the other binding, and its contract lists all accesses
- **THEN** the check accepts the contract

#### Scenario: A read in one clause

- **WHEN** only one clause of a pair rule reads a field, and that field is removed from the contract
- **THEN** the check rejects the contract and names the field and the binding

#### Scenario: A reduced pair rule

- **WHEN** a pair rule sums a field of one binding and writes the sum to the other
- **THEN** the check accepts the contract, and rejects it without the summed field

#### Scenario: A rule over relation rows

- **WHEN** a binding of a rule ranges over the rows of a relation
- **THEN** the handler is reported as unsupported with that reason

### Requirement: A relation test is an access

A test of a relation SHALL count as a read of that relation. The check SHALL reject a contract that omits it.

#### Scenario: A lost relation

- **WHEN** a pair rule tests a relation in `where:`, and the relation is removed from its contract
- **THEN** the check rejects the contract and names the relation

### Requirement: Skipping a whole pass has a proved condition

The proofs SHALL establish that a pass which runs only after a recorded change gives the same worlds as one that runs on every activation, for every meaning of the operations. The premises SHALL be:
- The pass reads no field it writes.
- Its choice of runs depends only on the entities with their traits and on fields it reads.
- No input varies between activations.
- Each change of these entities, of a read field or of a written field is recorded.

#### Scenario: Any choice of pairs

- **WHEN** a rule keeps the first pair for each entity, or a sum over its pairs
- **THEN** the proof covers skipping its pass, without a definition of the limit or the sum

#### Scenario: A pass that reads what it writes

- **WHEN** a pass adds 1 to a field for each pair
- **THEN** the condition fails
- **AND** an example shows that a skipped pass gives a different world

#### Scenario: A choice that reads an unrecorded field

- **WHEN** a field that only `where:` reads changes, and the change is not recorded
- **THEN** an example shows that the skipped pass differs from the full pass

#### Scenario: A written field changes from outside

- **WHEN** the host changes a field that the pass wrote, and the change is not recorded
- **THEN** an example shows that the skipped pass differs from the full pass

### Requirement: Pair rules that run all or nothing are checked

For each supported pair rule that the compiler runs in full or not at all, the check SHALL decide the condition from the checked contract. It SHALL require that the rule follows each field it reads or writes, each relation it tests, and each trait that a binding requires or excludes. A missing entry SHALL be an error that names it.

#### Scenario: A complete list

- **WHEN** a pair rule with a relation test follows all of these entries
- **THEN** the check accepts the rule

#### Scenario: A lost entry

- **WHEN** any one of these entries is removed from what the rule follows
- **THEN** the check fails and names that entry

#### Scenario: A derived relation

- **WHEN** a pair rule tests the closure of a relation and follows that relation
- **THEN** the check accepts the rule

#### Scenario: One trait on both sides

- **WHEN** both bindings require one trait and the rule writes a field of only one of them
- **THEN** the check accepts the rule

#### Scenario: Only changed pairs

- **WHEN** a pair rule runs only the pairs of changed rows
- **THEN** this condition does not accept it, and the check of its key decides

### Requirement: A recorded run covers pair rules

The recorded run SHALL include a pair rule with a limit and one with a reducer. After each step their results SHALL equal those of full runs in the model. The run SHALL show that a pass without a change of its inputs did not run. The guide SHALL list as an assumption that the choice of pairs depends only on what the proof names.

#### Scenario: The partner changes

- **WHEN** a field changes that only the `where:` of the limited rule reads from the partner
- **THEN** the pass runs and the world equals a full run

#### Scenario: Nothing changed

- **WHEN** a step changes nothing that the two rules read, write or select
- **THEN** neither pass runs

#### Scenario: A lost change of a partner

- **WHEN** the program changes this field without reporting it
- **THEN** the check rejects the run and names the step, the row and the written field

### Requirement: Running a group for changed entities has a proved condition

The proofs SHALL establish that a group of rules that write the same fields gives the same worlds when it runs only for the entities that a change concerns. They SHALL hold for any number of layers and every meaning of the operations. The premises SHALL be:
- Each run writes one entity only.
- No layer reads a field that the group writes.
- No input varies between activations.
- Each change of what a layer reads or selects, or of a written field, is recorded.

#### Scenario: The last layer wins

- **WHEN** a base layer sets a color, a second layer sets another color for some entities, and an entity leaves the second layer
- **THEN** the proof covers a run of both layers for this entity only

#### Scenario: Mixed layers

- **WHEN** a group holds a rule over single entities and a pair rule that runs whole after any change
- **THEN** the proof covers the group

#### Scenario: A record of one layer only

- **WHEN** an entity leaves the second layer and the base layer does not run for it again
- **THEN** an example shows that the result differs from a full run

#### Scenario: A layer that reads a written field

- **WHEN** a layer adds 1 to a field that the group writes
- **THEN** the condition fails
- **AND** an example shows that a left out entity gives a different world

### Requirement: Rules between two layers have a proved condition

The proofs SHALL cover other rules that run between two layers of a group. Such a rule SHALL NOT touch a written field on an entity that the group writes, and SHALL NOT write what a later layer reads.

#### Scenario: A rule about other fields

- **WHEN** a rule between two layers reads and writes only fields that no layer reads or writes
- **THEN** the proof covers the group

#### Scenario: A reader between two layers

- **WHEN** a rule between two layers reads a field that both write
- **THEN** the condition fails
- **AND** an example shows that the reader sees another value for an entity that was left out

#### Scenario: A late change of an input

- **WHEN** a rule between two layers writes a field that the later layer reads
- **THEN** the condition fails
- **AND** an example shows that the later layer leaves out an entity that changed

### Requirement: Groups of rules that write one field are checked

For each group that the compiler runs for changed entities, the check SHALL decide the conditions from the checked contracts and the planned order. That the compiler formed the group SHALL NOT be evidence. The check SHALL accept or refuse a group as a whole. Each layer SHALL follow what it reads, writes and selects, and a missing entry SHALL be an error that names it.

#### Scenario: A group of two layers

- **WHEN** two rules write one color, the later one for fewer entities, and both follow all their entries
- **THEN** the check accepts both rules

#### Scenario: A lost entry

- **WHEN** any one entry is removed from what a layer follows
- **THEN** the check fails and names that entry

#### Scenario: A layer outside the proof

- **WHEN** one layer has a body outside the model, or has a key that the check does not find in its `where:` clause
- **THEN** every rule of the group is reported as not covered
- **AND** the reason names that layer

#### Scenario: A rule between the layers breaks a condition

- **WHEN** a rule between two layers reads a written field, writes it, or writes what a later layer reads
- **THEN** the group is reported as not covered, and the reason names the rule and the field

### Requirement: Assumptions about rules between layers are visible

A rule between two layers may touch a written field if the compiler proved that it shares no entity with a layer that writes the field. The report SHALL say when an answer uses this. The guide SHALL list it as an assumption, next to the planned order and the contracts of rules outside the model.

#### Scenario: Disjoint entities

- **WHEN** a rule between two layers writes the color of one kind of entity, and the layers write the same color field on another kind
- **THEN** the check accepts the group and says that the answer uses disjoint entities

#### Scenario: Without the fact

- **WHEN** this fact is removed from the export
- **THEN** the group is reported as not covered, and the reason names the rule and the field

### Requirement: A recorded run covers a group

The recorded run SHALL include a group with two rules over single entities and a pair rule. After each step its results SHALL equal those of full runs in the model.

#### Scenario: Each kind of change

- **WHEN** the steps change an input of each layer, take an entity out of the top layer, close and open a gate, and edit a written field from the host
- **THEN** the check accepts the world after every step
- **AND** at least one step runs the layers for fewer entities than they select

#### Scenario: Nothing changed

- **WHEN** a step changes nothing that concerns the group
- **THEN** no layer runs for any entity

#### Scenario: A lost change

- **WHEN** the program changes an input of the lowest layer without reporting it
- **THEN** the check rejects the run and names the step, the row and the field

### Requirement: Old and new keys find every target that a change concerns

The proofs SHALL cover a pair rule that finds the partners of a target by an equal key. They SHALL establish that a target keeps its partners, their order and their values if neither the target nor a partner under its key changed. A changed partner SHALL count under the key that it had and under the key that it has. The result SHALL hold for every kind of key.

#### Scenario: A partner moves

- **WHEN** a partner changes its key from 1 to 2
- **THEN** the proof covers a run for the targets with key 1 and with key 2 only

#### Scenario: Without the old key

- **WHEN** the first of two partners moves away and only its new key is looked up
- **THEN** an example shows that the target keeps the value of the partner that left
- **AND** a full run gives it the value of the other partner

#### Scenario: Without the new key

- **WHEN** a partner moves to a target that had none and only its old key is looked up
- **THEN** an example shows that the target differs from a full run

#### Scenario: A limit for each partner

- **WHEN** a rule may run once for each partner and not once for each target
- **THEN** an example shows that a change of one target can concern another one

### Requirement: A record may compare two activations

The proofs SHALL cover a record that compares the start of an activation with the start of the one before. For each entity that is left out, what the rules read and select for it SHALL be the same at both times, and the written cells SHALL still hold the results. Changes in between that cancel out SHALL NOT need a record.

#### Scenario: Two moves between activations

- **WHEN** a partner moves from key 1 to 2 and then to 3 before the next activation
- **THEN** the proof covers a run for the targets with the keys 1 and 3 only

#### Scenario: A written field was changed

- **WHEN** a host changes a written field of an entity between two activations and the entity is left out
- **THEN** the condition of the proof fails

### Requirement: Rules that run only changed pairs are checked

For each supported pair rule that runs only the pairs of changed rows, the check SHALL find its key in the exported `where:` clause. Each key SHALL be an equality that must hold for every pair, with one side for the target and the other for the partner. The rule SHALL read only the two bindings and SHALL run each target for all its partners or for the first one. That the compiler chose the key SHALL NOT be evidence.

#### Scenario: A rule with a key

- **WHEN** a pair rule has `where: c.x == g.x` and `limit: 1 per column`, writes the column, and follows all its entries
- **THEN** the check accepts the rule

#### Scenario: A layer with a key

- **WHEN** a group has a layer that runs only the pairs of changed rows, and every layer meets its conditions
- **THEN** the check accepts every rule of the group

#### Scenario: A key that is not in the clause

- **WHEN** the exported key is not an equality of `where:`, or is only in one branch of an `or`
- **THEN** the rule is reported as not covered, and the reason names the key

#### Scenario: A side that reads both entities

- **WHEN** one side of the key reads the target and the partner
- **THEN** the rule is reported as not covered, and the reason names the key

#### Scenario: A lost entry

- **WHEN** any one entry is removed from what the rule follows
- **THEN** the check fails and names that entry

#### Scenario: A read of another entity

- **WHEN** a rule that runs only changed pairs reads a named entity or tests a relation
- **THEN** the check fails and names that read

### Requirement: Assumptions about keys are visible

The guide SHALL list as assumptions that two values that `==` accepts are equal, that both sides of a true `and` are true, and that the stored keys are those of the last activation that looked for changes.

#### Scenario: Reading the guide

- **WHEN** a reader looks up what the check of changed pairs assumes
- **THEN** the guide names these assumptions and the tests that support them

### Requirement: A recorded run covers changed pairs

The recorded run SHALL include a pair rule with a key alone and as a layer of a group. After each step the results SHALL equal those of full runs in the model, and the targets that ran SHALL be the expected ones.

#### Scenario: Each kind of change

- **WHEN** the steps move a partner, move it twice, remove the first of two partners, bring it back and change the key of a target
- **THEN** the check accepts the world after every step
- **AND** only the expected targets ran

#### Scenario: After a whole run

- **WHEN** many rows change, so the rule runs whole, and then one partner moves
- **THEN** the targets under its old key and its new key run

#### Scenario: Behind a closed gate

- **WHEN** rows change while the gate of the layer is closed, and the gate opens later
- **THEN** the check accepts the world after every step

#### Scenario: A lost change of a key

- **WHEN** the program changes the key of a partner without reporting it
- **THEN** the check rejects the run and names the step, the row and the field

### Requirement: Issued commands and events are checked

The contract check SHALL read `spawn`, `destroy`, `add`, `remove`, `set`, commands on relation rows and `emit` as steps that change no field of the running handler. It SHALL accept a contract only if the contract names each command of the body with its kind, its trait, relation or template and the fields it assigns, and each emitted event type.

#### Scenario: Declared commands and events

- **WHEN** a rule spawns a template, adds a trait to a named entity and emits an event, and its contract is the one the linked program holds
- **THEN** the check accepts the contract

#### Scenario: A lost command

- **WHEN** one command is removed from that contract
- **THEN** the check rejects the contract and names the kind and the target of the command

#### Scenario: A lost event

- **WHEN** the event is removed from that contract
- **THEN** the check rejects the contract and names the event

#### Scenario: A lost field of a command

- **WHEN** a rule sets two fields of a trait by command, and its contract names only one of them
- **THEN** the check rejects the contract and names the missing field

#### Scenario: A command in one branch

- **WHEN** a command stands in only one branch of a condition, and the contract omits it
- **THEN** the check rejects the contract

### Requirement: The data of commands and events counts as reads

What decides the entity and the data of a command or an event SHALL count as reads of the handler. The guide SHALL state that the check finds a lost event type but not a lost recipient.

#### Scenario: A read in the data

- **WHEN** a field is read only in the data of an event, and the contract omits the read
- **THEN** the check rejects the contract and names the missing read

### Requirement: Promises about the entity of a command are checked

The check SHALL decide from the body which entity a command acts on. It SHALL reject a contract that says that a command acts only on the own row, on one binding or on one named entity if the body has a command of that kind and target that can act on another entity. It SHALL reject a contract that calls an end of an added relation row sure to carry the end trait if the rule does not require that trait of the end. A contract that leaves the entity open SHALL be accepted.

#### Scenario: A false promise of the own row

- **WHEN** a rule adds a trait to an entity that it reads from a field, and its contract says that the command acts only on the own row
- **THEN** the check rejects the contract

#### Scenario: A false promise about a row end

- **WHEN** a rule adds a relation row whose end is an entity read from a field, and its contract calls that end sure
- **THEN** the check rejects the contract

#### Scenario: An open entity

- **WHEN** a rule adds a trait to its own row, and its contract says that the entity is unknown
- **THEN** the check accepts the contract

### Requirement: Declared commands and events have a proved consequence

The proofs SHALL establish, for every meaning of the operations, that commands and events of a body change no field while the handler runs, that a covered contract names each of those that any run issues, and that their entities, their data and their order depend only on what the contract lets the handler read. The program-specific decision SHALL use the same definitions as the theorems.

#### Scenario: The claim ends before the commit

- **WHEN** a contributor reads the entry for commands and events in the guide
- **THEN** it says that the result covers what a handler issues, and not what the commit does or whether two handlers conflict

### Requirement: Free row order with own-row commands has a proved condition

The proofs SHALL establish that all orders of the same distinct rows give the same traits and values when the condition for fields holds and each command adds or removes a trait of its own row. The row order check SHALL also require that the order of these commands cannot be seen: no lifecycle handler watches the trait, and the trait is neither `single` nor `Parent`. A rule that emits an event or issues any other command SHALL count as needing creation order.

#### Scenario: A marker on the own row

- **WHEN** a rule adds an ordinary trait to its own row, and no handler runs when that trait is added
- **THEN** the check reports a free order

#### Scenario: A watched trait

- **WHEN** another rule runs when that trait is added
- **THEN** the check reports creation order
- **AND** the check fails if the compiler's decision is changed to a free order

#### Scenario: A rule that emits

- **WHEN** a rule emits an event for each row, and the compiler's decision is changed to a free order
- **THEN** the check fails and names the event

### Requirement: Rules with commands or events are not skipped by proof

The check SHALL NOT accept that a rule that issues a command or an event runs only its changed rows. It SHALL report such a rule as not covered, with that reason.

#### Scenario: A rule that writes nothing but emits

- **WHEN** a rule that emits an event is given to the check as a rule that runs only changed rows
- **THEN** the check does not accept it and names the reason

### Requirement: Conflicts of commands need an order in the plan

The check SHALL decide from the contracts whether the commands of two handlers may be applied in any order. If they may not, the plan SHALL have an edge between the handlers, in the direction that the source orderings or a one-way field conflict give. The check SHALL reject a plan without this edge and name both handlers.

#### Scenario: Destroy and attach

- **WHEN** one handler destroys entities, another adds `Parent`, the source orders them, and the plan loses their edge
- **THEN** the check rejects the plan and names both handlers

#### Scenario: Different traits

- **WHEN** two handlers add different plain traits and the plan has no edge between them
- **THEN** the check accepts the plan

#### Scenario: Different fields of one trait

- **WHEN** two handlers set different fields of one trait with `set`
- **THEN** the check accepts a plan without an edge between them
- **AND** if both set the same field, it rejects that plan

### Requirement: Started handlers are part of the decision

The check SHALL find the handlers that the events and commands of each handler start, directly or through others. It SHALL find them from the contracts and triggers and SHALL NOT use the delivery edges of the compiler. Two handlers without an order SHALL NOT start handlers that conflict with each other.

#### Scenario: Two events reach writers of one field

- **WHEN** two handlers share no data, emit different events, the handlers of these events assign the same field, and the plan has no edge between the two
- **THEN** the check does not accept the plan and names the started handlers

#### Scenario: One handler is started twice

- **WHEN** two handlers without an order emit the same event, and its handler assigns a field
- **THEN** the check does not accept the plan

#### Scenario: A template starts a handler

- **WHEN** a handler spawns a template that carries the trait `T`
- **THEN** the handlers of `on added T` count as started

#### Scenario: A started handler cannot be read

- **WHEN** a handler started by one side of a pair without an order has an unsupported part, and the other side starts a handler too
- **THEN** the group is reported as unsupported with the name of the started handler

### Requirement: An accepted plan with commands has a proved consequence

The proofs SHALL establish that, in an accepted plan, every legal order of the required handlers gives the same fields, live entities, traits, values and parent links, after the dispatch and after the work that it starts. The commands of a handler MAY depend on the state, through the reads in its contract. The check SHALL use the same decision as the theorem.

#### Scenario: The data of a command depends on a field

- **WHEN** one handler writes a field that another puts into a trait that it adds, and the plan has no edge between them
- **THEN** the check rejects the plan

#### Scenario: The claim has limits

- **WHEN** a contributor reads the entry for an accepted plan with commands
- **THEN** it lists as assumptions correct contracts, the exported traits of templates and the events that the runtime consumes
- **AND** it excludes the order of new entities, relation rows, range checks and `single` traits from the claim

### Requirement: Visibility of pair bindings has a proved condition
The proofs SHALL establish, for a pass over two bindings in left-major order, that the choice of `limit: n per a` does not depend on the order of `a`, that a unique partner hides its order for a limit, and that it hides it for the whole pass when it is the right binding. They SHALL give a counterexample with the unique partner on the left.

#### Scenario: The left partner is a counterexample
- **WHEN** a contributor reads the entry for unique partners
- **THEN** it shows two orders of two parents, each with one child, that give different row lists

### Requirement: The spawn reader check covers pairs and kept rows
The check that compares the compiler with the model on spawn readers SHALL include a pair rule with a limit per each binding, a pair rule that emits, a grouped and a global count, both sides of a unique partner, and a reader of kept rows. It SHALL fail when the compiler and the model disagree.

#### Scenario: The compiler misses a pair reader
- **WHEN** the compiler accepts two unordered spawners whose entities a pair rule with `limit: 1 per log` can tell apart
- **THEN** the check fails and names that reader

### Requirement: One-pass folds have a proved condition
The proofs SHALL establish that, for matches in creation order and a filter that reads only the match, the running state of one pass before each item equals the fold over its older matches, for every step function. They SHALL establish the same for newer matches when the steps commute. They SHALL give a counterexample for a filter that reads the item and one for newer matches with steps that do not commute.

#### Scenario: A filter reads the item
- **WHEN** a contributor reads the entry for this theorem
- **THEN** it shows two items and a filter for which the running state differs from the fold

### Requirement: `older` is a proved reader of spawn order
The proofs SHALL establish that two orders of unordered spawners give the same results of `older` when no pair of bindings takes one entity from each of two swapped blocks, and SHALL give a counterexample when one does. The check that compares the compiler with the model on spawn readers SHALL include a call of `older` over one trait, one over two traits, and one with a single matching spawner.

#### Scenario: The compiler misses a call of `older`
- **WHEN** the compiler accepts two unordered spawners whose entities `older` can tell apart
- **THEN** the check fails and names that reader

### Requirement: Tree walks have a proved meaning
The proofs SHALL establish that rules which read one step along a well-founded relation have exactly one solution, and that every order which runs a target after the entities it reads computes it, also for several rules with a fixed order at each target. They SHALL give counterexamples for a read of the target itself and for reads in both directions.

#### Scenario: Reads in both directions
- **WHEN** a contributor reads the entry for this condition
- **THEN** it shows a parent and a child whose rules have no solution

### Requirement: Creation order is a proved walk order
The proofs SHALL establish that, when every parent is older than its children, creation order runs a walk down correctly, and its reverse a walk up. They SHALL give a counterexample for creation order after a reparent.

#### Scenario: A younger parent
- **WHEN** a contributor reads the entry for this condition
- **THEN** it shows a child that is older than its parent and gets a wrong value in creation order

### Requirement: The compiler's decision on walks is checked
A check SHALL compile a list of small programs and compare the compiler with the model: whether a rule or a group of rules is a walk, and its direction. The list SHALL contain at least one program for each condition of `rule-tree-walks`. The check of linked plans SHALL report a walk as outside its proof and SHALL NOT count it as covered.

#### Scenario: The compiler accepts a read between siblings
- **WHEN** the compiler accepts a pair rule that reads its own projection from a sibling
- **THEN** the check fails and names that program
