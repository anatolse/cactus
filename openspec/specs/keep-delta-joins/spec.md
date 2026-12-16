## Purpose

Defines how a keep rule evaluated by changes finds the rows that a change can affect through its joins, and what work one changed row or entity may cost it.

## Requirements

### Requirement: A relation test joins a pair evaluated by changes
A pair keep over two entity bindings SHALL be evaluated by changes when its `where:` has a top-level `and` part `R(a, b)` or `R(b, a)` that links its bindings, with `R` a stored or kept relation. The same SHALL hold when `where:` is an `or` of branches that each have such a part. Its result SHALL equal a full evaluation.

#### Scenario: Linked by one relation
- **WHEN** a keep pairs `tile: Tile` with `owner: Player` under `where: OwnedBy(tile, owner)`
- **THEN** it is evaluated by changes

### Requirement: A relation join re-evaluates only the linked units
After a change, a pair keep joined by a relation test SHALL re-evaluate only three kinds of rows: the rows of its changed units; the rows of the units linked through the joining relation to a changed entity of its other binding; and the rows of the units at the ends of the relation rows added or removed since its last run.

#### Scenario: A tile gains an owner
- **WHEN** a keep pairs `tile: Tile` with `owner: Player` under `where: OwnedBy(tile, owner)`, keeps a color on each tile, and one `OwnedBy` row is added on a board of N tiles
- **THEN** its next run checks only the candidates of that tile, the same number at N and at 2N, and the tile shows the owner's color

#### Scenario: A player changes color
- **WHEN** one player's color changes
- **THEN** the next run re-evaluates exactly the tiles that have an `OwnedBy` row to that player

#### Scenario: Either branch links the pair
- **WHEN** a keep's `where:` is `(DigMark(player, tile) and ...) or (Frontier(player, tile) and ...)`, and one `Frontier` row is added
- **THEN** its next run re-evaluates only the units at that row's ends

### Requirement: Relation rows bind a keep evaluated by changes
A pair keep that binds relation rows SHALL be evaluated by changes when its bindings are linked by `==` on row ends or by a relation test on row ends. Its tests of other relations SHALL count as bound when an end of the test is an end of one of its rows. After rows of a bound or tested relation change, its next run SHALL re-evaluate only the tuples in which a changed row takes part, or in which a row has an end at a changed row's end. Its result SHALL equal a full evaluation.

#### Scenario: A frontier follows one claim
- **WHEN** a keep pairs `owner: OwnedBy` with `step: Walk` under `owner.from == step.from` and `not OwnedBy(step.to, _)`, keeps `Frontier(owner.to, step.to)`, and one `OwnedBy` row is added on a board of N tiles
- **THEN** its next run checks a number of candidates that is bounded by the links at that tile, the same at N and at 2N

#### Scenario: A walk link is added
- **WHEN** a keep pairs `step: Walk` with `owner: OwnedBy`, and one `Walk` row is added
- **THEN** its next run re-evaluates only the tuples that bind that row, or a row with an end at one of its ends

### Requirement: Kept rows count the tuples that produce them
A pair keep evaluated by changes that keeps relation rows and reduces nothing SHALL keep a row while at least one of its tuples produces it, however many tuples share one end of the row. A change SHALL re-evaluate only the tuples it affects, even when every kept row has the same entity at one end.

#### Scenario: Two tuples produce one row
- **WHEN** two tuples produce the kept row `Frontier(P, T)`, and one of them stops passing `where:`
- **THEN** the row stays, and it is removed only when the other tuple stops passing too

#### Scenario: Every row shares one end
- **WHEN** every kept `Frontier` row has player `P` at its `from` end, and one tile next to `P`'s territory changes
- **THEN** the next run re-evaluates only the tuples of that tile, not every row of `P`

### Requirement: One changed row costs work bounded by its ends
After one relation row is added or removed, a keep evaluated by changes SHALL check a number of candidates bounded by `c · d`. Here `d` is the largest number of rows that the bindings the row is not in hold at that row's ends, and `c` depends only on the rule. The work SHALL NOT grow with the number of carriers or rows elsewhere in the world.

#### Scenario: Rows joined on a shared end
- **WHEN** a keep pairs `watch: Watches` with `owner: OwnedBy` under `watch.to == owner.to`, two `Watches` rows point at a player who owns half of a board of N tiles, and one `OwnedBy` row to that player is added
- **THEN** its next run checks 2 candidates, the same at N and at 2N, not the player's other `OwnedBy` rows

#### Scenario: The same work on a larger board
- **WHEN** the same claim is made on boards of N and 2N tiles
- **THEN** every keep evaluated by changes checks the same number of candidates on both boards

### Requirement: Every keep evaluated in full has a pinned cost
Each construct that still makes a keep run over its whole selection SHALL have a test that reads its work after one change and records its reason. These constructs are a derived relation, a grid, dense-index or nested-loop pair plan, and a read of a named entity. A change that lets such a keep be evaluated by changes SHALL update that test, so the test then shows bounded work.

#### Scenario: A keep over a derived relation
- **WHEN** a keep tests `Reach(heart, tile)` with `Reach = closure(Territory)`, and one `Territory` row is added
- **THEN** its test shows the keep evaluated in full, the reason "the derived relation `Reach`", and the number of candidates it checks
