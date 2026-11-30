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

### Requirement: Ordering counters
In test builds the perf counters SHALL count, as `key_sorts`, each row set any pass sorted by `order by:` keys. `orderings` SHALL keep counting each row set sorted by creation ordinal.

#### Scenario: Counters of a mixed frame
- **WHEN** one frame draws sprites over four layers and the storage order holds
- **THEN** the frame counts one key sort and no ordering
