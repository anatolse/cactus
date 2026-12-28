## Purpose
Define `template_names` and `spawn_template`, the two native functions that list the public templates of a
program and create one by name.

## Requirements

### Requirement: spawn_template creates a template by name
`std.editor` SHALL declare `pub extern func spawn_template(template_name: string, position_2d: vec2, position_3d: vec3) entity_id`. For a name that `template_names` lists it SHALL queue the creation like `spawn` does: the entity is made at the commit, at the place of the call among the other commands, and the returned handle names it. For any other name it SHALL create nothing and return a dead handle.

#### Scenario: Creation waits for the commit
- **WHEN** a handler calls `spawn_template` and another handler of the same phase counts the entities
- **THEN** the count does not include the new entity, and it does in the next phase

#### Scenario: Commands on the new entity
- **WHEN** a handler runs `add EditorSelected to` the returned handle
- **THEN** the new entity carries `EditorSelected` after the commit

#### Scenario: Unknown name
- **WHEN** `template_names` does not list the name
- **THEN** nothing is created, and commands on the returned handle do nothing

### Requirement: The position is part of the creation
`position_2d` SHALL become the position of the flat transforms of the new entity and `position_3d` of its volume transforms, `LocalTransform` and `WorldTransform` alike. They SHALL count as construction values.

#### Scenario: The dimension of the template decides
- **WHEN** a template has a volume `WorldTransform` and is spawned with (1, 1) and (2, 0, -3)
- **THEN** it stands at (2, 0, -3)

#### Scenario: A save keeps the place
- **WHEN** an entity with a `persist` field is placed at (5, 3), saved and restored
- **THEN** it stands at (5, 3)

### Requirement: template_names lists the public templates
`std.editor` SHALL declare `pub extern func template_names() list[string]`. It SHALL return the name of every `pub template` of the program's own modules, in declaration order. Templates of `std` modules SHALL NOT be in the list. The list SHALL have no fixed limit, and it SHALL be the same on every call.

#### Scenario: Declaration order
- **WHEN** a module declares `pub template Box` and then `pub template Ball`
- **THEN** `template_names()` returns `["Box", "Ball"]`

#### Scenario: No public template
- **WHEN** a program declares no `pub template`
- **THEN** the list is empty

#### Scenario: Many templates
- **WHEN** a program that imports the editor declares 20 `pub template`s
- **THEN** it compiles, and the list has 20 names

### Requirement: A spawn by name is a spawn of any public template
The compiler SHALL treat a call of `spawn_template` as a creation of each template that `template_names` lists: for conflicts between commands, for the reachable trait sets and for `single` traits. A second carrier of a `single` trait SHALL be refused with a warning, and the world SHALL stay as it was.

#### Scenario: Attached templates race with a destroy
- **WHEN** a listed template attaches itself to a parent, and an unordered rule of the same trigger destroys that parent
- **THEN** compilation fails and asks for an order, as for a plain `spawn`

#### Scenario: A second carrier of a single trait
- **WHEN** an entity carries a `single` trait and `spawn_template` names a template with the same trait
- **THEN** no second carrier exists after the commit, and a warning names the trait

### Requirement: A listed template takes no parameters
A program that calls `spawn_template` SHALL be rejected when a listed `pub template` has parameters. The message SHALL name the template and the ways out: drop `pub`, or add a `pub template` without parameters.

#### Scenario: A public template with a parameter
- **WHEN** a program that imports the editor declares `pub template Block(at: vec2)`
- **THEN** compilation fails and names `Block`
