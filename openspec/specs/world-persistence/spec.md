## Purpose

Define format-independent capture of live archetype instances, persistent values, construction data, and entity relationships into a typed snapshot document.

## Requirements

### Requirement: Explicit fields determine entity eligibility
A live entity SHALL be captured if a trait in its originating archetype's declared trait set declares at least one persist field, or if a currently attached trait declares one. Construction overrides, marker traits, and `std.core.KeepOnLoad` SHALL NOT grant eligibility. Archetype eligibility SHALL survive removal of its persistence-bearing traits. No record SHALL be emitted for an ineligible entity.

#### Scenario: Customized particles remain ephemeral
- **WHEN** a particle has spawn position, color, and lifetime overrides but neither its archetype's traits nor its attached traits has a persist field
- **THEN** capture emits no record for it

#### Scenario: Removed persistent trait preserves archetype eligibility
- **WHEN** a boss archetype includes a trait with persist health and gameplay removes that Health trait
- **THEN** capture includes the boss and records Health as absent

#### Scenario: Dynamic persistent trait changes eligibility
- **WHEN** an originally ephemeral entity gains a trait with a persist field
- **THEN** it becomes eligible while that trait is attached
- **AND** removing the trait makes it ephemeral again if no other eligibility condition holds

#### Scenario: Scene survivor is not automatically eligible
- **WHEN** an entity carries `std.core.KeepOnLoad` but no persistence-bearing trait
- **THEN** capture emits no record for it

### Requirement: Records carry archetype identity and evaluated construction data
Each captured entity record SHALL identify its resolved originating archetype node and carry the evaluated original construction parameters and overrides needed to reconstruct its unmarked state, alongside its current persist values. Construction values SHALL be the values evaluated once at creation, not re-evaluated expressions and not later unmarked mutations. Authored entity declaration overrides SHALL belong to that entity's archetype baseline rather than its construction data.

#### Scenario: Boss records its archetype rather than trait defaults
- **WHEN** a Health trait defaults maximum to 100, a Boss archetype sets it to 500, and current health is persistent
- **THEN** the record identifies the Boss archetype node, whose baseline supplies maximum 500, and carries the saved current health

#### Scenario: Override records initial rather than latest unmarked value
- **WHEN** an eligible enemy is spawned with unmarked maximum 700 and later maximum becomes 900
- **THEN** the record's construction data carries 700
- **AND** an explicitly persistent field records its latest value instead

#### Scenario: Parameter expression is evaluated once
- **WHEN** a constructor argument is evaluated from runtime state at spawn
- **THEN** the record carries the evaluated argument and capture does not evaluate that expression again

### Requirement: Provenance tracking is bounded by whole-program analysis
Construction provenance SHALL be retained for every entity that the program can make eligible, including currently ephemeral entities whose archetype can gain a persistence-bearing trait. When no path in the linked program attaches a persistence-bearing trait to an entity, entities of never-eligible archetypes SHALL carry no construction metadata. A separate construction copy of a trait SHALL be kept on an entity of an archetype node only when some path in the linked program can change a non-persist field of that trait on such an entity after it is made: a handler or extern field write, a `set` command, a `project` block, or a write through a named entity. Otherwise capture SHALL record the trait's live value as its construction values, which equals them because nothing can have changed it. Native and authored creation and structural paths SHALL maintain the same provenance. Capture SHALL fail with a diagnostic rather than emit an eligible record with missing provenance.

#### Scenario: Particle-only program pays no provenance cost
- **WHEN** a program never adds a persistence-bearing trait at runtime
- **THEN** its ephemeral particle archetypes carry no construction metadata

#### Scenario: Later-eligible entity keeps its provenance
- **WHEN** a program can add a persistence-bearing trait and an ephemeral entity later gains it
- **THEN** its original construction data is still available to capture

#### Scenario: Native spawn participates in provenance
- **WHEN** a contracted extern handler creates an eligible entity through its generated spawn capability
- **THEN** capture retains its archetype and evaluated construction overrides just as for an authored spawn

#### Scenario: An unwritten trait keeps no copy
- **WHEN** an eligible cell archetype carries `BoxCollider` and no handler, `set`, `project` or extern rule can change `BoxCollider` on a cell
- **THEN** cells keep no separate construction copy of `BoxCollider`, and a saved cell records its box size as construction data

#### Scenario: A persist-only write keeps no copy
- **WHEN** handlers write only a `persist` field of a cell's `Cell` trait
- **THEN** cells keep no separate construction copy of `Cell`, and a saved cell records its coordinates as construction data and its texture as a persist value

#### Scenario: A written trait keeps its copy
- **WHEN** a handler can change a non-persist field of an eligible enemy's `Health` after it is made
- **THEN** the enemy keeps a construction copy, and capture records the value it was made with rather than the changed one

#### Scenario: A projection counts as a write
- **WHEN** a handler can `project` a trait onto an eligible archetype
- **THEN** that archetype's entities keep a construction copy of the trait

### Requirement: Runtime structure and trait incarnations are recorded
Records SHALL carry the entity's final attached traits, including marker traits, and SHALL record baseline traits that were removed as absent. Each currently attached trait incarnation SHALL record its own initialization baseline and persist values. Removed traits SHALL contribute no field payloads. Projected traits SHALL NOT be captured as durable structure.

#### Scenario: Added marker and removed component are recorded
- **WHEN** an eligible enemy gains Poisoned and loses Shield
- **THEN** the record includes Poisoned and marks Shield absent

#### Scenario: Removed and re-added baseline trait records new initialization
- **WHEN** a baseline trait is removed and later added again
- **THEN** the record carries the current incarnation's initialization values and persist state rather than the removed incarnation's

### Requirement: Snapshots use stable canonical identities
Snapshots SHALL identify archetypes, nested child roles, traits, fields, enums, and declared assets and inputs by stable canonical module-qualified identities, independent of generated indices, allocation order, and source line numbers. Entities SHALL be referenced by document-local identities, including references nested in structs, lists, and construction values. Cycles and forward references among included records SHALL be representable. References to ineligible, excluded, or previously destroyed entities SHALL be recorded as a distinguished absent value that preserves equality of repeated references to the same absent target, without capturing the target.

#### Scenario: Mutual targets are recorded
- **WHEN** two included enemies persist references to one another
- **THEN** each record references the other's document identity

#### Scenario: Ephemeral target stays absent
- **WHEN** an included enemy persists a reference to an excluded particle
- **THEN** the reference is recorded as absent
- **AND** the particle is not implicitly captured

#### Scenario: Resource identity is independent of allocation order
- **WHEN** declared assets receive runtime handles in a given order
- **THEN** records reference canonical asset declarations rather than numeric runtime handles

### Requirement: Hierarchy and creation order are recorded
Records SHALL carry parent links between included entities and SHALL preserve relative creation order among included entities. A record whose parent is not itself included SHALL be recorded as a root, without adding a record for the parent. Destroyed and excluded archetype children SHALL NOT be recorded. Named authored entity bindings SHALL be recorded by canonical identity.

#### Scenario: Deleted child is not recorded
- **WHEN** a hierarchical archetype child was destroyed before capture
- **THEN** capturing the parent emits no record for that child

#### Scenario: Saved child has an ephemeral parent
- **WHEN** a saved child's parent has no persistence eligibility
- **THEN** the child is recorded as a root and no parent record is added

#### Scenario: Reparenting is recorded
- **WHEN** an included entity was reparented at runtime to another included entity
- **THEN** the record carries the current parent, not the archetype's parent

### Requirement: The typed schema describes value meaning
Capture SHALL produce a canonical schema descriptor and a typed snapshot without imposing a byte format. The descriptor SHALL cover reconstructible archetypes, baseline values, field identities, and each field's meaning: its language type with integer and floating widths and vector lanes as the language defines them, and every meaning fact declared on the field. It SHALL also cover persistence masks, enum identities, and nested structs and lists. It SHALL NOT depend on how a backend stores a value, on codegen options, or on the compiler's analysis of how the program uses a field. It SHALL exclude function bodies unrelated to construction. Ordering SHALL be canonicalized before fingerprinting so that declaration reordering and import aliasing produce an identical descriptor. Scalars, nested structs and lists, enums, strings, entity references, and declared asset and input references SHALL be representable without silent narrowing or raw native handle encoding. Raw resource pointers, registry handles, and padding SHALL NEVER be portable payloads. Unsupported reconstruction or persistent field types SHALL produce actionable field-path diagnostics rather than silently omitting values. Configured collection and depth limits SHALL be enforced during capture.

#### Scenario: Nested values are representable
- **WHEN** a persistent field contains a list of structs with enums, strings, and entity references
- **THEN** the snapshot retains their types and records references by document identity

#### Scenario: Declaration reordering does not change the descriptor
- **WHEN** trait declarations are reordered or a module is imported under a different alias
- **THEN** the canonical descriptor and its fingerprint are unchanged

#### Scenario: Unsupported field type is diagnosed
- **WHEN** a persist field has a type the schema cannot represent
- **THEN** compilation reports the field path and the unsupported type instead of omitting the value

#### Scenario: Backend options do not change the descriptor
- **WHEN** one program is compiled with and without `--parallel-handlers`
- **THEN** the canonical descriptor and its fingerprint are identical

### Requirement: Capture observes a committed, consistent world
Capture SHALL run outside any activation, after the originating activation's complete handler and event cascade and its structural and lifecycle commit drain. It SHALL produce an owned snapshot that no later gameplay mutation can alter, and SHALL NOT run ordinary gameplay handlers, mutate the live world, or create entities.

#### Scenario: Save observes committed spawn
- **WHEN** an activation queues an eligible spawn and a save request
- **THEN** the captured snapshot includes the committed entity even though the request was emitted before the spawn command applied

#### Scenario: Capture does not disturb the world
- **WHEN** a snapshot is captured
- **THEN** the live world's entities, traits, and field values are unchanged afterwards

### Requirement: Restore reconstructs recorded nodes with defined precedence
Restore SHALL create only the nodes present in the document. For each record it SHALL apply archetype defaults, then evaluated original construction parameters and overrides, then the current trait incarnation's initialization values, then persist values. Spawn expressions and template arguments SHALL NOT be re-evaluated. Unmarked mutations made after construction SHALL NOT reappear. Restore SHALL NOT regenerate a template's other children.

#### Scenario: Boss uses its archetype rather than trait defaults
- **WHEN** a Health trait defaults maximum to 100, a Boss archetype sets it to 500, and current health was persistent
- **THEN** restore sets maximum to 500 and current health to its saved value

#### Scenario: Override restores initial rather than latest unmarked value
- **WHEN** an eligible enemy was spawned with unmarked maximum 700 and maximum later became 900
- **THEN** restore sets maximum to 700
- **AND** an explicitly persistent field restores its latest saved value

#### Scenario: Parameter expression is not replayed
- **WHEN** a record carries a constructor argument evaluated from runtime state before the save
- **THEN** restore uses the recorded value and does not evaluate that expression

#### Scenario: Removed and re-added baseline trait restores its current incarnation
- **WHEN** a record carries a baseline trait that was removed and later added again
- **THEN** restore applies the recorded incarnation's initialization and persist state, not the removed incarnation's

### Requirement: References resolve to fresh handles
Restore SHALL allocate runtime handles for all records before applying any reference, so forward references and cycles among included records resolve. Document identities SHALL map to those handles, including references nested in structs, lists, and construction values. Recorded absent references SHALL restore as stale values on which total entity operations remain safe, preserving equality of repeated references to the same absent target. A reference naming an identity that the document does not include SHALL be rejected as malformed. Named authored entity bindings SHALL resolve to restored instances, or resolve stale when absent.

#### Scenario: Mutual targets restore
- **WHEN** two included enemies reference one another
- **THEN** each restored target resolves to the other restored entity

#### Scenario: Absent target stays stale
- **WHEN** an included enemy references an excluded particle
- **THEN** the restored reference is stale, total entity operations remain safe, and no particle is created

#### Scenario: Dangling document reference is malformed
- **WHEN** a reference names a document identity with no matching record
- **THEN** validation rejects the document before the world is replaced

### Requirement: Hierarchy and creation order are restored
Restore SHALL reproduce included parent relationships, including runtime reparenting, and SHALL preserve the recorded relative creation order among restored entities. A record whose parent is absent SHALL become a root; no record SHALL be added for the missing parent, and the record SHALL NOT be discarded. Destroyed and excluded archetype children SHALL NOT be recreated.

#### Scenario: Deleted child does not return
- **WHEN** a hierarchical archetype child was destroyed before capture
- **THEN** restoring the parent does not recreate that child

#### Scenario: Saved child has an ephemeral parent
- **WHEN** a saved child's parent had no persistence eligibility
- **THEN** the child restores as a root

#### Scenario: Ordering survives container changes
- **WHEN** the restored backend assigns different native handles or storage positions
- **THEN** creation-order-based selection among restored entities retains its previous relative order

### Requirement: Documents are fully validated before the world changes
Restore SHALL validate a decoded document before it changes the active world: compatibility of the schema descriptor, known archetypes, traits and fields, value kinds and ranges, complete construction values, unique identities, legal trait sets, no hierarchy cycle, resolvable references, and the size and depth limits. Diagnostics SHALL accumulate and name field paths rather than stop at the first problem.

#### Scenario: Incompatible baseline is rejected
- **WHEN** a document was captured against a different archetype default descriptor
- **THEN** restore reports incompatible schema before changing the active world

#### Scenario: Malformed document is diagnosed by field path
- **WHEN** a document carries a value of the wrong kind and a duplicate identity
- **THEN** restore reports both with their field paths and leaves the world unchanged

#### Scenario: Record with an unreachable trait set is rejected
- **WHEN** an adapter rewrites a document so a record carries a trait set that is not a reachable archetype of the running program
- **THEN** restore reports the record's path as an illegal trait combination and leaves the world unchanged

#### Scenario: Child recorded before its parent is rejected when the program never reparents
- **WHEN** the running program has no reachable reparent source and an adapter reorders a document so a child record precedes its parent's record
- **THEN** restore reports the child's path as invalid data and leaves the world unchanged

#### Scenario: Child recorded before its parent is accepted when the program reparents
- **WHEN** the running program has a reachable reparent source and a document records a reparented entity before its new parent
- **THEN** restore accepts the document and reproduces the parent link

### Requirement: Restore publishes an atomic replacement without gameplay creation effects
Successful restore SHALL replace the complete active ECS world, including previously live ephemeral entities and entities carrying `std.core.KeepOnLoad`, with the reconstructed snapshot. An empty compatible document SHALL produce an empty world. Reconstruction SHALL be staged: validation, allocation, and runtime resource preparation failures SHALL leave the previous world and its usable resources intact and SHALL release staged resources. No staged entity or resource SHALL be observable before publication. Ordinary spawn, destroy, load, and unload gameplay handlers SHALL NOT run as a consequence of replacement, while backend resource preparation and cleanup SHALL still occur. Completion SHALL be observable only after references, named bindings, and runtime resources are usable.

#### Scenario: Failed staging preserves the world
- **WHEN** resource preparation fails while constructing a restored world
- **THEN** the old world remains active, temporary resources are released, and restore reports failure with no gameplay lifecycle effects

#### Scenario: Restore does not repeat spawn rewards
- **WHEN** a saved entity's archetype has a spawn handler that creates loot
- **THEN** restoration does not execute that handler or duplicate loot

#### Scenario: Empty save replaces populated world
- **WHEN** an empty compatible document is restored over a populated world
- **THEN** no old ECS entity survives, including entities carrying `std.core.KeepOnLoad`

### Requirement: Old-world entity handles are unobservable after publication
Publication SHALL reset runtime state that holds entity handles from the replaced world, including pointer hover and capture state, pending-destruction sets, editor selection and camera state, and spatial or scheduler caches. No such handle SHALL be readable as a live entity of the restored world. This requirement SHALL be satisfied by resetting the holders; it SHALL NOT require restored entities to avoid reusing the numeric identifiers or versions of the replaced world.

#### Scenario: Stale hover target does not select a restored entity
- **WHEN** the pointer was hovering an entity in the replaced world
- **THEN** after publication no hovered entity is reported, rather than a restored entity that happens to reuse the identifier

#### Scenario: Ephemeral content is rebuilt by gameplay, not resurrected
- **WHEN** a restored world contains no camera because no camera archetype was eligible
- **THEN** gameplay can rebuild it in response to the restore outcome event, and nothing from the replaced world persists implicitly

### Requirement: Unset asset handles round-trip as unset
A recorded asset-reference field that holds no asset SHALL be captured as the empty declaration name, which no declaration can have, and SHALL restore as an unset handle instead of failing resource preparation.

#### Scenario: Air cells keep no texture
- **WHEN** a save contains cells whose persistent `texture_id` field was never assigned
- **THEN** the restore succeeds and those fields are unset again

### Requirement: Documents hold large worlds
Restore SHALL accept documents of up to 4,194,304 entity records, a limit separate from the per-collection limit on list values. A world whose every voxel cell is an entity SHALL save and restore within that limit.

#### Scenario: A full voxel world restores
- **WHEN** a world with 196,608 persistent cell entities is saved and loaded
- **THEN** the restore succeeds and every cell comes back

### Requirement: Snapshot memory follows the recorded data
An in-memory snapshot SHALL store each canonical identity (archetype node, trait, field, enum variant, declared asset or input) at most once per document, and SHALL store field values without a per-value name or a per-value heap allocation. Capture and restore SHALL make a number of heap allocations that does not grow with the number of recorded values, apart from string, list and other variable-length values. Canonical identities SHALL remain readable by name through the snapshot, and validation diagnostics SHALL keep identifying field paths by name.

#### Scenario: A full voxel world captures compactly
- **WHEN** a world with 196,608 persistent cell entities is captured
- **THEN** the snapshot occupies at most 256 bytes per entity record, and capture makes fewer than 1,000 heap allocations

#### Scenario: Names are readable by canonical identity
- **WHEN** a test or adapter reads a captured record's `std.voxel.volume.Cell` trait field `x`
- **THEN** it gets the recorded value by those names, without knowing the running program's generated indices

#### Scenario: Validation still names the field
- **WHEN** an adapter returns a document in which one record's field holds a value of the wrong kind
- **THEN** restore fails as invalid data with a diagnostic naming the archetype node, trait and field

### Requirement: Stored relation rows are recorded
A world snapshot SHALL record every row of every stored relation whose `from` and `to` entities are both recorded, with its document-local end identities and all field values. A row with an unrecorded end SHALL be left out. Kept relations SHALL NOT be recorded; after restore their rows are empty until their keep rule runs. Rows SHALL be recorded in row creation order, under the relation's canonical identity.

#### Scenario: Both ends saved
- **WHEN** a save captures robot `r` and task `t`, and `Claim` holds `(r, t)`
- **THEN** the document records the row `(r, t)`

#### Scenario: One end not saved
- **WHEN** `Walk` holds `(a, b)` and `b` is not eligible for capture
- **THEN** the document records no row for `(a, b)`

#### Scenario: Kept relation is not saved
- **WHEN** `Walk` is kept and a save runs
- **THEN** the document records no `Walk` rows

### Requirement: Stored relation rows are restored and validated
Restore SHALL rebuild each recorded row between the fresh handles of its two ends, in recorded order, with its recorded field values. Restore SHALL fire no trigger for rows. Document validation SHALL reject, before the world changes, a row whose end is missing from the document, an end that does not carry the relation's end trait in the restored world, two rows with the same pair, an unknown relation or field, and rows that break a `one` end.

#### Scenario: Round trip
- **WHEN** a world with `Claim(r, t)` is saved and restored
- **THEN** the restored world holds one `Claim` row between the restored `r` and `t`

#### Scenario: Document breaks a one end
- **WHEN** a document records `Claim(r, t1)` and `Claim(r, t2)` and `Claim` has `from: Robot one`
- **THEN** restore fails validation and the world is unchanged

### Requirement: Duration fields are saved as unit counts
The schema descriptor SHALL record a duration field's language type `duration`, as it records `int` or `float`. The snapshot SHALL record its count of units. The unit is fixed by the language, so the descriptor and the saved value SHALL NOT depend on any phase's period.

#### Scenario: A duration round-trips exactly
- **WHEN** a world with a `duration` field of `1500ms` is saved and restored by the same program
- **THEN** the field holds `1500ms`

#### Scenario: A changed step rate keeps saves compatible
- **WHEN** a document saved with `fixed_tick` at `every: 1s / 60` is restored by a build with `every: 1s / 120` and no other change
- **THEN** restore succeeds and every duration field holds the saved value

#### Scenario: A float field changed to a duration
- **WHEN** a field's type changes from `float` to `duration`
- **THEN** the schema fingerprint changes

### Requirement: Clamped bounds are part of the schema
The schema descriptor SHALL record each bound of a clamped field: a constant bound by its value, and a `let` bound by the field it reads. Restore SHALL evaluate the bounds against the restored record and SHALL fail as invalid data, before the world changes, when a value is outside them.

#### Scenario: Changed bound changes the fingerprint
- **WHEN** a field's `clamped(max = 100.0)` changes to `clamped(max = 120.0)`
- **THEN** the schema fingerprint changes

#### Scenario: Out-of-bounds value in a document
- **WHEN** a restored document holds `hp = 150.0` for a field clamped to `max_hp = 100.0`
- **THEN** restore fails as invalid data and the current world is unchanged

### Requirement: Saved colors keep their channel values
A saved `color` field SHALL record its four channel values as `float` values, exactly as the program holds them, including values below 0 or above 1. Restore SHALL give back the same channel values. A `color` field's schema meaning SHALL include its `float` channels, so a document that recorded color lanes as bytes SHALL fail to restore as a schema mismatch, before the world changes, rather than be read with a different meaning.

#### Scenario: Round trip of an out-of-range color
- **WHEN** a persisted field holds `color(1.5, -0.2, 0.3, 1.0)` and the world is saved and restored
- **THEN** the restored field reads red 1.5, green -0.2, blue 0.3 and alpha 1.0 exactly

#### Scenario: Document with byte lanes
- **WHEN** a document saved by a build whose color lanes were bytes is restored
- **THEN** restore fails as a schema mismatch and the world is unchanged

### Requirement: What restore accepts as a legal record
The trait set of a record SHALL be a reachable trait set of its own archetype node in the running program. States, projected traits, `Parent` and traits that any entity may carry or lack SHALL NOT be compared. When the running program has no reachable reparent source (`hierarchy-forest`), each included parent record SHALL come before its children. Changed archetype defaults, renames and field type changes SHALL fail compatibility unless an adapter migrated the document.

#### Scenario: A projected trait does not block a restore
- **WHEN** a rule projects a trait to every entity of an archetype while a condition holds, and a document captured then is restored
- **THEN** restore accepts the document, although the record does not name the projected trait
