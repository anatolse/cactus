# dsl-rule-order-by Specification

## Purpose
TBD - created by archiving change rename-system-to-rule. Update Purpose after archive.

## Requirements

### Requirement: Iteration without `order by:` is creation order where observable
A unary rule pass without `order by:` SHALL iterate its entities in stable creation order whenever the pass's result can observe the order. Where it cannot, the iteration order SHALL be unobservable, and a backend MAY iterate in any order. Pair passes already iterate left-binding-major in creation order (`dsl-pair-relations`), and reductions already fold in creation order (`dsl-rule-reduce`); this requirement does not change them.

A pass's result *observes* its order when permuting its rows can change the world after commit, the queued events, the effect calls, or anything the program can see of the commands' order. At least these SHALL count as observing:

- a `limit:` without `order by:`;
- a row that emits an event or queues `spawn`, `destroy` or `set`, or an `add` or `remove` that acts on another entity or on a relation, because queue order, command order and new entities' creation order follow row order;
- a row that queues `add` or `remove` of a trait, state variant or state on its own row entity, when the linked program has an `on added` or `on removed` handler for that trait (for a state variant or a state: for any variant of that state), or the trait is `single` or `std.core.Parent`;
- a row that writes a named entity's field, as in `Game[Match].score += coin.value`;
- a row that reads, by name, a field the pass writes, since the named entity may itself be a row;
- a row that calls an observable effect, such as drawing.

A pass whose rows only write fields of their own row entity and `add` or `remove` traits on it that no item above makes observable, and read by name no field the pass writes, SHALL NOT observe its order. The compiler SHALL decide this on the linked program. Creation order SHALL NOT be affected by destroying entities: after a destroy, the remaining entities keep their relative order, and newer entities come after older ones.

#### Scenario: Emitting pass iterates in creation order after a destroy
- **WHEN** entities A, B and C are created in that order, A is destroyed, D is created, and a rule without `order by:` emits one event per entity
- **THEN** the events are queued for B, C, D in that order

#### Scenario: Limit without order by takes the oldest rows
- **WHEN** a unary rule declares `limit: 2` and no `order by:`, and entities A, B, C, D were created in that order with A destroyed since
- **THEN** the handler runs for B and C

#### Scenario: Spawning pass gives deterministic creation order
- **WHEN** a rule without `order by:` spawns one entity per row
- **THEN** the new entities' creation order follows the creation order of the rows that spawned them

#### Scenario: Many rows writing one named entity
- **WHEN** a rule without `order by:` assigns `Game[Leader].position = p.value` for every row
- **THEN** `Game[Leader].position` after the pass is the value written by the newest row

#### Scenario: Self-only writes stay free
- **WHEN** a rule without `order by:` reads named entity fields and writes only its own row's `Position` and `Velocity`
- **THEN** its result is the same for every iteration order, and the backend may keep its unordered iteration

#### Scenario: Unwatched self swap stays free
- **WHEN** a rule without `order by:` adds `Mode.On` to its own row, and no handler in the linked program has `on added` or `on removed` for any variant of `Mode`
- **THEN** its result is the same for every iteration order, and the backend may keep its unordered iteration

#### Scenario: Watched self add keeps creation order
- **WHEN** a rule without `order by:` adds `Active` to its own row, and another module has a rule with `on added Active`
- **THEN** the pass iterates in creation order, so the `on added Active` deliveries follow it

### Requirement: `order by:` clause sorts a rule domain
Rule declarations SHALL support an optional `order by:` block on a unary (`each:`) domain or on a binary `pairs:` domain. When present, the domain's entity or tuple iteration order SHALL be sorted according to the specified sort keys before each handler invocation. A sort key SHALL be a pure expression — of the same expression and purity class as a `where:` predicate (literals and constants, in-scope binding reads, arithmetic and boolean operators, and calls to functions whose complete call graph is proven pure), rather than a bare field path — and MUST type-check as scalar-comparable (`int`, `float`, or `bool`). Multiple sort keys produce lexicographic ordering: the first key is the primary sort, subsequent keys break ties.

```ebnf
order_by_clause = "order" "by" ":" INDENT sort_key+ DEDENT ;
sort_key        = expression [ "asc" | "desc" ] ;
```

Direction is optional; `asc` is the default when omitted.

#### Scenario: Rule with single sort key
- **WHEN** a rule declares `order by: s.layer asc` with `Sprite as s` in its filter
- **THEN** entities are iterated in ascending `Sprite.layer` order each frame

#### Scenario: Rule with multi-key sort
- **WHEN** a rule declares `order by: s.layer asc` then `p.pos.y desc`
- **THEN** entities are sorted by `s.layer` ascending first, then by `p.pos.y` descending as a tiebreaker

#### Scenario: Direction defaults to asc when omitted
- **WHEN** `order by: s.layer` appears with no direction keyword
- **THEN** the sort direction is ascending

#### Scenario: Rule without order by iterates in creation order where observable
- **WHEN** a rule has no `order by:` clause
- **THEN** entity or tuple iteration order is creation order wherever the pass's result can observe it, and unobservable elsewhere

#### Scenario: Computed sort key over a single binding is valid
- **WHEN** a unary rule declares `order by: math.length(pos.value - origin) desc`, where `pos` is a filter alias and `origin` is a constant
- **THEN** the semantic analyzer accepts the expression as a sort key and evaluates it once per entity before sorting

#### Scenario: Computed sort key over two pair bindings is valid
- **WHEN** a `pairs:` rule with bindings `actor` and `target` declares `order by: spatial.distance_squared(actor[Position].value, target[Position].value)`
- **THEN** the semantic analyzer accepts the expression as a sort key and evaluates it once per tuple before sorting

### Requirement: Sort keys must reference filter aliases
A sort key expression MUST reference only bindings in scope for the rule's domain: an `each:` alias for a unary rule, or either of the two pair bindings for a `pairs:` rule. Referencing a name not in scope SHALL be a compile-time error.

#### Scenario: Sort key alias in filter is valid
- **WHEN** `each:` declares `Sprite as s` and `order by:` uses `s.layer`
- **THEN** the semantic analyzer accepts it

#### Scenario: Sort key alias not in filter is an error
- **WHEN** `order by:` uses `h.value` but `Health as h` is not in `each:`
- **THEN** the semantic analyzer SHALL report: "sort key alias 'h' is not declared in filter:"

#### Scenario: order by on filterless rule is an error
- **WHEN** a rule has neither an `each:` block nor a `pairs:` block and declares `order by:`
- **THEN** the semantic analyzer SHALL report: "`order by:` requires an `each:` or `pairs:` clause"

#### Scenario: Sort key expression spanning both pair bindings is valid
- **WHEN** a `pairs:` rule binds `actor` and `target` and its `order by:` expression reads fields through both `actor` and `target`
- **THEN** the semantic analyzer accepts it, resolving each name through that binding's trait namespace

#### Scenario: Sort key referencing an undeclared pair binding is an error
- **WHEN** a `pairs:` rule binds `actor` and `target` and `order by:` reads a field through a third name
- **THEN** the semantic analyzer SHALL report that the name is not a declared pair binding

### Requirement: Sort key field types must be scalar-comparable
A sort key expression MUST be pure — it must not mutate traits, emit events, spawn or destroy entities, add, remove, or project traits, execute world queries, or call a function whose effects are opaque or unknown — and MUST have a static type of `int`, `float`, or `bool`. Expressions of type `vec2`, `vec3`, `quat`, `color`, `string`, or other non-scalar types SHALL be rejected at compile time. Member access into a `vec2`/`vec3` result (e.g. `.y`) that resolves to `float` is valid.

#### Scenario: int field sort key is valid
- **WHEN** `order by: s.layer asc` and `Sprite.layer` is of type `int`
- **THEN** the semantic analyzer accepts it

#### Scenario: float field sort key is valid
- **WHEN** `order by: p.pos.y desc` and `Position.pos` is `vec2` and `.y` resolves to `float`
- **THEN** the semantic analyzer accepts it (member access of vec2/vec3 resolves to float)

#### Scenario: vec2 field sort key is invalid
- **WHEN** `order by: p.pos asc` and `Position.pos` is of type `vec2`
- **THEN** the semantic analyzer SHALL report: "sort key 'p.pos' has type 'vec2' which is not orderable; use a scalar field or member (e.g., 'p.pos.y')"

#### Scenario: color field sort key is invalid
- **WHEN** `order by: s.tint asc` and `Sprite.tint` is of type `color`
- **THEN** the semantic analyzer SHALL report: "sort key 's.tint' has type 'color' which is not orderable"

#### Scenario: Impure sort key expression is rejected
- **WHEN** a sort key expression emits an event, mutates a trait, or calls a function with unknown or non-empty effects
- **THEN** the semantic analyzer rejects it, using the same purity-violation diagnostic class as an impure `where:` predicate

### Requirement: Sorting applies once per handler invocation before iteration
The sort SHALL be applied before each handler's entity or tuple iteration. If a rule has multiple handlers (e.g., `on tick:` and `on late_tick:`), sorting is performed before each handler's iteration independently. Sorting runs every frame. On a `pairs:` domain, sorting reorders the existing tuple snapshot only — it SHALL NOT add, remove, or otherwise change which tuples are present or how many execute.

#### Scenario: Sort runs before tick handler
- **WHEN** a rule has `order by: s.layer asc` and `on tick:`
- **THEN** the sort is performed once before the `on tick:` handler iterates its entities

#### Scenario: Sort runs before each handler independently
- **WHEN** a rule has `order by: s.layer asc` and both `on tick:` and `on late_tick:`
- **THEN** the sort runs before `on tick:` iteration and again before `on late_tick:` iteration

#### Scenario: Pair-domain sort does not change tuple membership or count
- **WHEN** a `pairs:` rule declares both `where:` and `order by:`
- **THEN** the same tuples selected by `where:` still execute, in a reordered but otherwise unchanged sequence

### Requirement: `order by:` is valid on a pair-domain rule
A `pairs:` rule MAY declare `order by:`. This reorders the deterministic tuple invocation order already established for the pair pass (`dsl-pair-relations`); it SHALL NOT change tuple membership, tuple count, or any other pair-domain semantics such as read-only pair-bound trait access.

#### Scenario: Pairs rule with order by is accepted
- **WHEN** a `pairs:` rule declares `actor` and `target` bindings and an `order by:` block using a valid cross-binding expression
- **THEN** semantic analysis accepts the rule and the tuple pass executes in the specified order

#### Scenario: Pair-domain order by alone does not grant write access
- **WHEN** a `pairs:` rule declares `order by:` with no accompanying cardinality-bounding clause
- **THEN** both pair bindings remain read-only, unchanged from a pairs rule without `order by:`

### Requirement: Inline sort-key lists
A valid `order by:` position SHALL accept comma-separated inline sort keys alongside its block form. Each entry SHALL preserve its optional direction, with `asc` the existing default. Lexicographic key order, scope, purity, comparable typing, evaluation timing, and existing stable tie-breaking SHALL remain unchanged. Inline syntax SHALL preserve the current placement of sorting after `reduce:` when reduction is present.

#### Scenario: Computed keys retain nested arguments and directions
- **WHEN** a pair rule uses `order by: distance(a_pose.position, b_pose.position) asc, b[Priority].value desc` with a valid pure distance function
- **THEN** it parses two keys and ranks tuples exactly as the corresponding block

#### Scenario: Aggregate sorting uses retained scope
- **WHEN** `reduce per team:` is followed by `order by: total desc` and a global limit
- **THEN** the aggregate groups are ranked and limited with the legacy reduction behavior

#### Scenario: Compact sorting preserves placement errors
- **WHEN** a reduced rule places its inline `order by:` before its reduction
- **THEN** compilation retains the existing clause-placement error

### Requirement: Sort-key order is total and ties break by creation order
Sorting SHALL use a total order on keys, so it is defined for every key value. `int` and `bool` keys SHALL compare by value, with `false` before `true`. `float` keys SHALL compare by numeric value, with `-0.0` equal to `0.0`; every NaN SHALL be equal to every other NaN and SHALL sort after every number, for both `asc` and `desc`. When all keys of two entities or tuples are equal, the one earlier in stable creation order SHALL come first, whether or not the rule declares `limit:`.

#### Scenario: NaN sorts last ascending
- **WHEN** a rule declares `order by: s.v asc` and three entities have `v` equal to `2.0`, NaN and `1.0`
- **THEN** they are iterated in the order `1.0`, `2.0`, NaN

#### Scenario: NaN sorts last descending
- **WHEN** a rule declares `order by: s.v desc` and three entities have `v` equal to `2.0`, NaN and `1.0`
- **THEN** they are iterated in the order `2.0`, `1.0`, NaN

#### Scenario: Signed zeros tie
- **WHEN** two entities have sort keys `-0.0` and `0.0`
- **THEN** their order is their creation order

#### Scenario: Ties follow creation order without limit
- **WHEN** a rule with `order by:` and no `limit:` emits one event per entity, and two entities have equal keys
- **THEN** the earlier-created entity's event is emitted first

### Requirement: A global reduction does not observe row order
A unary pass with `reduce:` and no `per` SHALL NOT observe the order of its rows, whatever its handler writes, emits or commands, because the handler runs once. A pass with a `float` or `color` `product` or a `first_hit` SHALL still fold in creation order.

#### Scenario: A count that writes a named entity
- **WHEN** a rule `each: Pickup` with `reduce:` and `n = count()` assigns `Book[Log].n = n`
- **THEN** its result is the same for every iteration order, and the backend may visit the rows in any order

#### Scenario: A product keeps creation order
- **WHEN** a rule `each: Factor as f` with `reduce:` and `p = product(f.value)` over a `float` writes `p` to a named entity
- **THEN** the rows fold in creation order
