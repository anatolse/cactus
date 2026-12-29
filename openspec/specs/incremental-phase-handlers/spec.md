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
- It reads no field that it writes, except a join write's read of its own target. It reads no trait that a user extern rule writes. A trait that only stdlib extern rules write is read like any other.
- It reads only its own rows: no named entity, single trait, link, relation end, relation test or `exists`.
- Its pass can find the rows of one entity: a unary pass over entities, or a pair pass that writes one binding and whose bindings are joined by equalities that can be looked up from both ends.
- It has no `order by:`, and no `limit:` other than `limit: 1 per` the one binding it writes.

#### Scenario: A unary appearance rule is delta
- **WHEN** a `tick` rule over `each: Tile` only sets `cell.texture` from `tile.kind`
- **THEN** it is evaluated by changes

#### Scenario: A rule that reads what it writes is not delta
- **WHEN** a `tick` rule sets `glow.level = glow.level * 0.9`
- **THEN** it is not evaluated by changes

#### Scenario: A join write is delta
- **WHEN** a `late_tick` rule over unit markers only sets `draw.visible = false`
- **THEN** it is evaluated by changes

#### Scenario: Overwrites mixed with a bool literal are delta
- **WHEN** a `tick` rule sets `draw.visible = fraction > 0.0` in one match arm and `draw.visible = true` in another
- **THEN** it is evaluated by changes, since a bool literal overwrites its field like any assignment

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
- A field it writes was written by a handler outside its field fold, or by the host.
- It reads a fused projection (`projection-fusion`), and one of the above holds for what the projector reads.

A pair pass SHALL run the rows in which such an entity takes part. Its own writes, and the writes of the other members of its fold, SHALL NOT make an entity changed for it.

#### Scenario: A copy between two cells
- **WHEN** a `late_tick` pair rule joins each upper cell to the base cell below it by equal coordinates and sets `base.texture = upper.texture`, and one upper texture changes
- **THEN** the next activation runs the one pair of that cell

#### Scenario: An overwrite chain stays correct
- **WHEN** rule A sets `cell.texture` for every tile, and rule B, ordered after A, sets it again for marked tiles
- **THEN** an activation in which nothing changed runs neither rule, a tile that leaves the marked set gets A's texture at the next activation, and the textures equal those of a full run

#### Scenario: A new entity
- **WHEN** a tile is spawned
- **THEN** the next activation runs the rule for the new tile

#### Scenario: A host write
- **WHEN** host code patches a tile's `kind` through the registry
- **THEN** the next activation runs the rule for that tile

#### Scenario: The source of a fused projection changes
- **WHEN** a `tick` rule projects `Copy: value = s.value`, the projection is fused into a `late_tick` rule that sets `o.total = c.value + 1`, and `s.value` changes from 1 to 11 for one entity
- **THEN** the next `late_tick` runs the reader for that entity, and `o.total` is 12

### Requirement: A full handler is skipped when nothing it reads changed
A handler that meets every delta condition except the pass shape or the reads of its own rows only (for example a pair pass without a two-way lookup, one with `order by:` or a `limit:` other than one row per written entity, a pass over cells or a row domain, or a read of a named entity) SHALL be evaluated fully (full). It SHALL run for its whole selection in an activation where any of its inputs changed, or a field it writes was written by a handler outside its field fold or by the host, since its last run. It SHALL NOT run otherwise. Inside a fold whose other members run for some entities, it SHALL also run for those entities.

#### Scenario: A limited pair rule
- **WHEN** a pair rule with `limit: 1 per marker` sets marker colors from their tiles and no input changed
- **THEN** the activation runs it for no row

#### Scenario: A full member of a fold
- **WHEN** a full rule sets owned markers to their owner's color after a delta rule that sets every marker's color from its tile, and one tile's kind changes
- **THEN** the full rule runs for that tile's marker only, unless one of its own inputs changed

### Requirement: Other phase handlers run on every activation
A phase-activated handler SHALL run on every activation, as before this change, when it does any of these:
- emits, spawns or destroys;
- adds or removes a trait or a relation row;
- writes a field outside its own rows;
- reads a phase payload, input state or a clock;
- draws randomness, runs a world scan, or calls a function that is not pure;
- reads a field it writes, other than by a join write;
- reads a trait a user extern rule writes.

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
The backend SHALL offer a check mode for tests. In it, each skipped or narrowed handler that is a fold of its own also runs for its whole selection with its writes compared, and fails when a write would change a value. A fold of several members SHALL instead have every member run for its whole selection in schedule order, and SHALL fail when the final value of a fold field differs from the value the narrowed run gave. The check failure SHALL name the fold's first member, the field and the entity. It is the one check build of `change-feeds`. In that build, an input changed by host code in an unsupported way SHALL fail at the next frame, naming the trait, the field and the entity, before any handler runs.

#### Scenario: A missed change is caught
- **WHEN** a test program in check mode changes an input through a path that does not report the change
- **THEN** the check fails and names the handler and the field

#### Scenario: A missed change in a fold is caught
- **WHEN** a fold's narrowed run leaves a marker with a color that a full run of all its members would change
- **THEN** the check fails and names the fold's first member, `ModelRenderer.color` and the marker

#### Scenario: A direct host write is named
- **WHEN** host code writes a tile's `kind` directly through the trait's storage in check mode
- **THEN** the next frame fails before any handler runs and names `kind`, its trait and the tile

### Requirement: Writers of one field form a fold
In one phase activation, the handlers that write a field SHALL form a field fold when every write to it is an overwrite (`f = expr` with no read of `f`) or a join (`f = max(f, x)`, `f = min(f, x)`, `f = f or c`, `f = f and c`, `f = true`, `f = false`), no handler reads the field between two of them in the schedule, and each of them is delta or full. Two writers of a field SHALL be in one fold only when some reachable entity may lie in both of their target domains, and a handler between them SHALL cut the fold only when its domain may meet theirs. Folds that share a handler SHALL be one fold. A handler outside every fold is a fold of its own.

#### Scenario: Layered marker colors
- **WHEN** `tick` rules set `draw.color` of map markers from the tile, then from the owner, then from the room, each ordered by `after:`
- **THEN** the three rules form one fold of `ModelRenderer.color`

#### Scenario: Hide, then show
- **WHEN** one `late_tick` rule sets `draw.visible = false` for every unit marker, and a rule after it sets `draw.visible = true` for the known ones
- **THEN** the two rules form one fold of `ModelRenderer.visible`

#### Scenario: A reader between two writers
- **WHEN** rule A sets `draw.color`, rule B reads `draw.color`, and rule C sets `draw.color`, ordered A, B, C
- **THEN** neither A nor C is in a fold, and each runs as its own delta pass

#### Scenario: An accumulation is no fold member
- **WHEN** a rule sets `timer.left -= tick.delta`, and another rule sets `timer.left` after it
- **THEN** the first rule is in no fold with the second, and runs on every activation

#### Scenario: Writers on entities that never meet
- **WHEN** map-marker rules set `draw.color` of markers, and health-bar rules set `draw.color` of bars, and no reachable entity is both a marker and a bar
- **THEN** the marker rules and the bar rules form two folds, and a cut in one does not cut the other

#### Scenario: A rule writing two fields
- **WHEN** a rule sets `draw.color` and `draw.visible`, a rule before it sets `draw.color`, and a rule after it sets `draw.visible = false`
- **THEN** the three rules form one fold of both fields

### Requirement: A field fold runs for its changed entities only
A field fold SHALL run its members, each at its own place in the schedule, only for the entities that, since the fold's last run, had a change that would change the input of one of its members, as "A delta handler runs for changed entities only" defines. A write to a fold field by a member of the same fold SHALL NOT count as a change. A write by any other handler or by the host SHALL count. An activation with no such entity SHALL run no member. When an input of a full member changed, or a member's `when:` gate opened or closed, the fold SHALL run every member for its whole selection, since such a change cannot be traced to entities.

#### Scenario: A quiet frame
- **WHEN** the layered marker colors ran once and nothing changed since
- **THEN** the next activation runs none of the three rules

#### Scenario: A change under an overlay
- **WHEN** the kind of one owned tile changes
- **THEN** the next activation runs each of the three rules for that tile's marker only, and the marker keeps the owner color

#### Scenario: Leaving an overlay
- **WHEN** a tile loses its owner
- **THEN** the next activation runs the fold for its marker, and the marker gets the tile color

### Requirement: Readers learn a fold's net changes
After a fold's last member runs in an activation, the readers of a fold field SHALL learn exactly the entities whose value of that field differs from its value before the fold's first member ran. Values that a member writes and a later member overwrites in the same activation SHALL NOT reach any reader.

#### Scenario: An overwrite that changes nothing
- **WHEN** the fold runs for an owned marker whose tile changed kind, and the marker ends with the same owner color
- **THEN** no reader of `ModelRenderer.color` learns that marker

### Requirement: A fold member may have any gate
A member of a field fold SHALL accept every `when:` condition that a rule outside a fold accepts. The fold SHALL compare the value of the whole condition with its value at the last run, and not the values that the condition reads. The result SHALL equal the result of running every member for its whole selection.

#### Scenario: A comparison in a gate
- **WHEN** one of two rules that write the same field has `when: A[Gate].level >= 1`
- **THEN** the generated program compiles and applies the rule only while the level is at least 1

#### Scenario: A compound gate closes
- **WHEN** the gate of a member is `a and b >= 1`, it is open, and `b` becomes 0
- **THEN** the next activation runs every open member for its whole selection, and the closed one for none

#### Scenario: The condition keeps its value
- **WHEN** a field that the gate reads changes and the condition stays true
- **THEN** the next activation runs no member of the fold
