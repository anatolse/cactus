## Purpose

Define the semantic analysis pass's validation responsibilities, including type resolution, const-string enforcement, func purity and recursion checks, `persist`/`sync` modifier validation, and rule filter/event validation.
## Requirements

### Requirement: Type resolution
The semantic analyzer SHALL resolve all type references in the AST to concrete TypeInfo objects. Struct names, trait names, enum names, and parameterized types (`list[T]`) SHALL be resolved against declared types. Unresolved type references SHALL produce an error.

#### Scenario: Struct type resolves
- **WHEN** a field references type `Position` and a `struct Position:` is declared
- **THEN** the analyzer resolves the field's type to a TypeInfo with kind=Struct and name="Position"

#### Scenario: Unknown type reference
- **WHEN** a field references type `Foo` and no `struct Foo:` or `trait Foo:` is declared
- **THEN** the analyzer reports an error "unknown type 'Foo'" with the source location

### Requirement: Const-string enforcement
The semantic analyzer SHALL reject string literals (`"..."`) that appear outside of `const` blocks, `asset` declarations, or the first argument position of a recognized `std.text.format` call. String literals in other `trait`, `unit`, `rule`, `func`, and `event` expression positions SHALL produce a compile error.

#### Scenario: String literal in trait body rejected
- **WHEN** a trait field has a default value of `"hello"`
- **THEN** the analyzer reports an error "string literals are only allowed in const blocks"

#### Scenario: String literal in const block accepted
- **WHEN** a `const:` block contains `GREETING = "Hello"`
- **THEN** the analyzer accepts it and interns the string in the StringPool

#### Scenario: String literal in asset declaration accepted
- **WHEN** `asset Theme: music = "audio/theme.ogg"` appears in a source file
- **THEN** the analyzer accepts the string literal as an asset path without error

#### Scenario: Format string literal accepted in recognized format call
- **WHEN** a rule handler or pure function contains `text.format("HP: {}", hp)` and `text` resolves to `std.text`
- **THEN** the analyzer accepts the first string literal as a format string without reporting the const-string error

#### Scenario: Non-format string argument remains rejected
- **WHEN** authored code calls some ordinary function as `log("HP: {}", hp)` and that call is not recognized as `std.text.format`
- **THEN** the analyzer rejects the string literal outside a const block

### Requirement: Semantic analyzer validates `std.text.format` calls
The semantic analyzer SHALL recognize calls resolved to `std.text.format`, infer their result type as `string`, and validate their format string and arguments. The first argument MUST be a string literal. Format-string validation SHALL detect malformed braces, escaped braces, automatic/manual placeholder mode, placeholder arity, and manual placeholder indexes.

#### Scenario: Format call returns string
- **WHEN** authored code binds `let label = text.format("Score: {}", score)`
- **THEN** the analyzer infers `label` as type `string`

#### Scenario: Non-literal format string rejected
- **WHEN** authored code calls `text.format(fmt, score)` where `fmt` is a variable or const identifier rather than a literal at the call site
- **THEN** the analyzer reports that the first argument to `std.text.format` must be a string literal

#### Scenario: Too few arguments rejected
- **WHEN** authored code calls `text.format("{} {}", a)`
- **THEN** semantic analysis reports a placeholder/argument count mismatch

#### Scenario: Manual placeholder index out of range rejected
- **WHEN** authored code calls `text.format("{1}", a)`
- **THEN** semantic analysis reports that placeholder index `1` has no corresponding format argument

#### Scenario: Malformed brace rejected
- **WHEN** authored code calls `text.format("value={", value)`
- **THEN** semantic analysis reports a malformed format string

#### Scenario: Unsupported argument type rejected
- **WHEN** authored code calls `text.format("{}", some_vec2)` where the argument type is `vec2`
- **THEN** semantic analysis reports that the argument type is not supported by `std.text.format`

### Requirement: Func purity enforcement
The semantic analyzer SHALL verify that user-defined `func` declarations (those with `is_extern = false`) are pure: no `emit` statements, no mutation of external state, no `world` access. Violations SHALL produce a compile error. Reading a field of the `func`'s own trait or event parameter (`camera.position`) SHALL be allowed, and is the only trait or event access a `func` body may make; every other trait access, including through an `entity_id` value, SHALL stay an error. `extern func` declarations (those with `is_extern = true`) SHALL be skipped entirely — purity is not enforced over backend-provided functions.

#### Scenario: Emit in func rejected
- **WHEN** a non-extern `func` body contains an `emit` statement
- **THEN** the analyzer reports an error "emit is not allowed in pure functions"

#### Scenario: World access in func rejected
- **WHEN** a `func` body references `world` or accesses global mutable state
- **THEN** the analyzer reports an error "world access is not allowed in pure functions"

#### Scenario: Trait parameter field read is pure
- **WHEN** a `func` with parameter `h: Health` returns `h.current * 2.0`
- **THEN** the analyzer reports no purity error

#### Scenario: Named trait read in func rejected
- **WHEN** a `func` body reads `Game[Match].over`
- **THEN** the analyzer reports a purity error

#### Scenario: Extern func skipped by purity check
- **WHEN** `pub extern func play_sfx(id: sound_id)` is declared (which may have side effects in C++)
- **THEN** the analyzer does NOT report a purity violation for it

### Requirement: Functions do not spawn
The semantic analyzer SHALL reject a `spawn` anywhere in an expression of a `func` body. The error SHALL point at the `spawn`, name the function and say that funcs must be pure.

#### Scenario: Func with a spawn expression
- **WHEN** a `func` contains `let x = spawn T`
- **THEN** the compiler reports one error at the `spawn` that names the function

#### Scenario: Spawn nested in an expression
- **WHEN** a `spawn` stands in a returned value, a call argument or one branch of an `if` expression of a `func`
- **THEN** the compiler reports one error at that `spawn`

#### Scenario: Spawn in a rule
- **WHEN** a rule handler contains `let x = spawn T`
- **THEN** the analyzer reports no purity error

### Requirement: No recursion in func
The semantic analyzer SHALL detect recursive calls in non-extern `func` declarations (direct and indirect) and report them as errors. `extern func` declarations SHALL be excluded from the call graph — calling an extern func from a user func does not create a call-graph edge for the extern func itself.

#### Scenario: Direct recursion rejected
- **WHEN** `func factorial(n: int) -> int:` calls `factorial(n - 1)` in its body
- **THEN** the analyzer reports an error "recursion is not allowed in func declarations"

#### Scenario: Indirect recursion rejected
- **WHEN** `func a()` calls `func b()` which calls `func a()`
- **THEN** the analyzer reports an error for the recursive cycle

#### Scenario: Extern func call does not cause false recursion error
- **WHEN** a user func calls an extern func of the same name (e.g. wrapping it)
- **THEN** the analyzer does NOT report a recursion error

### Requirement: Rule filter validation
The semantic analyzer SHALL verify that all trait names referenced in rule `each:` clauses correspond to declared traits (local or imported).

#### Scenario: Valid filter traits
- **WHEN** a rule has `each:` listing `Position` and `Velocity`, and both traits are declared
- **THEN** the analyzer accepts the filter clause

#### Scenario: Unknown trait in filter
- **WHEN** a rule has `each:` listing `NonExistent` and that trait is not declared
- **THEN** the analyzer reports an error "unknown trait 'NonExistent' in rule filter"

### Requirement: Event validation
The semantic analyzer SHALL verify that all `emit` statements reference declared events. All event handlers SHALL have no parameter list (the new syntax has none). The analyzer SHALL NOT enforce separate rules for lifecycle vs. user event handlers — both are validated by resolving the event name against declared event types (including std.core lifecycle events). Event payload fields are declared without trait-style modifiers and are implicitly immutable members of the event type.

#### Scenario: Emit of declared event accepted
- **WHEN** a rule handler contains `emit Damage(amount = 10)` and `event Damage:` is declared with field `amount: int`
- **THEN** the analyzer accepts the emit statement

#### Scenario: Emit of undeclared event rejected
- **WHEN** a rule handler contains `emit Foo()` and no `event Foo:` is declared
- **THEN** the analyzer reports an error "undeclared event 'Foo'"

#### Scenario: Handler for undeclared event rejected
- **WHEN** `on GhostSignal:` appears and no `event GhostSignal` is declared in scope
- **THEN** the analyzer reports an error "undeclared event 'GhostSignal'"

#### Scenario: Handler for stdlib lifecycle event accepted
- **WHEN** `on tick:` appears in a rule body
- **THEN** the analyzer resolves `tick` from std.core and accepts the handler

#### Scenario: Event field is implicitly immutable
- **WHEN** `event Damage:` is declared with `amount: int`
- **THEN** the analyzer treats `amount` as a read-only field of the `Damage` event type

### Requirement: Dependency graph construction
The semantic analyzer SHALL build a canonical handler execution graph from phase dependencies, per-handler inferred or declared contracts, explicit handler ordering, data/effect conflicts, event production and consumption, and activation commits. The graph SHALL be included in the DecoratedProgram and SHALL preserve independent nodes as parallelizable dependency levels.

#### Scenario: Handler contracts are not merged by rule
- **WHEN** one rule has a tick handler that writes Position and a Damaged handler that writes Health
- **THEN** the graph records those accesses on separate handler nodes

#### Scenario: Filter selection adds no read
- **WHEN** a handler filters Position but does not access its data
- **THEN** Position is not added to the handler reads set

#### Scenario: Event edge is inferred
- **WHEN** one handler may emit Contact and another handles Contact
- **THEN** the graph records the producer-to-consumer event-flow relation

### Requirement: Phase and external-event semantic validation
The semantic analyzer SHALL resolve external-event and phase declarations canonically, type-check phase field initializers, validate phase cadence constants and dependency acyclicity, and resolve each handler trigger unambiguously as either a phase or an event.

Each declared phase field's initializer SHALL be a single member-chain expression (e.g. `frame.dt`, `fixed_tick.alpha`) that reads a field of the phase's runtime root event or an allowed upstream phase. The analyzer SHALL retain the resolved binding — source kind (root event vs. upstream phase), resolved source symbol, and member name — on the decorated phase field so downstream code generation can reproduce the initializer without re-resolving it. A phase field initializer that is not a plain member-chain expression (for example, a literal, unary, or binary composition) SHALL be rejected with an error, since no runtime lowering is defined for it.

#### Scenario: Trigger kind is preserved
- **WHEN** `on tick` resolves to a phase and `on Damaged` resolves to an event
- **THEN** the decorated handlers preserve distinct phase-trigger and event-trigger kinds

#### Scenario: Resolved binding recorded for downstream codegen
- **WHEN** `phase tick` declares `after: fixed_tick` and `dt: float = frame.dt`
- **THEN** the decorated phase field for `tick.dt` records that it is bound to the runtime root event's `dt` field

#### Scenario: Upstream phase binding recorded for downstream codegen
- **WHEN** `phase render` declares `alpha: float = fixed_tick.alpha`
- **THEN** the decorated phase field for `render.alpha` records that it is bound to upstream phase `fixed_tick`'s `alpha` field

#### Scenario: Compound phase field initializer rejected
- **WHEN** a phase field declares `dt: float = frame.dt * 2.0`
- **THEN** semantic analysis reports that the phase field initializer must be a plain member-chain read of upstream activation data

### Requirement: Accept imported symbols from dependency modules
The semantic analyzer SHALL accept imported public symbols from dependency modules keyed by module path or alias. Imported symbols SHALL be resolved only through an explicit module qualifier or alias, except for symbols provided by the implicit `std.core` prelude. Unique unqualified imported-symbol lookup SHALL NOT be performed for ordinary modules.

#### Scenario: Qualified trait resolution via module path
- **WHEN** module `enemies` does `use player` and references `player.Position`
- **THEN** the semantic analyzer resolves the trait reference to the canonical `player.Position` symbol identity

#### Scenario: Qualified trait resolution via alias
- **WHEN** module `enemies` does `use player as p` and references `p.Position`
- **THEN** the semantic analyzer resolves the trait reference to the canonical `player.Position` symbol identity via the alias

#### Scenario: Unqualified ordinary imported symbol rejected
- **WHEN** `Position` is exported by exactly one imported non-`std.core` module and no local declaration named `Position` exists
- **THEN** the semantic analyzer reports that `Position` must be referenced through its module path or import alias

#### Scenario: std.core prelude symbol resolves unqualified
- **WHEN** a module references lifecycle event `tick` without an explicit `use std.core`
- **THEN** the semantic analyzer resolves the reference to the canonical `std.core.tick` event symbol identity

### Requirement: Ambiguous unqualified reference produces error
The semantic analyzer SHALL report an error when an unqualified module-scope reference cannot resolve locally or through the `std.core` prelude. If matching imported symbols exist, the diagnostic SHALL name the matching modules and instruct the author to use qualified access.

#### Scenario: Ambiguous trait name
- **WHEN** module `A` and module `B` both export `pub trait Config:`, and module `C` references unqualified `Config`
- **THEN** the analyzer reports "ambiguous reference 'Config': defined in module A and module B; use qualified access to disambiguate"

#### Scenario: Unique imported trait still requires qualification
- **WHEN** module `A` exports `pub trait Config:` and module `C` imports only `A` but references unqualified `Config`
- **THEN** the analyzer reports that `Config` is imported from module `A` and must be referenced as `A.Config` or through an alias

### Requirement: Semantic analyzer produces resolved module-scope references
The semantic analyzer SHALL produce a resolved representation in which every module-scope reference used by later phases carries a typed symbol identity. This includes type references, trait applications, filters, excludes, query filters, trait-match arms, event handlers, emit statements, rule `after:` references, template uses, spawn sites, module-scope function calls, assets, inputs, and constants.

#### Scenario: Filter entry stores resolved trait identity
- **WHEN** a rule filter references `phys.Body as body` through `use std.physics.flat as phys`
- **THEN** the semantic representation stores the trait symbol identity `std.physics.flat.Body` on that filter entry

#### Scenario: Add statement stores resolved trait identity
- **WHEN** a handler contains `add phys.Body to target`
- **THEN** the semantic representation stores the trait symbol identity `std.physics.flat.Body` on the add statement

#### Scenario: after clause stores resolved rule identity
- **WHEN** a rule has `after:` containing `render.SpriteRenderer`
- **THEN** the semantic representation stores the referenced rule's canonical symbol identity rather than the authored string

### Requirement: Filter clause aliases for trait fields
The semantic analyzer SHALL support `as` aliases in rule `each:` clauses. The alias, the trait name, and — when it resolves to exactly one filtered trait — the bare field name are all valid access paths. See "Field access validation in rule handlers" for the bare-field resolution rule.

#### Scenario: Filter alias used for field access
- **WHEN** a rule has a filter entry `phys.Body as b`
- **THEN** `b.x` resolves to the `x` field of `Body`

#### Scenario: Filter with no alias uses trait name as access path
- **WHEN** a rule has a filter entry `Position` with no alias
- **THEN** `Position.x` resolves to the `x` field of `Position`

### Requirement: Field access validation in rule handlers
The semantic analyzer SHALL accept trait field access within rule handler bodies in the `alias.field` form, the `TraitName.field` form, or as a bare (unqualified) field name when the field name resolves to exactly one filtered trait.

#### Scenario: Alias.field access accepted
- **WHEN** a rule has `each: Position as pos` and the handler body contains `pos.x += 1.0`
- **THEN** the analyzer accepts the access

#### Scenario: Trait name as implicit alias accepted
- **WHEN** a rule has `each: Position` (no alias) and the handler body contains `Position.x += 1.0`
- **THEN** the analyzer accepts `Position.x`

#### Scenario: Bare field name resolves to the sole matching trait
- **WHEN** a rule filters on `Position` (no alias, no other filtered trait declares a field named `x`) and the handler body contains bare `x += 1.0`
- **THEN** the analyzer accepts the access and resolves `x` to `Position.x`

### Requirement: Implicit event variable binding in event handlers
The semantic analyzer SHALL introduce one implicit read-only local variable in every event handler body:
- If the handler has an `as alias` clause, the variable name is the alias; otherwise it is the event name.
- The variable's type is the resolved event struct type.
- The variable is read-only: assigning to any field via this variable SHALL be rejected.
- The variable is scoped to the handler body only.
- A handler alias that conflicts with a name already bound in the enclosing rule scope (e.g., a filter alias) SHALL produce an error.

This replaces the previous `event` implicit object (for user events) and the previous injected `dt` parameter (for lifecycle events). Trait lifecycle triggers (`on added T`, `on removed T`) are not events and introduce no implicit variable; their optional `as` binding follows `dsl-trait-lifecycle-triggers`.

#### Scenario: tick.dt access accepted
- **WHEN** `on tick:` handler body contains `pos.x = pos.x + vel.x * tick.dt`
- **THEN** the analyzer resolves `tick.dt` as `float` and accepts the expression

#### Scenario: tick alias access accepted
- **WHEN** `on tick as t:` handler body contains `pos.x = pos.x + t.dt`
- **THEN** the analyzer resolves `t.dt` as the `dt` field of the `tick` event type

#### Scenario: User event name access accepted
- **WHEN** `on PlayerDamaged:` handler body contains `h.health = h.health - PlayerDamaged.amount`
- **THEN** the analyzer resolves `PlayerDamaged.amount` as `int`

#### Scenario: User event alias access accepted
- **WHEN** `on PlayerDamaged as dmg:` handler body contains `h.health = h.health - dmg.amount`
- **THEN** the analyzer resolves `dmg.amount` as `int`

#### Scenario: Event variable field assignment rejected
- **WHEN** a handler body contains `tick.dt = 0.0`
- **THEN** the analyzer reports an error: "event fields are read-only; cannot assign to 'tick.dt'"

#### Scenario: Handler alias conflicts with filter alias rejected
- **WHEN** a rule has filter `Position as t` and a handler `on tick as t:`
- **THEN** the analyzer reports an error: "handler alias 't' conflicts with filter alias 't' already in scope"

#### Scenario: Spawn handler body has no accessible event fields
- **WHEN** a rule declares `on spawn:`
- **THEN** the analyzer reports that `spawn` is no longer an event and names the replacement `on added <Trait>`, instead of resolving any event fields

#### Scenario: Lifecycle trigger without alias has no binding
- **WHEN** `on added Dying:` handler body references `Dying.elapsed`
- **THEN** the analyzer does not resolve `Dying` as an implicit handler variable

### Requirement: Targeted emit validation
The semantic analyzer SHALL verify that the expression in an `emit ... to expression` statement evaluates to type `entity_id`.

#### Scenario: Targeted emit with entity_id field accepted
- **WHEN** `emit Damage(amount = 10) to EnemyAI.target` and `EnemyAI.target` is of type `entity_id`
- **THEN** the analyzer accepts the targeted emit

#### Scenario: Targeted emit with non-entity_id expression rejected
- **WHEN** `emit Damage(amount = 10) to Position.x` and `Position.x` is of type `float`
- **THEN** the analyzer reports an error: "emit target must be of type entity_id, got float"

### Requirement: `destroy entity_id` validation
The semantic analyzer SHALL verify that when `destroy` is given an expression argument, the expression evaluates to type `entity_id`. Without argument, it removes the current entity (always valid inside a rule handler). The `self` keyword SHALL satisfy this requirement because it has type `entity_id` in handler context.

#### Scenario: Destroy with entity_id expression accepted
- **WHEN** `destroy PlayerComposition.gun` and `PlayerComposition.gun` is of type `entity_id`
- **THEN** the analyzer accepts the destroy statement

#### Scenario: Destroy with non-entity_id expression rejected
- **WHEN** `destroy Position.x` and `Position.x` is of type `float`
- **THEN** the analyzer reports an error: "destroy argument must be of type entity_id, got float"

#### Scenario: Destroy self accepted
- **WHEN** `destroy self` appears inside a rule handler
- **THEN** the analyzer accepts the destroy statement because `self` has type `entity_id`

### Requirement: Pair domains resolve to canonical binding metadata
The semantic analyzer SHALL resolve every pair trait entry to a canonical trait identity and SHALL produce ordered binding metadata for each pair handler. It SHALL reject duplicate binding names, duplicate or ambiguous binding-local aliases, unknown traits, invalid domain combinations, and pair domains with other than two non-empty bindings.

#### Scenario: Imported pair traits resolve canonically
- **WHEN** binding `body` selects `tf.WorldTransform` through an imported module alias
- **THEN** semantic output stores the canonical WorldTransform identity under `body`

#### Scenario: Duplicate pair binding is rejected
- **WHEN** both entries in a pair clause are named `body`
- **THEN** semantic analysis reports a duplicate pair binding

### Requirement: Pair member access is resolved and typed
The semantic analyzer SHALL type a pair binding as `entity_id`. It SHALL resolve `binding[Trait]` against the traits that binding selects, and a bare alias against the trait it names, then type the field and aggregate-member path after it. Access to a trait not selected by that binding SHALL be rejected.

#### Scenario: Binding trait field has declared type
- **WHEN** `body[Collider].mask` refers to an integer field
- **THEN** the expression is typed as `int` and records a bound read of body.Collider

#### Scenario: Alias field has declared type
- **WHEN** binding `body` selects `Collider as collider` and code reads `collider.mask`, an integer field
- **THEN** the expression is typed as `int` and records a bound read of body.Collider

#### Scenario: Cross-binding trait access is rejected
- **WHEN** only `wall` selects Solid and code reads `body[Solid]`
- **THEN** semantic analysis reports that Solid is unavailable on `body`

### Requirement: Pair mutability and implicit-entity restrictions are validated
The semantic analyzer SHALL reject durable writes through pair-bound traits, `self`, implicit-self projection/add/remove/destroy forms, and writable trait matching on a pair binding. Explicit entity targets and spawning SHALL be validated under their existing type and command rules.

#### Scenario: Explicit pair target passes entity type checking
- **WHEN** a pair handler emits Contact to `body`
- **THEN** targeted emit validation accepts the binding's `entity_id` type

#### Scenario: Bare project is rejected in pair handler
- **WHEN** a pair handler contains `project Contacting` with no `to` expression
- **THEN** semantic analysis reports that no implicit entity exists

### Requirement: Pair contracts expose precise and conservative accesses
For a pair handler, semantic analysis SHALL infer the pair domain, binding-qualified trait reads, a conservative canonical trait-read union, projected outputs distinct from durable writes, emitted events, structural commands, and external effects from all reachable handler code. Pair selection alone SHALL add no read.

#### Scenario: Same trait on both bindings remains distinguishable
- **WHEN** a handler reads `body.Transform` and `wall.Transform`
- **THEN** bound reads record both binding accesses while the conservative read set contains canonical Transform once

#### Scenario: Projection is not a durable write
- **WHEN** a pair handler projects GroundContact to `body`
- **THEN** GroundContact is recorded as a projected output and not as a durable pair-bound write

### Requirement: Semantic analyzer type-checks where: predicates
The semantic analyzer SHALL type-check every `where:` predicate expression and SHALL require type `bool`.

#### Scenario: bool predicate accepted
- **WHEN** a `where:` line is a boolean comparison or boolean-valued function call
- **THEN** semantic analysis accepts it

#### Scenario: non-bool predicate rejected
- **WHEN** a `where:` line evaluates to `float`, `vec3`, or another non-`bool` type
- **THEN** semantic analysis reports a type error identifying the offending predicate

### Requirement: Semantic analyzer enforces where: purity
The semantic analyzer SHALL reject a `where:` predicate whose expression contains `emit`, a world query, `spawn`, `destroy`, `add`, `remove`, `project`, a durable trait mutation, or a call whose complete call graph reaches any of the above or reaches an extern function without a proven-pure effect summary. The semantic analyzer SHALL accept literals, constants, filter/pair-binding reads, entity identity comparisons, arithmetic/boolean operators, and calls to functions proven pure by the same purity analysis used for `func` bodies.

#### Scenario: Pure user function call accepted
- **WHEN** a `where:` predicate calls a `func` whose complete call graph is pure
- **THEN** semantic analysis accepts the predicate

#### Scenario: Emit in where: rejected
- **WHEN** a `where:` predicate's expression contains `emit`
- **THEN** semantic analysis reports that `where:` predicates must be pure

#### Scenario: World query in where: rejected
- **WHEN** a `where:` predicate calls `query.first()` or another world query
- **THEN** semantic analysis reports that `where:` predicates must be pure

#### Scenario: Mutation in where: rejected
- **WHEN** a `where:` predicate's expression assigns to a trait field
- **THEN** semantic analysis reports that `where:` predicates must be pure

#### Scenario: Structural command in where: rejected
- **WHEN** a `where:` predicate's expression contains `spawn`, `destroy`, `add`, `remove`, or `project`
- **THEN** semantic analysis reports that `where:` predicates must be pure

#### Scenario: Call to a function without a proven-pure effect summary rejected
- **WHEN** a `where:` predicate calls an extern function whose known effect summary is non-empty or unknown
- **THEN** semantic analysis reports that `where:` predicates must be pure

### Requirement: where: requires an existing unary or pair selection
The semantic analyzer SHALL reject `where:` on a rule that declares neither `each:` nor `pairs:`.

#### Scenario: where: on selectionless rule rejected
- **WHEN** a rule declares a `where:` block but no `each:` and no `pairs:`
- **THEN** semantic analysis reports that `where:` requires an existing unary or pair domain

### Requirement: `self` type-checks as `entity_id` in rule handlers
The semantic analyzer SHALL type `self` as `entity_id` only inside unary entity-selected rule handler bodies. It SHALL reject `self` in selectionless and pair handler bodies because those domains have no unique current entity.

#### Scenario: `self` accepted as add target
- **WHEN** a unary entity handler contains `add Parent to self`
- **THEN** the analyzer accepts `self` as a valid `entity_id` target expression

#### Scenario: `self` accepted in entity field assignment
- **WHEN** a unary entity handler assigns `Parent.parent = self`
- **THEN** the analyzer accepts the assignment because `Parent.parent` and `self` are both `entity_id`

#### Scenario: `self` rejected in pair handler
- **WHEN** a pair handler references `self`
- **THEN** the analyzer reports that pair handlers require an explicit binding

#### Scenario: `self` rejected in selectionless handler
- **WHEN** a selectionless handler references `self`
- **THEN** the analyzer reports that the handler has no current entity

### Requirement: `self` is rejected outside handler world context
The semantic analyzer SHALL report an error when `self` appears outside a rule event handler body.

#### Scenario: `self` in func rejected
- **WHEN** a `func` returns `self`
- **THEN** the analyzer reports that `self` requires a rule event handler context

#### Scenario: `self` in unit initializer rejected
- **WHEN** a unit trait assignment sets `parent = self`
- **THEN** the analyzer reports that `self` is unavailable during archetype initialization

### Requirement: hierarchy traits are semantically compatible only within one spatial dimension
The semantic analyzer SHALL reject entities that mix flat and volume hierarchy transform traits on the same entity.

#### Scenario: flat local with volume world rejected
- **WHEN** an entity applies `std.transform.flat.LocalTransform` and `std.transform.volume.WorldTransform`
- **THEN** the analyzer reports an error indicating that flat and volume hierarchy transform traits cannot be mixed on one entity

#### Scenario: flat hierarchy set accepted
- **WHEN** an entity applies `Parent`, `std.transform.flat.LocalTransform`, and `std.transform.flat.WorldTransform`
- **THEN** the analyzer accepts the trait combination

### Requirement: Non-pub symbol access produces helpful error
The semantic analyzer SHALL report a clear error when a module references a symbol that exists in a dependency module but is not marked `pub`.

#### Scenario: Non-pub trait referenced
- **WHEN** module `enemies` references `player.PlayerPhysics` which exists in `player.cactus` but without `pub`
- **THEN** the analyzer reports "trait 'PlayerPhysics' is not public in module 'player'; did you mean to mark it as 'pub'?"

### Requirement: Backward compatibility with single-file mode
The semantic analyzer SHALL continue to work identically for single-file programs when no `ImportedSymbols` are provided.

#### Scenario: Single-file compilation unchanged
- **WHEN** a single `.cactus` file with no `module`/`use` declarations is analyzed without imported symbols
- **THEN** the analyzer produces the same `DecoratedProgram` as before this change

### Requirement: Template declaration validation
The semantic analyzer SHALL validate `template` declarations by checking that every nested trait entry names a declared trait, every field assignment inside a trait block belongs to that trait, and every archetype-body `use` entry resolves to a template using the existing local/imported symbol resolution rules. Archetype-body `use` entries SHALL reject non-public templates from imported modules.

#### Scenario: Template with undeclared trait rejected
- **WHEN** a `template Foo:` contains a nested trait entry `UnknownTrait:`
- **THEN** the analyzer SHALL report an error: "undeclared trait 'UnknownTrait'"

#### Scenario: Template with invalid nested field rejected
- **WHEN** a `template` assigns a field inside `Health:` that is not declared on `Health`
- **THEN** the analyzer SHALL report an error naming the unknown trait field

#### Scenario: Template use of non-template rejected
- **WHEN** a template body contains `use Health` and `Health` resolves to a trait rather than a template
- **THEN** the analyzer SHALL report that archetype-body template uses must reference templates

#### Scenario: Imported private template rejected
- **WHEN** an archetype body uses a template from another module that is not `pub`
- **THEN** the analyzer reports that the template is not importable

### Requirement: Template composition flattening
The semantic analyzer SHALL flatten archetype-body `use TemplateName` entries in declaration order before backend generation and spawn-site validation. Flattening SHALL merge duplicate trait entries field-by-field, where later entries override earlier assignments for the same field, and SHALL reject cyclic template-use graphs.

#### Scenario: Local entry overrides composed template field
- **WHEN** `BossEnemy` uses `EnemyBase` and then defines `Health.health = 50`
- **THEN** the flattened `BossEnemy` archetype uses `Health.health = 50` while preserving other `Health` fields from `EnemyBase`

#### Scenario: Template-use cycle rejected
- **WHEN** `template A` uses `B` and `template B` uses `A`
- **THEN** semantic analysis reports a cyclic template-use error

#### Scenario: Marker duplicates collapse
- **WHEN** two used templates both apply marker trait `Persistent`
- **THEN** the flattened archetype contains one `Persistent` marker entry

### Requirement: Spawn-site validation
At each block-structured `spawn TemplateName:` call site, the semantic analyzer SHALL verify the template exists, every overridden trait exists on the template's flattened archetype, all overridden fields are valid for that trait, and all required fields remain satisfied after applying overrides.

#### Scenario: Spawn of undeclared template rejected
- **WHEN** `spawn UnknownFoo:` is used
- **THEN** the analyzer SHALL report an error: "undefined template 'UnknownFoo'"

#### Scenario: Spawn of entity (not template) rejected
- **WHEN** `spawn Player:` is used and `Player` is an `entity`, not a `template`
- **THEN** the analyzer SHALL report an error: "'Player' is an entity, not a template"

#### Scenario: Spawn overriding trait not present on template rejected
- **WHEN** `spawn Enemy:` contains an override block for `Loot:` but `Enemy` does not define `Loot`
- **THEN** the analyzer SHALL report an error naming the unknown trait override for template `Enemy`

#### Scenario: Spawn with missing required field rejected
- **WHEN** a template has a required field with no default or template initializer and the `spawn` site still leaves it unset
- **THEN** the analyzer SHALL report an error: "required field '<name>' not set for template '<T>'"

### Requirement: `destroy` statement context validation
The semantic analyzer SHALL verify that `destroy` only appears inside a rule event handler body.

#### Scenario: Destroy in func body rejected
- **WHEN** `destroy` appears inside a `func` declaration
- **THEN** the analyzer SHALL report an error: "`destroy` only allowed inside rule event handlers"

### Requirement: `load` statement module reference validation
The semantic analyzer SHALL verify that the module name in a `load` statement is reachable via the module's `use` declarations.

#### Scenario: Load of unreachable module rejected
- **WHEN** `load unknown.module` is used and that module was not imported via `use`
- **THEN** the analyzer SHALL report an error: "unknown module 'unknown.module'; add `use unknown.module` to import it"

### Requirement: `without:` trait reference validation
The semantic analyzer SHALL verify that all trait names listed in an `without:` block are declared traits.

#### Scenario: Exclude with undeclared trait rejected
- **WHEN** `without: SomeTrait` is used and `SomeTrait` is not declared anywhere
- **THEN** the analyzer SHALL report an error: "undeclared trait 'SomeTrait' in exclude clause"

#### Scenario: Exclude with declared marker trait accepted
- **WHEN** `without: Frozen` is used and `trait Frozen` is declared (even as a marker trait)
- **THEN** the exclude clause is valid

### Requirement: Filter and exclude validation — both optional; no filter matches all
The semantic analyzer SHALL validate that all trait names in `each:` and `without:` blocks are declared traits. Both are optional. A rule with no `each:` matches all entities and cannot access trait fields.

#### Scenario: No filter block is valid (match-all)
- **WHEN** a rule has no `each:` block
- **THEN** the analyzer accepts the rule as valid; it processes all entities

#### Scenario: Field access without filter rejected
- **WHEN** a rule has no `each:` block but its handler body reads or writes a trait field
- **THEN** the analyzer SHALL report an error: "trait field '<name>' not accessible — no filter clause declares this trait"

### Requirement: `add` statement semantic validation
The semantic analyzer SHALL validate `add` statements as follows: the trait name resolves to a declared trait, supplied field names and values match the trait definition, any `to expr` target has type `entity_id`, and `add` appears only inside rule event handler bodies.

#### Scenario: Cross-entity target type check
- **WHEN** `add Frozen to some_float` appears where `some_float` is of type `float`
- **THEN** the semantic analyzer SHALL report: "`to` target must be of type `entity_id`"

### Requirement: `remove` statement semantic validation
The semantic analyzer SHALL validate `remove` statements as follows: the trait name resolves to a declared trait, any `from expr` target has type `entity_id`, and `remove` appears only inside rule event handler bodies.

#### Scenario: Remove unknown trait
- **WHEN** `remove Phantom` appears and `Phantom` is not declared
- **THEN** the semantic analyzer SHALL report: "undeclared trait 'Phantom'"

### Requirement: Trait field default value validation
The semantic analyzer SHALL validate field default value expressions in trait declarations. The default expression MUST type-check against the field's declared type. The default expression MUST be a const expression, as defined by `dsl-const-expressions`; it MAY read module constants and construct struct values.

#### Scenario: Default value type mismatch
- **WHEN** `var count: int = 3.14` appears in a trait
- **THEN** the semantic analyzer SHALL report a type error: "default value type 'float' does not match field type 'int'"

#### Scenario: Default reads a constant
- **WHEN** a module declares `const:` with `MOVE_SPEED = 6.0` and a trait field `var speed: float = MOVE_SPEED * 0.5`
- **THEN** the analyzer accepts the default, and a new component's `speed` is `3.0`

#### Scenario: Default constructs a struct
- **WHEN** a trait field is declared `var stats: UnitDef = UnitDef(speed = 4.0, health = 3, run_clip = 6)`
- **THEN** the analyzer accepts the default

#### Scenario: Default with a trait read is rejected
- **WHEN** a trait field default reads another trait's field
- **THEN** the analyzer reports that a default value must be a const expression

### Requirement: Asset declaration registration
The semantic analyzer SHALL register `asset` declarations in the module symbol table, mapping the declared identifier name to its corresponding opaque ID TypeKind.

#### Scenario: Asset name resolves to opaque ID type in config
- **WHEN** `asset PlayerMesh: mesh = "player.glb"` is declared and used as `mesh = PlayerMesh` in a unit config
- **THEN** the analyzer resolves `PlayerMesh` to type `mesh_id` and accepts the assignment

#### Scenario: Undeclared asset identifier rejected
- **WHEN** a config block references `UnknownAsset` which has no `asset` declaration in scope
- **THEN** the analyzer reports an undeclared identifier error

### Requirement: Input declaration registration
The semantic analyzer SHALL register `input` declarations in the module symbol table, mapping the declared identifier name to `InputButton` or `InputAxis`.

#### Scenario: Button input name resolves to InputButton type
- **WHEN** `input Jump: button` is declared and `Jump` is referenced in a query call
- **THEN** the analyzer resolves `Jump` to type `InputButton`

#### Scenario: Axis input name resolves to InputAxis type
- **WHEN** `input MoveX: axis` is declared and `MoveX` is referenced in a query call
- **THEN** the analyzer resolves `MoveX` to type `InputAxis`

### Requirement: `after:` rule name resolution
The semantic analyzer SHALL resolve each rule name in an `after:` clause against the set of all declared rules in the current `DecoratedProgram`. If a name does not resolve to a rule declaration, the analyzer SHALL report an error.

#### Scenario: Known rule name resolves
- **WHEN** `after: MovementRule` is declared and `rule MovementRule:` is present in the linked program
- **THEN** the semantic analyzer records the ordering edge without error

#### Scenario: Unknown rule name rejected
- **WHEN** `after: GhostRule` is declared and no rule named `GhostRule` exists
- **THEN** the analyzer reports: "unknown rule 'GhostRule' in after clause"

#### Scenario: Trait name used in `after:` is rejected
- **WHEN** `after: Position` is declared and `Position` is a trait, not a rule
- **THEN** the analyzer reports: "'Position' is not a rule"

### Requirement: `after:` cycle detection
The semantic analyzer SHALL run a depth-first cycle detection algorithm over the combined rule ordering graph. Any cycle SHALL be reported as a compile error that includes the cycle path.

#### Scenario: Direct cycle rejected
- **WHEN** `rule A: after: B` and `rule B: after: A`
- **THEN** the analyzer reports an error including the cycle: "cycle in rule ordering: A → B → A"

#### Scenario: Indirect cycle rejected
- **WHEN** A → B → C → A transitively via `after:` declarations
- **THEN** the analyzer reports the cycle path: "cycle in rule ordering: A → B → C → A"

#### Scenario: No cycle in linear chain
- **WHEN** `rule C: after: B`, `rule B: after: A`, and A has no `after:`
- **THEN** the analyzer accepts all three rules

### Requirement: `after:` edges stored in RuleInfo within DecoratedProgram
The semantic analyzer SHALL populate the `after_rules` field of each `RuleInfo` in `DecoratedProgram.rules` with the list of rule names from validated `after:` clauses.

#### Scenario: `after_rules` populated for rules with `after:` clause
- **WHEN** `rule UI: after: Scene` is analyzed
- **THEN** `DecoratedProgram` contains `RuleInfo` for `UI` with `after_rules = ["Scene"]`

#### Scenario: `after_rules` is empty for rules without `after:` clause
- **WHEN** a rule has no `after:` clause
- **THEN** `RuleInfo.after_rules` is an empty vector

### Requirement: `ResolvedFunc` produced in `DecoratedProgram`
The semantic analyzer SHALL populate a `funcs` map in `DecoratedProgram` containing a `ResolvedFunc` entry for every `func` and `extern func` declaration in the analyzed program. The `ResolvedFunc` struct SHALL include: `name`, `is_pub`, `is_extern`, resolved parameter types, and resolved return type.

```
struct ResolvedParam {
    string name;
    TypeInfo type;
};

struct ResolvedFunc {
    string name;
    bool is_pub;
    bool is_extern;
    list<ResolvedParam> params;
    optional<TypeInfo> return_type;
};
```

#### Scenario: Extern func produces ResolvedFunc with is_extern = true
- **WHEN** `pub extern func lerp(a, b, t: float) float` is analyzed
- **THEN** `DecoratedProgram.funcs["lerp"]` contains a `ResolvedFunc` with `is_extern = true`, `is_pub = true`, three params of type float, and return type float

#### Scenario: User func produces ResolvedFunc with is_extern = false
- **WHEN** `pub func clamp_int(v, lo, hi: int) int:` is analyzed
- **THEN** `DecoratedProgram.funcs["clamp_int"]` contains a `ResolvedFunc` with `is_extern = false`

### Requirement: Pub extern funcs exported in `ImportedSymbols`
The semantic analyzer SHALL include `pub extern func` declarations in the `ImportedSymbols.funcs` map when extracting pub symbols from a module. Non-pub extern funcs SHALL NOT be exported.

#### Scenario: Pub extern func appears in ImportedSymbols
- **WHEN** a module declares `pub extern func lerp(a, b, t: float) float` and its pub symbols are extracted
- **THEN** `ImportedSymbols.funcs["lerp"]` is present with `is_extern = true`

#### Scenario: Non-pub extern func not exported
- **WHEN** a module declares `extern func internal()` without `pub`
- **THEN** `ImportedSymbols.funcs` does NOT contain `"internal"`

### Requirement: `order by:` semantic validation
The semantic analyzer SHALL validate `order by:` clauses in rule declarations with the following rules:
1. Each sort key alias MUST be declared in the rule's `each:` block
2. Each sort key field MUST exist on the trait bound to that alias
3. The resolved field type MUST be a scalar-comparable type: `int`, `float`, or `bool`
4. For `vec2`/`vec3` field members (e.g., `p.pos.y`): the member name must be a valid component (`x`, `y`, `z`) and resolves to `float`
5. A rule with `order by:` MUST have an `each:` clause

#### Scenario: Valid single-key order by
- **WHEN** `order by: s.layer asc` and `Sprite as s` in filter and `Sprite.layer` is `int`
- **THEN** the semantic analyzer accepts it

#### Scenario: Sort key alias not in filter
- **WHEN** `order by: h.value asc` and `Health as h` is not in `each:`
- **THEN** the semantic analyzer SHALL report: "sort key alias 'h' is not declared in filter:"

#### Scenario: Sort key field does not exist on trait
- **WHEN** `order by: s.missing_field asc` and `Sprite` has no field `missing_field`
- **THEN** the semantic analyzer SHALL report: "sort key: trait 'Sprite' has no field 'missing_field'"

#### Scenario: vec2 direct sort key rejected
- **WHEN** `order by: p.pos asc` and `Position.pos` is type `vec2`
- **THEN** the semantic analyzer SHALL report: "sort key 'p.pos' has type 'vec2' which is not orderable; use a scalar field or member"

#### Scenario: vec2 member sort key accepted
- **WHEN** `order by: p.pos.y desc` and `Position.pos` is type `vec2`
- **THEN** the semantic analyzer accepts it, resolving the type as `float`

#### Scenario: order by on filterless rule rejected
- **WHEN** a rule has `order by:` but no `each:` block
- **THEN** the semantic analyzer SHALL report: "`order by:` requires an `each:` clause"

### Requirement: Semantic validation of `TraitMatchStmt`
The semantic analyzer SHALL validate `TraitMatchStmt` nodes as follows:
1. The subject expression MUST have type `entity_id`
2. Each `TraitMatchArm.trait_name` MUST resolve to a declared trait in scope
3. If the trait has fields, an alias is optional; if declared, it MUST not conflict with any in-scope name
4. If the trait is a marker (no fields), an alias MUST NOT be declared
5. The wildcard arm `_ =>` is optional and, if present, MUST be the last arm
6. `TraitMatchStmt` MUST only appear inside rule event handler bodies
7. Aliases introduced in one arm are NOT in scope in other arms

#### Scenario: Valid entity_id subject accepted
- **WHEN** `match c.other:` and `c.other` is type `entity_id`
- **THEN** the semantic analyzer proceeds with trait pattern matching mode

#### Scenario: Non-entity_id subject at statement level rejected
- **WHEN** `match some_int:` at statement position and `some_int` is type `int`
- **THEN** the semantic analyzer SHALL report: "statement-level `match` subject must be of type `entity_id`"

#### Scenario: Trait arm with unknown trait rejected
- **WHEN** arm `Phantom as p =>` and `Phantom` is not declared
- **THEN** the semantic analyzer SHALL report: "undeclared trait 'Phantom'"

#### Scenario: Alias conflicts with filter binding rejected
- **WHEN** rule has `each: Position as p` and arm is `Boss as p =>`
- **THEN** the semantic analyzer SHALL report: "match arm alias 'p' conflicts with filter alias 'p'"

#### Scenario: Marker trait with alias rejected
- **WHEN** arm `Invincible as inv =>` and `Invincible` has no fields
- **THEN** the semantic analyzer SHALL report: "marker trait 'Invincible' has no fields; alias 'as inv' is not allowed"

#### Scenario: Wildcard before trait arm rejected
- **WHEN** `_ =>` arm appears before a trait arm
- **THEN** the semantic analyzer SHALL report: "wildcard arm `_ =>` must be the last arm"

#### Scenario: Arm alias in scope only within its arm body
- **WHEN** `Boss as b =>` arm ends and subsequent arm `EnemyAI as e =>` begins
- **THEN** `b` is no longer in scope; `e` is in scope only within its arm body

### Requirement: Semantic analyzer validates bounded foreach
The semantic analyzer SHALL validate foreach statements by requiring the iterable expression to have type `list[T]`, binding the loop variable as a read-only local of type `T` inside the loop body, and rejecting assignments to the loop variable.

#### Scenario: Foreach over list accepted
- **WHEN** `contacts` has type `list[phys.QueryContact2D]` and a handler contains `for contact in contacts:`
- **THEN** the semantic analyzer accepts the loop and binds `contact` as `phys.QueryContact2D` within the loop body

#### Scenario: Foreach over non-list rejected
- **WHEN** a handler contains `for x in 42:`
- **THEN** the semantic analyzer reports that foreach requires a `list[T]` iterable

#### Scenario: Loop variable is read-only
- **WHEN** a foreach body assigns directly to the loop variable
- **THEN** the semantic analyzer reports that foreach loop variables are read-only

### Requirement: Semantic analyzer restricts foreach context
Bounded foreach statements SHALL be valid in rule event handlers and pure func bodies. List and direct range iterables SHALL retain their existing type, snapshot and total-range rules. Within a pure func, iterable expressions and bodies SHALL obey ordinary function purity: only local value mutation is permitted, and world reads, effects and structural commands remain rejected. Loop bindings SHALL remain read-only.

#### Scenario: Foreach in handler accepted
- **WHEN** a rule event handler iterates a list value with for item in items
- **THEN** the semantic analyzer accepts the statement subject to ordinary type checks

#### Scenario: Foreach in pure func accepted
- **WHEN** a pure func iterates a finite list parameter and updates a local accumulator
- **THEN** the semantic analyzer accepts the loop and local mutation

#### Scenario: Range in pure func accepted
- **WHEN** a pure func iterates a direct range with pure integer bounds
- **THEN** the semantic analyzer accepts the loop with the existing finite range semantics

#### Scenario: Foreach in pure func rejected
- **WHEN** a function loop contains an event emission, structural command, world read or call whose effect summary is not proven pure
- **THEN** the semantic analyzer rejects the effect even when nested inside conditionals or other loops

### Requirement: Semantic analyzer validates project statements
The semantic analyzer SHALL validate `project` statements similarly to `add` statements: the trait name must resolve to a declared trait, field assignments must refer to fields on that trait, field values must type-check, and any `to` target expression must have type `entity_id`. If no target is supplied, the statement targets `self` and therefore requires a current entity context.

#### Scenario: Project declared trait to self accepted
- **WHEN** a handler on an entity-filtered rule contains `project GroundContact: normal = n`
- **THEN** the semantic analyzer accepts it if `GroundContact.normal` exists and `n` has the correct type

#### Scenario: Project target must be entity_id
- **WHEN** a handler contains `project Highlighted to 123`
- **THEN** the semantic analyzer reports that the projection target must have type `entity_id`

#### Scenario: Unknown projected trait rejected
- **WHEN** a handler contains `project GhostFact`
- **THEN** the semantic analyzer reports that `GhostFact` is not a declared trait

#### Scenario: Unknown projected field rejected
- **WHEN** a handler projects `GroundContact` with an assignment to an undeclared field
- **THEN** the semantic analyzer reports an unknown field error

### Requirement: Semantic analyzer models projected trait filter access
When a rule filters on a trait, semantic analysis SHALL treat the alias type the same whether the trait is supplied by durable storage or projected overlay storage at runtime. Projected overlays do not change the static field type of the alias.

#### Scenario: Projected trait alias has trait field types
- **WHEN** a rule filters `DamageFlash as flash`
- **THEN** `flash.color` type-checks according to the declared `DamageFlash` trait fields

### Requirement: Semantic analyzer validates query trait filters
The semantic analyzer SHALL validate that every trait referenced in a query-filter bracket resolves to a declared trait in scope using the same local/imported symbol rules as other trait-aware language constructs.

The semantic analyzer SHALL distinguish a query expression from a plain extern-function call by recognizing a resolved extern-function callee used with attached query-filter bracket metadata in a recognized query namespace.

#### Scenario: Query function resolved through imported module path
- **WHEN** authored code imports `std.query` and uses `std.query.count[EnemyAI]()`
- **THEN** the semantic analyzer resolves the callee as a query function from the imported module namespace rather than requiring a built-in keyword form

#### Scenario: Plain extern function without query filter remains ordinary call
- **WHEN** authored code uses `std.math.sqrt(x)`
- **THEN** the semantic analyzer treats it as a normal extern-function call because no query-filter metadata is attached

#### Scenario: Extern function with query filter in recognized namespace becomes query expression
- **WHEN** authored code uses `std.query.first[Boss]()`
- **THEN** the semantic analyzer treats it as a recognized query expression because the resolved callee is in a query namespace and the call carries query-filter metadata

#### Scenario: Valid query filter traits resolve successfully
- **WHEN** authored code uses `query.count[EnemyAI, not Dead]()` and both `EnemyAI` and `Dead` are declared or imported traits
- **THEN** the semantic analyzer accepts the query filter

#### Scenario: Unknown query filter trait is rejected
- **WHEN** authored code uses `query.first[GhostBoss]()` and `GhostBoss` is not a declared or imported trait
- **THEN** the semantic analyzer reports an error for the undeclared trait in the query filter

### Requirement: Semantic analyzer assigns query return types
The semantic analyzer SHALL assign fixed return types to recognized query expressions: `exists` returns `bool`, `count` returns `int`, `first`, `nearest`, and `parent` return `entity_id`, and `all` / overlap-style plural queries return `list[entity_id]`.

#### Scenario: First query inferred as entity_id
- **WHEN** authored code binds `let target = query.first[Boss]()`
- **THEN** the semantic analyzer infers `target` as type `entity_id`

#### Scenario: All query inferred as list of entity ids
- **WHEN** authored code binds `let hits = query.all[Enemy]()`
- **THEN** the semantic analyzer infers `hits` as type `list[entity_id]`

#### Scenario: Parent query inferred as entity_id
- **WHEN** authored code binds `let owner = query.parent(of = child_id)`
- **THEN** the semantic analyzer infers `owner` as type `entity_id`

### Requirement: Query expressions require world-aware context
Query expressions SHALL be treated as world-access operations. They MUST be accepted inside rule event handlers and rejected inside pure `func` bodies.

#### Scenario: Query inside rule handler accepted
- **WHEN** authored code evaluates `query.exists[Boss]()` inside `on tick:`
- **THEN** the semantic analyzer accepts the expression

#### Scenario: Query inside pure func rejected
- **WHEN** authored code evaluates `query.count[EnemyAI]()` inside a non-extern `func`
- **THEN** the semantic analyzer reports that query expressions require world access and are not allowed in pure functions

### Requirement: Semantic analyzer validates named arguments for recognized queries
The semantic analyzer SHALL validate the required named arguments for recognized spatial query operations and SHALL type-check each provided argument.

#### Scenario: Nearest query requires from argument
- **WHEN** authored code uses `query.nearest[Transform, Enemy]()` with no `from =` argument
- **THEN** the semantic analyzer reports that `nearest` requires a `from` argument

#### Scenario: Overlap box validates center and size argument types
- **WHEN** authored code uses `query.overlap_box[Pickup](center = p, size = s)` in `std.physics.flat.query`
- **THEN** the semantic analyzer validates `center` and `size` against the expected 2D spatial types

#### Scenario: Overlap circle validates center and radius argument types
- **WHEN** authored code uses `query.overlap_circle[Pickup](center = p, radius = r)` in `std.physics.flat.query`
- **THEN** the semantic analyzer validates `center` as a 2D point and `radius` as `float`

#### Scenario: Raycast validates origin direction and distance arguments
- **WHEN** authored code uses `query.raycast[Wall](origin = p, dir = d, max_dist = dist)`
- **THEN** the semantic analyzer validates the spatial argument set required by the active flat or volume query namespace

#### Scenario: Parent query validates entity argument
- **WHEN** authored code uses `query.parent(of = some_expr)`
- **THEN** the semantic analyzer validates that `some_expr` has type `entity_id`

### Requirement: Entity declarations replace unit declarations

The semantic analyzer SHALL treat `entity` declarations as the module/scene-load ECS entity instance construct. Legacy `unit` declarations SHALL NOT be accepted by the active language surface.

#### Scenario: Inline entity accepted
- **WHEN** `entity Player:` contains valid nested trait entries
- **THEN** semantic analysis accepts the entity as one load-time entity instance

#### Scenario: Legacy unit declaration rejected
- **WHEN** a parsed program contains a legacy `unit Player:` declaration
- **THEN** semantic analysis reports that `unit` has been renamed to `entity`

### Requirement: Template-backed entity references resolve to templates

The semantic analyzer SHALL resolve every `entity Name from TemplateName:` reference to a template declaration using existing local and imported symbol rules.

#### Scenario: Template-backed entity from local template accepted
- **WHEN** `entity Gem1 from BlueGem:` references a local `template BlueGem`
- **THEN** semantic analysis accepts the entity

#### Scenario: Template-backed entity from non-template rejected
- **WHEN** `entity Gem1 from Collectible:` references a trait rather than a template
- **THEN** semantic analysis reports that template-backed entities must instantiate templates

#### Scenario: Template-backed entity from private imported template rejected
- **WHEN** an entity references a non-public template from another module
- **THEN** semantic analysis reports that the template is not importable

#### Scenario: Template-backed entity from undefined template rejected
- **WHEN** `entity Gem1 from MissingGem:` references no visible template
- **THEN** semantic analysis reports an undefined template error

### Requirement: Template-backed entity overrides merge with template archetype

The semantic analyzer SHALL construct a flattened entity archetype by starting from the referenced template's flattened archetype and applying the entity declaration's nested trait override entries field-by-field.

#### Scenario: Template-backed entity overrides transform position
- **WHEN** `BlueGem` provides default shape and collectible traits and `entity Gem1 from BlueGem:` overrides `WorldTransform.position`
- **THEN** the entity archetype contains the template traits plus the overridden world transform field

#### Scenario: Template-backed entity partial override preserves template fields
- **WHEN** `Enemy` initializes `Health.max_hp` and `Health.hp`, and `entity Boss from Enemy:` overrides only `Health.hp`
- **THEN** the entity archetype uses the override for `hp` and preserves the template value for `max_hp`

#### Scenario: Unknown override field rejected
- **WHEN** a template-backed entity override assigns a field that does not exist on the target trait
- **THEN** semantic analysis reports an unknown field error for the entity

#### Scenario: Required field may be satisfied by entity override
- **WHEN** a template leaves a required field unset and `entity Gem1 from GemTemplate:` provides that field in an override block
- **THEN** semantic analysis accepts the entity

#### Scenario: Required field missing rejected
- **WHEN** a template leaves a required field unset and `entity Gem1 from GemTemplate:` also omits that field
- **THEN** semantic analysis reports a required field error for the entity

### Requirement: Entity declaration names are not entity_id constants

Entity declaration names SHALL be used for diagnostics and generated-symbol stability, but SHALL NOT introduce author-visible `entity_id` constants in this change.

#### Scenario: Entity name is not a value expression
- **WHEN** handler code attempts to use `Gem1` as an expression solely because `entity Gem1 from BlueGem:` exists
- **THEN** semantic analysis does not resolve `Gem1` as an `entity_id` value

### Requirement: Template-backed entity ordering is deterministic

The semantic analyzer SHALL preserve source declaration order among inline entities and template-backed entities so backends can instantiate them deterministically.

#### Scenario: Mixed entity order preserved
- **WHEN** a module declares `entity A:`, then `entity B from T:`, then `entity C:`
- **THEN** the decorated program records the entities in the source declaration order `A`, `B`, `C`

### Requirement: Persist modifier validation
The semantic analyzer SHALL validate that the `persist` modifier is only applied to `var` fields (not `let` fields). Using `persist` on a `let` field SHALL produce a compile error.

#### Scenario: Persist on var accepted
- **WHEN** a trait field is declared as `persist var health: int`
- **THEN** the analyzer accepts it and sets is_persist=true on the TypeInfo

#### Scenario: Persist on let rejected
- **WHEN** a trait field is declared as `persist let name: string`
- **THEN** the analyzer reports an error "persist modifier can only be used on var fields"

### Requirement: Event fields reject trait field modifiers
The semantic analyzer SHALL reject trait-oriented field modifiers when they appear in an `event` declaration body. `let`, `var`, `persist`, and other trait field modifiers MUST NOT be accepted as event-field metadata.

#### Scenario: let event field rejected
- **WHEN** `event Tick:` contains `let dt: float`
- **THEN** the compiler reports an error indicating event fields use bare `name: type` syntax

#### Scenario: persist event field rejected
- **WHEN** `event NetMessage:` contains `persist var sequence: int`
- **THEN** the compiler reports an error indicating trait field modifiers are not allowed in event declarations

### Requirement: Semantic analyzer rejects projecting persistent traits
Projecting a trait with `persist` fields SHALL be rejected in v1 because that modifier describes durable storage behavior and is incompatible with transient projected overlays.

#### Scenario: Persist projected trait rejected
- **WHEN** a trait has a `persist` field and authored code attempts to `project` that trait
- **THEN** the semantic analyzer reports that persistent traits cannot be projected

### Requirement: Trait access through entity_id values is rejected
The semantic analyzer SHALL reject any trait access whose object expression has type `entity_id`, whether written with brackets (`e[Health].hp`) or with dots (`e.Health.hp`). This applies to every source of an `entity_id` value: `let`/`var` locals, `for` loop variables, `func` parameters, event fields, `self`, and call results. It applies in handler bodies, `func` bodies, and rule clauses (`where:`, `order by:`, `when:`, `limit:`). An `entity_id` carries no fields, and another entity's traits SHALL be read through a rule domain (`pairs:`) and written through `set T on e:`.

When the access is read, the analyzer SHALL report: `can't read trait '<trait>' through entity_id '<object>'; read another entity's traits in a pairs: rule`. When the access is the target of an assignment or compound assignment, the analyzer SHALL report: `can't write trait '<trait>' through entity_id '<object>'; use 'set <trait> on <object>:'`. For a write, this error SHALL replace the immutable-binding and read-only loop variable errors, so only one error is reported for the statement.

`<trait>` SHALL be the trait as written in source (`Health`, `tv.WorldTransform`): the bracket contents for the bracketed form, or the member path when it resolves to a trait for the dotted form; otherwise it SHALL be the first member name after the object. `<object>` SHALL be the object's source spelling when it is an identifier or a dotted chain (`e`, `self`, `contact.other`); otherwise it SHALL be `value`.

These forms SHALL remain legal: named entity field access (`Game[Match].over`), pair binding access in a `pairs:` handler or rule clause (`body[Health].hp`, or a bare alias such as `health.hp`), filter-alias access, and `match e: T as t =>`.

#### Scenario: Read through a query result local rejected
- **WHEN** a handler declares `let e = query.first[Player]()` and reads `e.Health.hp`
- **THEN** the analyzer reports an error: "can't read trait 'Health' through entity_id 'e'; read another entity's traits in a pairs: rule"

#### Scenario: Bracketed read through a local rejected
- **WHEN** a handler declares `let e = query.first[Player]()` and reads `e[Health].hp`
- **THEN** the analyzer reports an error: "can't read trait 'Health' through entity_id 'e'; read another entity's traits in a pairs: rule"

#### Scenario: Read through a loop variable with a module-qualified trait rejected
- **WHEN** a handler loops `for wall in query.all[Solid]():` and reads `wall[tv.WorldTransform].position`, where `tv` is a `use ... as` alias of the module declaring `WorldTransform`
- **THEN** the analyzer reports an error: "can't read trait 'tv.WorldTransform' through entity_id 'wall'; read another entity's traits in a pairs: rule"

#### Scenario: Read of a missing field still rejected as entity_id access
- **WHEN** a handler reads `e[Health].nonexistent` where `e` is an `entity_id` local
- **THEN** the analyzer reports the "can't read trait 'Health' through entity_id 'e'" error
- **AND** the program does not reach code generation

#### Scenario: Read through an event field rejected
- **WHEN** a handler `on Contact as contact:` reads `contact.other[Health].hp`, where `other` is an `entity_id` event field
- **THEN** the analyzer reports an error: "can't read trait 'Health' through entity_id 'contact.other'; read another entity's traits in a pairs: rule"

#### Scenario: Read through self rejected
- **WHEN** a handler reads `self[Health].hp` or `self.Health.hp`
- **THEN** the analyzer reports an error: "can't read trait 'Health' through entity_id 'self'; read another entity's traits in a pairs: rule"

#### Scenario: Read in a where clause rejected
- **WHEN** a rule's `where:` predicate reads `self[Health].hp > 0`
- **THEN** the analyzer reports the "can't read trait 'Health' through entity_id 'self'" error

#### Scenario: Read through a func parameter rejected
- **WHEN** a `func f(e: entity_id) int` body returns `e[Health].hp`
- **THEN** the analyzer reports the "can't read trait 'Health' through entity_id 'e'" error

#### Scenario: Write through a let entity_id rejected
- **WHEN** a handler declares `let e = query.first[Player]()` and assigns `e[Health].hp = 3`
- **THEN** the analyzer reports an error: "can't write trait 'Health' through entity_id 'e'; use 'set Health on e:'"
- **AND** the analyzer does not report an immutable-binding error for that statement

#### Scenario: Compound write through a loop variable rejected
- **WHEN** a handler loops `for e in query.all[Health]():` and executes `e[Health].hp += 1`
- **THEN** the analyzer reports an error: "can't write trait 'Health' through entity_id 'e'; use 'set Health on e:'"
- **AND** the analyzer does not report a read-only loop variable error for that statement

#### Scenario: Write to an undeclared trait rejected
- **WHEN** a handler assigns `e[Bogus].x = 1` where `e` is an `entity_id` local and no trait `Bogus` exists
- **THEN** the analyzer reports an error: "can't write trait 'Bogus' through entity_id 'e'; use 'set Bogus on e:'"

#### Scenario: Named entity field access still allowed
- **WHEN** a rule reads `Game[Match].over` and `Game` is a declared entity whose archetype declares `Match`
- **THEN** the analyzer reports no entity_id access error

#### Scenario: Pair binding access still allowed
- **WHEN** a `pairs:` handler reads `body[Health].hp` where `body` is a pair binding that selects `Health`
- **THEN** the analyzer reports no entity_id access error

#### Scenario: Trait match on an entity_id still allowed
- **WHEN** a handler loops `for e in query.all[Solid]():` and writes `match e:` with arm `Health as h =>` reading `h.hp`
- **THEN** the analyzer reports no entity_id access error

#### Scenario: Duplicate pair binding is rejected
- **WHEN** both entries in a pair clause are named `body`
- **THEN** semantic analysis reports a duplicate pair binding

### Requirement: Local variable scope in rule and func bodies
The semantic analyzer SHALL maintain a per-handler and per-`func` local variable scope. `let` declarations introduce immutable bindings; `var` declarations introduce mutable bindings. Re-declaration of an existing local in the same scope SHALL produce an error. Assigning to a name that is not a declared local, trait alias, or other writable binding in scope SHALL produce an error; assignment SHALL NOT implicitly declare a local. For a `let` binding, any assignment whose target is the binding itself or a member path into its value (`v.x = ...`) SHALL be rejected. A member path into an `entity_id`-typed binding (`e.Trait.field = ...`) is not a rebinding; it is rejected as trait access through an `entity_id` value.

#### Scenario: Let binding immutable after declaration
- **WHEN** a handler declares `let speed = 5.0` and then assigns `speed = 6.0`
- **THEN** the analyzer reports an error: "cannot reassign immutable binding 'speed'"

#### Scenario: Compound assignment to let rejected
- **WHEN** a handler declares `let total = 0` and then executes `total += 1`
- **THEN** the analyzer reports an error: "cannot reassign immutable binding 'total'"

#### Scenario: Member write into let value rejected
- **WHEN** a handler declares `let v = vec2(0.0, 0.0)` and then assigns `v.x = 1.0`
- **THEN** the analyzer reports an error: "cannot reassign immutable binding 'v'"

#### Scenario: Trait write through let entity binding is an entity_id access error
- **WHEN** a handler declares `let e = query.first[Player]()` and assigns `e.Health.hp = 3`
- **THEN** the analyzer reports an error: "can't write trait 'Health' through entity_id 'e'; use 'set Health on e:'"
- **AND** the analyzer does not report an immutable-binding error

#### Scenario: Var binding reassignable
- **WHEN** a handler declares `var count = 0` and then assigns `count = count + 1`
- **THEN** the analyzer accepts both statements

#### Scenario: Let rules apply in func bodies
- **WHEN** a `func` body declares `let x = 1` and then assigns `x = 2`
- **THEN** the analyzer reports an error: "cannot reassign immutable binding 'x'"

#### Scenario: Re-declaration in same scope rejected
- **WHEN** a handler declares `let speed = 5.0` and later declares `let speed = 6.0` in the same block
- **THEN** the analyzer reports an error: "redeclaration of local 'speed' in the same scope"

#### Scenario: Assignment to undeclared name rejected
- **WHEN** a handler assigns `score = 3` and no local, alias, or writable binding named `score` is in scope
- **THEN** the analyzer reports an error: "assignment to undeclared local 'score'; declare it with `var`"

### Requirement: One diagnostic per distinct problem
The compiler SHALL record a diagnostic at most once for a given level, source location and message. A repeat of an already recorded diagnostic SHALL NOT be printed again and SHALL NOT increase the error or warning count. Diagnostics with the same message at different locations, or different messages at the same location, SHALL all be kept.

#### Scenario: Expression error in a handler let is reported once
- **WHEN** a rule handler contains `let z = if a.hp: 1 else: 2` and `a.hp` is an `int`
- **THEN** the semantic analyzer reports exactly one error that the `if` condition must be `bool`

#### Scenario: Expression error in a func let is reported once
- **WHEN** a `func` body contains `let x: int = if true: 1 else: 2.5`
- **THEN** the semantic analyzer reports exactly one error that the branches have types `int` and `float`

#### Scenario: Same message at two locations is kept twice
- **WHEN** two different lines each contain `let z = if a.hp: 1 else: 2`
- **THEN** the semantic analyzer reports two errors, one per line

### Requirement: A `let` trait field is written only when its trait value is made
A trait field declared with `let` SHALL get its value only when a value of its trait is made: from the field default, an entity or template body, a template argument, a `spawn` override block, a `children:` override block, an `add T:` block (whether it attaches `T` or replaces a carried `T` whole), or a `project T:` block. The compiler SHALL reject every other write to a `let` trait field, in every handler form and through every target spelling: a bare implicit filter field, a filter alias, a lifecycle-trigger alias (`on added T as x`), a trait-match or state-match alias, a named entity access, and a pair-binding access `b[T].f` (including a provably-one `limit: … per` binding and a retained `reduce per` binding). Plain assignment, every compound assignment (`+=`, `-=`, `*=`, `/=`), and a member write into a `let` field of vector or struct type (`h.pos.x = 1.0`) SHALL all be rejected. The diagnostic SHALL name the trait and the field and suggest giving the value with `add <Trait>:` or declaring the field `var`. Reading a `let` field, selecting or excluding its trait, and reacting to its trait with lifecycle triggers SHALL be unaffected. Every write the compiler rejects SHALL be reported; one rejected write SHALL NOT hide later diagnostics.

#### Scenario: Assignment through a filter alias is rejected
- **WHEN** trait `Hp` declares `let max: int = 10` and a rule with `each: Hp as h` assigns `h.max = 5`
- **THEN** compilation fails with a diagnostic naming `Hp.max` that suggests `add Hp:` or declaring `max` as `var`

#### Scenario: Compound assignment is rejected
- **WHEN** a handler writes `h.max += 1` on a `let` field `max`
- **THEN** compilation fails with the same diagnostic

#### Scenario: Implicit filter field write is rejected
- **WHEN** a rule selects `Hp` without an alias and a handler assigns the bare field `max = 5`
- **THEN** compilation fails with a diagnostic naming `Hp.max`

#### Scenario: Member write into a let vector field is rejected
- **WHEN** a trait declares `let anchor: vec2` and a handler writes `a.anchor.x = 1.0`
- **THEN** compilation fails with a diagnostic naming the trait and `anchor`

#### Scenario: Write through a retained reduce binding is rejected
- **WHEN** a pair rule with `reduce per team:` writes `team[Team].cap = 3` and `cap` is a `let` field of `Team`
- **THEN** compilation fails with a diagnostic naming `Team.cap`

#### Scenario: Write through a named entity is rejected
- **WHEN** a handler writes `Boss[Hp].max = 50` and `max` is a `let` field
- **THEN** compilation fails with a diagnostic naming `Hp.max`

#### Scenario: Write through a lifecycle alias is rejected
- **WHEN** a handler `on added Hp as h` writes `h.max = 50`
- **THEN** compilation fails with a diagnostic naming `Hp.max`

#### Scenario: Write through a state-match alias is rejected
- **WHEN** a state variant `Mode.Attacking` declares `let power: int` and a state-match arm `Mode.Attacking as a` writes `a.power = 2`
- **THEN** compilation fails with a diagnostic naming `Mode.Attacking.power`

#### Scenario: Values given when the trait value is made are accepted
- **WHEN** a `let` field gets its value from an entity body, a template argument, a `spawn` override block, a `children:` override block, an `add Hp:` block on an entity that already carries `Hp`, and a `project` block
- **THEN** compilation succeeds

#### Scenario: Reading a let field is accepted
- **WHEN** a handler reads `h.max` into a local and compares it in a `where:` predicate
- **THEN** compilation succeeds

#### Scenario: Every rejected write is reported
- **WHEN** one handler writes two different `let` fields and a second handler writes a third
- **THEN** compilation reports three diagnostics, one per write

### Requirement: Function loop analysis preserves purity and return guarantees
Function validation SHALL traverse loop iterable expressions and bodies for type checks, mutation rules, purity and direct/indirect recursion. A function requiring a result SHALL NOT satisfy its return obligation solely through a loop that can execute zero times. Loop syntax SHALL NOT grant mutable access to arguments or external values, general recursion, or new render-stage constructs.

#### Scenario: Zero-iteration return path
- **WHEN** a value-returning func returns only inside a loop whose range may be empty
- **THEN** the analyzer reports a missing return path

#### Scenario: Fall-through return path
- **WHEN** a value-returning func can reach the end of its body, such as through an `if` without `else`
- **THEN** the analyzer reports a missing return path, whether or not the func contains a loop

#### Scenario: Call not proven pure
- **WHEN** a func body, inside or outside a loop, calls an extern func whose effect summary is unknown or not empty
- **THEN** the analyzer rejects the call at its source location

#### Scenario: Recursive call hidden in a loop
- **WHEN** a function loop calls another function that calls the first
- **THEN** the normal indirect recursion diagnostic is reported

#### Scenario: Unsupported render-stage use stays explicit
- **WHEN** a render-stage expression transitively invokes a function construct unsupported by that stage
- **THEN** the compiler rejects that use with a source-located diagnostic instead of silently changing execution semantics

### Requirement: Arithmetic does not guess a type
When the type of one operand of `+`, `-`, `*`, `/` or `%` is unknown to the analyzer, the type of the result SHALL be unknown too, also when the other operand is a `float`. A type error SHALL be reported only for types that are known.

#### Scenario: A vector sum times a number
- **WHEN** a handler has `let step = quat.up(turn) * d.y - quat.right(turn) * d.x` and then `p.v += step * p.k`, with `p.v: vec3` and `p.k: float`
- **THEN** the program compiles, and `p.v` changes by that vector

#### Scenario: A known mismatch is still an error
- **WHEN** a handler has `p.v += 2.0` with `p.v: vec3`
- **THEN** compilation fails and names both types
