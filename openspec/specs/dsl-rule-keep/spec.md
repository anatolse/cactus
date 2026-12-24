# dsl-rule-keep Specification

## Purpose
Define kept traits: a rule names a trait that the compiler keeps on each recipient exactly while the rule's rows say so (an entity passing `where:`, a pair binding with a matching row, or a reduced group whose condition holds), so entering and leaving a fact (a state, a contact, a zone, a range) become ordinary `on added` / `on removed` triggers.

## Requirements

### Requirement: Keep clause shape

A rule SHALL accept one `keep` clause in one of the following forms:
- On a unary `each:` rule without `reduce:`: `keep T`, with no `on`.
- On a pair rule without `reduce:`: `keep T on b`, where `b` is one of its pair bindings.
- On a pair rule with `reduce per b:`: `keep T on b`, where `b` is the `per` binding, optionally followed by `if condition`.
- On a pair rule without `reduce:` whose two bindings are entity bindings: `keep R(a, b)`, where `R` is a relation and `a`, `b` are the two bindings (`dsl-relations`).
- On a pair rule with `reduce per b:`: `keep R(b, t)` or `keep R(t, b)`, where `t` is a `best` reducer of the rule, with no `if` (`dsl-relations`, "Reduced relation keeps follow the winner").
- On an unreduced unary row, mixed entity/row or two-row domain: `keep R(k1, k2)`, with the direct output keys and uniform field scope specified by "Relation row queries project kept pairs" in `dsl-relations`.

`T` SHALL be a durable trait declared in the same module as the rule, with no `persist` fields and not a state variant. `R` SHALL be a relation declared in the same module as the rule, or a relation of an imported module that its declaring module does not keep and that marks no end `one`. A linked program SHALL have at most one keeper per relation, and no rule other than its keeper, in any module, SHALL `add` or `remove` rows of a relation kept from another module; the linker SHALL report either conflict. The clause body SHALL assign zero or more fields of `T` or `R` from pure expressions; every field it leaves out SHALL take its declared default, and a field with no default SHALL be assigned. On a unary rule the expressions read the rule's filter traits and aliases, constants and named entity fields. On an unreduced pair rule keeping a trait they read only `b`, constants and named entity fields. On an entity-only relation keep they read both bindings, constants and named entity fields. On a row-domain projected relation keep they read only constants and named entity fields, with no domain binding or filter alias references. On a reduced rule, keeping a trait or a relation, they read the aggregates, `b`, constants and named entity fields. A condition SHALL be a pure `bool` over the same scope as the fields. `keep` is recognized contextually at the rule-clause position.

The compiler SHALL reject, with a source-located error, `keep` on selectionless, globally reduced and extern rules, and trait keeps on row-domain rules; `on` on a unary rule; a pair keep of a trait without `on`; a binding other than the `per` binding on a reduced rule; `keep R(...)` on a unary entity rule; `keep R(...)` on a reduced rule unless one argument is the `per` binding and the other a `best` reducer; `keep R(...)` whose arguments are not valid direct keys for its form; `if` on a unary, unreduced pair or relation keep; a field read outside the form's scope; and a field or condition whose type does not match. A read of the non-recipient binding on an unreduced pair keep of a trait SHALL be reported with help that suggests `reduce per` and `best(...)`.

#### Scenario: Valid keep clause
- **WHEN** a rule over `pairs: body, lava` uses `reduce per body:` with `n = count()` and declares `keep InLava on body:` with `zones = n`
- **THEN** compilation accepts it

#### Scenario: Wrong binding
- **WHEN** a rule with `reduce per body:` declares `keep InLava on lava:`
- **THEN** the compiler reports a source-located error naming the `per` binding

#### Scenario: Eliminated binding read
- **WHEN** a keep field expression on a reduced rule reads the eliminated `lava` binding
- **THEN** the compiler reports a source-located error

#### Scenario: Unary keep
- **WHEN** a rule with `each: Health as hp` and `where: hp.current < 30.0` declares `keep LowHealth`
- **THEN** compilation accepts it

#### Scenario: Unary keep names a recipient
- **WHEN** a unary rule declares `keep LowHealth on self`
- **THEN** the compiler reports an error at `on self` whose help says to remove it

#### Scenario: Unreduced rule
- **WHEN** a rule over `pairs: player, hurtbox` without `reduce:` declares `keep Caught on player`
- **THEN** compilation accepts it

#### Scenario: Unreduced pair keep without a recipient
- **WHEN** a pair rule without `reduce:` declares `keep Caught`
- **THEN** the compiler reports an error asking to name a pair binding with `on`

#### Scenario: Unreduced pair keep reads the other binding
- **WHEN** an unreduced pair keep on `player` assigns a field from `hurtbox[Hurtbox].damage`
- **THEN** the compiler reports a source-located error whose help suggests `reduce per player:` with `best(hurtbox, by = ...)`

#### Scenario: Condition on a reduced keep
- **WHEN** a rule with `reduce per owner:` and `n = count()` declares `keep EmptyInventory on owner if n == 0`
- **THEN** compilation accepts it

#### Scenario: Condition outside the reduced form
- **WHEN** a unary or unreduced pair keep declares `if` a condition
- **THEN** the compiler reports an error at the condition whose help says to use `where:`

#### Scenario: Invalid condition
- **WHEN** a keep condition has a type other than `bool`, or is impure
- **THEN** the compiler reports a source-located error

#### Scenario: Trait restrictions in every form
- **WHEN** a unary, unreduced pair or reduced keep names a state variant, a trait with `persist` fields, or a trait from another module
- **THEN** the compiler rejects it

#### Scenario: Relation keep
- **WHEN** a pair rule over `a` and `b` without `reduce:` declares `keep Walk(a, b):` with `cost = 1.0`
- **THEN** compilation accepts it

#### Scenario: Relation keep with other arguments
- **WHEN** a pair rule over `a` and `b` declares `keep Walk(a, a)`
- **THEN** the compiler reports that the arguments must be the rule's two bindings

#### Scenario: Reduced relation keep of the winner
- **WHEN** a rule with `reduce per player:` and `top = best(point, by = point[Checkpoint].order)` declares `keep AtCheckpoint(player, top)`
- **THEN** compilation accepts it

#### Scenario: Relation keep on a reduced rule
- **WHEN** a rule with `reduce per a:` declares `keep Walk(a, b)`
- **THEN** the compiler reports a source-located error that a reduced relation keep needs the `per` binding and a `best` reducer

#### Scenario: Keep an imported relation
- **WHEN** a game module's pair rule declares `keep visibility.HiddenIn(marker, port)` and `std.render.visibility` keeps no `HiddenIn`
- **THEN** compilation accepts it, and the linked `HiddenIn` is kept by that rule

#### Scenario: Imported relation already kept
- **WHEN** a rule keeps an imported relation that its own module keeps, or that marks an end `one`
- **THEN** the compiler reports a source-located error

#### Scenario: Two modules keep one imported relation
- **WHEN** two linked modules each keep the same imported relation, or one keeps it and another adds its rows
- **THEN** the linker reports an error naming the relation and both rules

#### Scenario: Projected relation keep over rows
- **WHEN** a valid unreduced row query declares `keep Frontier(owner.to, step.to)` in a phase group
- **THEN** compilation accepts the relation projection without making the rows trait recipients

#### Scenario: Trait keep remains invalid on rows
- **WHEN** a row-domain rule tries to keep a trait on a row endpoint
- **THEN** compilation rejects it and does not grant endpoint trait access

### Requirement: Kept trait presence follows rows

At each run of a keep rule, the rule SHALL compute which recipients carry `T`:
- Unary form: every entity of the rule's domain that passes `where:`.
- Unreduced pair form: every entity of `b`'s membership with at least one row after `where:`.
- Reduced form without a condition: every group with at least one row after `where:`.
- Reduced form with a condition: every live group, including a group with no rows, whose condition is true.

Each such recipient SHALL carry `T` after the activation commit, with every assigned field set to this run's value ("A kept value is projected onto its clamped bounds" for a clamped field), except a recipient whose value fails its range check ("A kept value out of range leaves its recipient unchanged") or whose clamped bounds cross. Every other carrier of `T`, including an entity that has left the domain or `b`'s membership, SHALL lose `T` at the commit. Adding and removing `T` SHALL happen at the activation commit, like `add` and `remove`, and SHALL fire `on added T` and `on removed T` triggers. Rewriting fields of a `T` that stays present SHALL fire no trigger. Changes SHALL be applied in creation order of the recipients.

#### Scenario: Enter fires once
- **WHEN** a body starts touching one lava zone and stays three ticks
- **THEN** `on added InLava` fires once, after the first tick's commit

#### Scenario: Overlapping zones
- **WHEN** a body in zone A also enters zone B, then leaves A while still in B
- **THEN** no trigger fires, and `InLava.zones` reads 1, then 2, then 1

#### Scenario: Exit carries the last value
- **WHEN** a body leaves its last lava zone
- **THEN** `on removed InLava as old` fires once with `old.zones` equal to the last kept value

#### Scenario: Zone destroyed
- **WHEN** the only zone a body touches is destroyed
- **THEN** the next run removes `InLava` from the body and `on removed InLava` fires

#### Scenario: Body leaves the binding
- **WHEN** a body loses a trait the `per` binding requires while it carries `InLava`
- **THEN** the next run removes `InLava` from it

#### Scenario: Kept entity destroyed
- **WHEN** an entity carrying a kept trait is destroyed
- **THEN** no trigger fires for it

#### Scenario: Unary fact follows where
- **WHEN** an entity's `Health.current` drops below 30 and later rises above it, under `keep LowHealth` with `where: hp.current < 30.0`
- **THEN** `LowHealth` is added at the commit of the first run below 30 and removed at the commit of the first run above it

#### Scenario: Unary entity leaves the domain
- **WHEN** an entity carrying `LowHealth` loses `Health`
- **THEN** the next run removes `LowHealth` from it

#### Scenario: Two witnesses give one fact
- **WHEN** a player touches two hurtboxes under `keep Caught on player`, then stops touching one of them
- **THEN** `on added Caught` fires once and no trigger fires when one hurtbox is left

#### Scenario: Unreduced pair fact ends with the last witness
- **WHEN** a player stops touching its last hurtbox
- **THEN** the next run removes `Caught` and `on removed Caught` fires

#### Scenario: Condition keeps an empty group
- **WHEN** an inventory owner has no items under `keep EmptyInventory on owner if n == 0`
- **THEN** `EmptyInventory` is present after the commit
- **AND** after the owner's first item appears, the next run removes it

#### Scenario: Threshold condition
- **WHEN** a unit has two allies in range, then three, under `keep Supported on unit if n >= 3`
- **THEN** `Supported` is absent with two and added at the commit of the run with three

#### Scenario: All conditions false
- **WHEN** every group's condition is false while earlier carriers exist
- **THEN** the run removes `T` from every carrier

### Requirement: A kept value out of range leaves its recipient unchanged
When `T` has a ranged field, a keep run SHALL check the value of each recipient as `add T:` does (`dsl-ranged-let-fields`), at the position of the keep's commands. A recipient whose value fails SHALL stay as it was: a carrier keeps its earlier value, and any other entity does not get `T`. No trigger SHALL fire for it, and the other recipients SHALL NOT be affected.

#### Scenario: A carrier keeps its earlier value
- **WHEN** `keep Level: value = u.n` runs with `u.n == 3` and then with `u.n == 4`, and `value` has the range `range(0, 4)`
- **THEN** `Level.value` stays 3, and no trigger fires

#### Scenario: A newcomer out of range gets no trait
- **WHEN** a recipient that does not carry `Level` gets the value 9
- **THEN** it does not carry `Level` after the commit, and `on added Level` does not fire

#### Scenario: A value back in range is written
- **WHEN** a recipient's value failed in one run and is 2 in the next
- **THEN** the recipient carries `Level` with `value == 2` after that commit

#### Scenario: A row that ends still removes the trait
- **WHEN** a carrier's last value failed and in the next run it is no recipient
- **THEN** it loses `Level`, and `on removed Level` binds the last value it held

#### Scenario: A destroyed container leaves kept values
- **WHEN** a carrier's value is ranged against a volume, the volume is destroyed, and the next run gives the same value
- **THEN** the carrier keeps its value, whether or not the backend evaluates it again

#### Scenario: A recipient that returns is checked again
- **WHEN** a carrier's value is ranged against a volume, the carrier stops being a recipient and loses the trait, the volume is destroyed, and a later run gives the same value
- **THEN** the entity does not get the trait, and `on added` does not fire

#### Scenario: A container spawned in the same activation counts
- **WHEN** a handler that runs before the keep spawns a volume and stores its handle, and the keep gives a value ranged against that volume and inside it
- **THEN** the recipient carries the trait after that commit

### Requirement: A failed kept value is reported when it is evaluated
The runtime SHALL report each failed range check of a value that a keep run evaluates, with the trait, the field, the value and the range. A run or a recipient that a backend does not evaluate again, because nothing it reads changed, SHALL report nothing.

#### Scenario: A lasting fault on a still tick
- **WHEN** a recipient's value failed in one run, and in the next activation the backend skips the run because nothing the keep reads changed
- **THEN** no new fault is reported, and the world is the same as after a full run

### Requirement: Keep rules run on phase activations only

A keep rule SHALL run once per activation of the phase of its `group:`. A keep rule with no `group:` SHALL be rejected with a diagnostic suggesting a `group:`. A keep rule SHALL declare no handler: every handler, whatever its trigger, SHALL be rejected with a source-located error whose help says to move the body to another rule and react with `on added T` / `on removed T` or a filter on `T`. A keep rule SHALL NOT declare `order by:` or `limit:`; each SHALL be rejected with a source-located error that says the clause has no effect on `keep T` and suggests narrowing rows with `where:` or storing `best(...)` in a kept field. When `when:` is false, the rule SHALL NOT run and every kept trait SHALL keep its presence and values. A rendered frame with zero activations of the phase SHALL change nothing.

#### Scenario: Handler-less keep rule
- **WHEN** a keep rule declares `group: physics.contacts` and no handler
- **THEN** it runs once per `fixed_tick` in that group's place

#### Scenario: Missing phase
- **WHEN** a keep rule has no `group:`
- **THEN** the compiler reports an error that suggests adding a `group:`

#### Scenario: Keep rule with a handler
- **WHEN** a keep rule declares `on fixed_tick:` or `on added InLava:`
- **THEN** the compiler reports an error at the handler that names `InLava` and suggests moving the body to another rule

#### Scenario: Keep rule with order by or limit
- **WHEN** a keep rule declares `order by:` or `limit:`
- **THEN** the compiler reports an error at that clause saying it has no effect on the kept trait

#### Scenario: Paused by when
- **WHEN** a keep rule's `when:` is false while a body carries its kept trait and then leaves the zone
- **THEN** the trait stays present until `when:` is true again and the rule runs

### Requirement: Only the keep rule changes a kept trait

A program SHALL have at most one `keep` clause per trait. Every other write to a kept trait SHALL be rejected at compile time: direct field assignment, `set`, `add`, `remove`, `project`, and spawning or declaring an entity with it. Reading a kept trait, filtering on it and reacting with `on added` / `on removed` SHALL be allowed.

#### Scenario: Two keep rules
- **WHEN** two rules both declare `keep InLava on ...`
- **THEN** the compiler reports an error naming both rules

#### Scenario: Manual add
- **WHEN** a handler writes `add InLava`
- **THEN** the compiler reports that `InLava` is kept by `TouchLava`

#### Scenario: Read is allowed
- **WHEN** a rule filters on `InLava as lava` and reads `lava.dps`
- **THEN** compilation accepts it

### Requirement: Keep rules don't depend on themselves

A keep rule depends on another keep rule when any of its clauses reads the trait or relation the other keeps: a domain filter (`each:`, `without:`, a pair binding's traits), a row binding, a relation test, `where:`, a reducer input, a field value, the condition, or `when:`, including named entity reads. These dependencies SHALL form no cycle across the linked program. A keep rule that reads its own kept trait or relation SHALL count as a cycle. Each cycle SHALL be reported as a compile error that names every keep rule in it with its source location. This enforces determinacy of a kept trait or relation as a function of other data.

#### Scenario: Keeper reads its own trait
- **WHEN** a unary rule with `without: Lit` declares `keep Lit`
- **THEN** the compiler reports an error that names the rule and says it reads its own kept trait `Lit`

#### Scenario: Two keepers read each other
- **WHEN** rule `AFact` keeps `A` and filters `without: B`, and rule `BFact` keeps `B` and filters on `A`
- **THEN** the compiler reports one error naming `AFact` and `BFact`

#### Scenario: Chain is accepted
- **WHEN** `LowHealthFact` keeps `LowHealth` from `Health`, and `CanEscapeFact` keeps `CanEscape` and filters on `LowHealth`
- **THEN** compilation accepts both

#### Scenario: Cycle across modules
- **WHEN** a keep rule in one module reads a trait kept in an imported module whose keeper reads the first rule's trait
- **THEN** the two modules import each other, and the compiler reports the import cycle

#### Scenario: Relation keeper tests its own relation
- **WHEN** a rule declares `keep Reach(a, b)` with `where: Reach(a, _) or a == b`
- **THEN** the compiler reports an error that the rule reads its own kept relation `Reach`

#### Scenario: Trait kept from a relation
- **WHEN** `WalkLinks` keeps `Walk`, and `Connected` keeps a trait with `where: Walk(heart, t)`
- **THEN** compilation accepts both

### Requirement: Keep dependencies pass through derived relations
A keep rule that reads a derived relation SHALL depend on every keep rule that keeps one of the relations it is derived from, directly or through other derived relations. These dependencies SHALL take part in the existing cycle check, and a cycle through a derived relation SHALL be reported like any other keep cycle.

#### Scenario: Keeper reads the closure of its own relation
- **WHEN** `WalkLinks` keeps `Walk` and also tests `Reach(a, b)` where `Reach = closure(Walk)`
- **THEN** the compiler reports a cycle that names `WalkLinks`

#### Scenario: Chain through a closure
- **WHEN** `WalkLinks` keeps `Walk`, and `Connected` keeps a trait from `Reach(heart, t)` where `Reach = closure(Walk)`
- **THEN** compilation accepts both, and when both run in one phase `Connected` follows the `Walk` rows that `WalkLinks` committed in the same activation, as it would by testing `Walk` itself

### Requirement: Dependent keep rules read the current activation
Within one phase, the *depth* of a keep rule SHALL be 0 when it depends on no keep rule of that phase, and otherwise one more than the greatest depth among the keep rules of that phase it depends on, with dependencies as defined by "Keep rules don't depend on themselves" and "Keep dependencies pass through derived relations".

A keep rule of depth 0 SHALL run in its group's place, as before. A keep rule of depth `d >= 1` SHALL run in commit round `d` of the same activation, after that round's commands are applied and before that round's lifecycle deliveries, and SHALL read the presence, field values and rows that the keep rules it depends on produced in this activation. Its own changes SHALL be applied in the next commit round, where their `on added` and `on removed` triggers fire. Keep rules of one round SHALL run in a fixed order that does not depend on declaration or link order. The `group:` of a keep rule of depth one or more SHALL still name its phase.

A dependency on a keep rule of another phase SHALL NOT add depth: the rule reads what that keeper last committed. When a keeper's `when:` is false it does not run, its rows stay, and the rules that depend on it SHALL run and read those rows.

#### Scenario: A chain settles in one activation
- **WHEN** `AnchoredFact` keeps `Anchored` from `Bedrock`, `HeldFact` keeps `Held(m, root)` over roots with `Anchored`, and `FloatingFact` keeps `Floating` where `not Held(self, _)`, all in one phase, and the world starts with every cell joined to bedrock
- **THEN** after the first activation no cell carries `Floating`, and `on added Floating` has fired for no cell

#### Scenario: Depth follows the longest path
- **WHEN** `C` depends on `A` and on `B`, and `B` depends on `A`
- **THEN** `A` has depth 0, `B` depth 1 and `C` depth 2

#### Scenario: Triggers of a dependent fact fire in the same activation
- **WHEN** a change makes `LowHealth` appear on an entity and `CanEscapeFact` filters on `LowHealth`
- **THEN** `on added CanEscape` fires in the activation in which `LowHealth` was computed

#### Scenario: Dependency across phases
- **WHEN** `A` is kept in a `fixed_tick` group and `B`, in a `tick` group, filters on `A`
- **THEN** `B` has depth 0 and reads the `A` that the last `fixed_tick` activation committed

#### Scenario: A gated keeper
- **WHEN** `A`'s `when:` is false in an activation and `B` depends on `A`
- **THEN** `A`'s rows stay as they were and `B` runs against them

#### Scenario: Each keep rule still runs once
- **WHEN** a phase with a chain of three keep rules is activated once
- **THEN** each of the three rules runs exactly once

### Requirement: Incremental evaluation is unobservable
However a backend evaluates a keep rule, the result of each run SHALL equal the result of evaluating the rule over the whole world: the same kept traits with the same field values, the same relation rows with the same values and positions, and the same `on added` / `on removed` deliveries in the same order. A skipped run SHALL leave everything as the previous run left it. The repository SHALL provide a test build mode that evaluates every keep run both incrementally and fully and fails on any difference, naming the rule and the first differing row.

#### Scenario: Delta and full agree on rows
- **WHEN** a pair keep is evaluated incrementally after two entities moved
- **THEN** its rows, their values and their positions equal those of a full evaluation of the same run

#### Scenario: Delivery order is unchanged
- **WHEN** an incremental run adds `Caught` to two entities created in the order B, A
- **THEN** `on added Caught` is delivered in the order a full evaluation would deliver it

#### Scenario: Last witness leaves
- **WHEN** a row-domain relation keep has two witnesses for one row and both disappear in one tick
- **THEN** the row is removed at that keeper's commit, as in a full evaluation

#### Scenario: Check mode catches a stale keep
- **WHEN** the check mode runs and an incremental run misses a changed row
- **THEN** the test fails and names the keep rule and the row

### Requirement: A keep run is one creation-ordered sequence of commands
A run of a trait keep SHALL be equivalent to one pass, in creation order, over its recipients and the carriers of `T`, issuing at the rule's position among the activation's commands `add T` with this run's values for each recipient and `remove T` for each other carrier. Additions, rewrites and removals SHALL form that one sequence, and the run's `on added T` and `on removed T` occurrences SHALL be delivered in it.

#### Scenario: An exit and an entry in one run follow creation order
- **GIVEN** `keep LowHealth`, an `on added LowHealth` handler that emits `Note(kind = 1)`, an `on removed LowHealth` handler that emits `Note(kind = 2)`, and an `on Note` handler that sets `seq = seq * 10 + kind` from `seq = 1`
- **WHEN** in one run an older entity rises above 30 and a newer one drops below it
- **THEN** `seq` is `121`: the older entity's removal is delivered before the newer one's addition

#### Scenario: A rewrite fires nothing
- **WHEN** a carrier stays in the fact and its kept field changes
- **THEN** its field holds this run's value after the commit and no trigger fires for it

### Requirement: A kept value is projected onto its clamped bounds
When `T` has a clamped field, a keep run SHALL project the value of each recipient as `add T:` does (`dsl-clamped-fields`), whether or not the recipient already carries `T`. Bounds SHALL be read from the same run's value. When they give `min > max`, that recipient SHALL stay as it was, no trigger SHALL fire for it, the runtime SHALL report a fault that names the trait and the field, and the other recipients SHALL NOT be affected.

#### Scenario: A carrier's value is moved to the bound
- **WHEN** `keep Heat: level = u.n` runs with `u.n == 3` and then with `u.n == 7`, and `level` declares `clamped(min = 0, max = 4)`
- **THEN** `Heat.level` is 3 and then 4, and no trigger fires in the second run

#### Scenario: A newcomer's value is moved to the bound
- **WHEN** a recipient that does not carry `Heat` gets the value -2
- **THEN** it carries `Heat` with `level == 0`, and `on added Heat` binds 0

#### Scenario: Bounds kept in the same run
- **WHEN** a keep gives `cap = 5` and `fill = 9` to a carrier that holds `cap == 10`, and `fill` declares `clamped(max = cap)`
- **THEN** the carrier holds `cap == 5` and `fill == 5`

#### Scenario: Crossed bounds leave a carrier unchanged
- **WHEN** a keep gives `lo = 5` and `hi = 1` to a carrier, and a field declares `clamped(min = lo, max = hi)`
- **THEN** the carrier keeps its earlier values, no trigger fires, and the runtime reports the trait and the field

#### Scenario: Skipping a projected value is unobservable
- **WHEN** a kept value was moved to a bound, and in the next activation nothing the keep reads changed
- **THEN** the world is the same whether or not the backend evaluates the run again
