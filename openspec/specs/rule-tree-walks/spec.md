# rule-tree-walks Specification

## Purpose

Rules that read what they project one `Parent` step away: when they form a walk over the tree, what it computes, and which forms are errors.

## Requirements

### Requirement: A rule may read what it projects one Parent step away
A pair rule that reads a field or the membership of a trait it projects SHALL be a tree walk when it is a phase handler, projects only to one binding, the target, and makes each such read through the other binding, while a top-level `and` operand of `where:` equates `Parent.parent` of one with the other. A trait the target requires, which no other rule of the walk projects, is no such read. It SHALL go **down** when the other binding is the parent of the target, and **up** when it is a child.

#### Scenario: Down
- **WHEN** a rule has `item: Node, Parent` and `above: Node, Depth`, `where: item[Parent].parent == above`, and projects `Depth` to `item` with `value = above[Depth].value + 1`, and another rule projects `Depth` to the roots with `value = 0`
- **THEN** each node of a chain of 5 gets its distance from the root, 0 to 4

#### Scenario: Up
- **WHEN** a rule has `item: Node` and `child: Node, Total, Parent`, `where: child[Parent].parent == item`, `reduce per item: below = sum(child[Total].sum)`, and projects `Total` to `item` with `sum = item[Node].own + below`
- **THEN** each node gets the sum of `own` over its whole subtree, and a leaf gets its own value

#### Scenario: A patch of a trait the target has
- **WHEN** a rule has `item: Total, Parent` and `above: Node`, and projects only the field `deep` of `Total` to `item` from `above[Node].own`
- **THEN** it is an ordinary pair rule

#### Scenario: A rule that reads no own projection
- **WHEN** a rule joins a node with its parent and reads only traits that no rule of its activation projects
- **THEN** it is an ordinary pair rule

### Requirement: Rules that read each other's projections form one walk
When handlers of one phase activation read each other's projections in a cycle, they SHALL form one walk if each read between them meets the conditions of "A rule may read what it projects one Parent step away" and all go in the same direction. Conflicts between two rules of a walk SHALL need an order as between any two handlers. `after:` between them SHALL mean that, for each target, the rows of the earlier rule run before the rows of the later one.

#### Scenario: Containers of two kinds
- **WHEN** one rule gives each child of a `Stack` its `Layout` from the `Layout` of its parent, another does so for each child of a `Grid`, and one declares `after:` the other
- **THEN** a grid inside a stack inside a grid is laid out at every level

#### Scenario: Two rules without an order
- **WHEN** two rules of a walk can project one field to one entity, and nothing orders them
- **THEN** compilation fails, names both rules and the field, and suggests `after:`

#### Scenario: Opposite directions
- **WHEN** one rule projects `A` to a node from the `B` of its parent, and another projects `B` to a node from the `A` of its children
- **THEN** compilation fails and names both reads and their directions

### Requirement: A walk computes the one solution of its rules
A walk SHALL run the rows of each target after all rows that target an entity they read. So each read SHALL see the complete entry of the other entity for this activation. The result SHALL be the only table in which every entry is the one its rules give. It SHALL NOT depend on the creation order of parents and children, and it SHALL reach every level of the tree. `Parent` SHALL be read as it is at the start of the activation.

#### Scenario: A parent created after its child
- **WHEN** `add Parent` moves a node below an entity that was created later, and a walk runs down in the next activation
- **THEN** the node gets its value from the new value of that entity in the same activation

#### Scenario: A parent outside the walk
- **WHEN** the parent of a node does not match the other binding, or is gone
- **THEN** a rule without `reduce per` runs no row for the node, and a rule with `reduce per` the target runs it with the values of an empty group

#### Scenario: Two activations
- **WHEN** nothing changes between two activations
- **THEN** the walk gives the same table in both

### Requirement: A walk runs between its sources and its readers
For the order with other handlers, a walk SHALL count as one step. A handler outside it that projects a trait the walk reads SHALL run before the whole walk, and a handler outside it that observes what the walk projects SHALL run after the whole walk. An order that puts another handler between two rules of a walk SHALL be a schedule cycle.

#### Scenario: Roots come first
- **WHEN** a rule with `without: Parent` projects `Layout` to the roots, and a walk reads `Layout` of the parent
- **THEN** the rule for the roots runs before the walk with no `after:`

#### Scenario: A rule between two rules of a walk
- **WHEN** a rule declares `after:` one rule of a walk and `before:` another rule of it
- **THEN** compilation fails with a schedule cycle that names the three rules

### Requirement: Rules of a walk only project to their target
The body of a rule in a walk SHALL only compute values and project to the target. Commands, events, writes of stored fields, other effects and `project` to another entity SHALL be compile errors. So SHALL `limit:`, `order by:`, `repeat:` and `keep`, and a `reduce:` that is not grouped by the target. A rule of a walk that goes up SHALL have `reduce per` the target, so that each target runs once.

#### Scenario: An event from a walk
- **WHEN** the body of a walk has `emit Resized to item`
- **THEN** compilation fails at the statement and says that a rule that reads its own projection may only project

#### Scenario: Up without a fold
- **WHEN** a rule reads `child[Total].sum` of each child and projects `Total` to the parent without `reduce per item`
- **THEN** compilation fails and suggests `reduce per item:`

### Requirement: Other reads of an own projection are errors
When a pair rule reads its own projection and is not a tree walk, compilation SHALL fail. When rules read each other's projections in a cycle, some read goes a `Parent` step, and they are not one walk, compilation SHALL fail too. The error SHALL name each rule and the location of each read that breaks a condition, and say which condition it breaks. The rows of a unary rule SHALL stay fixed at pass start, as "A pass that observes its own projection fixes its rows" says.

#### Scenario: A read of the target itself
- **WHEN** a walk also reads `item[Total].sum` of its target
- **THEN** compilation fails at that read and says that it goes no `Parent` step

#### Scenario: Siblings
- **WHEN** a rule projects `Slot` to `item` and reads `other[Slot].size` with `where: older(other, item)`
- **THEN** compilation fails at the read of `other[Slot]` and says that `other` is not the parent or a child of `item`

#### Scenario: An event handler
- **WHEN** an `on Refresh` handler of a pair rule reads its own projection from the parent of its target
- **THEN** compilation fails and says that a walk needs a phase

#### Scenario: A unary rule stays legal
- **WHEN** a rule has `each: Node`, `without: Mark` and projects `Mark`
- **THEN** it compiles and runs as before

### Requirement: A match on a binding is a read through it
In a pair rule, an arm of `match b:` on a binding `b` SHALL count as a read of the arm's trait through `b`, for the conditions of a tree walk. A match on any other expression SHALL count as a read of an unknown entity.

#### Scenario: A walk matches its parent
- **WHEN** a walk down that projects `Layout` to `item` has `match above:` with an arm `Layout as outer =>` on the parent binding
- **THEN** the program compiles, and the arm sees the value that the walk gave to the parent in this activation

#### Scenario: A match through a local
- **WHEN** the same rule writes `let it: entity_id = above` and matches `it`
- **THEN** compilation fails, and the error says that the read goes no `Parent` step

### Requirement: A destroyed parent does not disturb a walk
An entity whose `Parent` names a destroyed entity SHALL take its place in a walk as an entity without a parent. It SHALL NOT change when any other entity runs, also when a new entity reuses the storage of the destroyed one.

#### Scenario: A new child reuses the storage of a destroyed parent
- **WHEN** a node keeps a destroyed parent, a new child of a live node reuses the storage of that parent, and a walk down gives each node the value of its parent plus one
- **THEN** the new child gets the value of its live parent plus one

#### Scenario: Two rules in one walk
- **WHEN** the same happens in a walk of two rules
- **THEN** every node still runs after the entities that it reads
