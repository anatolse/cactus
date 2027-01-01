## Purpose
Define the required behavior of the `std.query` stdlib namespace: query expressions that walk the entity hierarchy.

## Requirements

### Requirement: Query filter brackets support positive and negative trait predicates
Bracketed query filters SHALL support one or more trait predicates. A bare trait name is a positive predicate. `not TraitName` is a negative predicate. The result set SHALL be the intersection of all positive predicates minus all negative predicates.

#### Scenario: Multi-trait intersection
- **WHEN** authored code uses `query.hierarchy_preorder[Interactable, Highlighted]()`
- **THEN** the query matches only entities that currently have both `Interactable` and `Highlighted`

#### Scenario: Negative trait excludes entities
- **WHEN** authored code uses `query.hierarchy_preorder[Enemy, not Invisible]()`
- **THEN** entities with `Enemy` but also `Invisible` are excluded from the result

### Requirement: `std.query` supports parent relationship lookup
The `std.query` namespace SHALL provide a `parent` query operation for parent-child relationship lookup. `parent` takes an entity argument through an ordinary named parameter rather than a trait-filter bracket.

#### Scenario: Parent query returns direct parent
- **WHEN** authored code uses `query.parent(of = child_id)` and `child_id` currently has a parent relationship
- **THEN** the expression returns that parent as `entity_id`

#### Scenario: Parent query returns stale handle when no parent exists
- **WHEN** authored code uses `query.parent(of = root_id)` and `root_id` has no parent relationship
- **THEN** the expression returns a stale/non-live `entity_id` value

### Requirement: `std.query` provides deterministic direct-child snapshots
The `std.query` namespace SHALL provide a `children(of: entity_id) list[entity_id]` query operation that accepts the ordinary bracketed positive and negative trait predicates. It SHALL return the live direct children whose `Parent.parent` equals the supplied entity and that satisfy the filter, sorted by stable entity creation ordinal. The returned list SHALL be a finite immutable snapshot for bounded foreach.

#### Scenario: Direct children retain stable order
- **WHEN** authored code evaluates `query.children[ui.Node](of = panel)` for three matching children
- **THEN** it receives those direct children in stable creation order and does not include grandchildren

#### Scenario: Stale parent produces empty snapshot
- **WHEN** `children` is called with a stale entity handle
- **THEN** it returns an empty list without an error

### Requirement: `std.query` provides deterministic hierarchy preorder snapshots
The `std.query` namespace SHALL provide `hierarchy_preorder() list[entity_id]` with ordinary bracketed trait predicates. It SHALL return every matching live entity exactly once as a filtered forest in parent-before-descendant order. A matching entity whose direct parent is absent, stale, or does not satisfy the positive/negative filter SHALL be a root of that filtered forest. Roots and siblings SHALL use stable creation ordinal.

#### Scenario: Preorder arranges parent before descendant
- **WHEN** a matching forest contains root A, children B and C, and B's child D
- **THEN** `query.hierarchy_preorder[Marker]()` returns A, B, D, C

#### Scenario: Nonmatching parent creates filtered root
- **WHEN** a matching Node has a live parent that does not carry Node
- **THEN** the Node appears as a root in `hierarchy_preorder[Node]()`

### Requirement: `std.query` provides deterministic hierarchy postorder snapshots
The `std.query` namespace SHALL provide `hierarchy_postorder() list[entity_id]` with ordinary bracketed trait predicates. It SHALL return the same filtered forest membership and stable sibling order as hierarchy_preorder but with every descendant before its matching parent.

#### Scenario: Postorder measures descendants before parent
- **WHEN** a matching forest contains root A, children B and C, and B's child D
- **THEN** `query.hierarchy_postorder[Marker]()` returns D, B, C, A

### Requirement: Hierarchy snapshots handle any depth
`hierarchy_preorder` and `hierarchy_postorder` SHALL visit each matching entity once and SHALL complete for a hierarchy of any depth. A stale parent SHALL be treated as a missing parent.

#### Scenario: Deep chain snapshot
- **WHEN** a chain of 100000 entities carrying `Node` each has the previous one as parent
- **THEN** `query.hierarchy_preorder[Node]()` returns all 100000 entities root first, without exhausting the stack

#### Scenario: Stale parent makes a root
- **WHEN** a matching entity's parent was destroyed and its handle is stale
- **THEN** the entity is a root of the snapshot

### Requirement: Hierarchy queries in loops build no container
When `query.children[...]` is the iterable of a bounded foreach, and the enclosing handler cannot project any trait that the query's filter tests, the generated loop SHALL visit the same children in the same order as the snapshot would, and SHALL NOT construct a list or other heap-backed container. Preorder, postorder and root traversals SHALL reuse their storage across evaluations, so that once warmed they make no heap allocation. Structural commands issued inside the loop body SHALL still apply only at commit and SHALL NOT change the children the loop visits.

#### Scenario: A child loop allocates nothing
- **WHEN** a handler runs `for child in query.children[ui.Node](of = panel)` over three children every frame
- **THEN** after the first frame the loop makes no heap allocation, and it visits the children in creation order

#### Scenario: A spawn inside the loop does not change the iteration
- **WHEN** the loop body spawns a new child of `panel`
- **THEN** the loop still visits only the children that existed when it began, and the new child appears after commit

#### Scenario: A projected filter trait keeps the snapshot
- **WHEN** the enclosing handler can `project ui.Node` onto entities
- **THEN** the loop iterates a snapshot taken when it begins, with the same result as before

### Requirement: `std.query` offers only hierarchy queries
The `std.query` namespace SHALL provide `parent`, `children`, `hierarchy_preorder` and `hierarchy_postorder`, and no other query. The stdlib SHALL NOT provide a function that lists, counts or picks entities by a trait filter alone or by a place.

#### Scenario: A hierarchy query is accepted through a module path or an alias
- **WHEN** a rule handler iterates `std.query.children[Node](of = self)`, or `query.children[Node](of = self)` under `use std.query as query`
- **THEN** the program compiles

#### Scenario: A removed query is rejected
- **WHEN** a handler calls `query.exists[Boss]()`, `query.count[Boss]()`, `query.first[Boss]()` or `query.all[Boss]()`
- **THEN** the compiler reports an error that names the function and `std.query`

#### Scenario: A removed module is rejected
- **WHEN** a program contains `use std.physics.volume.query` or `use std.physics.flat.query`
- **THEN** the compiler reports that the module is not found
