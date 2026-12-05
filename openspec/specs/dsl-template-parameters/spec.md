## Purpose

Define typed template interfaces, argument binding, static composition, and creation-time evaluation. This capability gives gameplay authors predictable behavior without backend plumbing.

## Requirements

### Requirement: Typed named template interfaces

Templates SHALL accept typed immutable parameters with named arguments in entity-from, spawn, archetype-use, and explicit child entity template references. Omitting a parameter list SHALL preserve parameterless behavior. Parameter defaults SHALL be pure expressions of constants and earlier parameters; required, unknown, duplicate, wrong-type and positional arguments SHALL produce source-located diagnostics.

#### Scenario: Named application
- **WHEN** Bullet(origin = p, radius = 4.0) is applied in a spawn site
- **THEN** origin and radius bind only declared parameters, not arbitrary trait fields

#### Scenario: Invalid arguments accumulate diagnostics
- **WHEN** separate applications contain missing, duplicate and wrong-type arguments
- **THEN** the compiler reports each error without abandoning analysis of unrelated declarations

#### Scenario: Dependent default
- **WHEN** velocity defaults to vec2(speed, 0.0) and speed is supplied as 12.0
- **THEN** velocity uses 12.0; references to later parameters are rejected

### Requirement: Single evaluation and static composition

Every application's explicit arguments SHALL be evaluated exactly once in source order, followed by omitted defaults in parameter declaration order. Root and descendant initializers SHALL reuse bound values. Template expansion SHALL fix all traits and children statically, retain existing hierarchy creation/commit timing, and apply explicit override bodies after parameter substitution.

#### Scenario: Reuse across hierarchy
- **WHEN** one argument is referenced by the root and two child initializers
- **THEN** all three use the same evaluated value

#### Scenario: Override precedence
- **WHEN** an application supplies radius and explicitly overrides one derived visual field
- **THEN** that field uses the override and unrelated parameter-derived fields retain their values

#### Scenario: No new structural visibility
- **WHEN** a parameterized tree is spawned within an activation
- **THEN** its structural visibility follows the same commit barriers as a parameterless tree

### Requirement: Application context and compatibility

At every spawn or explicit `entity Name from T` site, including explicit children, omitting parentheses SHALL supply zero arguments. The override block SHALL be independently optional. Lookup, validation of parameters and required fields, defaults, results and creation timing SHALL match the corresponding explicit application.

#### Scenario: Argument scope
- **WHEN** a template argument is evaluated
- **THEN** it must be pure and valid at that creation site
- **AND** handler locals, selected traits and event or phase data are available to spawn arguments, while load-time arguments cannot capture handler state

#### Scenario: Cross-module template
- **WHEN** an imported public template is instantiated from a compiled module artifact
- **THEN** binding and results match a source import

#### Scenario: Existing program
- **WHEN** a parameterless entity, spawn or use is compiled
- **THEN** existing behavior remains unchanged

#### Scenario: Static structure restriction
- **WHEN** a template recursively expands or attempts to choose traits or children from a parameter value
- **THEN** compilation rejects it with the application path

#### Scenario: Template is not a value
- **WHEN** a template application appears as an ordinary value expression outside a creation reference
- **THEN** compilation rejects it

#### Scenario: Creation without overrides
- **WHEN** a template can be instantiated with zero arguments and the source declares `entity TorchSpark from Spark` or executes `spawn Spark`
- **THEN** each site creates the same entity at the same time as its existing `Spark()` form

#### Scenario: Required parameter or non-template name
- **WHEN** a bare creation names a template with a missing required parameter, or names an entity instead of a template
- **THEN** the compiler rejects it at the reference with the corresponding empty application's diagnostic

#### Scenario: Independent arguments and overrides
- **WHEN** a template with defaulted parameters is created with a bare name, empty parentheses or named arguments followed by an override block
- **THEN** argument defaults and field overrides follow their existing precedence and the block belongs to that creation

