## Purpose
Define projected trait overlays: frame-local ECS facts created by handler code and consumed by later rules in the same frame.

## Requirements

### Requirement: Project statement creates projected trait facts
The DSL SHALL support a `project` statement that creates or patches a projected trait value for a target entity.

```cactus
project TraitName:
    field = value

project TraitName to target_entity:
    field = value
```

With no target expression, the target SHALL be `self` where that binding exists. For a live target, the statement SHALL update the table of this trait immediately, and later reads in the same handler SHALL see it. Pass membership SHALL be fixed at pass start, except in a tree walk (`rule-tree-walks`): there the binding the walk reads is matched when its entity is complete.

#### Scenario: Project marker trait to self
- **WHEN** a handler executes `project Grounded`
- **THEN** the current entity has a projected `Grounded` trait visible to later rules

#### Scenario: Project trait payload to another entity
- **WHEN** a handler executes `project InExplosion to hit.entity: damage = 10`
- **THEN** `hit.entity` has a projected `InExplosion` value with `damage = 10`

#### Scenario: A walk matches a parent it has just reached
- **WHEN** a rule joins `item` with its parent `above: Layout` and projects `Layout` to `item`, and only the root has `Layout` at pass start
- **THEN** a grandchild of the root also gets `Layout`, because its parent matches once the walk has reached it

### Requirement: A projection lasts until its phase runs again
A projected trait's values SHALL stay visible until the next activation of the phase its projectors run on. At the start of that activation, before any of its handlers runs, every value of the trait SHALL be dropped, and that activation's projectors SHALL give the new set. A frame boundary SHALL NOT clear projected values, so a reader in another phase or a later frame sees the last set.

#### Scenario: A child reads its parent's entry
- **WHEN** one handler projects a parent's layout and later reads it while visiting the child
- **THEN** it reads the parent's new layout in that invocation

#### Scenario: A tick with no event produces an empty table
- **WHEN** an `on Hit` projector ran in one tick and the next tick has no hits
- **THEN** no entity has its projected flash after the second tick

#### Scenario: Destruction removes a projected entry
- **WHEN** destruction of a projected target takes effect and another entity is spawned
- **THEN** the old identity leaves the table and the new identity inherits no entry

#### Scenario: A projection survives the frame boundary
- **WHEN** a `late_tick` handler projects `Lit` onto `e` in frame N, and an `input` handler of frame N+1 has `each: Lit`
- **THEN** the `input` handler matches `e` in frame N+1

#### Scenario: The next activation replaces the set
- **WHEN** a `late_tick` handler projects `Lit` onto `e` in frame N and onto `f` only in frame N+1
- **THEN** after `late_tick` of frame N+1 starts, `e` no longer carries `Lit`, and `f` carries it once its projector ran

#### Scenario: A phase that does not run keeps the set
- **WHEN** a `fixed_tick` handler projects `Lit` onto `e`, and the next frame runs no `fixed_tick` repetition
- **THEN** `e` still carries `Lit` during that frame

### Requirement: A projected trait has projectors on one phase
Every projector of one trait, authored or extern, SHALL run on the clock of one phase. A handler on a phase trigger runs on that phase. Event and lifecycle projectors inherit the clocks of all reachable delivery paths, including delayed paths. The compiler SHALL reject a host path or multiple clocks. It SHALL name the trait and show a path from each conflicting clock to its projector, or the host path alone for a host-only projector.

#### Scenario: Two phases are rejected
- **WHEN** one handler on `input` and one on `late_tick` both project `Lit`
- **THEN** compilation fails with an error naming `Lit` and both handlers

#### Scenario: An event projector on one phase is accepted
- **WHEN** a `tick` pair rule emits `Hit`, and the only handler of `Hit` projects `DamageFlash`
- **THEN** the program compiles, and `DamageFlash` is replaced at every `tick` activation

#### Scenario: One handler reached from two clocks
- **WHEN** both `tick` and `input` can emit `Hit` to the same projector
- **THEN** the diagnostic identifies the trait and shows both paths to that handler

#### Scenario: A projector on the host clock is rejected
- **WHEN** an `on load` handler projects `Lit`
- **THEN** compilation fails with an error naming `Lit` and the handler

### Requirement: A projected trait is never stored
A trait that any reachable handler projects SHALL have no other writer. Declaring it on an entity or template, `single`, native creation, `add`, `set`, `remove`, a field write through any alias, `keep`, and an external capability to perform any of these mutations of it SHALL be compile errors that name the trait and the projector.

#### Scenario: A template carrying a projected trait is rejected
- **WHEN** a template declares `ScreenLabel` and a handler projects `ScreenLabel`
- **THEN** compilation fails with an error naming `ScreenLabel`, the template and the projector

#### Scenario: A field write to a projected trait is rejected
- **WHEN** a handler with `each: Lit as l` writes `l.level = 2` and another handler projects `Lit`
- **THEN** compilation fails with an error naming `Lit`

#### Scenario: Removing a projected trait is rejected
- **WHEN** a handler issues `remove Lit` and a reachable projector defines `Lit`
- **THEN** compilation fails with the trait, the removal site and the projector

### Requirement: Observations of projected entries are determinate
The compiler SHALL accept potentially conflicting projections only when the language orders them or it proves that their permitted orders preserve observations. An unresolved conflict SHALL identify the trait, the common fields and the conflicting producers.

Two projections of one trait potentially conflict when both blocks name a common field and one entity can be the target of both. This SHALL hold for every kind of rule domain. Projections that name no common field preserve observations in either order, because a projection patches its entry. Two projections of a trait with no fields SHALL NOT conflict.

#### Scenario: Competing values for one key
- **WHEN** two unordered handlers can project different values of the same field on the same target
- **THEN** compilation fails and names both producers

#### Scenario: Two pair rules compete for one field
- **WHEN** two `pairs:` rules on `render`, with no order between them, run `project Mark to b` with different values of `glow`
- **THEN** compilation fails and names both rules and `Mark.glow`, in either order of their declarations

#### Scenario: A unary and a pair rule compete for one field
- **WHEN** an `each: Node` rule and a `pairs:` rule whose target binding requires `Node`, with no order between them, both project `Mark` with `glow`
- **THEN** compilation fails and names both rules

#### Scenario: Different fields need no order
- **WHEN** two unordered `each: Node` rules project `Mark`, one naming only `glow` and the other only `size`
- **THEN** the program compiles, and a later reader sees both values

#### Scenario: Ordered updates to one key
- **WHEN** the same handlers are legally ordered and both project that field
- **THEN** a subsequent reader sees the later value

### Requirement: Projected trait values are coalesced, not accumulated
Projected trait state SHALL contain at most one projected value per `(entity, trait)` at a time. A `project` statement SHALL patch the entry of its target: a target with no entry gets one with the field defaults, then the fields the block names are written and the other fields keep their values. Unlike `add T:`, it never resets fields it does not name.

Projected traits SHALL NOT create multiple per-entity facts. Multiple occurrences SHALL be modeled with events or explicit bounded foreach logic.

#### Scenario: Repeated projection coalesces by entity and trait
- **WHEN** a handler projects `DamageFlash` to the same entity twice in one activation
- **THEN** the entity has one projected `DamageFlash` value rather than two accumulated records

#### Scenario: Events remain the multiple occurrence model
- **WHEN** two independent damage occurrences must both be processed
- **THEN** authored code uses `emit Damage` for each occurrence rather than relying on accumulated projected traits

#### Scenario: Projections of different fields combine
- **WHEN** one handler projects `PoseChange` with `shift = s` and another handler of the same activation projects `PoseChange` with only `scale = k` to the same entity
- **THEN** a later reader sees `shift = s` and `scale = k`, in either order of the two handlers

#### Scenario: A field no projection names keeps its default
- **WHEN** the only projection of `PoseChange` to an entity in an activation names `scale`
- **THEN** a later reader sees `shift` at its declared default

### Requirement: Projected traits participate in rule filtering
Rule `each:` and `without:` matching SHALL consider both durable trait state and projected trait state visible at the time the rule handler is scheduled.

`after:` ordering constraints SHALL be the author-facing mechanism for ensuring a consumer rule runs after a producer rule that projects traits.

#### Scenario: Later rule filters projected trait
- **WHEN** `DetectGround` projects `GroundContact` and `ApplyGroundState` has `each: GroundContact as ground` with `after: DetectGround`
- **THEN** `ApplyGroundState` matches the entity during the same frame and may access `ground` fields

#### Scenario: Exclude sees projected traits
- **WHEN** an entity has a projected `Suppressed` trait and a later rule has `without: Suppressed`
- **THEN** that entity is skipped by the later rule for the current frame

### Requirement: Projected traits support VFX and render hints
Projected traits SHALL be suitable for transient presentation facts consumed by later gameplay, VFX, render, or backend-owned rules in the same frame.

Examples include damage flash, tint override, outline, current-frame camera shake intent, impact markers, and highlight state. Long-lived effects SHALL continue to use events, spawned entities, or durable traits.

#### Scenario: Damage flash projected for render consumption
- **WHEN** gameplay projects `DamageFlash` during `tick`
- **THEN** a later render/VFX rule in the same frame can filter on `DamageFlash` and render the entity with a flash effect

#### Scenario: Long-lived VFX uses spawned entity instead
- **WHEN** an effect needs to persist across multiple frames, such as a particle emitter or floating damage number
- **THEN** it is modeled as a spawned entity or durable state rather than a projected trait

### Requirement: Projection bookkeeping makes no steady-state allocation
The runtime state that tracks projected values SHALL keep its storage across activations. Once an activation has projected a trait onto a given number of entities, later activations that project it onto at most that many entities SHALL make no heap allocation for this bookkeeping.

#### Scenario: Per-frame layout projections reuse storage
- **WHEN** a UI arrangement projects `ComputedLayout` onto the same 150 nodes every frame
- **THEN** after the first frame projection bookkeeping makes no heap allocation
