# projection-fusion Specification

## Purpose

Define when the compiler computes a projected trait inside its readers instead of storing it as a component, what each reader sees, and how the reports show it. Fusion never changes what a program observes: it is a choice of the generated code, made from the whole program.

## Requirements
### Requirement: A fusable projector makes one plain projection
A rule handler SHALL be a candidate projector of trait `T` only when it is a unary phase handler with no `where:`, `limit:`, `repeat:` or `order by:`, and its body is exactly one `project T` statement onto its own row whose every field is a pure expression of the row's own trait fields, module constants and literals. A candidate SHALL be fused only when the other requirements of this capability also hold; any other projector SHALL keep today's behavior.

#### Scenario: The plain pose
- **WHEN** a program draws stdlib sprites with no effect
- **THEN** `std.render.picture.PlainPose` and `PlainColor` are fused, and no `DrawnPose` or `DrawnColor` component is stored for an entity with no pose change or color change

#### Scenario: A filtered projector
- **WHEN** a rule with `where: thing.lit` projects `Glow` onto its row
- **THEN** it is not fused

#### Scenario: A projector that reads another entity
- **WHEN** a rule projects `Copy` with `x = Field[Board].scale`
- **THEN** it is not fused

### Requirement: A fused trait has no owner and no overlapping projector
A projection of `T` SHALL be fused only when no entity can own `T` (no archetype, `add`, durable write, native creation or `single` declaration gives it) and every other rule that projects `T` has a domain proven disjoint from the fused one.

#### Scenario: Two overlapping projectors
- **WHEN** two rules project `Copy` over domains the compiler cannot prove disjoint
- **THEN** neither is fused

#### Scenario: A trait an entity can own
- **WHEN** a template carries `Copy` and a rule projects `Copy`
- **THEN** the projection is not fused

### Requirement: Nothing changes a fused projector's inputs before its readers
A projection SHALL be fused only when no handler that may run after the projector and before a reader of `T` in the same frame writes, projects, adds or removes a trait the projector's domain or field expressions read.

#### Scenario: A writer in between
- **WHEN** a handler ordered after `PlainPose` and before `DrawSprites` writes `WorldTransform`
- **THEN** `PlainPose` is not fused

### Requirement: The projector runs before its readers
A projection SHALL be fused only when its projector's phase runs once per frame, and every reader of `T` runs after the projector in the same frame: in the projector's phase, ordered after it, or in a later phase of the frame. A spawn, an `add`, `remove` or `set` command, or an accumulation that commits after the projector ran and can change its domain or field reads SHALL make `T` unfusable.

#### Scenario: A reader that runs first
- **WHEN** a rule projects `Copy` in `render` and another rule reads `Copy` in `late_tick`
- **THEN** the projection is not fused

#### Scenario: A projector in fixed_tick
- **WHEN** a rule in `fixed_tick` projects `Copy` and a rule in `tick` reads it
- **THEN** the projection is not fused

### Requirement: Fusable reads
A use of a fused trait `T` SHALL be fusable only when it reads `T` on a handler's own row through a binding of its `each:` domain. The handler may be a unary phase handler, a drawing rule, or a stdlib renderer the backend lowers itself. A use of `T` in a `without:` filter, a pair or relation domain, a cross-entity or named-entity read, a trait match, a keep, a reduce, an event or lifecycle trigger, or an extern rule the backend does not lower SHALL make `T` unfusable in that program.

#### Scenario: A game rule that reads the drawn pose
- **WHEN** a game rule with `each: tf.DrawnPose as pose` reads `pose.position` on its own row
- **THEN** the plain pose is still fused, and the rule sees the same value as without fusion

#### Scenario: A filter on the drawn pose
- **WHEN** a rule declares `without: tf.DrawnPose`
- **THEN** `PlainPose` is not fused in that program

### Requirement: Readers visit the same rows
A reader of a fused trait `T` SHALL visit, in the same order, exactly the rows it would visit if the projection were stored.

#### Scenario: Plain and changed rows together
- **WHEN** a drawing rule reads `DrawnPose` and some of its rows have a `PoseChange`
- **THEN** it visits every row once, in creation order or its `order by:` order, as without fusion

### Requirement: Readers see the same values
For a row that another rule projected `T` onto, a reader SHALL see that projected value. For a row in the fused projector's domain, it SHALL see the value the projector's statement computes from the row, with unset fields at their declared defaults. A drawing rule's row buffer and draw runs SHALL be byte-identical with and without fusion.

#### Scenario: A sprite with a pose change
- **WHEN** one sprite has a `PoseChange` and the others have none
- **THEN** that sprite is drawn at its composed pose and the others at their `WorldTransform`, in the same order as without fusion

#### Scenario: Same row buffer
- **WHEN** a program with mixed layers, hidden sprites and two textures is drawn with and without fusion
- **THEN** each frame's row buffer and draw runs are the same bytes

### Requirement: Reports show fused projections
`--report-cost` SHALL list a fused projector with no cost term, marked as fused into its readers by name. `--explain-rule` for a fused projector SHALL say that it is fused and name its readers. With `--trace-rules`, the compiler SHALL fuse no projection, so a trace lists every row each projector projects.

#### Scenario: Cost report
- **WHEN** a sprite program is compiled with `--report-cost`
- **THEN** `PlainPose` is shown as fused into `DrawSprites`, with no `N(...)` term

#### Scenario: Traced program
- **WHEN** a sprite program is compiled with `--trace-rules`
- **THEN** `PlainPose` runs as a handler and its rows appear in the trace
