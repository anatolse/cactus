# dsl-relations Specification

## Purpose

Define named binary relations between entities: their declaration, row identity and lifetime, kept and stored relations, `one` ends and the compile-time proof that keeps them, row bindings, and relation tests in `where:`.

## Requirements

### Requirement: Relation declaration

A module SHALL accept a top-level declaration `[pub] relation R:` whose body declares, in this order, a `from:` end, a `to:` end, and zero or more fields. Each end SHALL name exactly one durable trait, optionally followed by the contextual word `one`. A field SHALL use the trait field grammar with `let` only. A `var` field SHALL be rejected with help that says to replace the row with `add R(a, b):`. A `persist` modifier on a relation field SHALL be rejected. A missing end, a second `from:` or `to:`, an end that names a state variant, a projected trait or more than one trait, and a relation name that clashes with another declaration in the module SHALL be source-located compile errors. `relation` SHALL be a keyword. `one` SHALL be contextual at end positions only.

```ebnf
relation_decl = [ "pub" ] "relation" IDENTIFIER ":" NEWLINE INDENT
                "from" ":" dotted_name [ "one" ] NEWLINE
                "to" ":" dotted_name [ "one" ] NEWLINE
                { field_decl }
                DEDENT ;
```

#### Scenario: Many-to-many relation with a field
- **WHEN** a module declares `relation Walk:` with `from: Tile`, `to: Tile` and `let cost: float = 1.0`
- **THEN** compilation accepts it

#### Scenario: One-to-one relation
- **WHEN** a module declares `relation Claim:` with `from: Robot one` and `to: DigTask one`
- **THEN** compilation accepts it

#### Scenario: Var field is rejected
- **WHEN** a relation declares `var cost: float = 1.0`
- **THEN** the compiler reports an error at the field whose help says to replace the row with `add R(a, b):`

#### Scenario: Missing end
- **WHEN** a relation declares `from: Tile` and no `to:`
- **THEN** the compiler reports a source-located error naming the missing `to:` end

#### Scenario: Imported end trait
- **WHEN** a relation declares `from: tf.WorldTransform` through an import alias
- **THEN** the end resolves to the canonical imported trait

### Requirement: A row is identified by its pair of ends

A relation SHALL be a set of rows. A row SHALL be identified by its ordered pair `(from, to)` of entities, so a relation holds at most one row per pair. A row SHALL have no entity identity of its own: it carries no traits, receives no events and cannot be a `spawn`, `destroy` or `emit` target. A row with `from == to` SHALL be allowed. Rows SHALL be ordered by row creation: the commit position of the command or keep run that created the row.

#### Scenario: A second add of the same pair replaces the row
- **WHEN** one round adds `Walk(a, b):` with `cost = 1.0` and a later round adds `Walk(a, b):` with `cost = 3.0`
- **THEN** `Walk` holds one row `(a, b)` with `cost = 3.0`, and its creation position is unchanged

#### Scenario: Reverse pair is a different row
- **WHEN** a program adds `Walk(a, b)` and `Walk(b, a)`
- **THEN** `Walk` holds two rows

#### Scenario: Self row
- **WHEN** a program adds `Walk(a, a)`
- **THEN** `Walk` holds the row `(a, a)`

### Requirement: A row lives only while both ends are valid

A row SHALL be removed when its `from` or `to` entity is destroyed, or loses the trait its end names. The removal SHALL happen at the commit, at the position of the command that destroyed the entity or removed the trait. No relation row SHALL ever refer to a destroyed entity, or to an entity without its end trait.

#### Scenario: Destroying an end removes its rows
- **WHEN** a commit destroys tile `b` while `Walk` holds `(a, b)` and `(b, c)`
- **THEN** after that commit `Walk` holds neither row

#### Scenario: Losing the end trait removes the row
- **WHEN** a commit removes `DigTask` from `t` while `Claim` holds `(r, t)`
- **THEN** after that commit `Claim` holds no row for `t`, and `r` can claim again

#### Scenario: Earlier tuples see the old rows
- **WHEN** a handler destroys tile `b` and a later handler in the same activation tests `Walk(a, b)`
- **THEN** the later handler's test is true, because the destroy applies at the commit

### Requirement: A relation is kept or stored

A relation that a `keep R(...)` clause names SHALL be a kept relation. Every other relation SHALL be a stored relation. A program SHALL have at most one `keep` clause per relation; a second one SHALL be an error that names both rules. `add R` and `remove R` of a kept relation SHALL be compile errors that name its keep rule. A kept relation SHALL NOT mark an end `one`, except the end that the `per` binding fills in a reduced relation keep ("Reduced relation keeps follow the winner"). Any other kept `one` end SHALL be an error whose help says to store the relation, or to keep it from `reduce per` with `best(...)`.

#### Scenario: Add of a kept relation
- **WHEN** `WalkLinks` keeps `Walk` and a handler writes `add Walk(a, b)`
- **THEN** the compiler reports that `Walk` is kept by `WalkLinks`

#### Scenario: Two keepers
- **WHEN** two rules both declare `keep Walk(a, b)`
- **THEN** the compiler reports an error naming both rules

#### Scenario: One end on a kept relation
- **WHEN** a relation with `from: Robot one` is named by an unreduced `keep` clause
- **THEN** the compiler reports an error at `one` whose help suggests storing the relation or a reduced `best` keep

#### Scenario: One end filled by the per binding
- **WHEN** `AtCheckpoint` has `from: Player one` and is kept by `keep AtCheckpoint(player, top)` on a rule with `reduce per player:`
- **THEN** compilation accepts it

#### Scenario: One end filled by the winner
- **WHEN** `AtCheckpoint` has `to: Checkpoint one` and is kept by `keep AtCheckpoint(player, top)` on a rule with `reduce per player:`
- **THEN** the compiler reports an error at `one`, because two players can share a winner

### Requirement: Kept relation rows follow the rule's tuples

`keep R(a, b)` SHALL be accepted on an entity-only `pairs:` rule without `reduce:`, where `a` and `b` are the rule's two entity bindings in either order. An unreduced unary row, mixed entity/row or two-row domain SHALL additionally accept the direct-key projection form defined by "Relation row queries project kept pairs". The binding passed for `from` SHALL select `R`'s `from` end trait, and the binding passed for `to` SHALL select its `to` end trait. The clause body SHALL assign zero or more fields of `R` from pure expressions over both bindings, constants and named entity fields. A field it leaves out SHALL take its declared default, and a field with no default SHALL be assigned. At each run of the entity-only form, `R` SHALL hold exactly one row per tuple that passes `where:`, with that tuple's field values. The row-domain projection form SHALL instead hold exactly the distinct output pairs supported by passing tuples, with its uniform field values. Rows SHALL be added, updated and removed at the run's commit. Kept relations SHALL follow the same run, `when:`, `group:` and no-handler rules as kept traits (`dsl-rule-keep`).

#### Scenario: Rows track the where: clause
- **WHEN** `WalkLinks` keeps `Walk(a, b)` where `a` and `b` are adjacent floor tiles, and a tile next to `a` becomes floor
- **THEN** after the next run `Walk` holds a row from `a` to the new floor tile and from it to `a`

#### Scenario: Field from both bindings
- **WHEN** `keep Walk(a, b):` assigns `cost = a[Tile].height + b[Tile].height`
- **THEN** compilation accepts it, and each row's `cost` comes from its own tuple

#### Scenario: Binding lacks the end trait
- **WHEN** `Walk` has `from: Tile` and the rule's binding `a` selects only `Floor`
- **THEN** the compiler reports that `a` must select `Tile` to be the `from` end of `Walk`

#### Scenario: Paused keeper
- **WHEN** a kept relation's rule has `when:` false for a run
- **THEN** every row and its field values stay as they were

#### Scenario: A row query keeps projected endpoints
- **WHEN** a bounded join of ownership and walk rows projects the owning player and unowned destination into a kept relation
- **THEN** each supported player/destination pair is present once after the keeper commits

### Requirement: Stored relation commands

A handler SHALL accept `add R(x, y)`, optionally with a field block, and `remove R(x, y)` on a stored relation. `x` and `y` SHALL be `entity_id` expressions. In `remove`, either argument MAY be `_`, which matches any entity. These SHALL be structural commands that apply at the activation commit in command order, like `add T` and `remove T`. At its position in the commit:
- `add` SHALL create the row, or replace the field values of an existing row. Fields the block leaves out SHALL take their defaults.
- `add` SHALL do nothing when either end is stale or does not carry its end trait.
- `remove` SHALL delete every matching row, and do nothing when none match.

#### Scenario: Add then remove in one round
- **WHEN** one handler adds `Claim(r, t)` and a later handler in the same activation removes `Claim(r, t)`
- **THEN** after the commit `Claim` holds no row `(r, t)`

#### Scenario: Wildcard remove
- **WHEN** a handler writes `remove Claim(robot, _)`
- **THEN** every `Claim` row with `from == robot` is removed at the commit

#### Scenario: Add with a stale end
- **WHEN** a handler adds `Claim(r, t)` and `t` is destroyed earlier in the same commit
- **THEN** the add does nothing

#### Scenario: Wildcard in add
- **WHEN** a handler writes `add Claim(robot, _)`
- **THEN** the compiler reports a source-located error that `_` is allowed only in `remove` and in tests

### Requirement: `one` ends are proved at compile time

An end marked `one` SHALL hold at most one row per entity on that end, in every committed state. The compiler SHALL accept an `add R(x, y)` of a relation with a `one` end only when it can prove that the add keeps the limit. For each `one` end, with `e` the argument at that end, all of the following SHALL hold:
- `e` is `self` of a unary entity rule, an entity pair binding that the rule's `limit:` provably limits to one, or a direct row endpoint exactly matching a partition key whose count is provably one (`dsl-rule-limit`). Equality predicates or computed endpoint expressions SHALL NOT substitute for an exact key match.
- The other argument is an entity pair binding, a direct endpoint of a bound relation row, `self` of a unary entity rule, a named entity, or a constant expression. Existing relation endpoint type checks SHALL still apply.
- The handler's trigger is a phase, so the handler runs once per activation.
- The rule's `where:` contains, as a top-level conjunct, the test that `e` has no row on that end: `not R(e, _)` for `from`, `not R(_, e)` for `to`.
- No other handler in the program that runs in the same phase contains an `add R`.

Any other `add R` of such a relation SHALL be a source-located compile error that names the end and the first condition that fails, with help that shows the proven form. Restore SHALL reject a document that breaks a `one` end (`world-persistence`).

#### Scenario: Proven claim
- **WHEN** a `pairs:` rule over `robot` and `task` declares `limit: 1 per robot, 1 per task`, `where: not Claim(robot, _)` and `not Claim(_, task)`, and an `on fixed_tick:` handler that adds `Claim(robot, task)`
- **THEN** compilation accepts it

#### Scenario: Missing limit
- **WHEN** the same rule declares only `limit: 1 per robot`
- **THEN** the compiler reports an error that the `to` end of `Claim` is `one` and `task` is not limited to one

#### Scenario: Missing existence test
- **WHEN** the rule omits `not Claim(robot, _)`
- **THEN** the compiler reports an error that names `not Claim(robot, _)` as the missing `where:` test

#### Scenario: Event-triggered add
- **WHEN** an `on OrderGiven:` handler adds `Claim(robot, task)`
- **THEN** the compiler reports an error that the handler can run more than once per activation, with help that suggests recording the order as a trait and claiming in a phase rule

#### Scenario: Two adders in one phase
- **WHEN** two rules in the `fixed_tick` phase both add `Claim`
- **THEN** the compiler reports an error naming both rules

#### Scenario: Unary owner
- **WHEN** relation `Owns` has `to: Room one`, and a unary `fixed_tick` rule over rooms with `where: not Owns(_, self)` adds `Owns(Player, self)`
- **THEN** compilation accepts it

#### Scenario: Proven row-endpoint claim
- **WHEN** a phase rule over `Candidate as c` declares `limit: 1 per c.from, 1 per c.to`, top-level `not Claim(c.from, _)` and `not Claim(_, c.to)`, and adds `Claim(c.from, c.to)`, with compatible end types and no second adder in that phase
- **THEN** compilation accepts the claim

#### Scenario: Endpoint proof must match the written end
- **WHEN** a rule limits `c.from` but writes a different endpoint to a `one` end without that endpoint being limited to one
- **THEN** compilation rejects the write and names the missing endpoint proof

#### Scenario: Endpoint allocation preserves the other proof checks
- **WHEN** an endpoint-limited claim lacks an empty-end test, runs on an ordinary event, or has another adder in its phase
- **THEN** compilation rejects it using the applicable existing proof condition

#### Scenario: Exact endpoint keys do not grant equality inference
- **WHEN** a rule limits `a.from` and writes `b.from` to a `one` end, with only `a.from == b.from` as justification
- **THEN** compilation rejects that write unless `b.from` independently has an accepted proof

### Requirement: Relation rows as rule bindings

A rule SHALL bind relation rows in two places:
- A `pairs:` binding whose only entry is a relation name, `r: R`.
- A unary `each:` with exactly one relation entry and an alias, `each: R as r`, and no `without:`.

A row binding SHALL expose `r.from` and `r.to` as `entity_id` values and `r.<field>` for each field. It SHALL be read-only, and it SHALL NOT be used with brackets, as a command or `emit` target, or in `reduce:` or a trait `keep`. An endpoint SHALL accept brackets that name the declared trait of that end: `r.from[F].g` and `r.to[T].g`, where `F` and `T` are the relation's `from` and `to` traits, SHALL read field `g` of the entity on that end, wherever `r.<field>` may be read. For a derived relation both ends name the end trait of the relation it is derived from. Any other trait in the brackets SHALL be a source-located error that names the end's trait and suggests joining the entity in `pairs:`, and any write through an endpoint SHALL be a source-located error. The read SHALL enter the handler's contract as a read of that trait's field on another entity. Direct-key relation projection SHALL be the permitted keep form on a row domain, as defined by "Relation row queries project kept pairs". A rule SHALL have at most two row bindings, both in the existing two-binding `pairs:` form. A pair with two row bindings SHALL meet "Two relation rows join by their endpoints". Stored and kept row domains SHALL use row creation order; derived row domains SHALL use their declared endpoint creation order. A unary row domain SHALL accept `where:`, `order by:`, a global or direct-endpoint `limit:` and `when:`.

#### Scenario: Row joined to an entity
- **WHEN** a pair rule binds `w: Walker` and `r: Route` with `where: r.from == w[Walker].tile`
- **THEN** compilation accepts it, and each handler run sees one walker and one matching row

#### Scenario: Unary row domain
- **WHEN** a rule declares `each: Claim as claim` and its handler emits `Done to claim.from`
- **THEN** the handler runs once per `Claim` row in row creation order

#### Scenario: Write to a row field
- **WHEN** a handler assigns `r.cost = 2.0`
- **THEN** the compiler reports that relation rows are read-only, with help that suggests `add R(a, b):`

#### Scenario: Two row bindings
- **WHEN** a pair rule binds `r1: Walk` and `r2: Door` with the top-level predicate `r1.to == r2.from`
- **THEN** compilation accepts it and runs only tuples whose named endpoints are equal

#### Scenario: Reading the end's declared trait
- **WHEN** `MaySee` declares `from: Watcher` and `to: Target`, and a pair rule over `s: MaySee` and `lamp: Lamp` declares `where: s.from[Watcher].range > lamp[Lamp].power`
- **THEN** compilation accepts it, and each tuple compares the range of the row's watcher with the lamp

#### Scenario: Another trait through an end
- **WHEN** the same rule reads `s.from[Health].hp`
- **THEN** the compiler reports an error that names `Watcher` as the trait of that end and suggests a `pairs:` binding

#### Scenario: Write through an end
- **WHEN** a handler assigns `s.to[Target].loud = 0.0`
- **THEN** the compiler reports that an endpoint is read-only

#### Scenario: End of a derived row
- **WHEN** `Route = shortest(Walk, by = cost)`, `Walk` joins `Tile` to `Tile`, and a rule reads `route.to[Tile].x`
- **THEN** compilation accepts it

#### Scenario: Row as a trait namespace
- **WHEN** a handler reads `r[Tile].x`
- **THEN** the compiler reports that `r` is a relation row, with help that suggests joining a `Tile` binding on `r.from`

A row SHALL remain read-only under endpoint limits. Direct endpoint partitioning SHALL NOT make the row an entity binding or grant any access through its endpoints beyond the read of the end's declared trait.

#### Scenario: Unary scored rows allocate by both endpoints
- **WHEN** a unary relation-row rule orders by its distance field and limits both direct endpoints
- **THEN** the row rule selects candidates using the endpoint allocation semantics of `dsl-rule-limit`

### Requirement: Relation tests in `where:`

`R(x, y)` SHALL be a pure `bool` expression that is true when `R` holds the row `(x, y)` in the snapshot of the current pass. Either argument MAY be `_`, which matches any entity. `R(_, _)` SHALL be rejected. A relation test SHALL be allowed in `where:` and `when:` only. Elsewhere it SHALL be a source-located error that suggests moving it into `where:`. Tests SHALL see rows as of the start of the pass; commands queued during the pass SHALL NOT change them. `not R(...)`, `and` and `or` SHALL compose relation tests as union, intersection and difference.

#### Scenario: Union of two relations
- **WHEN** a keep rule for `Passable(a, b)` declares `where: Walk(a, b) or Bridge(a, b)`
- **THEN** `Passable` holds a row for each pair linked by either relation

#### Scenario: Inverse
- **WHEN** a rule tests `Walk(b, a)` for bindings `a` and `b`
- **THEN** the test is true when `Walk` holds the row `(b, a)`

#### Scenario: Test in a handler body
- **WHEN** a handler writes `if Claim(robot, task):`
- **THEN** the compiler reports an error that suggests moving the test into `where:`

#### Scenario: Both wildcards
- **WHEN** a predicate tests `Claim(_, _)`
- **THEN** the compiler reports a source-located error

#### Scenario: Test sees the pass snapshot
- **WHEN** an early tuple in a pass adds `Claim(r, t)` and a later tuple tests `Claim(r, _)`
- **THEN** the later test is false

### Requirement: Derived relation declarations
A module SHALL accept `[pub] relation N = closure(R)`, `[pub] relation N = shortest(R, by = f)` and `[pub] relation N = components(R)`, where `R` is a relation visible in the module. `R`'s `from` and `to` ends SHALL name the same trait. Otherwise the declaration is a compile error that names both traits. `N` SHALL be a derived relation whose ends both name that trait. A derived relation SHALL be read-only: `keep N`, `add N` and `remove N` SHALL be compile errors. It SHALL take part in tests and row bindings like any relation, except as limited below. `R` MAY itself be a derived relation.

```ebnf
derived_relation = [ "pub" ] "relation" IDENTIFIER "=" derived_form NEWLINE ;
derived_form     = "closure" "(" dotted_name ")"
                 | "shortest" "(" dotted_name "," "by" "=" IDENTIFIER ")"
                 | "components" "(" dotted_name ")" ;
```

#### Scenario: Closure of a kept relation
- **WHEN** a module declares `relation Reach = closure(Walk)` and `Walk` has `from: Tile` and `to: Tile`
- **THEN** compilation accepts it, and `Reach` has ends `Tile` and `Tile`

#### Scenario: Ends differ
- **WHEN** `Claim` has `from: Robot` and `to: DigTask`, and a module declares `relation C = closure(Claim)`
- **THEN** the compiler reports that `closure` needs one trait on both ends, naming `Robot` and `DigTask`

#### Scenario: Writing a derived relation
- **WHEN** a handler writes `add Reach(a, b)`
- **THEN** the compiler reports that `Reach` is derived from `Walk` and is read-only

### Requirement: Closure rows are reachability
`closure(R)` SHALL hold the row `(a, b)` exactly when there are rows `(a, x1), (x1, x2), …, (xk, b)` of `R` with `k ≥ 0`, or when `b` is `a` and `a` carries `R`'s end trait. Every entity that carries the end trait SHALL therefore reach itself, with or without rows.

#### Scenario: Chain
- **WHEN** `Walk` holds `(a, b)` and `(b, c)`
- **THEN** `Reach` holds `(a, b)`, `(b, c)`, `(a, c)`, `(a, a)`, `(b, b)` and `(c, c)`, and not `(c, a)`

#### Scenario: Reflexive without rows
- **WHEN** `a` carries `Walk`'s end trait and has no `Walk` rows
- **THEN** `Reach(a, a)` is true

#### Scenario: Not reflexive
- **WHEN** `x` does not carry `Walk`'s end trait
- **THEN** `Reach(x, x)` is false

#### Scenario: Territory connected to the heart
- **WHEN** a keep rule over `heart` and `t` declares `where: Reach(heart, t)` and `keep Connected on t`
- **THEN** the heart and exactly the tiles linked to it by `Walk` chains carry `Connected`

#### Scenario: A node on a cycle
- **WHEN** a rule tests `Walk(a, n) and Reach(n, a)` and `Walk` holds `(a, b)` and `(b, a)`
- **THEN** the test is true for `a`, and false for a node with no chain back to itself

### Requirement: Shortest rows carry the first step and the cost
In `shortest(R, by = f)`, `f` SHALL be an `int` field of `R`. A row's cost SHALL be `f`, or `0` when `f` is negative. The cost of a chain SHALL be the exact sum of its rows' costs. `shortest(R, by = f)` SHALL hold the row `(a, b)` for every `b ≠ a` that a chain leads to whose cost is at most `2147483647`, with fields:
- `distance: int`, the least cost of such a chain;
- `next: entity_id`, the second entity of a least-cost chain. When several least-cost chains have different second entities, `next` SHALL be the one with the lowest creation order.

`shortest` SHALL hold no `(a, a)` row, unlike `closure` and `components`: the empty path has no second entity for `next`, so a missing route from `a` to its own goal means it has arrived.

#### Scenario: Cheapest step
- **WHEN** `Walk` links `a→b` (cost 1), `b→d` (cost 1), `a→c` (cost 1) and `c→d` (cost 5)
- **THEN** `Route` holds `(a, d)` with `distance = 2` and `next = b`

#### Scenario: Tie by creation order
- **WHEN** two chains from `a` to `d` cost the same, one through `b` and one through `c`, and `b` was created before `c`
- **THEN** `Route(a, d).next` is `b`, as seen through a row binding

#### Scenario: Unreachable goal
- **WHEN** no chain leads from `a` to `d`
- **THEN** `Route` has no row `(a, d)`, and a rule joining a walker at `a` with goal `d` runs no tuple for it

#### Scenario: Arrived walker
- **WHEN** a walker's position and goal are the same tile
- **THEN** `Route` has no row for it, and a rule joining the walker with its route runs no tuple for it

#### Scenario: Float cost field
- **WHEN** a module declares `shortest(Walk, by = cost)` and `cost` is a `float`
- **THEN** the compiler reports that `by` needs an `int` field, with help that says to scale costs to integers

### Requirement: Components map every member to its oldest member
`components(R)` SHALL treat `R`'s rows as two-way links over the entities that carry `R`'s end trait. It SHALL hold one row `(m, root)` for every such entity `m`, where `root` is the member of `m`'s connected group with the lowest creation order. An entity with no rows SHALL be its own group. The `from` end SHALL be `one`.

#### Scenario: Two rooms
- **WHEN** lair tiles form two groups with no link between them
- **THEN** every tile's `Room` row points to the oldest tile of its own group

#### Scenario: Merge keeps the older name
- **WHEN** a new link joins a group whose oldest tile is `t3` with a group whose oldest tile is `t9`, and `t3` is older
- **THEN** every tile of both groups maps to `t3`

#### Scenario: Split
- **WHEN** removing a tile splits a group with root `t3` into a part that holds `t3` and a part whose oldest tile is `t7`
- **THEN** the first part maps to `t3` and the second to `t7`

#### Scenario: Lone tile
- **WHEN** a lair tile has no `SameRoom` rows
- **THEN** `Room` holds `(tile, tile)`

### Requirement: Derived relations are current, unsaved and bounded

A derived relation SHALL be read as a function of `R`'s rows in the same snapshot that the reading pass sees for `R`. It SHALL NOT be saved, and SHALL be correct immediately after restore. A row binding of a `closure` or `shortest` relation SHALL require a top-level `where:` conjunct that equates `r.from` or `r.to` with an expression that does not read that binding. Either equality orientation SHALL be accepted. In a two-row join, dependencies between such endpoint expressions SHALL admit an evaluation order starting with a stored relation, a kept relation, a `components` relation, or a derived binding whose endpoint expression reads neither row binding. A `closure` or `shortest` binding SHALL become available only after every row binding read by its chosen endpoint expression is available. A rule with no such evaluation order SHALL be rejected with a diagnostic naming the unanchored bindings and asking for an independently fixed endpoint. `components` row bindings and every relation test SHALL have no endpoint-fixing requirement. Derived rows SHALL be ordered by the creation order of their `from` end, then of their `to` end.

#### Scenario: Seen in the same pass as its source
- **WHEN** a keep run adds `Walk(b, c)` and a later activation's rule tests `Reach(a, c)` while `Walk` holds `(a, b)`
- **THEN** the test is true in that later activation

#### Scenario: Unbounded row binding
- **WHEN** a rule declares `each: Reach as r` with no equality on `r.from` or `r.to`
- **THEN** the compiler reports an error with help that says to fix one end by equality

#### Scenario: After restore
- **WHEN** a world with stored links is restored
- **THEN** the first pass that reads their closure sees the restored links' reachability

#### Scenario: Stored location anchors a shortest route
- **WHEN** a rule joins `place: Located` to `route: Route`, where `Located` is stored, with `route.from == place.to` and `route.to == Goal`
- **THEN** the rule is accepted, and each tuple exposes the location row and the matching route's `distance` and `next`

#### Scenario: The derived binding is authored first
- **WHEN** the same rule lists `route: Route` before `place: Located`
- **THEN** it is accepted and uses route-major logical order even if locating candidates starts from `Located`

#### Scenario: Two derived bindings have an anchor
- **WHEN** a rule joins two closure bindings `a` and `b` with `a.from == Origin` and `a.to == b.from`
- **THEN** it is accepted, because `Origin` bounds `a` and each available `a` row bounds `b`

#### Scenario: Two derived bindings have only a circular bound
- **WHEN** two shortest bindings have only `a.to == b.from` and neither has an endpoint fixed independently of the other
- **THEN** compilation reports the unanchored bindings instead of expanding all derived rows

### Requirement: Two relation rows join by their endpoints

A `pairs:` rule whose two bindings name relation rows SHALL contain at least one top-level conjunct of the form `a.<end> == b.<end>`, where each `<end>` is `from` or `to` and `a` and `b` are the two different binding names. The equality SHALL be recognized in either orientation and within top-level `and` chains, ignoring parentheses. An equality only under `or` or `not`, a row-field equality, or an equality of one binding with itself SHALL NOT satisfy this requirement. Other pure predicates SHALL remain permitted and SHALL filter candidates normally. Both bindings SHALL support stored, kept and derived relations, subject to derived bounds, including two aliases of the same relation. No extra join annotation or clause SHALL be required.

#### Scenario: All endpoint orientations
- **WHEN** rules join `a.from` to `b.from`, `a.from` to `b.to`, `a.to` to `b.from`, or `a.to` to `b.to`
- **THEN** each rule is accepted and selects exactly its matching row pairs

#### Scenario: No endpoint join
- **WHEN** a two-row rule has no endpoint equality, or only `a.cost == b.cost`
- **THEN** compilation reports that a two-row pair needs a top-level endpoint equality and shows an example using its binding names

#### Scenario: A disjunction does not bound the join
- **WHEN** the only endpoint equality is inside `a.to == b.from or a.from == b.to`
- **THEN** the rule is rejected with the endpoint-join diagnostic

#### Scenario: Several predicates match one tuple
- **WHEN** a row pair satisfies two endpoint equalities and additional field predicates
- **THEN** the handler runs once for that ordered row pair

#### Scenario: Self-join
- **WHEN** both bindings name the same relation under different names
- **THEN** same-row and reversed-role tuples are permitted when they pass `where:`, and each ordered row pair runs once

### Requirement: Joined row passes preserve order and activation timing

A two-row pass SHALL read the row membership and row values of both relations from the current pass snapshot. Its logical tuple order SHALL be the left row domain's order followed by the right row domain's order for each left row. `where:` SHALL filter this product, `order by:` SHALL sort surviving tuples with ties preserving logical order, and a global `limit:` SHALL select from that filtered and ordered sequence. Changing the physical lookup direction SHALL NOT change the selected tuples or their order. Queued changes to either relation or its ends SHALL become visible only at the normal commit and subsequent pass snapshots.

Two-row rules SHALL retain all existing row restrictions: no row writes, trait access through an endpoint expression, row reductions, row-domain trait keeps, `without:`, lifecycle handlers, `self`, or `limit:` parts keyed by a bare row. A direct row endpoint SHALL support a capacity partition and a static-one proof only through its own endpoint key (`dsl-rule-limit`); it SHALL NOT become an entity binding or gain trait writability. A two-row pass SHALL run for phase occurrences and untargeted ordinary events. A targeted occurrence SHALL select no tuples, because neither binding supplies an entity recipient; emitting an event to a row endpoint SHALL remain valid.

#### Scenario: Lookup direction preserves observed order
- **WHEN** stored rows were created in an order different from their endpoint entity order and the physical plan probes the authored left relation
- **THEN** emitted occurrences still follow left-row-major, then right-row order

#### Scenario: Sorting and a global limit
- **WHEN** a joined pass declares `order by: route.distance asc` and `limit: 2`, and several tuples tie
- **THEN** the two lowest-distance tuples run, with ties resolved by the original logical tuple order

#### Scenario: Mutation during a joined pass
- **WHEN** the first tuple queues a row replacement, removal, or endpoint destruction affecting a later tuple
- **THEN** that later tuple still reads its snapshot rows, and the next pass observes the committed change

#### Scenario: Endpoint targeting remains explicit
- **WHEN** a phase-driven join emits `Step to place.from` and a unary entity rule handles `Step`
- **THEN** the unary rule receives the occurrence for that entity; the joined pass is not an implicit receiver for events targeted to that endpoint

#### Scenario: A row endpoint grants no one-end proof
- **WHEN** a joined pass tries to add a `one` relation using `place.from` as the one-end argument without the existing accepted proof
- **THEN** compilation rejects the command with the existing one-end diagnostic

#### Scenario: Existing unsupported row clauses remain errors
- **WHEN** a joined rule declares `reduce:`, a trait `keep`, or `limit: 1 per place`
- **THEN** compilation reports the applicable row-domain restriction instead of treating a row as an entity, while valid direct endpoint keys remain accepted

A valid projected relation keeper SHALL use phase-group scheduling instead of a handler and SHALL retain the snapshot and logical source order of its row query. It SHALL keep no implicit entity recipient and SHALL NOT enable endpoint trait access.

#### Scenario: Projection has no event handler
- **WHEN** a two-row projection keeper declares a phase group and no handler
- **THEN** it runs on that group's phase and commits projected membership at the normal boundary

### Requirement: Relation row queries project kept pairs
An unreduced unary row rule or pair rule containing at least one row binding SHALL accept `keep R(k1, k2)`, where R is a kept relation, each key is a direct declared row endpoint (`r.from` or `r.to`) or an entity binding of a mixed pair, and at least one key is a row endpoint. Both keys SHALL be permitted to refer to one row, including the same endpoint twice when endpoint traits fit. Output endpoint types SHALL be checked from source relation declarations or entity filters against the target relation's declared end traits; unknown or narrower runtime traits SHALL NOT be assumed. Bare rows, row fields, nested paths, arbitrary expressions and undeclared keys SHALL be rejected with source-located diagnostics.

The output membership SHALL equal the distinct pairs obtained by projecting the passing snapshot tuples. Multiple witnesses SHALL produce one pair. Removing one witness SHALL preserve a pair supported by another; removing the final witness SHALL remove it on the next keeper commit. Existing pairs SHALL retain their row creation position. New pairs SHALL be created in the order of their first witness in logical domain order, independent of physical lookup direction. A pair removed and later recreated SHALL receive a new row creation position.

The new form's fields SHALL use defaults or pure expressions that reference no domain binding or its filter aliases. Constants and named entity field reads SHALL be accepted under existing purity and type rules. Witness-dependent payload expressions SHALL be rejected even when a particular query happens to have no duplicate pairs. Existing entity-only relation keeps SHALL retain their field scopes. A required field with no default and no valid assignment SHALL remain an error.

Every existing relation-keep restriction SHALL remain in force except the explicitly extended domains and keys: a phase group is required; handlers, `reduce:`, `on`, `if`, `order by:` and `limit:` are rejected; imported-relation ownership, one keeper, no stored writers and no kept `one` ends still apply. Existing endpoint join equalities and bounds on derived row inputs SHALL remain required. All source rows, derived sources, predicates, field expressions and `when:` SHALL participate in read contracts and keeper cycle analysis. Source rows SHALL remain read-only. A false `when:` or an inactive phase SHALL preserve output membership and values. Projected kept rows SHALL be unsaved and rebuilt by their first scheduled run after restore.

#### Scenario: Frontier has several witnesses
- **WHEN** two tiles owned by one player each have a walk link to the same unowned floor tile, and a keeper projects player and destination
- **THEN** the frontier holds exactly one row for that player and destination

#### Scenario: A frontier witness disappears
- **WHEN** one of those two ownership or walk rows is removed
- **THEN** the frontier row remains after its keeper runs
- **AND** removing the last supporting witness removes that row after the next keeper commit

#### Scenario: Unary inverse projection
- **WHEN** a unary row rule binds `each: Walk as edge` and keeps `Reverse(edge.to, edge.from)` with compatible end traits
- **THEN** the output contains exactly the reversed input pairs

#### Scenario: Mixed entity and row projection
- **WHEN** a mixed entity/row rule projects its entity binding and a compatible direct row endpoint
- **THEN** the filtered distinct output pairs are kept

#### Scenario: Same endpoint in both output roles
- **WHEN** a unary row keeper projects `edge.from` to both compatible output ends
- **THEN** each supported source entity has one reflexive output row

#### Scenario: Output type mismatch
- **WHEN** an output expects Player but its key is an endpoint declared as Tile
- **THEN** compilation rejects the key instead of assuming an additional runtime trait

#### Scenario: Uniform fields
- **WHEN** a projected relation keeper assigns `cost = 1` and a field from a named entity, with no domain references
- **THEN** compilation accepts the assignments and all witnesses in the pass give identical field values to each output pair

#### Scenario: Witness-dependent fields
- **WHEN** a row-domain keeper assigns a field from `route.distance`, an entity binding's trait, or a function argument that reads a domain binding
- **THEN** compilation reports that projected keep fields must be independent of domain bindings

#### Scenario: Stable first-witness ordering
- **WHEN** logical tuple order creates pairs A, B, A and the physical join direction changes
- **THEN** new output rows are ordered A then B in either physical plan
- **AND** subsequent witness reordering does not move either surviving output row

#### Scenario: Empty output
- **WHEN** a keeper runs with no passing source tuples while old output rows exist
- **THEN** all old rows are removed at its commit

#### Scenario: Output endpoint retired earlier in the commit
- **WHEN** a passing snapshot tuple projects an endpoint whose entity or required end trait is removed earlier in the same activation's commit
- **THEN** the queued keep creates no row for that invalid endpoint

#### Scenario: Projected keeper is paused
- **WHEN** `when:` is false and the sources change
- **THEN** output rows and values remain unchanged until the keeper runs again

#### Scenario: Restore recomputes projection
- **WHEN** saved ownership and walk rows are restored
- **THEN** the first scheduled frontier keeper rebuilds membership from the restored rows without loading a saved frontier copy

#### Scenario: Bounded derived input
- **WHEN** a projected row query binds a shortest or closure input without the required endpoint bound
- **THEN** compilation rejects the unbounded input just as for an ordinary row query

#### Scenario: Projection participates in keep cycles
- **WHEN** the target relation is read directly or through a derived input or another keeper in a cycle
- **THEN** compilation rejects the cycle and names its keepers
### Requirement: Reduced relation keeps follow the winner

`keep R(b, t)` or `keep R(t, b)` on a pair rule with `reduce per b:`, where `t` is a `best` reducer over the other binding, SHALL keep relation `R`. `b` SHALL select the end trait of the end it fills, and the binding `t` ranges over SHALL select the end trait of the other end. At each run, `R` SHALL hold exactly one row for each group whose `t` names an entity, between `b` and that entity, with the field values the clause assigns from the aggregates, `b`, constants and named entity fields. A group whose `t` is stale SHALL hold no row. When a group's winner changes, its old row SHALL be removed and the new row added at the run's commit. A row whose winner is unchanged SHALL keep its position. Changes SHALL apply in creation order of the `per` entities. Every other kept relation rule (one keeper, `group:`, `when:`, no handler, unsaved rows) SHALL apply.

#### Scenario: Winner row
- **WHEN** a player touches checkpoints with orders 1 and 3
- **THEN** after the run, `AtCheckpoint` holds one row from the player to the checkpoint with order 3

#### Scenario: Winner changes
- **WHEN** the player then touches a checkpoint with order 5
- **THEN** after the next run, the row to order 3 is gone and a row to order 5 exists

#### Scenario: Empty group
- **WHEN** the player touches no checkpoint
- **THEN** `AtCheckpoint` holds no row from that player

#### Scenario: Same winner with new fields
- **WHEN** a player's winner stays the checkpoint with order 3 while the kept `touches` field changes from 1 to 2, and another player's row was created after it
- **THEN** the first player's row keeps its position before the other row and holds `touches = 2`

### Requirement: A relation keep run is a sequence of row commands
A run of a relation keep SHALL be equivalent to `add R` of each supporting tuple's pair in logical tuple order, then `remove R` of each row no passing tuple supports, at the rule's position among the activation's commands. A row that stays SHALL keep its position with this run's fields; a row the run creates SHALL take its position in the order of its first supporting tuple.

#### Scenario: New rows follow tuple order
- **GIVEN** tiles `A`, `B`, `C` created in that order, and an empty kept `Walk`
- **WHEN** one run of `keep Walk(a, b)` finds the passing tuples `(B, C)` and `(A, B)`
- **THEN** `Walk` holds `(A, B)` before `(B, C)`, because `A` comes first in left-binding-major order

#### Scenario: A row whose fields change keeps its position
- **WHEN** `Walk` holds `(A, B)` then `(B, C)`, and a run changes the `cost` of `(A, B)` only
- **THEN** `Walk` still holds `(A, B)` before `(B, C)`, with the new cost
