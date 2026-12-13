# change-feeds Specification

## Purpose
Define how changes to traits, fields, relation rows and cells reach the backend's incremental readers: keeps, incremental handlers, pair-binding indexes, derived-relation caches and voxel surfaces. Each reader then follows the changes and never misses one.

## Requirements
### Requirement: Every incremental reader learns changes the same way
Every part of the backend that reuses work between runs SHALL learn what changed since its last run in one form: the changed entities, relation rows or cells, each named once, or that everything may have changed. This covers keeps, delta and full handlers, pair-binding indexes, derived-relation caches and voxel surfaces. A reader that learns "everything" SHALL compute its result in full.

#### Scenario: One tile changes
- **WHEN** a handler changes one tile's `kind`, and a delta keep and a pair-binding index both read `kind`
- **THEN** each of them learns that one tile and no other entity at its next run

#### Scenario: A reader sees each change once
- **WHEN** one entity's field is written ten times between two runs of a delta handler that reads it
- **THEN** that handler's next run learns the entity once

### Requirement: Changes to relation rows are learned row by row
A keep or handler that is evaluated by changes and reads relation rows SHALL re-evaluate only for the entities at the ends of the rows added, removed or changed since its last run. It SHALL NOT run for its whole selection because some row of the relation changed.

#### Scenario: One link is added
- **WHEN** a delta keep reads `Walk` rows, the world has 10,000 tiles, and one `Walk` row is added
- **THEN** the keep's next run re-evaluates only the rows in which the two tiles at that row's ends take part, and its result equals a full evaluation

### Requirement: Large changes fall back to a full run
A reader SHALL learn "everything" instead of single keys when more keys changed since its last run than the fallback threshold allows against its domain size. One threshold SHALL apply to every reader. The changes kept for one reader SHALL never use more memory than its domain size allows, however long the reader goes without running.

#### Scenario: A wave of spawns
- **WHEN** half of a keep's domain is spawned in one frame
- **THEN** the keep's next run computes its result in full

#### Scenario: A reader that runs rarely
- **WHEN** a field of 10,000 entities is written every frame, and a reader of that field runs once per 600 frames
- **THEN** the changes kept for that reader stay within its domain size, and the reader's runs equal full evaluations

### Requirement: A world reset tells every reader that everything changed
After a world is initialized, restored, or announced as changed by the host, every incremental reader SHALL compute its result in full at its next run. One reset SHALL reach every reader. No reader SHALL need a separate signal. A load only adds entities; every reader learns them as changes, like any other creation.

#### Scenario: Restore
- **WHEN** a saved game is restored
- **THEN** every keep, delta and full handler, pair-binding index, derived-relation cache and voxel surface computes its next result in full

### Requirement: Host code changes the world only through announced writes
Host code SHALL change traits and relation rows only through the registry's `patch`, `replace`, `emplace` and `remove` operations or the generated relation commands. After a bulk edit it MAY call `announce_world_changed(registry)` instead. Every incremental reader SHALL see a change made in these ways. A direct write to a trait's storage is not supported.

#### Scenario: A host patch reaches every reader
- **WHEN** host code patches a tile's `Transform`, and a delta handler and a pair-binding index both read it
- **THEN** the handler runs for that tile, and the index offers the tile at its new place in the next pass

#### Scenario: A bulk edit is announced
- **WHEN** an editor host rewrites many traits directly and then calls `announce_world_changed(registry)`
- **THEN** every incremental reader computes its next result in full

### Requirement: The check build proves every incremental reader and every host write
The repository SHALL provide one check build in which every incremental reader also computes its result in full and compares the two results. A difference SHALL fail and name the reader and the first differing row. In the same build, a trait value that changed between two frames with no announced write SHALL fail and name the trait, the field and the entity.

#### Scenario: A missed change in a keep
- **WHEN** an incremental keep run misses a changed row in the check build
- **THEN** the test fails and names the keep rule and the row

#### Scenario: A direct host write
- **WHEN** a test writes `registry.get<Ball>(e).velocity` directly between two frames in the check build
- **THEN** the next frame fails and names `Ball.velocity` and the entity

### Requirement: Stdlib extern rules report the entities they change
A stdlib extern rule that writes traits SHALL report each entity whose written field took a different value, once per field, as Cactus code does. It SHALL NOT report an entity whose value it wrote again unchanged, and SHALL NOT report the whole trait as changed. A user extern rule SHALL report every trait it writes as possibly changed for every entity after each call.

#### Scenario: A still world
- **WHEN** a volume of 20,000 static cells is indexed by a pair rule's spatial index, the cells have `LocalTransform` and `WorldTransform`, and transform propagation runs every frame with no transform changing
- **THEN** the index learns no changed entity and does not rebuild

#### Scenario: One body moves
- **WHEN** `FollowBodies` moves one character body and its two children
- **THEN** every reader of `WorldTransform` learns those three entities and no other

#### Scenario: The screen keeps its size
- **WHEN** `MeasureScreen` runs and the window size did not change
- **THEN** no reader of `ScreenSize` learns a change

#### Scenario: A user extern rule
- **WHEN** a user extern rule lists `Score` under `writes:` and runs
- **THEN** every reader of `Score` learns that everything may have changed

### Requirement: Storage changes name the entities they change
When a trait is added to, replaced on or removed from an entity, by an `add`, a `remove`, a state transition, a spawn, a destroy or a host `emplace`, `patch`, `replace` or `remove`, every reader of that trait or of any of its fields SHALL learn that entity. A handler whose writes to a trait come only from such storage changes SHALL NOT mark that trait as changed for every entity.

#### Scenario: A transition handler with no row
- **WHEN** a handler that moves units to `Order.AttackUnit` runs in every `input` phase and selects no row, and a pair rule's spatial index follows `Order.Held`
- **THEN** the index learns no changed entity and does not rebuild

#### Scenario: One unit changes state
- **WHEN** a handler moves one unit from `Order.Held` to `Order.AttackUnit`
- **THEN** every reader of `Order.Held`, of `Order.AttackUnit` or of their fields learns that unit and no other

#### Scenario: A field reader on another entity
- **WHEN** a full handler reads `Board[Stats].limit`, and a handler adds `Stats` to `Board` again with a new `limit`
- **THEN** the full handler runs at its next activation, and its result equals a full evaluation

#### Scenario: A projection keeps the whole mark
- **WHEN** a handler projects a trait, which writes it in place with no signal
- **THEN** the handler still marks that trait as changed for every entity when it returns
