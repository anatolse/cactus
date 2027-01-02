## Purpose

Define which query shapes the compiler reports as unaccelerated, so a superlinear scan or a full scan for one key is never silent. Diagnostics describe cost; they never change behavior.

## Requirements

### Requirement: Superlinear scans are warned
The compiler SHALL warn, naming the rule and the scan's source location, when a world scan runs on either of these paths:
1. Once per row of a unary or pair pass triggered by a phase, when the pass's domain is not bounded by named entities or a `single` trait.
2. Inside a `for` loop over another world scan, for any trigger.

A warning SHALL be reported once per scan call. The check SHALL run on the whole linked program, because boundedness depends on every template and spawn.

#### Scenario: Per-row scan
- **WHEN** a `tick` rule has `each: Unit` and its body calls `physics.query_overlap_all(self, MASK, self)`, and spawned entities carry `Unit`
- **THEN** the compiler warns and names the rule

#### Scenario: Nested scan loop
- **WHEN** a handler with no domain runs `for a in physics.query_overlap_all(Probe, MASK, Probe):` and that loop calls `physics.query_overlap_all(self, MASK, self)`
- **THEN** the compiler warns and names the rule

#### Scenario: One scan per activation is linear
- **WHEN** a handler with no domain calls `physics.query_overlap_all(self, MASK, self)` once
- **THEN** no warning is reported

#### Scenario: A named row is not a multiplier
- **WHEN** a `tick` rule's domain can only match named entities and its body calls `physics.query_overlap_all(self, MASK, self)`
- **THEN** no warning is reported

#### Scenario: Event handlers are not multiplied
- **WHEN** a rule with `each: Unit` handles an ordinary event and calls `physics.query_overlap_all(self, MASK, self)`
- **THEN** no warning is reported, because the rows depend on how the event is delivered

### Requirement: A full scan for a key is warned
The compiler SHALL warn, naming the rule and the predicate, when a unary `where:` has a top-level conjunct that compares `self` or a field of a domain trait with `==` to an expression that does not read the row, and the domain is not bounded by named entities or a `single` trait. A unary `where:` with no such conjunct SHALL NOT be warned, because one visit per row is the cost of the pass.

#### Scenario: Key lookup
- **WHEN** a rule has `each: Unit as u` and `where: u.id == W[Want].id`, and spawned entities carry `Unit`
- **THEN** the compiler warns and names the rule

#### Scenario: Range filter
- **WHEN** a rule has `each: Health as hp` and `where: hp.current < 30.0`
- **THEN** no warning is reported

#### Scenario: Comparing two row fields
- **WHEN** a rule has `each: Unit as u` and `where: u.team == u.owner`
- **THEN** no warning is reported

### Requirement: The standard library is free of warnings
Compiling a program that uses any standard library module SHALL report no query cost warning located in a standard library file. The 3D editor example SHALL compile with `--warnings-as-errors`, because it fills the editor's pair rules from real templates.

#### Scenario: A stdlib rule introduces a scan
- **WHEN** a stdlib rule would trigger a query cost warning
- **THEN** a guard test fails until the rule is fixed

#### Scenario: The editor example is clean
- **WHEN** `examples/editor-3d` is compiled with `--warnings-as-errors`
- **THEN** the build passes

### Requirement: A template spawned repeatedly and never destroyed is warned
On the linked program, the compiler SHALL find every recurring spawn site: a `spawn` in a reachable handler that can run in more than one activation, meaning any reachable handler except one reachable only from `load` or from the startup arrival activation. For each template spawned at a recurring site, the compiler SHALL check whether a reachable handler other than an `unload` handler can destroy an entity of that template: by `destroy` of `self` or of a pair binding in a rule whose domain matches an archetype the template's entities can reach, by `destroy` of an `entity_id` the program does not pin down, by destroying an entity the template is spawned under, or by emitting `std.persistence.RestoreRequested`, since a successful restore replaces the whole world. When none can, the compiler SHALL warn at each recurring spawn site that the template is spawned repeatedly and never destroyed, naming the template, and SHALL suggest a `std.time.Span` with `std.time.Ending.Expires`, a rule that destroys it, or a `single` trait. A template that carries a `single` trait SHALL NOT be warned. Value guards SHALL be ignored, so the message SHALL NOT say that the population is unbounded or grows. The standard library and the maintained examples SHALL build without this warning.

#### Scenario: A spawn every tick with no destroyer
- **WHEN** a `tick` rule spawns `Spark` and no reachable rule destroys an entity with `Spark`'s traits
- **THEN** the compiler warns at the spawn that `Spark` is spawned repeatedly and never destroyed, and suggests `std.time.Span` with `std.time.Ending.Expires`

#### Scenario: A guarded spawn gets the same message
- **WHEN** a `tick` rule spawns `Boss` inside `if not arena.boss_spawned:` and nothing destroys `Boss`
- **THEN** the compiler warns that `Boss` is spawned repeatedly and never destroyed, and the message does not say its population is unbounded

#### Scenario: A lifetime bounds the population
- **WHEN** a `tick` rule spawns `Spark` and `Spark` carries `std.time.Span` and `std.time.Ending.Expires`
- **THEN** no warning is reported

#### Scenario: A load-time spawn
- **WHEN** an `on load` handler spawns ten `Tree` entities and nothing destroys them
- **THEN** no warning is reported

#### Scenario: A singleton template
- **WHEN** an event handler spawns `Cursor` repeatedly and `Cursor` carries a `single` trait
- **THEN** no warning is reported

#### Scenario: A world restore counts as a destroy
- **WHEN** a `tick` rule spawns `Spark`, nothing destroys it, and a reachable handler emits `std.persistence.RestoreRequested`
- **THEN** no warning is reported

#### Scenario: Teardown does not count
- **WHEN** a `tick` rule spawns `Spark` and only an `on unload` handler destroys entities with `Spark`'s traits
- **THEN** the compiler warns at the spawn

### Requirement: A world scan is a native that visits every candidate entity
A world scan SHALL be a call of a native function whose cost grows with the number of entities in the world: `std.physics.flat.query_cast_nearest`, `query_overlap_deepest` and `query_overlap_all`. A native that answers all calls of one pass from one traversal, such as `std.ui.stacking_order`, SHALL NOT be a world scan. The repository SHALL contain a test that fails when one of these natives is not classified.

#### Scenario: A physics query is a world scan
- **WHEN** a handler calls `physics.query_overlap_all(self, MASK, self)`
- **THEN** the call is a world scan

#### Scenario: Draw order is not a scan
- **WHEN** a rule over `each: ui.Node` calls `std.ui.stacking_order(self)`
- **THEN** no query cost warning is reported
