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
