# incremental-phase-handlers Specification

## Purpose
Let a handler that a frame phase activates and that only sets fields from other state run for the entities whose inputs changed, so its cost follows changes, not the size of the world, without any author annotation.

## Requirements

### Requirement: Skipping a phase handler is not observable
The backend MAY run a phase-activated handler for fewer entities than its selection, or not at all, only when the world after the activation, and every value a later handler of the same activation reads, are the same as if the handler had run for its whole selection. Authors SHALL write nothing to obtain this, and no program SHALL behave differently because of it.

#### Scenario: An appearance rule over a large grid
- **WHEN** a `tick` rule over 10,000 tiles sets `cell.texture = texture_for(tile.kind)` and one tile's `kind` changes
- **THEN** the next activation runs the rule for that tile only, and every tile's texture equals the one the full run would give

#### Scenario: Nothing changed
- **WHEN** no input of such a rule changed since its last run
- **THEN** the next activation runs it for no entity

### Requirement: Which phase handlers are evaluated by changes
A handler SHALL be evaluated by changes (delta) when all of these hold:
- A frame phase (`input`, `fixed_tick`, `tick`, `late_tick`) activates it.
- Its body changes the world only by assigning fields of the rows its rule selects.
- It reads no phase payload (such as `dt` or `delta`), input state (such as `input.down(...)`), clock, randomness, world scan or function that is not pure.
- It reads no field that it writes, and no trait that a user extern rule writes. A trait that only stdlib extern rules write is read like any other.
- It reads only its own rows: no named entity, single trait, link, relation end, relation test or `exists`.
- Its pass can find the rows of one entity: a unary pass over entities, or a pair pass that writes one binding and whose bindings are joined by equalities that can be looked up from both ends.
- It has no `order by:`, and no `limit:` other than `limit: 1 per` the one binding it writes.

#### Scenario: A unary appearance rule is delta
- **WHEN** a `tick` rule over `each: Tile` only sets `cell.texture` from `tile.kind`
- **THEN** it is evaluated by changes

#### Scenario: A rule that reads what it writes is not delta
- **WHEN** a `tick` rule sets `glow.level = glow.level * 0.9`
- **THEN** it is not evaluated by changes

#### Scenario: A reader of stdlib transforms is delta
- **WHEN** a `tick` rule over `each: Marker, WorldTransform` only sets `marker.height` from `WorldTransform.position.y`, and `FollowBodies` and `TransformPropagation` write `WorldTransform`
- **THEN** it is evaluated by changes, and an activation in which no transform changed runs it for no entity

#### Scenario: A reader of a user extern write is not delta
- **WHEN** a `tick` rule only sets `label.value` from `Score.points`, and a user extern rule writes `Score`
- **THEN** it runs on every activation

### Requirement: A delta handler runs for changed entities only
A delta handler SHALL run, in an activation, only for the entities with one of these since its last run:
- A field it reads was written.
- A trait it requires, excludes or tests was added or removed.
- A relation row it reads was added, removed or changed.
- The entity entered its selection.
- A field it writes was written by another handler or by the host.

A pair pass SHALL run the rows in which such an entity takes part. Its own writes SHALL NOT make an entity changed for itself.

#### Scenario: A copy between two cells
- **WHEN** a `late_tick` pair rule joins each upper cell to the base cell below it by equal coordinates and sets `base.texture = upper.texture`, and one upper texture changes
- **THEN** the next activation runs the one pair of that cell

#### Scenario: An overwrite chain stays correct
- **WHEN** rule A sets `cell.texture` for every tile, and rule B, ordered after A, sets it again for marked tiles on every activation
- **THEN** every activation runs A for the marked tiles, because B wrote the field A writes, and the textures equal those of a full run

#### Scenario: A new entity
- **WHEN** a tile is spawned
- **THEN** the next activation runs the rule for the new tile

#### Scenario: A host write
- **WHEN** host code patches a tile's `kind` through the registry
- **THEN** the next activation runs the rule for that tile

### Requirement: A full handler is skipped when nothing it reads changed
A handler that meets every delta condition except the pass shape or the reads of its own rows only (for example a pair pass without a two-way lookup, one with `order by:` or a `limit:` other than one row per written entity, a pass over cells or a row domain, or a read of a named entity) SHALL be evaluated fully (full). It SHALL run for its whole selection in an activation where any of its inputs or written fields changed since its last run, and SHALL NOT run otherwise.

#### Scenario: A limited pair rule
- **WHEN** a pair rule with `limit: 1 per marker` sets marker colors from their tiles and no input changed
- **THEN** the activation runs it for no row

### Requirement: Other phase handlers run on every activation
A phase-activated handler that emits, spawns, destroys, adds or removes a trait or a relation row, writes a field outside its own rows, reads a phase payload, input state or a clock, draws randomness, runs a world scan, calls a function that is not pure, reads a field it writes, or reads a trait a user extern rule writes SHALL run on every activation, as before this change.

#### Scenario: A timer
- **WHEN** a `fixed_tick` rule sets `timer.left = timer.left - fixed_tick.delta`
- **THEN** it runs for its whole selection on every activation

#### Scenario: A walk read from held keys
- **WHEN** a `fixed_tick` rule sets `body.velocity.x` when `input.down(MoveForward)` holds
- **THEN** it runs on every activation, and `--report-cost` names the input read

#### Scenario: A per-tick event
- **WHEN** a `tick` rule emits an event to every owned floor tile
- **THEN** it runs on every activation and every event is delivered

### Requirement: Load, restore and reset re-run every handler
After a load, a restore or any reset of the world, every delta and full handler SHALL run for its whole selection in its next activation.

#### Scenario: Restored game
- **WHEN** a saved game is restored
- **THEN** the first activation after the restore runs every delta handler for its whole selection

### Requirement: A check mode proves skipping
The backend SHALL offer a check mode for tests in which each skipped or narrowed handler also runs for its whole selection with its writes compared, and fails when a write would change a value. It is the one check build of `change-feeds`. In that build, an input changed by host code in an unsupported way SHALL fail at the next frame, naming the trait, the field and the entity, before any handler runs.

#### Scenario: A missed change is caught
- **WHEN** a test program in check mode changes an input through a path that does not report the change
- **THEN** the check fails and names the handler and the field

#### Scenario: A direct host write is named
- **WHEN** host code writes a tile's `kind` directly through the trait's storage in check mode
- **THEN** the next frame fails before any handler runs and names `kind`, its trait and the tile
