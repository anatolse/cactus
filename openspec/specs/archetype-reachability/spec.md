# archetype-reachability Specification

## Purpose
Derive, from the whole linked program, which trait sets entities can actually have, and use that fact to reject declarations that can never take effect and spawn orders that a program could observe without defining them.

## Requirements

### Requirement: Reachable archetypes are a least fixpoint over trait sets
The compiler SHALL compute, for every linked program, the set of reachable archetypes: the trait sets that some entity can carry at some point while the program runs. It SHALL be the least set that:

- contains the trait set of every named entity and every load-time entity created from a module, scene or data file, including every descendant of a hierarchical declaration with its generated `Parent` relation;
- contains the flattened trait set of every template named by a reachable `spawn`, including its descendants;
- contains every entity a stdlib function creates natively when a reachable handler calls it (the editor's `spawn_template` can spawn any `pub template`);
- is closed under every `add`, `remove`, state variant swap, state removal and `project` that a reachable handler can apply to an entity of that archetype.

A handler is reachable when its rule domain matches a reachable archetype (or it has no domain, or it is a global `reduce:`, which runs once even over an empty domain) and its trigger has a producer. `destroy` fires no lifecycle trigger, so it produces no `on removed`. Projected traits SHALL count as members of the archetype they overlay, because rule filters match them.

The computation SHALL terminate for every program, because the traits of a program are finite. The result SHALL depend only on resolved canonical identities, never on source spelling, import aliases, file order or module link order.

#### Scenario: Template and add make two archetypes
- **WHEN** a program spawns template `Enemy` with traits `{Position, Health}` and a rule `each: Health` runs `add Dying`
- **THEN** the reachable set contains `{Position, Health}` and `{Position, Health, Dying}`

#### Scenario: State swap replaces the variant
- **WHEN** a template starts in `Door.Closed` and a rule `each: Door.Closed` runs `add Door.Open`
- **THEN** the reachable set contains the archetype with `Door.Open` and without `Door.Closed`, and no archetype carries both variants

#### Scenario: Entities created by stdlib native code are reachable
- **WHEN** a reachable handler calls the editor's `spawn_template`
- **THEN** the reachable set contains the trait set of every `pub template` of the program

#### Scenario: Result is independent of declaration and link order
- **WHEN** the same program is linked with its modules in a different order, or its rules reordered within a file
- **THEN** the reachable set is identical

### Requirement: Unknown targets are approximated soundly
Where program text does not determine which entities a structural operation reaches, the analysis SHALL assume it can reach every reachable archetype, so the reachable set is never smaller than what the program can create at runtime. This SHALL apply to:

- `add`, `remove` or `project` whose target is an `entity_id` value that is not the rule's own entity, a pair binding, a named entity, or the result of a `spawn` in the same handler;
- commands declared by an `extern rule` contract, whose targets are chosen by host code.

When the target is the rule's own entity, a pair binding, or a named entity, the operation SHALL apply only to the archetypes that target can have.

#### Scenario: Add to an unknown entity reaches every archetype
- **WHEN** a handler runs `add Frozen to f.target` and `f.target` is an `entity_id` field
- **THEN** every reachable archetype also appears with `Frozen` added

#### Scenario: Add to a pair binding stays within that binding's domain
- **WHEN** a pair rule binds `b: Crate` and runs `add Broken to b`
- **THEN** `Broken` is added only to reachable archetypes that carry `Crate`

#### Scenario: Extern commands are approximated
- **WHEN** an `extern rule` contract declares `add Selected`
- **THEN** every reachable archetype also appears with `Selected` added

### Requirement: A rule domain that matches nothing is a compile error
The compiler SHALL report an error when a rule's domain matches no reachable archetype. A unary domain matches an archetype that contains every `each:` trait and no `without:` trait. A pair domain matches when each binding's traits match some reachable archetype. The diagnostic SHALL name the rule, the domain, and the reason: either the traits never appear together on any reachable archetype, or the domain contradicts itself.

A domain that contradicts itself SHALL be an error in every module: it requires and excludes the same trait, or it requires two variants of one state. A domain that is only unreached in this program SHALL be an error in non-stdlib modules. In stdlib modules it SHALL NOT be an error; the rule is recorded as unreachable instead.

#### Scenario: Traits that never meet
- **WHEN** a user rule declares `each: Player, Bullet` and no reachable archetype carries both
- **THEN** compilation fails with an error at the rule naming `Player` and `Bullet`

#### Scenario: Self-contradictory domain is rejected anywhere
- **WHEN** a rule, in any module, declares `each: Door.Open, Door.Closed`
- **THEN** compilation fails because one entity can hold only one variant of `Door`

#### Scenario: Unused stdlib rule is not an error
- **WHEN** a program imports `std.physics` and no reachable archetype carries `RigidBody`
- **THEN** compilation succeeds and the stdlib rule over `RigidBody` is recorded as unreachable

#### Scenario: A reached domain compiles
- **WHEN** a rule declares `each: Health` and a reachable archetype carries `Health`
- **THEN** no reachability error is reported for that rule

### Requirement: A `without:` trait that can never be present is a compile error
The compiler SHALL report an error, in non-stdlib modules, when a `without:` trait appears on no reachable archetype that also matches the rule's `each:` traits, since the filter can never exclude anything. The diagnostic SHALL name the rule and the trait.

#### Scenario: Dead exclusion
- **WHEN** a user rule declares `each: Enemy` and `without: Frozen`, and no reachable archetype carries both `Enemy` and `Frozen`
- **THEN** compilation fails with an error naming `Frozen` as a filter that excludes nothing

#### Scenario: Live exclusion
- **WHEN** some reachable archetype carries both `Enemy` and `Frozen`
- **THEN** the `without: Frozen` filter compiles

### Requirement: Named access to a trait the entity can never carry is a compile error
The compiler SHALL report an error, in non-stdlib modules, when a named field access `Name[Trait].field`, in a `when:` clause or a handler body, names a trait that no reachable archetype of entity `Name` carries. The diagnostic SHALL name the entity and the trait.

#### Scenario: Named entity never gets the trait
- **WHEN** a rule declares `when: Game[Match].over` and entity `Game` never carries `Match`
- **THEN** compilation fails with an error naming `Game` and `Match`

### Requirement: Observable spawn order must be defined
Two handlers that can run in one activation and both spawn entities SHALL have a defined order when their creation order is observable. A schedule path, an event-flow path or a later commit round defines it; a lifecycle handler runs after every phase or host-event handler of its activation. Otherwise compilation SHALL fail, naming both spawners and the rule that observes the order, and suggesting an `after:` in either direction. When the order is not observable, the backend MAY use any order.

#### Scenario: Two spawners feed a limit
- **WHEN** two unordered handlers of one activation spawn `Coin` and `Gem`, both carrying `Pickup`, and a rule `each: Pickup` uses `limit: 1`
- **THEN** compilation fails naming both spawners and the `limit:` rule

#### Scenario: Order fixed by after
- **WHEN** the same program adds `after:` from one spawner to the other
- **THEN** the program compiles

#### Scenario: Order not observable
- **WHEN** two unordered handlers spawn `Coin` and `Gem`, and every rule that matches both only uses commuting writes on each row
- **THEN** the program compiles

#### Scenario: A first-match query observes the order
- **WHEN** two unordered handlers spawn `Coin` and `Gem`, both with a collider, and a handler keeps the hit of `physics.query_cast_nearest(self, delta, MASK, self)`
- **THEN** compilation fails naming both spawners and the handler that calls the query

#### Scenario: A list query observes the order
- **WHEN** the only reader keeps the last contact of `physics.query_overlap_all(self, MASK, self)`
- **THEN** compilation fails naming both spawners and the reader

#### Scenario: Draw order observes the order
- **WHEN** two unordered handlers spawn two templates with `std.ui.Node`, and the only reader calls `std.ui.stacking_order`
- **THEN** compilation fails naming both spawners and the reader

#### Scenario: Counting does not observe the order
- **WHEN** the only reader of both spawns is a pair rule over `log: Log` and `item: Pickup` that writes `n = count()` of `reduce per log` to `log`
- **THEN** the program compiles

#### Scenario: The query cannot match both
- **WHEN** only one of the two spawned templates carries `std.ui.Node`
- **THEN** a call of `std.ui.stacking_order` does not make their order observable

### Requirement: The reachable set is part of the compiled program
The linked program SHALL record the reachable archetypes and the set of unreachable stdlib rules, so a backend can read them without recomputing. A backend MAY use them for storage layout, view specialization and dropping unreachable rules; doing so SHALL NOT change any observable behavior.

#### Scenario: Backend reads the reachable set
- **WHEN** a program is linked
- **THEN** the linked program lists every reachable archetype by canonical trait identities

#### Scenario: Unreachable stdlib rule is dropped
- **WHEN** a stdlib rule is recorded as unreachable
- **THEN** the backend may omit it, and the program behaves the same as if it were emitted

### Requirement: Widening loses precision within one origin only
When the abstract entities pass the bound, the analysis SHALL make a non-state trait free only within one origin: one named entity, load-time entity, template root or descendant, or native creation. Entities of other origins SHALL keep their exact trait sets. A trait added or removed through an unknown target SHALL stay free in every origin.

#### Scenario: A widened cell trait does not reach markers
- **GIVEN** cells from one origin gain so many independent traits that the bound is passed, and `Heart` is made free among them
- **WHEN** a template `Marker` never matches a domain that adds `Heart`
- **THEN** no reachable trait set of `Marker` may carry `Heart`, and a writer over `{Heart, Model}` may not share a target with a writer over `{Marker, Model}`

#### Scenario: Unknown targets stay global
- **WHEN** a handler runs `add Frozen to f.target` and `f.target` is an `entity_id` field
- **THEN** `Frozen` may be carried by every reachable trait set of every origin

#### Scenario: The choice is deterministic
- **WHEN** the same program is analyzed twice, or linked with its modules in another order
- **THEN** the same traits are made free in the same origins, and the reachable trait sets are identical

### Requirement: Widening needs no restart
Making a trait free during the fixpoint SHALL give the same reachable trait sets, reachable handlers and gained or lost traits as an analysis that starts with the same traits free in the same origins. The analysis SHALL check the bound after each handler's changes, so the abstract entities never pass the bound by more than one handler's changes before a trait is made free.

#### Scenario: Same result as a fresh run
- **GIVEN** a program whose analysis makes `B` free in origin `O` during the fixpoint
- **WHEN** the same program is analyzed with `B` free in `O` from the start and no bound
- **THEN** both give the same reachable trait sets and the same reachable handlers

#### Scenario: One handler cannot run far past the bound
- **WHEN** one sweep of handlers would grow the abstract entities from below the bound to many times the bound
- **THEN** a trait is made free right after the handler that passed the bound, before the next handler runs

### Requirement: Each reachable trait set records its free traits
The linked program SHALL record, for every reachable trait set, the traits that its entities may carry or lack because they are free in its origin or free everywhere. A trait set SHALL match a domain when it carries or may carry every required trait and carries no excluded trait.

#### Scenario: A backend reads free traits per set
- **WHEN** a program widens `Tile` in the cell origin only
- **THEN** the recorded trait sets of that origin list `Tile` as free, and the trait sets of other origins do not

#### Scenario: Matching uses the set's own free traits
- **WHEN** a rule requires `{Tile, Marker}`, `Tile` is free only in the cell origin, and only the `Marker` template carries `Marker`
- **THEN** no reachable trait set matches the rule, and the rule is reported as unreached

### Requirement: Pair rules observe spawn order through each binding
The spawn-order check SHALL decide for each binding of a pair rule whether the rule's result can depend on the creation order of the entities it matches. It SHALL treat the filter of such a binding as the domain of an observer. A tie between equal `order by:` or `best` keys SHALL NOT count.

#### Scenario: A limit per one binding sees the other
- **WHEN** two unordered handlers spawn `Coin` and `Gem`, both carrying `Pickup`, and a rule over `log: Log` and `item: Pickup` has `limit: 1 per log` and no `order by:`
- **THEN** compilation fails naming both spawners and that rule

#### Scenario: A limit does not see its own binding
- **WHEN** the same handlers spawn entities, and the only reader is a rule over `item: Pickup` and `log: Log` that has `limit: 1 per item` and writes only a field of `item`
- **THEN** the program compiles

#### Scenario: Emitting for each pair sees both bindings
- **WHEN** a rule over `log: Log` and `item: Pickup` without `reduce:` emits an event for each pair
- **THEN** compilation fails naming both spawners and that rule

#### Scenario: Ordering the spawners fixes the program
- **WHEN** a rejected program adds `after:` from one spawner to the other
- **THEN** it compiles

### Requirement: Reductions hide the order of the rows they fold
For a rule with `reduce per b:`, only `b` SHALL be able to observe spawn order. For a rule with `reduce:` and no `per`, no binding SHALL. A `float` or `color` `product` is the exception: the rows it folds SHALL count as observed, because it rounds after each step.

#### Scenario: Counting partners hides their order
- **WHEN** the only reader of two unordered spawners is a rule with `reduce per log:` and `n = count()` that emits an event to `log`
- **THEN** the program compiles

#### Scenario: Groups are seen in order
- **WHEN** both spawners create `item` entities, and a rule with `reduce per item:` emits an event for each group
- **THEN** compilation fails naming both spawners and that rule

#### Scenario: A global count of an each rule hides the order
- **WHEN** the only reader is a rule `each: Pickup` with `reduce:` and `n = count()` that writes `Book[Log].n`
- **THEN** the program compiles

#### Scenario: A float product sees the order
- **WHEN** the only reader is a rule with `reduce per log:` and a `float` `product` over the spawned entities
- **THEN** compilation fails naming both spawners and that rule

### Requirement: A binding fixed by the other binding hides its order
When a top-level conjunct of `where:` equates a binding `b` itself with an expression that does not read `b`, each entity of the other binding `a` has at most one partner. A `limit:` per `a` SHALL then not observe the order of `b`. If `a` is the left binding, the rule SHALL NOT observe the order of `b` in any way.

#### Scenario: A child joined with its parent
- **WHEN** both spawners create units, and a rule over `bar: Bar` and `unit: Unit` has `where: link.parent == unit` and `limit: 1 per bar`, where `link` is the `Parent` of `bar`
- **THEN** the units do not make that rule an observer

#### Scenario: The fixed binding on the left stays visible
- **WHEN** both spawners create units, and a rule over `unit: Unit` and `bar: Bar` with `where: link.parent == unit` emits an event for each pair
- **THEN** compilation fails naming both spawners and that rule

### Requirement: Kept relation rows carry spawn order
When a rule can observe the order of the rows of a relation, and a rule keeps that relation from pairs of entities, the check SHALL treat the bindings of the keep rule as domains of the observing rule. This SHALL hold through any chain of relations kept from other relations.

#### Scenario: A limit over kept rows
- **WHEN** a rule keeps `Near(item, log)` for the items of two unordered spawners, and another rule `each: Near as r` has `limit: 1` and no `order by:`
- **THEN** compilation fails naming both spawners and the rule with the `limit:`

#### Scenario: Kept rows that are only tested
- **WHEN** the only use of `Near` is the test `Near(item, log)` in the `where:` of a rule that writes only fields of `item` with `limit: 1 per item`
- **THEN** the program compiles

### Requirement: A grouped reduction is reachable through its group
The pair domain of a `reduce per` rule SHALL match when its group binding matches a reachable archetype, whether or not the other binding does, because the rule also runs for a group without rows. The compiler SHALL still reject the rule when no reachable archetype matches the group binding.

#### Scenario: A grouped reduction that creates its own partners
- **WHEN** a rule over `unit: Unit` and `bar: Bar` with `reduce per unit: bars = count()` spawns the only template that carries `Bar` when `bars` is 0, and an archetype with `Unit` is reachable
- **THEN** the program compiles and the archetype with `Bar` is reachable

#### Scenario: A grouped reduction without a group
- **WHEN** a rule over `unit: Unit` and `bar: Bar` uses `reduce per unit:` and no reachable archetype carries `Unit`
- **THEN** compilation fails with an error that names the binding `unit`

### Requirement: `older` observes spawn order
A rule that calls `older` on its two pair bindings SHALL count as a reader of spawn order. For two spawners without an order between them, as "Observable spawn order must be defined" describes, their order SHALL be observable when one binding can match an entity of the first spawner and the other binding an entity of the second. The diagnostic SHALL be the one of that requirement, and it SHALL name the rule that calls `older`.

#### Scenario: Two spawners feed `older`
- **WHEN** two unordered handlers of one activation spawn `Coin` and `Gem`, both carrying `Pickup`, and a rule over `a: Pickup` and `b: Pickup` has `where: older(a, b)` and writes a count per `b`
- **THEN** compilation fails and names both spawners and that rule

#### Scenario: Bindings of different traits
- **WHEN** one handler spawns only entities with `Coin`, an unordered one only entities with `Gem`, and a rule over `c: Coin` and `g: Gem` has `where: older(c, g)`
- **THEN** compilation fails, although no binding matches entities of both spawners

#### Scenario: Ordered spawners
- **WHEN** one of the two spawners declares `after:` the other
- **THEN** the program compiles

#### Scenario: Only one spawner matches
- **WHEN** no entity of the second spawner can match either binding
- **THEN** the call does not make their order observable

### Requirement: Observers of spawn order
The creation order of two spawners is observable when reachable archetypes descended from the templates of each:
- match the domain of one rule whose result changes when its rows are permuted; or
- carry the traits that a native function declares for the entities it visits, when a reachable handler calls it and its result is ordered by creation or breaks ties by creation.

A rule that only counts its rows SHALL NOT be an observer.

#### Scenario: A rule that only counts
- **WHEN** the only reader of both spawns folds `n = count()`
- **THEN** the two spawners need no order
