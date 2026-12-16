# ordered-row-iteration Specification

## Purpose
Defines how the cpp-entt backend gets a pass's rows in creation order or in `order by:` order at the cost of walking them, without sorts that cannot change the order.
## Requirements
### Requirement: Storage order serves as creation order
A unary pass that iterates in creation order SHALL read no creation ordinals and sort nothing when the storage it walks holds its entities in creation order. The rows it visits and their order SHALL be the same as with a sort.

#### Scenario: A still scene
- **WHEN** 5000 sprites are spawned on load and nothing is spawned, destroyed, added or removed afterwards
- **THEN** from the second frame on, the drawing rule draws them oldest first, and the frame counts no ordering

#### Scenario: New entities appended
- **WHEN** a frame spawns three sprites after the existing ones
- **THEN** the next frame draws them last, in spawn order, and counts no ordering

### Requirement: A broken storage order is sorted and repaired once
When the walked storage does not hold creation order, the pass SHALL order its rows by creation ordinal as before. It SHALL then put that storage back in creation order, so that a storage changed once is not sorted again. It SHALL NOT walk or repair a storage that another pass permutes by an `order by:` key.

#### Scenario: A middle entity destroyed
- **WHEN** sprites A, B, C, D exist, B is destroyed and nothing else changes
- **THEN** the next frame draws A, C, D and counts one ordering, and the frame after counts none

#### Scenario: A trait added to an older entity
- **WHEN** sprites B and C exist and a rule adds `sprites.Renderer` to entity A, created before them
- **THEN** the next frame draws it at its creation-order position

#### Scenario: A storage another pass sorts by key
- **WHEN** an ordinary rule with `order by:` permutes a storage that a drawing rule also walks
- **THEN** the drawing rule still draws in creation order, sorting each frame, and does not repair that storage

### Requirement: A fused reader walks one storage
A creation-ordered reader of fused traits SHALL visit its rows by walking one stored storage of its domain. It SHALL choose each row's source, stored or plain, by membership tests, and SHALL NOT collect the sources apart and sort their union.

#### Scenario: Some rows have a picture of their own
- **WHEN** 10 of 5000 sprites carry a `PoseChange` and the storage order holds
- **THEN** the drawing rule draws all 5000 oldest first, the 10 at their composed pose, and counts no ordering

### Requirement: Order by sorts only rows that pass where
A drawing rule with `order by:` SHALL test `where:` before ordering. It SHALL compute a surviving row's keys from the components it already has bound, once per walk of its rows. Rows that fail `where:` SHALL NOT be sorted.

#### Scenario: Hidden sprites
- **WHEN** 1000 of 5000 sprites are not visible and layers differ
- **THEN** the sort orders 4000 rows

### Requirement: Rows already in key order are not sorted
A drawing rule with `order by:` SHALL NOT sort its rows when, in creation order, their keys already follow the declared order. It SHALL count each row set it does sort as one key sort. Ties need no creation ordinals, because the rows arrive in creation order.

#### Scenario: Equal layers
- **WHEN** 5000 sprites share one `layer`
- **THEN** the frame counts no key sort, and the sprites are drawn oldest first

#### Scenario: Layers rising with age
- **WHEN** every sprite's layer is at least the layer of every older sprite
- **THEN** the frame counts no key sort

### Requirement: Small integer keys use a stable counting sort
A drawing rule whose `order by:` has one `int` or `bool` key SHALL order its rows with a stable counting sort when the keys span a range no larger than the row count. The order SHALL equal a stable sort by that key with ties in creation order, for `asc` and `desc`.

#### Scenario: Four layers
- **WHEN** 5000 sprites spread over layers 0..3, with mixed creation order
- **THEN** lower layers are drawn first and each layer is drawn oldest first

#### Scenario: Keys far apart
- **WHEN** two sprites have layers 0 and 1000000
- **THEN** they are drawn in key order by the general sort

### Requirement: Only a unary ordered rule permutes a storage
A storage SHALL count as permuted by `order by:` only when a rule whose rows come from its own `each:` traits orders by key, and then only the storage of its first trait. A `pairs:` rule, a row rule or a drawing rule with `order by:` SHALL permute no storage, so passes may still walk every storage it reads.

#### Scenario: A pair rule ordered by key
- **WHEN** the only rule with `order by:` is a `pairs:` rule, and 5000 sprites are spawned on load and nothing changes afterwards
- **THEN** from the second frame on, the drawing rule draws the sprites oldest first and the frame counts no ordering

#### Scenario: A unary rule ordered by key
- **WHEN** an `each:` rule over `Renderer` has `order by:`
- **THEN** the drawing rule over `Renderer` still sorts by creation ordinal each frame, as before

### Requirement: A fixed-end relation test narrows the rows
A unary pass with no `order by:` or `limit:` whose `where:` has a top-level `and` part `R(n, self)` or `R(self, n)`, with `n` a named entity and `R` a stored relation, SHALL visit only the entities that carry its traits and have that row. It SHALL visit them oldest first. It SHALL test the rest of `where:` on each of them. The rows it runs and their order SHALL be the same as when every carrier is tested.

#### Scenario: Explored tiles
- **WHEN** 7225 tiles carry the drawn traits, and the named player has an `Explored` row to 645 of them
- **THEN** the drawing rule with `where: Explored(Player, self)` visits 645 rows, oldest first, and draws the same quads as when every tile is tested

#### Scenario: A phase handler
- **WHEN** a tick handler over `Tile` has `where: Marked(Player, self) and tile.kind == Kind.Gold`
- **THEN** it runs for each marked gold tile, oldest first, and no other tile is visited

#### Scenario: Not a fixed end
- **WHEN** the relation test is `R(other, self)` with `other` bound by `pairs:`, or sits under `or` or `not`
- **THEN** the pass tests it on every carrier as before

### Requirement: Narrowed rows follow changes
A narrowed pass SHALL hold its rows from run to run. On each run it SHALL take only the entities whose traits or rows of that relation changed since its last run, and recheck each of them. With no such change, a run SHALL read no creation ordinal and sort nothing. A new world SHALL rebuild the rows from the rows of `n`. So SHALL a different `n`, and more changes than the pass holds.

#### Scenario: A still map
- **WHEN** no tile and no `Explored` row changes between two frames
- **THEN** the second frame counts no ordering and no row update for that pass

#### Scenario: One tile explored
- **WHEN** one `Explored` row from the player is added to a tile created before most others
- **THEN** the next frame visits one more row, draws that tile at its creation-order position, and counts one row update and no ordering

#### Scenario: A drawn tile destroyed
- **WHEN** an explored tile is destroyed
- **THEN** the next frame no longer visits it, and the frame after counts no row update

#### Scenario: A restore
- **WHEN** a saved world is restored
- **THEN** the next run rebuilds the rows and draws what the restored rows say

### Requirement: Narrowed rows are checked
In a check build, each run of a narrowed pass SHALL compare its held rows with rows computed afresh, in order. It SHALL fail the run if they differ.

#### Scenario: Held rows that disagree
- **WHEN** the held rows of a narrowed pass miss an entity that rows computed afresh contain
- **THEN** the run fails the check, and names the pass and that entity

### Requirement: Maintained row counter
In test builds the perf counters SHALL count, as `maintained_row_updates`, each entity a narrowed pass rechecks when it takes its changes. A rebuild SHALL count one ordering and no row updates.

#### Scenario: Counters of an exploring frame
- **WHEN** three tiles are explored in one frame and the map pass runs once
- **THEN** that pass counts three row updates and no ordering

### Requirement: Ordering counters
In test builds the perf counters SHALL count, as `key_sorts`, each row set any pass sorted by `order by:` keys. `orderings` SHALL keep counting each row set sorted by creation ordinal.

#### Scenario: Counters of a mixed frame
- **WHEN** one frame draws sprites over four layers and the storage order holds
- **THEN** the frame counts one key sort and no ordering
