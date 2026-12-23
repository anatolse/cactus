## Purpose
Define the required behavior of the EnTT-based C++ backend, including registry-oriented code generation, event integration, and correctness expectations for generated output.

## Requirements

### Requirement: EnTT component struct generation
The backend SHALL generate EnTT-compatible component structs for each resolved trait. Empty traits SHALL generate empty tag structs. The generated C++ type SHALL be declared in the C++ namespace that mirrors the trait's module (see "Generated program names mirror module namespaces") and SHALL be named after the trait, so distinct trait symbols always produce distinct qualified C++ types.

#### Scenario: Trait becomes component
- **WHEN** the resolved semantic program contains trait symbol `game.components.Position` with fields `var x: float` and `var y: float`
- **THEN** the backend generates the component struct `cactus_gen::game::components::Position` with fields `float x; float y;`

#### Scenario: Empty trait becomes tag
- **WHEN** the resolved semantic program contains marker trait symbol `game.state.Alive`
- **THEN** the backend generates the empty tag component struct `cactus_gen::game::state::Alive`

#### Scenario: Same local trait name from different modules produces different C++ types
- **WHEN** traits `std.transform.flat.WorldTransform` and `std.transform.volume.WorldTransform` are both present
- **THEN** the backend generates `cactus_gen::stdlib::transform::flat::WorldTransform` and `cactus_gen::stdlib::transform::volume::WorldTransform`

### Requirement: Code generation consumes resolved symbol identities
The cpp-entt backend SHALL consume resolved typed symbol identities for all module-scope declarations and references. It MUST NOT perform semantic name resolution by scanning `UseNode` declarations, resolving aliases, interpreting unique unqualified imports, or falling back from source-spelled strings to declaration maps.

#### Scenario: Alias-qualified trait lowered without alias lookup
- **WHEN** semantic analysis resolved source `phys.Body` to trait symbol `std.physics.flat.Body`
- **THEN** cpp-entt codegen emits the component name derived from `std.physics.flat.Body` without inspecting the `phys` alias

#### Scenario: Stdlib function binding keyed by resolved identity
- **WHEN** semantic analysis resolved a call to function symbol `std.input.mouse_delta`
- **THEN** cpp-entt lowers the call using the stdlib/runtime binding for `std.input.mouse_delta` rather than searching imported modules for a source spelling

#### Scenario: Query lowering keyed by resolved identity
- **WHEN** semantic analysis resolved a query call to `std.physics.volume.query.raycast`
- **THEN** cpp-entt selects the volume raycast lowering from that resolved function identity

#### Scenario: User declaration with stdlib-like local name does not bind stdlib behavior
- **WHEN** module `game.custom` declares `trait WorldTransform` and uses it in a rule
- **THEN** cpp-entt treats it as `game.custom.WorldTransform` and does not apply stdlib transform behavior unless the resolved symbol identity is the stdlib symbol

### Requirement: Registry-based system generation
The backend SHALL generate system functions that iterate over the EnTT registry and apply declared filter clauses. For ordinary generated systems with non-empty filters, the backend SHALL use `entt::registry::view<Components...>()`-style iteration so filtering is performed by EnTT rather than by scanning every entity with early-exit guards. When `without:` clauses are present, the backend SHALL use native EnTT exclusion where possible. For each event handler the backend SHALL emit a second parameter `const EventType& <name>` where `<name>` is the handler alias if present, otherwise a C++ identifier derived from the trigger name. In the handler body, every reference to the trigger name — bare, or module-qualified as written after `on` — and every reference to the alias SHALL lower to that parameter. The backend SHALL NOT emit individual field parameters (e.g., `float dt`) — handler body code accesses fields via the event variable (e.g., `tick.dt`).

Projected traits SHALL participate in this same registry-based filtering by being materialized as registry components during the current frame.

#### Scenario: System with filter
- **WHEN** a rule has `each:` listing `Position` and `Velocity`, and an `on tick:` handler
- **THEN** the backend generates a function `void RuleName_tick(entt::registry& registry, const TickEvent& tick)` that iterates matching entities through an EnTT view and binds `Position` and `Velocity` component references for the handler body

#### Scenario: Non-matching entity does not terminate handler
- **WHEN** multiple live entities exist and the first live entity does not satisfy a rule filter
- **THEN** generated system filtering continues considering later entities rather than returning from the entire handler

#### Scenario: on tick handler body accesses tick.dt
- **WHEN** a handler body references `tick.dt`
- **THEN** the generated C++ handler function receives `const TickEvent& tick` as a parameter and accesses `tick.dt` directly (no translation to bare `dt`)

#### Scenario: on tick with alias uses alias name in generated code
- **WHEN** `on tick as t:` is declared
- **THEN** the generated handler function receives `const TickEvent& t` as a parameter and body references use `t.dt`

#### Scenario: User event handler uses event name as variable
- **WHEN** `on PlayerDamaged:` handler body contains `h.health -= PlayerDamaged.amount`
- **THEN** the generated C++ compiles, and the expression reads `amount` from the handler's `PlayerDamagedEvent` parameter

#### Scenario: Trigger-name reference in an emit field value
- **WHEN** an `on Contact:` handler contains `emit Reaction:` with the field value `amount = Contact.amount`
- **THEN** the emitted `Reaction` occurrence carries the `amount` of the `Contact` occurrence that ran the handler

#### Scenario: Trigger name and alias both reach the payload
- **WHEN** an `on PlayerDamaged as dmg:` handler body reads both `dmg.amount` and `PlayerDamaged.amount`
- **THEN** both reads lower to the same handler parameter and yield the same value

#### Scenario: Module-qualified trigger name reaches the payload
- **WHEN** a module imports `combat` and a handler `on combat.Hit:` reads `combat.Hit.amount`
- **THEN** the read lowers to the handler's `Hit` event parameter and the generated C++ compiles

#### Scenario: Trigger-name read at runtime
- **WHEN** a headless program emits `Turn` with `amount = 3` and a filtered `on Turn:` handler stores `Turn.amount` into a trait field
- **THEN** the trait field holds `3` after the activation completes

#### Scenario: Marker event handler receives empty-struct parameter
- **WHEN** the program declares `event ping` (no fields) and a rule `Init` has an `on ping:` handler
- **THEN** the generated handler function signature begins `void init_ping(entt::registry& registry, const pingEvent& ping,` where `pingEvent` is an empty struct

### Requirement: Event struct fields use resolved types
The backend SHALL generate each event struct's field types from the types the semantic analyzer resolved for that event's fields, using the same type mapping as trait component fields (with `entity_id` mapped to the backend entity type). Every event field type the analyzer accepts SHALL produce its matching C++ type; the backend SHALL NOT substitute a different type for a field type it does not special-case. Each event struct SHALL be generated once, whether or not the program carries an AST.

#### Scenario: Quaternion event field
- **WHEN** a module declares `event Turn:` with field `rotation: quat`
- **THEN** the generated `Turn` event struct declares `rotation` with the backend quaternion type, and an `emit Turn:` that assigns a `quat` value to `rotation` compiles

#### Scenario: Quaternion payload survives delivery
- **WHEN** a headless program emits `Turn` with `rotation = quat.from_euler(0.0, 1.0, 0.0)` and an `on Turn:` handler stores `Turn.rotation` into a `quat` trait field
- **THEN** the trait field equals that quaternion after the activation completes

#### Scenario: Struct, enum, and entity_id event fields
- **WHEN** an event declares fields of a user struct type, a user enum type, and `entity_id`
- **THEN** the generated event struct declares them with the struct's C++ type, the enum's C++ type, and the backend entity type

#### Scenario: Event fields are value-initialized
- **WHEN** an event struct is generated
- **THEN** each field is value-initialized, so an `emit` that omits a field delivers that field's type default

#### Scenario: Same struct with and without an AST
- **WHEN** the same event is generated once from a program with an AST and once from a linked program without one
- **THEN** both produce the same event struct text

### Requirement: EnTT dispatcher event generation
The backend SHALL generate event structs and configure `entt::dispatcher` for event routing. `emit` statements SHALL map to `dispatcher.trigger<EventType>(...)`.

#### Scenario: Event emit
- **WHEN** a rule handler contains `emit Damage(amount: 10)`
- **THEN** the backend generates `dispatcher.trigger<DamageEvent>(DamageEvent{10});`

#### Scenario: Event handler registration
- **WHEN** a trait has `on damage(amount: int):` handler
- **THEN** the backend generates dispatcher sink connection for the DamageEvent type

### Requirement: Entity creation from units
The backend SHALL generate entity creation code from `entity` declarations. Each nested trait entry SHALL be added as a component to the created entity with authored or default field values.

#### Scenario: Entity with nested trait config
- **WHEN** the decorated AST contains `entity Cactus:` with nested `Position:` and `Renderable:` trait entries
- **THEN** the backend generates `auto entity = registry.create();` followed by `registry.emplace<Position>(entity, ...);` and `registry.emplace<Renderable>(entity, ...);`

### Requirement: cpp-entt codegen consumes flattened composed archetypes
The cpp-entt backend SHALL generate inline entities, template-backed entities, and spawned template instances from the semantic analyzer's flattened archetype representation after archetype-body template uses have been resolved and merged.

#### Scenario: Composed entity emits used-template components
- **WHEN** an inline entity uses `WalkerEnemy` and `WalkerEnemy` uses `EnemyBase`
- **THEN** the generated cpp-entt setup code emplaces components from both templates exactly once according to the flattened archetype

#### Scenario: Spawned composed template emits used-template components
- **WHEN** a handler spawns `WalkerEnemy` and `WalkerEnemy` uses `EnemyBase`
- **THEN** the generated spawn code emplaces all flattened component traits from the composed template

### Requirement: cpp-entt setup instantiates template-backed entities

The cpp-entt backend SHALL instantiate each analyzed `entity Name from TemplateName:` declaration during generated module/world setup using the flattened template-backed entity archetype.

#### Scenario: Template-backed entity emits template components plus overrides
- **WHEN** `entity Gem1 from BlueGem:` overrides `WorldTransform.position`
- **THEN** generated setup code creates one entity with all components from `BlueGem` and the overridden `WorldTransform.position` value

### Requirement: Inline and template-backed entity creation order is deterministic

The cpp-entt backend SHALL preserve source declaration order among inline entities and template-backed entities within a module when generating setup code.

#### Scenario: Mixed entity order preserved
- **WHEN** a source module declares `entity A:`, then `entity B from T:`, then `entity C:`
- **THEN** generated setup code creates A before B and B before C

### Requirement: Code generation for `add` statement
The backend SHALL generate code for `AddTraitStmt` nodes. For the EnTT backend, marker adds use `registry.emplace_or_replace<TraitName>(entity)`, data-bearing adds initialize fields, and `to` targets use the resolved target entity.

#### Scenario: add marker trait generates emplace_or_replace
- **WHEN** `add Frozen` is compiled and `Frozen` is a marker trait
- **THEN** the generated code is `registry.emplace_or_replace<Frozen>(entity)`

### Requirement: Code generation for `remove` statement
The backend SHALL generate code for `RemoveTraitStmt` nodes. For the EnTT backend, `remove TraitName` compiles to `registry.remove<TraitName>(entity)` and `remove TraitName from target_expr` uses the resolved target entity.

#### Scenario: remove trait generates registry.remove call
- **WHEN** `remove Frozen` is compiled
- **THEN** the generated code is `registry.remove<Frozen>(entity)`

### Requirement: Persist field serialization hooks
The backend SHALL generate a working typed world capture entry point from persist field metadata and archetype construction metadata, implementing world-persistence and stdlib-persistence. Capturing marked component values SHALL be combined with eligible entity membership, construction baselines, current trait structure, hierarchy, and canonical identities. The generated public API SHALL expose the schema descriptor and owned typed snapshots to external adapters without choosing a serialization format or granting registry access. All supported creation and structural command paths SHALL preserve the provenance needed for capture, and generated `main()` SHALL register the example file adapter by default.

#### Scenario: Persist field in EnTT context
- **WHEN** a trait has `persist var health: int`
- **THEN** the backend generates executable capture of health for eligible archetype instances rather than empty save/load stubs

#### Scenario: Native spawn participates in persistence
- **WHEN** a contracted extern handler creates an eligible entity using its generated spawn capability
- **THEN** capture retains its archetype and evaluated construction overrides just as for an authored spawn

#### Scenario: Generated integration remains C++20
- **WHEN** a generated project links a custom persistence adapter
- **THEN** its public generated API and runtime integration compile under the C++23 generated-code target

### Requirement: Raylib integration in generated code
The backend SHALL support a standard runtime-driven game loop for EnTT projects, with EnTT registry and dispatcher initialized before frame execution. The default compiled-project integration SHALL be realized through generated project output that embeds a backend-generated `main()` and links against the standard Cactus EnTT backend/runtime library.

#### Scenario: Linked EnTT runtime integration
- **WHEN** the full pipeline runs on a complete `.cactus` program with the EnTT backend selected
- **THEN** the generated project-specific output contains the backend-generated executable entrypoint and links against the standard Cactus EnTT backend/runtime library, which provides reusable runtime integration for the project

### Requirement: EnTT standard executable output includes backend-generated entrypoint
The cpp-entt backend SHALL support standard executable builds by emitting a backend-generated `main()` into generated project output and linking that generated output with the standard Cactus EnTT backend/runtime library. The emitted `main()` SHALL be owned by the cpp-entt backend template and SHALL NOT be authored by CMake or a separate host source file.

#### Scenario: Generated EnTT executable contains backend-generated main
- **WHEN** a supported `.cactus` program is generated with the `cpp-entt` backend for the standard executable path
- **THEN** the generated C++ output contains a standalone `int main()` implementation emitted by the cpp-entt backend

#### Scenario: Generated EnTT executable links with runtime library
- **WHEN** the generated cpp-entt output is built as an executable
- **THEN** the executable links the generated C++ file containing `main()` with the standard Cactus EnTT backend/runtime library

#### Scenario: EnTT generated main initializes registry and dispatcher
- **WHEN** the cpp-entt backend-generated `main()` starts a generated project
- **THEN** it owns creation of `entt::registry` and `entt::dispatcher` and passes them to the generated setup, init, update, and render hooks

### Requirement: Compilable C++20 output with EnTT
The backend SHALL produce valid C++23 generated project glue that compiles and links successfully with EnTT v3.x headers, Raylib, and the standard Cactus EnTT backend/runtime library.

#### Scenario: Generated EnTT project links successfully
- **WHEN** the backend generates C++ from a supported example or authored project
- **THEN** the generated project-specific C++ compiles as C++23 without errors and links successfully when combined with the standard Cactus EnTT backend/runtime library and required dependencies

#### Scenario: Curated example compilation coverage validates linked EnTT projects
- **WHEN** automated example-compilation integration coverage runs for an example configured for the EnTT backend path
- **THEN** the generated C++ project glue compiles successfully as C++23 and links against the project's configured EnTT-enabled toolchain and the standard Cactus EnTT backend/runtime library

### Requirement: EnTT backend provides complete stdlib extern function coverage
The cpp-entt backend and its linked runtime/library SHALL provide concrete implementations or binding paths for stdlib-declared extern functions that are part of the supported stdlib surface and are not blocked by missing language/runtime features, including scalar math, vec2/vec3 helpers, quaternion helpers, and input query functions.

Pure helpers that do not depend on runtime state SHALL use allocation-free implementations and SHALL be declared `constexpr` and `noexcept` where permitted by the underlying C++ operations.

#### Scenario: Math extern declarations resolve through runtime library
- **WHEN** a program imports stdlib modules that declare supported math/vector/quaternion extern functions and is compiled with cpp-entt
- **THEN** the generated project links successfully and the extern calls resolve through concrete cpp-entt/shared runtime-library implementations

#### Scenario: Input extern declarations resolve through EnTT runtime adapter
- **WHEN** a program imports `std.input` and is compiled with cpp-entt
- **THEN** the generated project links successfully and the input extern calls resolve through concrete cpp-entt runtime adapter implementations

### Requirement: Emit `cactus_runtime.hpp` include when extern funcs are in scope
The cpp-entt backend SHALL emit `#include "cactus_runtime.hpp"` in the generated C++ output when any extern func is present — either declared in the program itself or in any imported module's `ImportedSymbols.funcs` map (where `is_extern = true`).

The include SHALL be placed in the standard include block near the top of the generated file, after the fixed system headers (`<cstdint>`, `<string>`, etc.) and before the generated type definitions.

#### Scenario: Runtime header emitted when module imports std.math
- **WHEN** a program imports `std.math` (which declares extern funcs) and is compiled with cpp-entt
- **THEN** the generated file contains `#include "cactus_runtime.hpp"` in its include section

#### Scenario: Runtime header not emitted for extern-free programs
- **WHEN** a program contains no extern funcs and imports no modules with extern funcs
- **THEN** the generated file does NOT contain `#include "cactus_runtime.hpp"`

### Requirement: No C++ body emitted for extern funcs
The cpp-entt backend SHALL NOT emit a C++ function definition for any `FuncNode` or `ResolvedFunc` entry where `is_extern = true`. Extern funcs are satisfied by `cactus_runtime.hpp` and require no generated body.

#### Scenario: Extern func produces no generated function body
- **WHEN** the program declares `pub extern func lerp(a, b, t: float) float`
- **THEN** the generated C++ does NOT contain a definition `float lerp(float a, float b, float t) { ... }`

### Requirement: EnTT render runtime provides deterministic default cameras for backend-owned render passes
The cpp-entt backend SHALL provide deterministic default camera behavior for its backend-owned 2D and 3D render passes so simple renderable programs remain viewable without authored camera setup. Active `std.camera.*` trait consumption is out of scope for this change.

#### Scenario: 2D render path falls back to default camera
- **WHEN** sprite rendering occurs in a cpp-entt program
- **THEN** the backend still renders using its default 2D camera configuration

#### Scenario: 3D render path falls back to default camera
- **WHEN** mesh rendering occurs in a cpp-entt program
- **THEN** the backend still renders using its default 3D camera configuration

### Requirement: User-defined extern rule codegen — C++ scaffold
For `extern rule` declarations with user-defined (non-stdlib) traits, the EnTT backend SHALL generate typed declarations and scheduling glue that call user-provided callback implementations from the project’s user library. The backend SHALL generate the iteration infrastructure (including `order by:` support when present), and the final linked project SHALL obtain the callback implementation from the user library rather than from a generated implementation body.

The callback name convention remains `<RuleName>_update`. The signature includes typed references to all filter components.

#### Scenario: User extern rule generates library-facing declaration
- **WHEN** `extern rule MyParticleRule: filter: Position as pos, ParticleEmitter as pe` is compiled
- **THEN** the generated EnTT project output declares a typed `MyParticleRule_update(...)` callback contract and emits scheduling glue that expects the implementation to be supplied by the user library

#### Scenario: order by in user extern rule still generates sort call
- **WHEN** a user `extern rule` has `order by: pos.pos.y asc`
- **THEN** the generated EnTT scheduling glue includes a `registry.sort<Position>(...)` call before invoking the user-library callback for each matched entity

### Requirement: Code generation for `order by:` clause
When a `RuleNode` has a non-empty `order_by` field, the EnTT backend SHALL emit a `registry.sort<T>(comparator)` call before the view iteration loop for each handler. `T` is the component type corresponding to the first sort key's alias. The comparator lambda implements the full multi-key lexicographic comparison.

Generated pattern for `order by: s.layer asc, p.pos.y desc`:

```cpp
registry.sort<Sprite>([&](const entt::entity a, const entt::entity b) {
    const auto& sa = registry.get<Sprite>(a);
    const auto& sb = registry.get<Sprite>(b);
    if (sa.layer != sb.layer)
        return sa.layer < sb.layer;
    const auto& pa = registry.get<Position>(a);
    const auto& pb = registry.get<Position>(b);
    return pa.pos.y > pb.pos.y;
});
```

The comparator is placed immediately before the `auto view = registry.view<...>()` call for the handler.

#### Scenario: Single sort key generates single-component comparator
- **WHEN** `order by: s.layer asc` is compiled
- **THEN** the generated comparator compares only `Sprite.layer` with `<`

#### Scenario: Multi-key sort generates if-chain comparator
- **WHEN** `order by: s.layer asc, p.pos.y desc` is compiled
- **THEN** the generated comparator uses `if (sa.layer != sb.layer) return sa.layer < sb.layer; return pa.pos.y > pb.pos.y;`

#### Scenario: desc direction reverses comparison
- **WHEN** a sort key has `desc` direction
- **THEN** the comparator uses `>` for that key's comparison

#### Scenario: asc direction uses less-than comparison
- **WHEN** a sort key has `asc` direction (explicit or default)
- **THEN** the comparator uses `<` for that key's comparison

#### Scenario: No order by generates no sort call
- **WHEN** a rule has no `order by:` clause
- **THEN** no `registry.sort()` call is generated; the view iterates in default order

### Requirement: Code generation for `TraitMatchStmt`
The EnTT backend SHALL generate an `if/else-if` chain for `TraitMatchStmt` nodes. Each `TraitMatchArm` compiles to a conditional block testing whether the entity has the trait, with an optional bound pointer for traits with fields. Marker traits (no fields) use `registry.all_of<T>()`. The wildcard arm `_ =>` compiles to the final `else` block.

Generated pattern for:
```cactus
match c.other:
    Boss as b =>
        b.phase += 1
    EnemyAI as e =>
        h.value -= e.base_damage
    Spike =>
        h.value -= 1
    _ =>
        pass
```

Generates:
```cpp
if (auto* b = registry.try_get<Boss>(c_other)) {
    b->phase += 1;
} else if (auto* e = registry.try_get<EnemyAI>(c_other)) {
    health->value -= e->base_damage;
} else if (registry.all_of<Spike>(c_other)) {
    health->value -= 1;
} else {
    // wildcard (or omitted if no _ arm)
}
```

Where `c_other` is the resolved `entity_id` value from the subject expression.

#### Scenario: Trait arm with fields generates try_get pointer
- **WHEN** `Boss as b =>` arm is compiled and `Boss` has fields
- **THEN** the generated code is `if (auto* b = registry.try_get<Boss>(subject_entity)) { ... }`

#### Scenario: Marker trait arm generates all_of check
- **WHEN** `Spike =>` arm is compiled and `Spike` is a marker trait
- **THEN** the generated code is `} else if (registry.all_of<Spike>(subject_entity)) { ... }`

#### Scenario: Wildcard arm generates else block
- **WHEN** `_ =>` arm is compiled
- **THEN** the generated code is a bare `else { ... }` block

#### Scenario: No wildcard arm generates no else block
- **WHEN** the match has no `_ =>` arm
- **THEN** the generated if/else-if chain has no final `else` clause; no-match is a silent no-op

#### Scenario: Subject expression evaluated once
- **WHEN** `match c.other:` is compiled
- **THEN** `c.other` (the entity_id expression) is evaluated once and stored in a local variable used for all `try_get`/`all_of` calls

### Requirement: Cross-entity operations guarded by validity check
The EnTT backend SHALL wrap all generated code that operates on a `entity_id` expression (other than `self`) with a `registry.valid(id)` guard. If the entity is not valid (stale handle), the operation is skipped with no side effects. This applies to:
- `add Trait to target_expr` → guarded `emplace_or_replace`
- `remove Trait from target_expr` → guarded `remove`
- `destroy target_expr` → guarded `destroy`

The guard is always generated; it is not optional. In debug builds, the backend MAY emit a trace message when a stale handle is encountered.

```cpp
// Generated for: add Stunned(duration = 3.0) to c_other
if (registry.valid(c_other)) {
    registry.emplace_or_replace<Stunned>(c_other, Stunned{.duration = 3.0f});
}
```

#### Scenario: add to target generates validity guard
- **WHEN** `add Trait to some_id` is compiled
- **THEN** the generated code wraps `emplace_or_replace<Trait>(some_id)` with `if (registry.valid(some_id))`

#### Scenario: remove from target generates validity guard
- **WHEN** `remove Trait from some_id` is compiled
- **THEN** the generated code wraps `registry.remove<Trait>(some_id)` with `if (registry.valid(some_id))`

#### Scenario: destroy target generates validity guard
- **WHEN** `destroy some_id` is compiled
- **THEN** the generated code wraps `registry.destroy(some_id)` with `if (registry.valid(some_id))`

#### Scenario: self operations do not require validity guard
- **WHEN** `add Trait` (no `to` clause) is compiled
- **THEN** no validity guard is generated — the current entity is always valid within its own handler

### Requirement: `self` compiles to the current EnTT entity handle
The EnTT backend SHALL compile `self` to the `entt::entity` currently being processed by the generated handler or iteration loop.

#### Scenario: `self` used as destroy target in EnTT
- **WHEN** `destroy self` is compiled
- **THEN** the generated code destroys the current `entity` rather than requiring a validity guard for another handle

#### Scenario: `self` stored into Parent.parent
- **WHEN** `Parent.parent = self` is compiled in a handler
- **THEN** the generated code writes the current `entity` handle into the `parent` field

### Requirement: EnTT backend recognizes hierarchy extern rules
The EnTT backend SHALL recognize stdlib hierarchy extern rules for transform propagation and cascade deletion and generate complete registry-aware implementations for them.

#### Scenario: hierarchy propagation extern rule generates registry traversal
- **WHEN** the stdlib hierarchy propagation extern rule is compiled
- **THEN** the backend emits registry-aware code that reads parent relationships and writes `WorldTransform` values

#### Scenario: hierarchy cascade extern rule generates descendant destruction
- **WHEN** the stdlib hierarchy cascade-delete extern rule is compiled
- **THEN** the backend emits registry-aware code that recursively destroys descendants of the removed entity

### Requirement: cpp-entt lowers pair domains to deterministic snapshot products
The cpp-entt backend SHALL lower a pair handler to two typed EnTT membership passes, stable entity-creation-order snapshots, and left-binding-major nested iteration. It SHALL avoid materializing the complete Cartesian-product tuple list and SHALL bind selected component data as immutable access. Each tuple's handler body SHALL execute within its own per-invocation boundary so that a generated `return` statement ends only that tuple's invocation; iteration over the remaining snapshot product SHALL continue unaffected.

#### Scenario: Same trait selected by both bindings has distinct generated access
- **WHEN** both bindings require Collider
- **THEN** generated code retrieves separate const Collider access for each bound entity without identifier collision

#### Scenario: Empty binding snapshot produces no tuple execution
- **WHEN** either pair binding has no live matches
- **THEN** the generated handler body executes zero times

#### Scenario: Projected membership cannot change current product
- **WHEN** a tuple projects a required trait onto another entity
- **THEN** generated iteration continues over the snapshots created before the first tuple

#### Scenario: return inside a tuple body skips only that tuple
- **WHEN** a pair handler body contains `return` and the generated snapshot product includes a tuple that reaches it before the last tuple in the product
- **THEN** the generated code continues iterating and executing the remaining tuples instead of returning from the enclosing handler function

### Requirement: cpp-entt maintains stable entity creation ordinals
The generated cpp-entt runtime SHALL assign every load-time and spawned entity a monotonic, non-reused creation ordinal and SHALL use that ordinal to sort relation snapshots. Hierarchical load/spawn creation SHALL retain deterministic parent-first order, and committed spawns SHALL receive ordinals in command-commit order.

#### Scenario: Repeated generation yields identical tuple event order
- **WHEN** the same deterministic program state executes a pair handler in two runs
- **THEN** emitted tuple occurrence order is identical

### Requirement: Targeted event dispatch guarded by validity check
When an event is emitted with a `to expr` clause, cpp-entt SHALL evaluate the target once, retain it in the queued event envelope, and check `registry.valid(target)` before delivery. A stale target SHALL drop the event. A live target SHALL constrain unary consumers to that entity and pair consumers to tuples incident to that entity; the backend MUST NOT implement targeted emission as a validity guard around broadcast dispatch.

```cpp
// Conceptual generated result for: emit PlayerDamaged to walker_id
generated_emit_targeted_event(PlayerDamagedEvent{...}, walker_id);
```

#### Scenario: targeted emit to stale entity is dropped
- **WHEN** `emit SomeEvent to dead_id` executes and `dead_id` is stale at delivery
- **THEN** the event is not delivered to any handler and no error occurs

#### Scenario: targeted emit does not broadcast across unary view
- **WHEN** a valid targeted event has a unary filtered consumer with several matching entities
- **THEN** generated dispatch invokes the consumer only for the target when it satisfies the filter

#### Scenario: target survives cascade deferral
- **WHEN** a targeted event occurrence is moved to the deferred event queue
- **THEN** its recipient is preserved for later dispatch

### Requirement: `exists(entity_id)` compiles to `registry.valid()`
The `exists(expr)` built-in expression SHALL compile to `registry.valid(expr_value)` where `expr_value` is the resolved `entt::entity` value. The result is `bool`.

```cpp
// Generated for: if exists(f.target):
if (registry.valid(f_target)) { ... }
```

#### Scenario: exists compiles to registry.valid
- **WHEN** `exists(f.target)` is compiled
- **THEN** the generated code is `registry.valid(f->target)`

### Requirement: `match entity_id:` with stale handle generates early-exit guard
The generated if/else-if chain for `TraitMatchStmt` SHALL begin with a `registry.valid(subject)` check. If the entity is not valid, the entire if/else-if chain (including the `_ =>` wildcard) is skipped.

```cpp
// Generated for: match c_other:  Boss as b => ...  _ => ...
if (registry.valid(c_other)) {
    if (auto* b = registry.try_get<Boss>(c_other)) {
        // Boss arm
    } else {
        // wildcard arm
    }
}
// If !valid → nothing executes
```

#### Scenario: match on stale entity skips all arms
- **WHEN** `match c_other:` is compiled and `c_other` is stale at runtime
- **THEN** neither trait arms nor the wildcard arm execute

### Requirement: EnTT backend recognizes the full supported stdlib extern rule set
The cpp-entt backend SHALL recognize supported stdlib extern rule patterns and bind them to backend-library implementations rather than treating them as generic user extern rules.

The supported recognized set SHALL include, at minimum, the stdlib extern rule patterns whose required language/runtime features are already implemented, such as hierarchy propagation, cascade deletion, sprite rendering, animated sprite advancement, mesh rendering, point-light registration, and directional-light registration where applicable.

#### Scenario: Supported stdlib renderer binds to backend library
- **WHEN** a recognized stdlib render extern rule is compiled with cpp-entt
- **THEN** generated output binds to the corresponding cpp-entt backend-library implementation rather than user-library callback scaffolding

#### Scenario: Supported hierarchy behavior binds to backend library
- **WHEN** a recognized stdlib hierarchy extern rule is compiled with cpp-entt
- **THEN** generated output binds to the corresponding cpp-entt backend-library implementation rather than project-local traversal logic

### Requirement: EnTT backend runtime-owned dynamic storage uses pmr containers
When the cpp-entt backend/runtime requires dynamic storage for performance-critical generated runtime behavior, it SHALL use `std::pmr` containers/resources rather than default-allocator standard containers, unless the implementation is allocation-free.

#### Scenario: Temporary backend-owned collections use pmr
- **WHEN** cpp-entt runtime/library code creates dynamic scratch collections for stdlib-owned backend behavior
- **THEN** those collections use `std::pmr` storage or an allocation-free equivalent

### Requirement: EnTT backend stdlib coverage is tested behaviorally
The cpp-entt backend SHALL include tests that verify stdlib extern function correctness, recognized extern rule binding, and representative runtime behavior for supported stdlib backend features.

#### Scenario: Extern function behavior is tested
- **WHEN** the cpp-entt backend test suite runs
- **THEN** it includes behavioral tests for supported stdlib math/vector/quaternion/input extern functions

#### Scenario: Recognized extern rule behavior is tested
- **WHEN** the cpp-entt backend test suite runs
- **THEN** it includes tests covering recognized hierarchy and render extern rule behavior or binding outcomes

### Requirement: EnTT mesh render pass applies registered point lights to mesh shading
The cpp-entt backend SHALL treat recognized stdlib point-light registration as render-pass input for backend-owned mesh shading rather than debug-only accounting. During a render frame, enabled point lights registered through the recognized `std.render.meshes.PointLightRender` binding SHALL contribute lighting data consumed by the backend-owned mesh pass.

#### Scenario: Enabled point light participates in the mesh pass
- **WHEN** a cpp-entt program registers an enabled `std.render.meshes.PointLight` and also submits a visible mesh in the same render frame
- **THEN** the backend-owned mesh pass retains that light as active lighting input for the frame

#### Scenario: Disabled point light does not contribute shading input
- **WHEN** a registered `std.render.meshes.PointLight` has `enabled = false`
- **THEN** the backend does not add that light to the active lighting inputs used for mesh shading in that frame

### Requirement: EnTT runtime supports at least two simultaneous point lights for stdlib mesh rendering
The cpp-entt backend-owned mesh render path SHALL support at least two enabled point lights contributing in the same frame so curated multi-light mesh examples render through the standard runtime path.

#### Scenario: Two active point lights are retained in one frame
- **WHEN** two enabled recognized stdlib point lights are registered before the mesh pass flushes
- **THEN** the cpp-entt runtime retains both lights for the frame instead of dropping to a single-light debug path

### Requirement: EnTT mesh and model render passes apply registered directional lights to shading
The cpp-entt backend SHALL treat recognized stdlib directional-light registration as render-pass input for backend-owned mesh and model shading rather than debug-only accounting. During a render frame, an enabled directional light registered through the recognized `std.render.meshes.DirectionalLightRender` binding SHALL contribute lighting data consumed by both the backend-owned mesh pass and the backend-owned model pass (including skinned models), sharing the same per-frame light-slot budget already used by point lights.

#### Scenario: Enabled directional light participates in the mesh pass
- **WHEN** a cpp-entt program registers an enabled `std.render.meshes.DirectionalLight` and also submits a visible mesh in the same render frame
- **THEN** the backend-owned mesh pass retains that light as active lighting input for the frame, oriented along the light's authored `direction`

#### Scenario: Enabled directional light participates in the model pass
- **WHEN** a cpp-entt program registers an enabled `std.render.meshes.DirectionalLight` and also submits a visible model (skinned or unskinned) in the same render frame
- **THEN** the backend-owned model pass retains that light as active lighting input for the frame

#### Scenario: Disabled directional light does not contribute shading input
- **WHEN** a registered `std.render.meshes.DirectionalLight` has `enabled = false`
- **THEN** the backend does not add that light to the active lighting inputs used for mesh or model shading in that frame

#### Scenario: Directional and point lights share one frame's light budget
- **WHEN** enabled point lights and an enabled directional light are registered in the same frame, together exceeding the backend's per-frame light-slot budget
- **THEN** the backend retains lights up to that budget and does not crash or silently corrupt unrelated shading state for the frame

### Requirement: cpp-entt backend lowers bounded foreach over list values
The cpp-entt backend SHALL compile bounded foreach statements into C++ iteration over the evaluated list snapshot. The iterable expression SHALL be emitted once before the generated loop.

#### Scenario: Foreach iterable emitted once
- **WHEN** a handler contains `for hit in phys.query_overlap_all(self, mask, self):`
- **THEN** generated code evaluates `phys.query_overlap_all(...)` once into a temporary list value before iterating

#### Scenario: Foreach body emitted inside generated loop
- **WHEN** a foreach body emits `Damage` to `hit.entity`
- **THEN** generated code emits the body statements inside the C++ loop with `hit` bound to the current element

### Requirement: cpp-entt backend stores projected traits as registry components
The cpp-entt backend SHALL materialize projected traits as normal EnTT registry components, except a fused projection (`projection-fusion`). A projected component SHALL stay in the registry while its entity lives, until its trait's set is reset. Newly generated helper identifiers for this tracking SHALL NOT use the `cactus` prefix.

#### Scenario: Project writes a registry component
- **WHEN** generated code executes `project DamageFlash to target`
- **THEN** the backend writes or patches the `DamageFlash` component in the registry for `target`

#### Scenario: Project to a stale target is a no-op
- **WHEN** generated code executes `project DamageFlash to target` and `target` is stale/non-live
- **THEN** the operation is a safe no-op consistent with total `entity_id` semantics

#### Scenario: Projection helpers avoid the cactus prefix
- **WHEN** the backend emits helper storage or functions for registry-backed projected traits
- **THEN** the generated helper identifiers do not use the `cactus` prefix

#### Scenario: A fused projection stores nothing
- **WHEN** a program draws stdlib sprites with no effect
- **THEN** no `DrawnPose` or `DrawnColor` component is emplaced during the frame

### Requirement: cpp-entt backend coalesces projected registry components
The cpp-entt backend SHALL maintain at most one projected value per `(entity, trait)` at a time. A projection SHALL patch the current registry component: a target without the component gets one with the field defaults, then the named fields are written and the other fields keep their values.

#### Scenario: Repeated projection coalesces
- **WHEN** `DamageFlash` is projected twice to the same entity in one activation
- **THEN** later filter matching observes one `DamageFlash` value for that entity

#### Scenario: A second projection keeps the fields it does not name
- **WHEN** `PoseChange` is projected to an entity with `shift = s`, and then with only `scale = k`, in one activation
- **THEN** the entity's `PoseChange` component holds `shift = s` and `scale = k`

### Requirement: cpp-entt backend lowers `std.text.format` to C++20 `std::format`
The cpp-entt backend SHALL compile recognized `std.text.format` calls to C++20 `std::format` expressions. The generated C++ SHALL preserve the source format string and pass each Cactus formatting value in argument order after normal expression lowering.

Generated cpp-entt translation units that contain at least one lowered `std.text.format` call SHALL include `<format>`.

#### Scenario: Unqualified format call lowers to std::format
- **WHEN** authored code imports `std.text` and calls `format("HP: {}", hp)`
- **THEN** the backend emits a C++ expression equivalent to `std::format("HP: {}", hp)` and includes `<format>`

#### Scenario: Aliased format call lowers to std::format
- **WHEN** authored code imports `std.text as text` and calls `text.format("Score: {}", score)`
- **THEN** the backend emits a C++ expression equivalent to `std::format("Score: {}", score)` and includes `<format>`

#### Scenario: Non-format stdlib calls are not affected
- **WHEN** authored code calls `std.math.sqrt(x)`
- **THEN** the backend lowers it using existing stdlib math behavior and does not treat it as a text-format call

### Requirement: cpp-entt backend preserves C++20 format semantics
The cpp-entt backend SHALL preserve C++20 replacement-field syntax in generated format strings, including automatic placeholders, manual positional placeholders, format-spec tails, and escaped braces.

#### Scenario: Format specifier preserved
- **WHEN** authored code calls `text.format("time={:.2f}", seconds)`
- **THEN** the generated C++ format string remains `"time={:.2f}"`

#### Scenario: Manual placeholder order preserved
- **WHEN** authored code calls `text.format("{1} / {0}", first, second)`
- **THEN** the generated C++ format string remains `"{1} / {0}"`

### Requirement: cpp-entt rule filters include projected registry components
For generated rule handlers, the cpp-entt backend SHALL match entities that satisfy filter traits through registry components, including components materialized by projection earlier in the frame. Exclude traits SHALL also consider projected registry components.

#### Scenario: Filter matches projected trait through registry view
- **WHEN** an entity has durable `Health` and projected `DamageFlash`
- **AND** a later rule filters `Health as hp` and `DamageFlash as flash`
- **THEN** the generated handler processes that entity through normal registry-based filtering and binds `flash` to the current projected component value

#### Scenario: Exclude skips projected trait through registry exclusion
- **WHEN** an entity has projected `Suppressed`
- **AND** a later rule excludes `Suppressed`
- **THEN** the generated handler skips that entity for the current frame

### Requirement: cpp-entt backend resets a projected trait when its phase starts
At the start of each activation of the phase a trait's projectors run on, before any handler of that activation, the backend SHALL remove every component of that trait. It SHALL NOT remove projected components at the frame boundary, and SHALL keep no stored value to restore.

#### Scenario: Projected component visible next frame
- **WHEN** `ArrangeUi` projects `ComputedLayout` in `late_tick` of frame N
- **THEN** an `input` handler of frame N+1 matches `ComputedLayout` with frame N's values

#### Scenario: Reset at the phase start
- **WHEN** a `late_tick` projector projected `Lit` onto `e` in frame N and does not project it in frame N+1
- **THEN** from the start of `late_tick` in frame N+1, `e` does not match `Lit`

### Requirement: The world digest observes the logical projected table
When the world digest is enabled it SHALL include projected membership and values in entity creation order. For identical source executions the digest SHALL be identical with and without projection fusion.

#### Scenario: A projector input changes after its last gameplay reader
- **WHEN** a rule projects a value from an input field and that field changes after the last gameplay read but before the digest
- **THEN** the digest observes the projected value computed before the change under either fusion setting

### Requirement: Projected-trait tracking is implemented as a shared runtime template
The cpp-entt backend SHALL implement per-component-type projected-trait tracking (project/reset) with the shared runtime templates `project_trait<Component>` and `reset_projected<Component>`, hosted in the backend runtime and instantiated once per projected component type, rather than emitting an independent copy of the project/reset function bodies as per-program generated text for each projected trait. Generated per-program output SHALL be limited to the calls that route project/reset operations through these templates. Tag components (no fields) and data-bearing components SHALL both be supported by the same templates, selected via `std::is_empty_v<Component>`.

#### Scenario: Tag and data-bearing projected traits share one template
- **WHEN** a program projects both a marker trait and a field-bearing trait
- **THEN** the generated output calls `project_trait` for both component types from the shared runtime template rather than emitting distinct hand-written project/reset function bodies for each

#### Scenario: Per-program generated text no longer scales with tracking logic size
- **WHEN** two programs each project a projected trait
- **THEN** the per-program generated projected-trait tracking text for each is limited to the routing calls for its projected types, with the project/reset logic itself residing once in the shared runtime templates rather than duplicated per program

### Requirement: Backend recognizes TextRenderer2D and emits DrawTextPro-based 2D text rendering
The cpp-entt backend SHALL recognize the `extern rule TextRenderer2D` from `std.render.text` (identified by its filter containing `std.transform.flat.WorldTransform` and `TextLabel`) and emit a rule body that submits text draw calls for the backend-owned 2D render pass. The generated code SHALL use `DrawTextPro` (or equivalent rotation-capable raylib function) so that `WorldTransform.rotation` (radians) is applied to the rendered text.

#### Scenario: TextRenderer2D generates a draw-text submission
- **WHEN** the backend encounters a recognized `TextRenderer2D` extern rule
- **THEN** it emits a tick function that iterates entities with `std.transform.flat.WorldTransform` and `TextLabel`, and for each visible entity submits a text draw call carrying position, rotation (converted from radians to degrees), font_size, color, and text string to the 2D render pass

#### Scenario: Invisible 2D label is excluded from submission
- **WHEN** `TextLabel.visible = false` on a flat-world entity
- **THEN** the generated body skips the draw submission for that entity

#### Scenario: Rotation is passed as degrees to the raylib draw call
- **WHEN** a flat-world entity has `WorldTransform.rotation = r` (in radians)
- **THEN** the emitted raylib call receives `r * (180.0f / PI)` as the rotation argument

### Requirement: Backend recognizes TextRenderer3D and emits render-to-texture plane rendering
The cpp-entt backend SHALL recognize the `extern rule TextRenderer3D` from `std.render.text` (identified by its filter containing `std.transform.volume.WorldTransform` and `TextLabel`) and emit a rule body that participates in the backend-owned 3D render pass. The implementation SHALL use a per-entity `RenderTexture2D` as the text surface and SHALL draw it as a plane mesh with the entity's full world transform applied via `DrawMesh`.

#### Scenario: TextRenderer3D generates a render-texture-backed draw call
- **WHEN** the backend encounters a recognized `TextRenderer3D` extern rule
- **THEN** it emits a tick function that for each visible entity with `std.transform.volume.WorldTransform` and `TextLabel`: ensures a per-entity `RenderTexture2D` exists, conditionally rebakes the texture if content is dirty, and submits a plane mesh draw to the 3D render pass using the entity's world position, rotation quaternion, and scale

#### Scenario: Render texture is rebaked only when content changes
- **WHEN** a volume-world entity's `TextLabel.text`, `TextLabel.font_size`, or `TextLabel.color` differs from the cached values
- **THEN** the backend executes a bake pass (`BeginTextureMode → ClearBackground → DrawText → EndTextureMode`) before the 3D draw

#### Scenario: Render texture is reused when content is unchanged
- **WHEN** a volume-world entity's `TextLabel` fields have not changed since the previous bake
- **THEN** the backend skips the bake pass and uses the existing `RenderTexture2D` for the draw call

#### Scenario: Invisible 3D label is excluded from draw
- **WHEN** `TextLabel.visible = false` on a volume-world entity
- **THEN** the generated body skips both the bake check and the draw submission for that entity

#### Scenario: Plane mesh orientation follows WorldTransform quaternion
- **WHEN** a volume-world entity has `WorldTransform.rotation` set to a non-identity quaternion
- **THEN** the backend applies the quaternion to the plane mesh draw call via a full 4×4 transform matrix (same `mesh_transform_matrix` pattern as `MeshRenderer`)

### Requirement: Backend manages per-entity RenderTexture2D lifecycle
The cpp-entt backend SHALL allocate `RenderTexture2D` resources lazily on first render and SHALL unload all text render textures during window/runtime teardown alongside other managed render resources.

#### Scenario: Render texture is allocated on first render
- **WHEN** a volume-world entity with `TextLabel` appears for the first time in a frame
- **THEN** the backend allocates a `RenderTexture2D` sized appropriately for the text content and stores it keyed by entity

#### Scenario: All render textures are released at teardown
- **WHEN** the backend runtime tears down (window close or application exit)
- **THEN** all `RenderTexture2D` resources held for text labels are unloaded via `UnloadRenderTexture`

### Requirement: Backend uses a shared plane mesh for all TextRenderer3D draw calls
The cpp-entt backend SHALL allocate a single plane mesh (XY-oriented, 1×1 world units, normal along +Z) shared across all `TextRenderer3D` entities. Per-entity variation SHALL be expressed only through the `DrawMesh` transform matrix and the per-entity bound texture.

#### Scenario: Single plane mesh is allocated once
- **WHEN** one or more volume-world entities with `TextLabel` are present
- **THEN** the backend allocates exactly one plane mesh for all such entities, not one per entity

#### Scenario: Per-entity texture is bound before each draw call
- **WHEN** the backend draws two volume-world `TextLabel` entities with different text in the same frame
- **THEN** each `DrawMesh` call uses the plane mesh but a distinct `RenderTexture2D`-backed material

### Requirement: editor_spawn_template resolves template names at runtime via codegen-emitted registry
`editor_spawn_template` SHALL NOT return `entt::null` for valid `pub template` names declared in the current module. It SHALL consult a `cactus_template_registry` map (emitted by the codegen) to resolve the name to a factory function, create the entity, and patch its position. Previously this function was a stub returning `entt::null` unconditionally.

#### Scenario: Spawn by name succeeds for registered template
- **WHEN** the module declares `pub template Box` and `editor_spawn_template(registry, "Box", {2.0, 1.0}, {})` is called
- **THEN** a new entity is created with all Box template components and `LocalTransform.position = {2.0, 1.0}`
- **THEN** a valid entity handle is returned

#### Scenario: Spawn by unregistered name returns null
- **WHEN** `editor_spawn_template(registry, "DoesNotExist", {}, {})` is called
- **THEN** `entt::null` is returned

### Requirement: editor_hit_test_2d performs world-space AABB hit testing
`editor_hit_test_2d` SHALL convert the screen position to world space using `editor_screen_to_world_2d` and test it against all entities with `WorldTransform` and `BoxCollider`. Previously this function returned `entt::null` unconditionally.

#### Scenario: Hit test finds entity under cursor
- **WHEN** the cursor is at a screen position that maps to world point inside an entity's AABB
- **THEN** `editor_hit_test_2d` returns that entity (not `entt::null`)

#### Scenario: Hit test skips locked entities
- **WHEN** the entity under the cursor has `EditorLocked`
- **THEN** `editor_hit_test_2d` returns `entt::null`

### Requirement: editor_screen_to_world_2d applies camera inverse transform
`editor_screen_to_world_2d` SHALL return the world-space point corresponding to the given screen coordinate, using the active camera set by `set_active_camera_2d`. Previously this function returned the screen coordinate unchanged.

#### Scenario: World-space conversion with active camera
- **WHEN** the active camera has zoom=64 and `offset={400, 300}`
- **THEN** `editor_screen_to_world_2d({400, 300})` returns `{0, 0}`

### Requirement: editor_mouse_delta_2d returns world-space delta
`editor_mouse_delta_2d` SHALL return the mouse pixel delta divided by the active camera zoom, giving world-unit displacement per frame. Previously this function returned zero.

#### Scenario: Delta is non-zero on mouse movement
- **WHEN** the mouse moved 64 pixels to the right and the active camera zoom is 64.0
- **THEN** `editor_mouse_delta_2d()` returns approximately `{1.0, 0.0}`

### Requirement: cpp-entt backend lowers world query expressions to registry queries
The cpp-entt backend SHALL compile recognized `std.query` expressions to direct `entt::registry` queries rather than reflective or name-based lookup logic. The backend SHALL distinguish these from ordinary extern-function calls using semantic metadata that marks the call as a recognized query expression and carries the parsed trait filters.

#### Scenario: Exists query compiles to registry/view check
- **WHEN** authored code uses `query.exists[Boss]()`
- **THEN** the backend generates code that checks whether any live entity currently satisfies the `Boss` filter

#### Scenario: Plain extern func call does not use query lowering
- **WHEN** authored code uses `std.math.sqrt(x)`
- **THEN** the backend lowers it as an ordinary extern-function call and does not attempt registry-query code generation

#### Scenario: Query lowering uses call-site filter metadata
- **WHEN** authored code uses `std.query.count[EnemyAI, not Dead]()`
- **THEN** the backend uses the resolved query callee together with the attached positive and negative trait filters to generate the registry query

#### Scenario: Count query compiles to filtered iteration
- **WHEN** authored code uses `query.count[EnemyAI, not Dead]()`
- **THEN** the backend generates code that counts live registry entities matching the positive and negative trait filter

#### Scenario: Parent query lowers to relationship lookup
- **WHEN** authored code uses `query.parent(of = child_id)`
- **THEN** the backend generates code that looks up the direct parent relationship for `child_id` and returns it as `entity_id`

#### Scenario: Parent query returns stale handle when relationship missing
- **WHEN** authored code uses `query.parent(of = root_id)` and no parent relationship exists
- **THEN** the generated code returns an `entity_id` value for which `registry.valid(id)` is false or which otherwise behaves as stale/non-live under total handle semantics

### Requirement: cpp-entt implements std.input cursor capture
The cpp-entt backend SHALL lower the resolved std.input.set_cursor_captured function to a concrete Raylib-backed runtime operation. A true value SHALL disable and capture the cursor for relative mouse motion; a false value SHALL enable and release it. Lowering SHALL use resolved canonical function identity rather than source alias spelling.

#### Scenario: True captures the Raylib cursor
- **WHEN** a cpp-entt project calls std.input.set_cursor_captured(true)
- **THEN** the runtime requests Raylib's captured cursor state

#### Scenario: False releases the Raylib cursor
- **WHEN** a cpp-entt project calls std.input.set_cursor_captured(false)
- **THEN** the runtime restores Raylib's ordinary cursor state

#### Scenario: Alias spelling uses the same binding
- **WHEN** one program calls inp.set_cursor_captured after alias-importing std.input and another uses the canonical qualifier
- **THEN** both calls lower to the same cpp-entt runtime behavior

#### Scenario: Fake Raylib exposes capture transitions
- **WHEN** a headless test calls the generated capture and release paths
- **THEN** fake Raylib records the resulting cursor-captured state and transition calls

### Requirement: cpp-entt backend returns stale handle sentinel for empty single-entity queries
For recognized single-entity query expressions such as `first` and `nearest`, the cpp-entt backend SHALL return an `entity_id` value that behaves as stale/non-live when no live entity matches.

#### Scenario: First query on empty result returns stale handle
- **WHEN** `query.first[Boss]()` executes with no live matching entity
- **THEN** the generated code returns an `entity_id` value for which `registry.valid(id)` is false

#### Scenario: Nearest query on empty result returns stale handle
- **WHEN** `query.nearest[Transform, Enemy](from = p)` executes with no live matching entity
- **THEN** the generated code returns an `entity_id` value for which `registry.valid(id)` is false

### Requirement: cpp-entt backend lowers spatial queries to geometry-filtered entity searches
The cpp-entt backend SHALL compile recognized `std.physics.flat.query` and `std.physics.volume.query` expressions to runtime spatial search logic intersected with the provided trait filters.

#### Scenario: Flat nearest query intersects trait filter
- **WHEN** authored code uses `query.nearest[Transform, Enemy](from = p)`
- **THEN** the generated code searches candidate entities using the flat spatial representation and ignores entities missing `Transform` or `Enemy`

#### Scenario: Flat overlap query excludes negative filter matches
- **WHEN** authored code uses `query.overlap_box[Pickup, not Collected](center = p, size = s)`
- **THEN** the generated code excludes any candidate entity that has `Collected`

#### Scenario: Flat circle overlap query lowers to radius-based search
- **WHEN** authored code uses `query.overlap_circle[Enemy](center = p, radius = r)`
- **THEN** the generated code performs a 2D radius-based spatial search and filters matches by the listed traits

#### Scenario: Volume sphere overlap query lowers to radius-based search
- **WHEN** authored code uses `query.overlap_sphere[Enemy](center = p3, radius = r)`
- **THEN** the generated code performs a 3D sphere-overlap search and filters matches by the listed traits

#### Scenario: Raycast query lowers to directional hit search
- **WHEN** authored code uses `query.raycast[Wall, not Trigger](origin = p, dir = d, max_dist = dist)`
- **THEN** the generated code performs a raycast-style search limited by the listed trait filters

### Requirement: cpp-entt backend implements spatial queries via shared runtime helpers
The cpp-entt backend SHALL implement the search logic for `nearest`, `overlap_box`, `overlap_circle`, `overlap_sphere`, and `raycast` spatial queries as shared runtime helper functions rather than duplicating a per-dimension inline search loop at each generated call site. Generated call sites for these queries and for `std.query` expressions (`exists`, `count`, `first`, `all`, `parent`) SHALL NOT use C++ reserved double-leading-underscore identifiers.

#### Scenario: Flat and volume spatial queries share search logic
- **WHEN** the backend lowers a `std.physics.flat.query` or `std.physics.volume.query` spatial query expression
- **THEN** the generated call site invokes a shared runtime helper for that query kind rather than emitting a fully inlined search loop

#### Scenario: Spatial query call sites avoid reserved identifiers
- **WHEN** the backend lowers `nearest`, `overlap_box`, `overlap_circle`, `overlap_sphere`, or `raycast`
- **THEN** the generated call site does not declare or reference a C++ reserved (double-leading-underscore) local identifier

#### Scenario: ECS query call sites avoid reserved identifiers
- **WHEN** the backend lowers a `std.query` expression (`exists`, `count`, `first`, `all`, `parent`)
- **THEN** the generated code does not declare or reference a C++ reserved (double-leading-underscore) local identifier

### Requirement: Editor glue emission is gated on canonical trait identity
The cpp-entt backend SHALL decide whether to emit editor runtime glue — the
`register_editor_hit_test_impl`, `register_editor_spawn_impl`, and
`register_editor_raycast_impl` registrations, the edit-mode HUD overlay, and the viewport
camera translation helpers — using trait lookups that succeed for both canonically-keyed
linked programs (trait map keyed by `std.module.Name`) and simple-name-keyed
single-module programs. Simple-name presence probes that only match the map key SHALL NOT
be used as emission gates.

#### Scenario: Hit-test and spawn impls emitted for a linked 2D editor program
- **WHEN** a multi-module program using `std.editor`, `std.transform.flat`, and
  `std.physics.flat` is linked from artifacts (traits keyed by canonical id) and code is
  generated
- **THEN** the generated `generated_init_project` registers
  `register_editor_hit_test_impl` and `register_editor_spawn_impl`

#### Scenario: Raycast impl emitted for a linked 3D editor program
- **WHEN** a multi-module program using `std.editor`, `std.transform.volume`, and
  `std.render.models` is linked from artifacts and code is generated
- **THEN** the generated `generated_init_project` registers
  `register_editor_raycast_impl`

#### Scenario: Edit-mode overlay emitted for a linked editor program
- **WHEN** any linked program whose merged traits include `std.editor.EditorState` is
  generated
- **THEN** the edit-mode HUD overlay block gated on `EditorState.active` is emitted within
  the render-frame flush boundary — inside `generated_render_project` for the legacy main
  loop, or inside the render phase activation's dispatch for the graph-driven main loop

#### Scenario: Emitted impl lambdas reference resolved component names
- **WHEN** the hit-test, spawn, or raycast impl registration is emitted for a linked
  program
- **THEN** the lambda bodies reference the namespace-qualified C++ component types (e.g.
  `cactus_gen::stdlib::transform::flat::WorldTransform`) rather than bare simple names, and the
  generated translation unit compiles

### Requirement: Editor rig dimensionality derives from root-program transform usage
The cpp-entt backend SHALL derive the editor camera rig dimensionality (2D, 3D, or both)
from which `WorldTransform` variant(s) — `std.transform.flat.WorldTransform` or
`std.transform.volume.WorldTransform` — the root module's declarations resolve to. Mere
presence of a variant in the merged trait map SHALL NOT be used, because `std.editor`
transitively imports both variants into every editor program. The selected dimensionality
determines which `camera_enter` rig branch, which viewport camera helper
(`set_active_camera_2d` / `set_active_camera_3d`), and which transform component the
emitted glue uses.

#### Scenario: 3D program generates the 3D rig path and active 3D camera
- **WHEN** a program whose root module entities and templates reference only
  `std.transform.volume.WorldTransform` is generated with `std.editor` and a viewport
- **THEN** the generated `camera_enter` impl contains the 3D rig branch (spawning
  `EditorCamera3D`), and the viewport render loop calls `set_active_camera_3d` for
  viewport entities carrying the volume camera

#### Scenario: 2D program generates the 2D rig path and active 2D camera
- **WHEN** a program whose root module entities and templates reference only
  `std.transform.flat.WorldTransform` is generated with `std.editor` and a viewport
- **THEN** the generated `camera_enter` impl contains the 2D rig branch (spawning
  `EditorCamera2D`), and the viewport render loop calls `set_active_camera_2d`

#### Scenario: Dimensionality is deterministic
- **WHEN** the same program is generated repeatedly
- **THEN** the emitted rig branches and camera helper calls are identical across runs
  (independent of trait map iteration order)

### Requirement: Ambiguous simple-name trait lookups fail loudly in codegen
When a codegen trait lookup by simple name matches two or more traits with different
canonical ids in the merged program, the backend SHALL raise an internal codegen error
identifying the ambiguous name instead of selecting an arbitrary match. Call sites that
can legitimately encounter both stdlib variants SHALL look up by canonical id.

#### Scenario: Ambiguous lookup raises an error
- **WHEN** codegen performs a simple-name trait lookup for a name carried by two traits
  with different canonical ids (e.g. `WorldTransform` with both flat and volume linked)
- **THEN** code generation fails with an internal error naming the ambiguous trait,
  rather than emitting code based on an arbitrary variant

#### Scenario: Unique simple names still resolve
- **WHEN** codegen performs a simple-name lookup for a trait whose name is unique in the
  merged program (e.g. `ModelRenderer`)
- **THEN** the lookup succeeds regardless of whether the map key is the simple name or
  the canonical id

### Requirement: Input bindings emitted from resolved enum member identities
The cpp-entt backend SHALL emit keyboard and mouse binding constants for `input` declarations by consuming the resolved enum member identity attached to each binding property value: members of `std.input.Key` map to raylib `KEY_*` constants (with side-agnostic modifiers mapping to the left-side constants: `Shift` → `KEY_LEFT_SHIFT`, `Ctrl` → `KEY_LEFT_CONTROL`, `Alt` → `KEY_LEFT_ALT`), and members of `std.input.MouseButton` map to raylib `MOUSE_BUTTON_*` constants. The backend SHALL NOT recognize binding constants by source spelling or AST shape. Members of `std.input.GamepadButton` and `std.input.GamepadAxis` are accepted from the frontend but produce no bindings in this backend.

#### Scenario: Alias-qualified key binding emits raylib constant
- **WHEN** an axis input declares `negative = inp.Key.A` and `positive = inp.Key.D` with `use std.input as inp`
- **THEN** the generated axis evaluation reads `KEY_A` and `KEY_D`, not placeholder constants

#### Scenario: Spelling-independent emission
- **WHEN** the same key binding is written `inp.Key.Space` in one program and `std.input.Key.Space` in another
- **THEN** both programs generate identical binding code using `KEY_SPACE`

#### Scenario: Modifier maps to left-side constant
- **WHEN** a button input declares `key = inp.Key.Shift`
- **THEN** the generated binding uses `KEY_LEFT_SHIFT`

#### Scenario: Mouse binding emits mouse constant
- **WHEN** a button input declares `mouse = inp.MouseButton.Left`
- **THEN** the generated mouse binding lookup returns `MOUSE_BUTTON_LEFT`

#### Scenario: Missing resolution fails generation loudly
- **WHEN** an input binding property reaches code generation without a resolved enum member identity
- **THEN** generation fails with an internal error identifying the input declaration, instead of emitting a dead binding such as `0` or `-1`

### Requirement: Generated phase scheduler
The cpp-entt backend SHALL generate execution from the DecoratedProgram phase and handler graph rather than hard-coded lifecycle names or extern-rule name/filter heuristics. It SHALL implement the declared accumulator, max catch-up, phase barriers, stable topological order, and synthesized periodic `dt` and `alpha` fields.

#### Scenario: Standard frame schedule follows declarations
- **WHEN** the standard frame, input, fixed_tick, tick, late_tick, and render declarations are linked
- **THEN** generated code executes their declared activation graph without special-casing rule names

#### Scenario: Fixed catch-up and alpha are generated
- **WHEN** fixed_tick declares `every: 1.0 / 60.0` and `max: 8`
- **THEN** generated code runs at most eight repetitions, drops excess whole steps, preserves the remainder, and computes alpha

### Requirement: Phase field initializer propagation
For each declared phase field with a resolved initializer binding, the backend SHALL emit an assignment in that phase's runtime batch function that writes the bound source value into the phase's runtime-state field before dispatching handlers. A field bound to the runtime root event SHALL be assigned from the batch function's `root_event` parameter. A field bound to an upstream phase SHALL be assigned from that upstream phase's own persisted runtime state. Each assignment SHALL be wrapped in a cast to the declared field's C++ type when the source's underlying storage type differs.

This requirement does not apply to synthesized periodic-phase fields (`dt`, `alpha` on a phase with `every:`), which the backend already populates via accumulator/catch-up bookkeeping.

#### Scenario: Root-event-bound field is assigned before dispatch
- **WHEN** `phase tick` in `std.core` declares `dt: float = frame.dt`
- **THEN** the `std.core.tick` runtime batch function assigns `phase.dt` from `root_event.dt` before calling the `std.core.tick` phase dispatch function

#### Scenario: Upstream-phase-bound field is assigned before dispatch
- **WHEN** `phase render` in `std.core` declares `alpha: float = fixed_tick.alpha`
- **THEN** the `std.core.render` runtime batch function assigns `phase.alpha` from the persisted `cactus_gen::stdlib::core::FixedTickPhase` runtime state's `alpha` field before calling the `std.core.render` phase dispatch function

#### Scenario: Synthesized periodic fields are unaffected
- **WHEN** `phase fixed_tick` declares `every: 1.0 / 60.0`
- **THEN** its synthesized `dt` and `alpha` fields continue to be populated by the existing accumulator/catch-up logic, not by initializer-binding assignment

### Requirement: Activation command buffer and event cascade
The cpp-entt backend SHALL buffer spawn, destroy, add, and remove commands during an activation, drain emitted event cascades, and apply buffered commands deterministically at that activation's commit boundary. Occurrences along immediate edges SHALL be delivered in the current activation; occurrences along delayed edges SHALL be queued as specified by "Delayed occurrences are queued per clock". The backend SHALL NOT apply a configured cascade-depth bound or count cascade depth at runtime. When the linked program declares at least one trait lifecycle trigger (`on added T` or `on removed T`), commit SHALL deliver those triggers, as specified by `dsl-trait-lifecycle-triggers`, back into the same activation's cascade after each commit round, along immediate lifecycle edges, and SHALL queue them along delayed lifecycle edges. Programs with no lifecycle trigger SHALL NOT emit this delivery code path.

Commit applies commands in rounds: a round applies every queued command, delivers that round's immediate lifecycle triggers, and drains the resulting cascade; commands queued by that cascade form the next round. Every command SHALL be applied in the activation that queued it, whether its lifecycle trigger is immediate or delayed. Because immediate edges form an acyclic graph, commit SHALL terminate for every program, including one whose lifecycle handlers always issue further structural commands.

#### Scenario: Structural command is deferred to commit
- **WHEN** a fixed_tick handler issues `spawn Particle`
- **THEN** the entity is created at the repetition commit and is selectable by the next activation

#### Scenario: Event consumer runs before commit
- **WHEN** a phase handler emits Contact and a Contact handler issues commands
- **THEN** the Contact cascade completes and its commands join the same activation commit

#### Scenario: Commit delivers added trigger to the changed entity
- **WHEN** the linked program declares `on added Dying` and some handler issues `add Dying` on one entity
- **THEN** after that round commits, the `on added Dying` handler runs once, targeted at that entity

#### Scenario: Commit delivers removed trigger with snapshot
- **WHEN** the linked program declares `on removed Burning as old` and some handler issues `remove Burning` on an entity
- **THEN** after that round commits, the handler runs targeted at that entity with `old` holding the value `Burning` had before removal

#### Scenario: Spawn delivers added triggers, not a spawn event
- **WHEN** some handler issues `spawn Enemy`
- **THEN** commit emits no `std.core.spawn` occurrence (the event no longer exists); instead, `on added` is delivered to the new entity for each watched trait it carries

#### Scenario: Destroy delivers no lifecycle trigger
- **WHEN** some handler issues `destroy` on an entity
- **THEN** commit emits no `std.core.destroy` occurrence and delivers no lifecycle trigger for the destroyed entity

#### Scenario: No lifecycle trigger means no tracking codegen
- **WHEN** the linked program declares no `on added` or `on removed` handler
- **THEN** `generated_commit_activation` applies commands without lifecycle tracking or delivery, and no spawn/destroy dispatch overload is generated for any program

#### Scenario: Self-feeding lifecycle handlers terminate
- **WHEN** an `on added Pulse` handler issues `remove Pulse`, and an `on removed Pulse` handler issues `add Pulse`
- **THEN** each activation commits one round of that cycle, queues the resulting trigger for the next activation of the same clock, and returns

#### Scenario: Deferred delivery runs in a later activation
- **WHEN** a lifecycle delivery travels along a delayed lifecycle edge
- **THEN** its handler runs in the next activation of the producing clock, and a command it issues is applied at that later activation's commit

#### Scenario: Commit rounds share depth with event cascades
- **WHEN** a round-*r* lifecycle handler emits an event whose handler emits further events, all along immediate edges
- **THEN** those events are delivered in the same activation, and the total chain length is bounded by the static cascade depth recorded for that activation root

#### Scenario: Spawning chain advances one spawn per activation
- **WHEN** an `on added Offspring` handler spawns a template carrying `Offspring`, starting from one spawn
- **THEN** each activation of the producing clock creates exactly one new entity and queues one `on added Offspring` delivery

#### Scenario: Long acyclic chains are never cut off
- **WHEN** an acyclic chain of 100 event handlers, each emitting the next event, starts in one `tick` activation
- **THEN** all 100 handlers run in that activation

### Requirement: Activation and event-scheduler machinery is implemented as shared runtime helpers
The cpp-entt backend SHALL implement its per-frame activation/event-scheduler machinery — entity reservation, structural command queuing and commit, trait-presence tracking and net-change computation for lifecycle triggers, event emission (including targeted emission), and event-cascade draining — using helpers templated on the program's `EventOccurrence` type and hosted in the backend runtime, rather than emitting an independent copy of this machinery as per-program generated text. Generated per-program output SHALL be limited to declaring the program's concrete `EventOccurrence` type and its program-specific hooks (the set of watched traits, lifecycle occurrence types, event dispatch to handlers), calling through to the shared runtime helpers for the scheduler logic itself.

#### Scenario: Structurally identical scheduler machinery is shared across programs
- **WHEN** two programs with different event sets are both generated for cpp-entt
- **THEN** the generated output for each contains only its program-specific `EventOccurrence` declaration and dispatch/lifecycle hooks calling into the shared runtime scheduler helpers, not two independent copies of the queuing/commit/drain/tracking logic

#### Scenario: Programs without lifecycle triggers pay no extra runtime cost
- **WHEN** a program declares no `on added` or `on removed` handler
- **THEN** the generated activation-commit path does not emit or execute lifecycle tracking for that program

### Requirement: Graph-driven main loop runs one-shot load/unload boundary activations
When the cpp-entt backend generates the graph-driven main loop, and the linked program declares at least one handler triggered by `std.core.load`, the generated `main()` SHALL run one activation — inject a `std.core.load` root occurrence, execute its handler cascade, then commit — exactly once, after `generated_init_project` completes and before the first frame occurrence is injected. Symmetrically, when the linked program declares at least one handler triggered by `std.core.unload`, generated `main()` SHALL run one `std.core.unload` activation (inject, cascade, commit) exactly once, after the frame loop exits and before `CloseWindow()`. Neither activation SHALL execute when the corresponding trigger has no handler in the linked program.

#### Scenario: Load activation runs once before the first frame
- **WHEN** a linked program declares `rule SpawnCharacters: filter: SpawnerMarker` `on load:` that queues three `spawn` commands
- **THEN** generated `main()` runs the load activation (including its commit) after `generated_init_project` and before the loop's first `frame` injection, so all three entities exist for the first frame's phases

#### Scenario: Unload activation runs once at teardown
- **WHEN** the linked program imports `std.core` (providing `SceneCleanup`'s `on unload: destroy`)
- **THEN** generated `main()` runs the unload activation after `WindowShouldClose()` becomes true and before `CloseWindow()`, so non-persistent entities are destroyed through the normal commit path before the window closes

#### Scenario: No load handler means no boot activation
- **WHEN** the linked program declares no handler triggered by `std.core.load`
- **THEN** generated `main()` does not inject a `std.core.load` occurrence or run a boot activation; `generated_init_project` is followed directly by the frame loop

#### Scenario: Legacy main loop is out of scope
- **WHEN** `graph_driven_frame` is false
- **THEN** the boot/teardown activation behavior described here is not emitted; `generated_load_project` remains the pre-existing empty compatibility stub, and legacy-mode `on load`/`on unload` dispatch is unchanged by this requirement (no currently-built example uses the legacy main loop)

### Requirement: Graph-driven main loop executes per-frame render and input housekeeping
When the cpp-entt backend generates the graph-driven main loop (`graph_driven_frame` true — the program has a non-empty execution graph and a resolved external frame event), the generated code SHALL still execute, once per real display frame, the same housekeeping the legacy main loop performs via `generated_update_project`/`generated_render_project`:

- Input-consumption reset (`reset_consumed_input()`) SHALL execute before the input phase activates for that frame occurrence.
- The render-frame flush boundary (`begin_render_frame()` / `end_render_frame()`) SHALL wrap the render phase activation's system dispatch, so render-phase extern rules (mesh/sprite/light/text renderers, the viewport loop, and the editor HUD overlay) submit draw work that reaches the screen.
- Projected traits SHALL be reset at the start of each activation of their projectors' phase, and SHALL NOT be cleared at the frame boundary.

This SHALL hold regardless of custom phase names — the program's identified render phase (the phase already used to decide which extern rules are render-phase systems) is the one wrapped by the render-frame flush boundary, not necessarily a phase literally named `render`.

#### Scenario: Input reset runs once per frame under the graph-driven loop
- **WHEN** a graph-driven program's main loop injects one frame occurrence
- **THEN** `reset_consumed_input()` executes exactly once before that frame's input phase activation runs

#### Scenario: Render-phase systems draw between begin and end render frame
- **WHEN** a graph-driven program declares a `MeshRenderer`-recognized render-phase extern rule
- **THEN** the generated render phase activation calls `begin_render_frame()`, then the render-phase system dispatch, then `end_render_frame()`, in that order, every frame

#### Scenario: Projected traits are reset when their phase starts
- **WHEN** a graph-driven program projects a trait in the render phase
- **THEN** the trait's components are removed at the start of the next render phase activation, before `begin_render_frame()`, and stay visible until then

#### Scenario: Legacy main loop is unaffected
- **WHEN** `graph_driven_frame` is false
- **THEN** `generated_update_project`/`generated_render_project` continue to perform this housekeeping exactly as before, and the graph-driven housekeeping described above is not emitted

### Requirement: Contract-shaped external handler lowering
The cpp-entt backend SHALL lower each external handler to a callback or recognized runtime implementation whose const/mutable component access, event emitter, command interface, and effect services are bounded by its declared contract. Selectionless handlers SHALL be invoked once; selected handlers SHALL use typed EnTT views.

#### Scenario: External renderer uses declared render phase
- **WHEN** SpriteRenderer declares `on render`, trait reads, and `effects: graphics`
- **THEN** it executes in the render handler graph without renderer-name scheduling heuristics

#### Scenario: External producer runs once
- **WHEN** selectionless InputSource handles input
- **THEN** generated code calls it once rather than iterating registry entities

### Requirement: cpp-entt backend avoids reserved identifiers for spawn and foreach temporaries
The cpp-entt backend SHALL NOT use C++ reserved double-leading-underscore identifiers (e.g. `__spawned`) for locally-scoped temporaries emitted while lowering spawn expressions or `foreach` statements. Generated temporaries for these constructs SHALL use plain, non-reserved names, with `foreach` snapshot temporaries remaining unique per call site.

#### Scenario: Spawn expression temporaries avoid reserved prefix
- **WHEN** the backend lowers a `spawn` expression, a template-backed spawn with overrides, or a hierarchical spawn with child overrides
- **THEN** the generated entity-handle, existing-component, override-accumulator, and committed-copy temporaries do not use a C++ reserved (double-leading-underscore) name

#### Scenario: Foreach snapshot temporaries avoid reserved prefix
- **WHEN** the backend lowers a `foreach` statement over a list-valued expression
- **THEN** the generated snapshot temporary's name does not use a C++ reserved (double-leading-underscore) prefix
- **AND** the name remains unique per call site so nested or sibling `foreach` statements in the same generated function do not collide

### Requirement: cpp-entt lowers deterministic hierarchy query snapshots
The cpp-entt backend SHALL lower trait-filtered `std.query.children`, `std.query.hierarchy_preorder`, and `std.query.hierarchy_postorder` calls to finite entity-list snapshots with the standard Parent, filter, stable creation-order, stale-parent, and cycle semantics.

#### Scenario: Authored postorder foreach lowers successfully
- **WHEN** an authored rule iterates `query.hierarchy_postorder[ui.Node]()`
- **THEN** generated cpp-entt code produces a finite child-before-parent entity snapshot and iterates it through ordinary bounded foreach lowering

#### Scenario: Direct children exclude grandchildren
- **WHEN** generated code evaluates `query.children[ui.Node](of = parent)`
- **THEN** its result contains only matching entities whose direct Parent references that parent

### Requirement: cpp-entt preserves lexical local mutation in nested authored control flow
The cpp-entt backend SHALL lower assignment and compound assignment to an already-declared mutable local as mutation of that lexical binding inside nested `if`, trait-match, and bounded-foreach bodies. It SHALL NOT silently redeclare a shadow local when the Cactus statement semantically targets the outer binding.

#### Scenario: Foreach accumulator is updated
- **WHEN** a handler declares `var total = 0.0` and executes `total += value` inside bounded foreach
- **THEN** generated code mutates the outer total and its post-loop value reflects every iteration

#### Scenario: Nested cursor mutation is visible to next iteration
- **WHEN** an authored Stack arrangement rule advances an outer cursor inside a child foreach body
- **THEN** each later child observes the advanced cursor rather than the initial value

### Requirement: cpp-entt lowers phase-bound external project capabilities
The cpp-entt backend SHALL preserve resolved external projected outputs in linked program data and SHALL expose contract-bounded projection operations to external handlers. Such operations SHALL use standard projected-trait coalescing, stale-target safety and the projection lifetime of `dsl-projected-traits`.

#### Scenario: External projection follows its phase
- **WHEN** an external handler projects a contracted trait to a live entity
- **THEN** later handlers observe it until the next activation of the trait's phase resets it

#### Scenario: Undeclared projection is unavailable
- **WHEN** a trait is absent from an external handler's projects contract
- **THEN** the generated callback interface does not provide projection capability for that trait

### Requirement: cpp-entt provides intrinsic Standard UI metric facts
The cpp-entt standard binding SHALL provide the intrinsic text and texture dimensions required by authored Standard UI measurement. Metric calls SHALL return deterministic pixel-space values for loaded resources and safe non-negative fallback values when content is empty or unavailable.

#### Scenario: Text metrics feed authored measurement
- **WHEN** the authored MeasureUi rule requests metrics for a text value and font size
- **THEN** cpp-entt returns a non-negative pixel size that the Cactus rule can combine with PreferredSize

### Requirement: cpp-entt renders Standard UI in unified painter order
The cpp-entt backend SHALL render visible Standard UI primitives in ascending computed draw order after world/viewport content, apply effective opacity and nested rectangular clipping, and use the fitting and per-entity primitive order required by `stdlib-standard-ui`.

#### Scenario: Nested clip constrains drawing
- **WHEN** a UI visual extends beyond its ComputedLayout effective clip
- **THEN** cpp-entt draws no pixels for that visual outside the effective clip rectangle

#### Scenario: Sibling painter order is preserved
- **WHEN** two overlapping sibling subtrees have different computed draw orders
- **THEN** cpp-entt draws them in that order without globally resorting descendants by raw z-index

### Requirement: cpp-entt provides the generic pointer router
The cpp-entt standard binding SHALL collect supported window, flat-world, and volume-world PointerTarget candidates; select them using the standard coordinate-space, priority, painter, distance, blocking, and stable-order rules; maintain hover and primary capture; consume accepted logical input; and emit the standard targeted pointer events.

#### Scenario: Window and world candidates share event dispatch
- **WHEN** cpp-entt selects either a window UI target or a collider-backed world target
- **THEN** it delivers the same canonical targeted PointerPress, PointerRelease, and Click event types to that selected entity

#### Scenario: Pointer state survives only live targets
- **WHEN** a hovered or captured entity becomes stale
- **THEN** cpp-entt clears the stored handle safely without accessing destroyed components

### Requirement: cpp-entt tests Standard UI and pointer behavior headlessly
The cpp-entt test surface SHALL expose sufficient deterministic debug state or headless hooks to verify computed layout, painter order, clipping, selected pointer target, capture transitions, targeted click delivery, and input consumption without relying only on manual visual inspection.

#### Scenario: Headless topmost-click test
- **WHEN** an automated test creates overlapping window targets and injects a primary press/release at their overlap
- **THEN** it can assert that only the visually topmost accepted target received Click

### Requirement: Portable GLSL translation is an explicit per-function registration
An `extern func` is only callable from a stage handler body if the `cpp-entt` backend has a registered GLSL translation for its canonical symbol. `std.math.sqrt`, `std.math.clamp`, `std.math.radians` and `std.math.degrees` SHALL be registered; no other extern function is assumed portable merely because its signature uses supported types. A pure Cactus `func`, such as `std.color.with_alpha`, SHALL be callable when its own body is in the stage subset, and SHALL be translated from that body.

#### Scenario: Registered intrinsic is callable from a stage handler
- **WHEN** a fragment-stage handler calls `math.sqrt(radius_squared)`
- **THEN** compilation succeeds and the generated fragment shader calls GLSL's built-in `sqrt`

#### Scenario: Pure func translated from its body
- **WHEN** a fragment-stage handler calls `color.with_alpha(base, alpha)`
- **THEN** compilation succeeds and the generated fragment shader holds a translation of the function's body

#### Scenario: Unregistered function is rejected
- **WHEN** a stage handler body calls an extern function with no registered GLSL translation
- **THEN** compilation fails with a diagnostic naming the call (per `dsl-drawing-rules`, "Stage handler body subset")

### Requirement: Generated handler bodies are emitted once and dispatched into
For a targeted or pair-domain event handler whose per-entity/per-tuple body is
invoked from multiple generated dispatch sites (recipient-targeted delivery,
broadcast iteration, and — for pair handlers — the spatial-broadphase
activation path), the cpp-entt backend SHALL emit the rewritten handler
statement block as a single local callable within the generated handler
function and SHALL have every applicable dispatch site invoke that callable
rather than re-emitting a copy of the statement text.

This requirement governs generated-output shape only; observable runtime
behavior (which entities/tuples execute the body, in what order, and how many
times each executes) SHALL remain identical to the pre-existing per-site
emission.

#### Scenario: Targeted handler body appears once in generated output
- **WHEN** a filtered (non-pair) event handler is compiled and both the
  recipient-targeted branch and the broadcast `view.each` branch of its
  generated dispatch function apply
- **THEN** the rewritten handler body text appears exactly once in the
  generated function, as the body of a single local callable invoked from
  both branches

#### Scenario: Pair handler body appears once in generated output
- **WHEN** a pair-domain event handler is compiled and its generated dispatch
  function contains a recipient-as-left branch, a recipient-as-right branch,
  and a full-scan (or spatial-broadphase) branch
- **THEN** the rewritten tuple body text appears exactly once in the generated
  function, as the body of a single local callable invoked from all
  applicable branches

#### Scenario: Single-emission does not change dispatch behavior
- **WHEN** a targeted or pair handler compiled under single-emission is
  exercised by the existing per-example behavioral test suite
- **THEN** observed entity/tuple selection, execution counts, and side effects
  are unchanged from the pre-single-emission generated output

### Requirement: Non-hinted entity-factory functions delegate to their hinted counterpart
For every generated archetype (inline entity, template, or hierarchical
archetype root) that produces both a hinted creation function (accepting an
explicit `entt::entity hint`) and a non-hinted creation function, the cpp-entt
backend SHALL generate the non-hinted function's body as a call to the hinted
function with a freshly created entity (`registry.create()`) rather than
duplicating the field-initialization statements.

#### Scenario: Non-hinted factory delegates instead of duplicating initialization
- **WHEN** an archetype `X` (flat or hierarchical-root) generates both
  `create_X_at(registry, hint)` and `create_X(registry)`
- **THEN** the generated body of `create_X(registry)` is
  `return create_X_at(registry, registry.create());` and does not repeat
  `create_X_at`'s field-initialization statements

#### Scenario: Delegation preserves entity contents
- **WHEN** `create_X(registry)` is called on a generated program
- **THEN** the returned entity has the same components and field values as an
  entity created by `create_X_at(registry, registry.create())` directly

### Requirement: Phase-dispatch call emission deduplicates shared implementation functions
When emitting the call sequence for one phase-dispatch batch, the cpp-entt
backend SHALL invoke each distinct underlying generated implementation
function at most once per activation, even when multiple execution-graph
nodes scheduled in that phase resolve to the same underlying function.

#### Scenario: Two rules resolving to the same implementation call it once
- **WHEN** two distinct execution-graph nodes in the same phase batch resolve
  to the same generated implementation function
- **THEN** the generated phase-dispatch function contains exactly one call to
  that implementation function

#### Scenario: Distinct implementation functions are unaffected
- **WHEN** two execution-graph nodes in the same phase batch resolve to two
  different generated implementation functions (for example
  `std.transform.flat.TransformPropagation` and
  `std.transform.volume.TransformPropagation`)
- **THEN** the generated phase-dispatch function calls each of them once

#### Scenario: Runtime behavior unaffected by dedup
- **WHEN** a program containing a phase-batch collision is run
- **THEN** the shared implementation executes once per activation, and
  observable transform and propagation results are the same as if each node
  had called it, since the duplicate call was idempotent

### Requirement: Generated restore entry points and staged construction
The backend SHALL generate a typed restore entry point that reconstructs recorded nodes from the same schema its capture path produces. Node initialization SHALL be reusable independently of whole-tree template spawn, so a single recorded child can be created without its siblings. Reconstruction SHALL build a staged registry and staged runtime resources, publish them atomically into the live world, and retire the replaced world's resources through backend cleanup without dispatching authored destroy handlers. Generated restore integration SHALL compile under the C++23 generated-code target. Restoring one recorded trait SHALL be a single runtime template instantiated per trait type. Generated code SHALL supply only the persisted trait types in layout order and each trait's construction-retention policy (never, always, or a per-node mask). It SHALL NOT emit one numbered function per trait or a table of function pointers.

#### Scenario: Single recorded child is created without siblings
- **WHEN** a document contains one child of a hierarchical archetype whose other children were destroyed
- **THEN** the backend initializes that node alone rather than running the template's whole-tree creation

#### Scenario: Publication retires old resources without gameplay dispatch
- **WHEN** a staged world is published over a populated world
- **THEN** the replaced world's runtime resources are released by backend cleanup and no authored destroy handler runs

#### Scenario: Staged failure releases staged resources
- **WHEN** staged resource preparation fails
- **THEN** the staged registry and its resources are discarded and the live registry is untouched

#### Scenario: Restore dispatch is a type list
- **WHEN** a program persists 124 trait types
- **THEN** the generated restore code names them in one type list with their retention policies, contains no `generated_restore_trait_<N>` functions or function-pointer table, and passes the generated-code clang-tidy check

### Requirement: Startup arrival activation for load-time entities
When the linked program declares at least one `on added` trigger, the graph-driven generated `main()` SHALL run one arrival activation after `generated_init_project` completes and before the `std.core.load` boot activation (or, when there is none, before the first frame occurrence). That activation SHALL deliver `on added T` for every load-time entity and every watched trait it carries, in entity creation order then trait canonical-identity order, then drain and commit like any activation. It SHALL NOT run when the program declares no `on added` trigger, and world restore SHALL NOT run it.

#### Scenario: Arrival runs before load
- **WHEN** a program has an `entity Boss` carrying `Enemy`, an `on added Enemy` handler, and an `on load` handler
- **THEN** generated `main()` runs the `on added Enemy` handler for `Boss` before the load activation, and both before the first frame

#### Scenario: No added trigger means no arrival activation
- **WHEN** the program declares no `on added` handler
- **THEN** generated `main()` runs no arrival activation; `generated_init_project` is followed directly by the load activation or the frame loop

#### Scenario: Arrival commands commit before load
- **WHEN** an `on added Enemy` handler issues `add Armed` during the arrival activation
- **THEN** `Armed` is committed before any `on load` handler runs

### Requirement: Module constants are emitted module-qualified in dependency order
The backend SHALL emit every module constant under a C++ name derived from its resolved symbol identity, so constants with the same name in different modules produce distinct C++ names. It SHALL emit constants in dependency order, so each constant's initializer refers only to constants emitted before it. Constant initializers SHALL be lowered through the same resolved expression lowering as handler expressions, including qualified constants, calls, vector constructors, struct construction, and list literals. Each constant SHALL be emitted as an immutable value that is initialized before any handler runs.

#### Scenario: Same-name constants compile
- **WHEN** modules `other` and `main` each declare `SPEED`
- **THEN** the generated C++ declares two differently named constants and compiles

#### Scenario: Forward-referencing constants compile
- **WHEN** a module declares `HALF = LATER * 0.5` before `LATER = 2.0`
- **THEN** the generated C++ declares `LATER` before `HALF` and compiles

#### Scenario: Call and vector constants compile
- **WHEN** a module declares `ROOT_TWO = math.sqrt(2.0)` and `ORIGIN = vec2(1.0, 2.0)`
- **THEN** the generated C++ compiles and a handler reading them sees `1.41421…` and `(1.0, 2.0)`

#### Scenario: Window configuration constants still apply
- **WHEN** the main module declares `WINDOW_WIDTH = 640 * 2`
- **THEN** the generated project configuration uses a window width of `1280`

### Requirement: Struct construction lowers to the generated struct type
The backend SHALL lower a struct construction expression to a value of the C++ struct generated for that struct's resolved symbol, with every field initialized from its named argument. The lowering SHALL be the same in every expression position, including handler bodies, deferred command field blocks, template and entity bodies, trait field defaults, and constants.

#### Scenario: Construction in an add block compiles
- **WHEN** a handler writes `add Roster to self:` with `squad = Squad(lead = other, size = 3)`
- **THEN** the generated C++ constructs the generated `Squad` struct type with `lead` and `size` set, and compiles

### Requirement: cpp-entt accelerates broad-phase-eligible pair passes across two binding snapshots
For a pair handler whose `where:` has a broad-phase-eligible predicate (`dsl-where-clause`), the cpp-entt backend SHALL find candidate tuples with a runtime broad phase built from both binding membership snapshots, whether or not the bindings require the same traits. Each entity's broad-phase bounds SHALL be computed once per pass from that entity's own shape arguments: a sphere or circle from its center and radius, a box from the axis-aligned bounds that enclose the oriented box. Bounds SHALL be conservative, so no tuple the predicate accepts is ever missed. Every candidate SHALL still be checked against the full `where:` clause, including the recognized predicate itself.

The accelerated pass SHALL execute exactly the tuples the unaccelerated directed-product pass would execute, in the same left-binding-major creation order. This includes a self-tuple `(e, e)` when an entity belongs to both memberships and the predicate accepts it, targeted delivery restricted to tuples incident to the recipient, and any `order by:` and `limit:` applied after `where:`. The broad-phase algorithm and its small-domain fallback are internal and not observable.

#### Scenario: Cross-domain pass matches the unaccelerated pass
- **WHEN** a pair rule joins 300 `Actor` spheres against 300 `Solid` boxes with `sphere_box_overlap` in `where:`
- **THEN** the generated program executes the same tuples, in the same order, as the same rule compiled without acceleration

#### Scenario: Entity in both memberships keeps its self-tuple
- **WHEN** an entity satisfies both binding requirements and `spheres_overlap` accepts it against itself
- **THEN** the accelerated pass executes the `(e, e)` tuple at the same position as the unaccelerated pass

#### Scenario: Rotated box candidate is not missed
- **WHEN** a sphere overlaps only the rotated corner of a box whose rotation is 45° about Y
- **THEN** the accelerated pass executes that tuple

#### Scenario: Expression radius is evaluated per entity
- **WHEN** the sphere radius argument is `a[Actor].radius + PROBE_DISTANCE`
- **THEN** each left entity's bounds use its own radius plus the constant, and tuples within that inflated radius execute

#### Scenario: Targeted delivery stays incident to the recipient
- **WHEN** an accelerated pair handler consumes an event targeted at entity `r`
- **THEN** only accepted tuples with `r` as the left or right binding execute, in the same order as without acceleration

#### Scenario: Order by and limit see the same tuples
- **WHEN** an accelerated pair rule also declares `order by:` and `limit: 1 per a`
- **THEN** the selected tuples are the same as without acceleration

### Requirement: EnTT backend supports std.physics collider and Solid traits
The cpp-entt backend SHALL support the `std.physics.flat` and `std.physics.volume` collider traits, including `Solid`, used by authored programs and curated examples. It SHALL NOT dispatch collision events. This support SHALL be limited to the cpp-entt backend/runtime path and SHALL NOT require other backends to implement physics simulation.

#### Scenario: Imported 2D collider traits generate usable EnTT components
- **WHEN** a program imports `std.physics.flat` and applies `Collider` plus a supported shape trait to a unit
- **THEN** cpp-entt generation produces usable EnTT components for shared filtering data and the selected 2D shape dimensions initialized from authored values or stdlib defaults

#### Scenario: Imported 3D collider traits generate usable EnTT components
- **WHEN** a program imports `std.physics.volume` and applies `Collider` plus a supported shape trait to a unit
- **THEN** cpp-entt generation produces usable EnTT components for shared filtering data and the selected 3D shape dimensions initialized from authored values or stdlib defaults

#### Scenario: Collider recognition uses fully qualified stdlib trait identity
- **WHEN** a collider trait is imported through an alias such as `use std.physics.flat as phys` or `use std.physics.volume as phys` and used as `phys.Collider`, `phys.BoxCollider`, `phys.CircleCollider`, `phys.SphereCollider`, or `phys.CapsuleCollider`
- **THEN** the cpp-entt backend recognizes it as a stdlib collider trait rather than as an unrelated user-defined component

#### Scenario: EnTT runtime detects 2D primitive overlap for stdlib colliders
- **WHEN** two valid entities have `std.transform.flat.WorldTransform`, compatible `std.physics.flat.Collider` components, and supported 2D shape collider components whose primitive bounds overlap
- **THEN** the cpp-entt runtime detects the overlap using transform position plus shape-specific dimensions

#### Scenario: EnTT runtime detects 3D primitive overlap for stdlib colliders
- **WHEN** two valid entities have `std.transform.volume.WorldTransform`, compatible `std.physics.volume.Collider` components, and supported 3D shape collider components whose primitive bounds overlap
- **THEN** the cpp-entt runtime detects the overlap using transform position plus shape-specific dimensions

#### Scenario: EnTT runtime honors collider layer masks
- **WHEN** two colliders overlap geometrically but their layer and mask bitmasks do not allow interaction
- **THEN** the cpp-entt runtime does not report a collision between them

#### Scenario: EnTT runtime dispatches no collision events
- **WHEN** two compatible stdlib colliders overlap in a cpp-entt program
- **THEN** the generated program emits no collision event and runs no all-pairs collision pass; contacts are observed only through rules that call collider queries

#### Scenario: Platformer compiles with stdlib collider usage
- **WHEN** `examples/platformer/platformer.cactus` uses `std.physics.flat.Collider` and a supported 2D shape collider and is generated for cpp-entt
- **THEN** the generated output compiles and links with the standard cpp-entt backend/runtime library without requiring user-provided collider callbacks

### Requirement: Conditional expressions and value match lower to C++
The EnTT backend SHALL lower the `if` expression, the `match` expression and the statement-level value match wherever they appear: rule handlers, `func` bodies, constants, rule clauses and template arguments. The generated code SHALL evaluate a match subject exactly once, evaluate only the selected result expression, and select the same branch the language semantics select for every input.

#### Scenario: If expression compiles and selects the right value
- **WHEN** a rule handler assigns `t.hp = if t.speed > 1.0: 1 else: 2`, and the program is compiled and run headless with `t.speed = 3.0`
- **THEN** the generated C++ compiles and `t.hp` is `1` after the handler runs

#### Scenario: Match expression compiles and selects the right arm
- **WHEN** a rule handler contains `let s = match t.mode:` with arms `Mode.Idle => 0.0` and `Mode.Run => 2.0`, followed by `t.speed = s`, and it runs with `t.mode = Mode.Run`
- **THEN** the generated C++ compiles and `t.speed` is `2.0`

#### Scenario: Match subject is evaluated once
- **WHEN** a value match subject is an extern function call and the match has three arms
- **THEN** the generated code calls that function once per evaluation of the match

#### Scenario: Value match statement runs one arm body
- **WHEN** a rule handler contains a statement-level value match on an enum field with a body per variant
- **THEN** the generated code runs exactly the body of the arm equal to the field's value

### Requirement: Unsupported expression forms are compile errors
When the backend meets an expression or statement form it cannot lower, compilation SHALL fail with a diagnostic at that form's source location. The backend SHALL NOT emit placeholder text such as a comment in place of code, and SHALL NOT report success for output that does not compile.

#### Scenario: No placeholder text in generated code
- **WHEN** any maintained example or stdlib module is compiled
- **THEN** the generated C++ contains no `unsupported expr` placeholder

#### Scenario: Unlowered form fails compilation
- **WHEN** the backend meets an expression form it has no lowering for
- **THEN** the compiler exits with an error naming the form and its source location, and writes no output file

### Requirement: Delayed occurrences are queued per clock
The cpp-entt backend SHALL keep one delayed-occurrence queue per phase that can produce a delayed occurrence, and one host-clock queue. An emit, or a lifecycle delivery, whose producer has both immediate and delayed edges to the occurrence's consumers SHALL dispatch the occurrence now to the immediate consumers only and SHALL queue it for the delayed consumers only, so no consumer runs twice for one occurrence. A phase activation SHALL deliver its phase's queued occurrences at the start of its event cascade. `generated_drain_external_events` SHALL deliver the host-clock queue, each occurrence as its own activation, taking only the occurrences queued before the drain began. A queued targeted occurrence whose recipient is no longer valid SHALL be dropped, and otherwise SHALL be delivered only to that recipient. Delayed queues SHALL be discarded at teardown. A program with no delayed edge SHALL generate no delayed-queue code.

#### Scenario: Delayed self-emit runs in the next repetition
- **WHEN** a `fixed_tick` handler emits `Knock to self` from its own `Knock` handler, and a frame runs two repetitions
- **THEN** the handler runs once per repetition, and the second run happens inside the second repetition's activation

#### Scenario: Immediate and delayed consumers of one occurrence
- **WHEN** `Answer.Knock` emits `Knock`, consumed by `Answer.Knock` (delayed) and `Logger.Knock` (immediate)
- **THEN** `Logger.Knock` runs in the current activation, `Answer.Knock` runs in the next activation of the same clock, and neither runs twice

#### Scenario: Host-clock delay waits for the next drain
- **WHEN** an activation of an event that no phase claims produces a delayed occurrence
- **THEN** the occurrence runs as its own activation in the next `generated_drain_external_events` call, not in the current one

#### Scenario: Delayed targeted occurrence keeps its recipient
- **WHEN** a delayed occurrence targets an entity
- **THEN** its handlers run only for that entity, and not at all if the entity is no longer valid at delivery

#### Scenario: Acyclic program has no delayed queue
- **WHEN** the linked program has no delayed edge
- **THEN** the generated scheduler state declares no delayed queue and no code moves occurrences between activations

### Requirement: Entity allocation never reissues a handle
The cpp-entt runtime SHALL create, reserve and destroy every entity of a registry through one allocator that belongs to that registry. The allocator SHALL never give out a handle value that it gave out before for the same registry. A slot whose version would wrap SHALL be retired and never used again. Handles reserved for deferred spawns SHALL come from the same allocator as immediate creations, and reserving one SHALL NOT grow storage beyond the slots actually handed out. Generated code and runtime helpers SHALL NOT create or destroy entities by calling the registry directly.

#### Scenario: Slot is retired before its version wraps
- **WHEN** one slot is destroyed and reused until its version reaches the last value before the wrap, and that entity is destroyed
- **THEN** the slot is never used again, and every handle that slot ever had stays not valid

#### Scenario: Reserved handle never repeats a destroyed handle
- **WHEN** an entity is created, destroyed, and later a deferred spawn reserves a handle
- **THEN** the reserved handle differs from every handle the registry gave out before

#### Scenario: Reserving a handle allocates one slot
- **WHEN** the first deferred spawn of a run reserves a handle
- **THEN** the registry's entity storage grows by at most one slot

#### Scenario: Restore starts a fresh allocator
- **WHEN** world restore builds a staged registry and publishes it
- **THEN** the published registry carries its own allocator, and handles from the replaced world are unobservable as the world-persistence requirements define

#### Scenario: Generated code has no direct registry creation
- **WHEN** the backend generates C++ for any example program
- **THEN** the generated code creates and destroys entities only through the runtime allocator helpers

### Requirement: Hierarchy strategy follows the hierarchy facts
The cpp-entt backend SHALL choose its hierarchy propagation, recursive destroy and hierarchy query strategy from the linked program's hierarchy facts. Every strategy SHALL give bit-identical world state, the same destroy set, and the same query results. Every strategy SHALL visit each entity at most once per propagation pass, SHALL use no recursion whose depth grows with the hierarchy, and SHALL find an entity's children without scanning every `Parent` carrier. When the program has no reachable reparent source, the backend SHALL NOT emit the commit-time cycle check. When it has one, the commit SHALL apply the check of `hierarchy-forest` to every `add Parent` command, including extern command capabilities, in command order.

#### Scenario: Program without reparent omits the cycle check
- **WHEN** a program's `Parent` sources are all structural
- **THEN** the generated commit contains no reparent cycle check

#### Scenario: Program with reparent checks at commit
- **WHEN** a program contains a reachable `add Parent` statement
- **THEN** the generated commit checks each `add Parent` command against the current hierarchy before applying it

#### Scenario: Strategies agree
- **WHEN** the same world is propagated by each strategy the backend supports (the strategy forced through a test-only override)
- **THEN** every `WorldTransform` field has the same bits under every strategy

#### Scenario: Children found without a pool scan
- **WHEN** a root with 3 children is destroyed in a world with 10000 other `Parent` carriers
- **THEN** the cascade visits the root and its 3 children and no other `Parent` carrier

### Requirement: Rule passes evaluate clause expressions at their recorded stage
The cpp-entt backend SHALL use the recorded stages (`expression-staging`) when it emits a rule pass:
- it SHALL evaluate activation-stage `where:` predicates once per pass, before taking membership snapshots. When one is false, an unreduced pass SHALL run no invocation, and a reduced pass SHALL behave exactly as if every row (and, for a predicate the reduce clause treats as a group filter, every group) were rejected: a global reduction still runs its handler once with identity values, and `keep` still removes the kept trait from former carriers;
- for a pair rule, it SHALL remove members that fail a binding-stage predicate from that binding's snapshot before forming tuples, so the product, the broad phase and the `limit:` candidates see only surviving members;
- it SHALL evaluate row-stage predicates once per candidate tuple or entity;
- it SHALL compute each `order by:` key at most once per row, and a binding-stage key or reducer input at most once per binding member.

None of this SHALL change the rows that run, their order, `limit:` slots, `reduce per` groups (a group entity that fails only a row predicate still gets its group), aggregates, or the self-tuple and recipient-targeting rules.

#### Scenario: Pass gate skips the pass
- **WHEN** an unreduced pair rule's activation-stage predicate is false
- **THEN** the generated pass takes no snapshot and runs no invocation

#### Scenario: Pass gate on a global reduction
- **WHEN** a globally reduced rule's activation-stage predicate is false
- **THEN** its handler runs once with `count` 0 and every other aggregate at its identity

#### Scenario: Pass gate on a keep rule
- **WHEN** a keep rule's activation-stage predicate becomes false while three entities carry the kept trait
- **THEN** all three lose it at the commit and `on removed` fires for each

#### Scenario: One-sided predicate filters the snapshot
- **WHEN** a pair rule has a binding-stage predicate on its right binding and 10 of 100 right members pass it
- **THEN** the right-binding predicate is evaluated 100 times, and the row predicates are evaluated only over tuples whose right member is one of the 10

#### Scenario: Sort key evaluated once per row
- **WHEN** a pair rule with `order by:` buffers N tuples
- **THEN** each key expression is evaluated N times, not once per comparison

#### Scenario: Recipient-targeted pass keeps its rules
- **WHEN** a targeted event reaches a pair rule with a binding-stage predicate on the binding that is not the recipient
- **THEN** only tuples incident to the recipient run, filtered as they would be without staging

### Requirement: Generated program names mirror module namespaces
Every C++ type the backend generates for a module-scope declaration (trait, struct, enum, event, phase) SHALL be declared in a namespace under the single root `cactus_gen` whose path mirrors the declaring module's dotted path. Modules under `std` SHALL map to `cactus_gen::stdlib`. Traits, structs and enums SHALL use the declared name. Events SHALL use the declared name followed by `Event`. Phases SHALL use the declared name converted to PascalCase followed by `Phase`. A declared name that is a C++ keyword SHALL get a trailing `_`.

#### Scenario: User module trait
- **WHEN** module `robot` declares `trait Robot`
- **THEN** the generated type is `cactus_gen::robot::Robot`

#### Scenario: Stdlib module type
- **WHEN** the program uses `std.camera.volume.Camera`
- **THEN** the generated type is `cactus_gen::stdlib::camera::volume::Camera`, and the generated file defines no `Camera` macro and does not `#undef PI`

#### Scenario: Event and phase suffixes
- **WHEN** module `game` declares `event Reset` and `std.core` declares `phase fixed_tick`
- **THEN** the generated types are `cactus_gen::game::ResetEvent` and `cactus_gen::stdlib::core::FixedTickPhase`

#### Scenario: Keyword name
- **WHEN** a module declares a trait field or enum variant named `default`
- **THEN** the generated member is named `default_`

### Requirement: Codegen helpers live in a detail namespace
Functions, variables and types the backend invents (systems, handler bodies, dispatch, creation functions, capture/restore, projected-trait trackers, named-entity slots) SHALL be declared under `cactus_gen::detail` or in the runtime library, never in a module namespace, so they cannot collide with authored names.

#### Scenario: Authored name equal to a helper name
- **WHEN** module `game` declares a trait named `projected_Session`, and trait `Session` is projected
- **THEN** the generated output compiles, and the trait type and the projection helper are distinct entities

### Requirement: Generated output contains no module-mangled identifiers
No identifier in generated cpp-entt output SHALL contain `__` after its first two characters, so no
name joins a module path and a local name with `__`. Leading-`__` codegen locals are outside this
requirement.

#### Scenario: Robot sandbox output
- **WHEN** C++ is generated for `examples/robot-sandbox/main.cactus`
- **THEN** no identifier token in the output contains `__` after its first two characters

### Requirement: Generated output carries no file-wide lint suppression
Generated cpp-entt output SHALL NOT contain a `NOLINTBEGIN`/`NOLINTEND` region. Any remaining line-scoped `NOLINT` in generated output SHALL name a single check and SHALL be limited to constructs a later change is scheduled to remove.

#### Scenario: Generated file has no suppression region
- **WHEN** the backend generates C++ for any supported program
- **THEN** the output contains no `NOLINTBEGIN` and no `NOLINTEND` text

### Requirement: Generated output uses no reserved identifiers
Every identifier the backend emits (template slot parameters, temporaries, helper functions, locals) SHALL avoid names reserved to the C++ implementation: no identifier SHALL contain a double underscore, and no identifier SHALL start with an underscore followed by an uppercase letter.

#### Scenario: Template creation parameters are not reserved
- **WHEN** a template with construction slots is generated
- **THEN** its creation function parameters and the matching call-site temporaries use names that contain no `__`

#### Scenario: Robot sandbox output passes the reserved-identifier check
- **WHEN** clang-tidy runs `bugprone-reserved-identifier` on the generated robot sandbox C++
- **THEN** it reports no diagnostics

### Requirement: Generated constants have constant initialization
A module-level authored constant whose type and initializer C++ can evaluate at compile time SHALL be emitted with constant initialization: scalar, vector, quaternion, color, enum, and string-literal constants, and struct constants whose fields are all of those non-string kinds, built from literals, other such constants, vector and color constructors, and struct construction. String constants SHALL be emitted as compile-time string views. Other constants (lists, structs holding strings, and initializers that call a function) SHALL remain immutable globals initialized before any handler runs.

#### Scenario: String constant is a compile-time view
- **WHEN** a module declares `TITLE = "Robot Sandbox"` in its `const:` block
- **THEN** the generated constant is a `constexpr std::string_view`, and uses of it that need a `std::string` construct one at the use site

#### Scenario: No throwing static initialization
- **WHEN** clang-tidy runs `bugprone-throwing-static-initialization` on generated output of a curated example
- **THEN** it reports no diagnostics

### Requirement: Relation row joins use endpoint lookups

The cpp-entt backend SHALL derive a row-join plan from the accepted endpoint equalities and available derived anchors. It SHALL enumerate candidates through matching endpoint lookups, or exact pair lookups when both ends are known, rather than evaluating the full product of unrelated row domains. It SHALL check all remaining predicates and visit each candidate ordered row pair at most once. A `closure` or `shortest` binding SHALL be evaluated only through its bounded lookups; the join SHALL NOT materialize that relation's all-pairs domain. These obligations SHALL hold in either authored binding order and for self-joins.

When a shortest binding has both an independently fixed `to` and a `from` fixed by the other row, the backend SHALL reuse the goal-keyed route cache across source rows. An unchanged source snapshot and goal SHALL NOT cause a new graph search per source row. Join lookup work after derived caches are built SHALL depend on driving rows and matching endpoint buckets, not on the full unrelated row product; an actual many-to-many output can still contain a product number of matching tuples.

#### Scenario: Sparse stored joins avoid the Cartesian product
- **WHEN** two large stored relations share only a small number of endpoint keys
- **THEN** candidate instrumentation shows endpoint-bucket probes and no checks of unrelated row pairs

#### Scenario: Several robots share a goal
- **WHEN** twenty location rows join a shortest relation with `route.from == place.to` and `route.to == Goal` against an unchanged graph
- **THEN** a single goal-keyed graph search serves all twenty lookups, and each source finds its matching row without rescanning the whole goal's route field

#### Scenario: Two anchored derived bindings
- **WHEN** a closure binding fixed to `Origin` joins a second closure on its endpoint
- **THEN** only the required keyed reachability queries run, without materializing either all-pairs relation

### Requirement: Optimized row joins preserve snapshots and stable tuple selection

The backend SHALL preserve the logical row orders, field values, filtering, sorting, global limits and event order required by `dsl-relations`, independent of physical probe direction. Buffered row references SHALL remain valid throughout candidate collection and handler execution, including self-joins, new derived cache keys and queued structural changes. Restore SHALL discard obsolete join state and derived references before the next pass. Generated output SHALL build as C++23 and comply with the repository's enabled clang-tidy checks without added suppressions.

#### Scenario: Physical plans agree with a reference join
- **WHEN** endpoint-indexed joins and a test reference over the same small ordered row snapshots run the same filters, sort and limit
- **THEN** their selected row pairs, field values and emitted event sequences are identical

#### Scenario: Self-join lookup grows a derived cache
- **WHEN** a self-join requests several keyed views of the same derived relation during collection
- **THEN** all previously retained row references remain valid and each handler sees its original snapshot values

#### Scenario: A restore replaces relation ends
- **WHEN** a saved world is restored after joined rows and their endpoint entities have changed
- **THEN** the first subsequent pass uses remapped restored rows and current derived results, with no old entity handles or cache references

#### Scenario: Generated join code passes static checks
- **WHEN** the row-join fixture's generated C++ is compiled and checked with the repository clang-tidy configuration
- **THEN** it builds and passes all enabled checks without a file-wide or newly added local suppression

### Requirement: A keep pass queues its result as one batched command

The cpp-entt backend SHALL queue the result of one keep pass as one structural command, not one per kept row or entity. A relation keep pass's command SHALL start the keep run, keep every row the pass selected and drop the rest. A trait keep pass's command SHALL add, update or remove the trait for each recipient and leaving carrier in their creation order. Batching SHALL NOT change what the program observes: the keep run's commit position, the creation order of its rows, field values, `one`-end checks and the order of `on added` and `on removed` deliveries SHALL equal those of one command per entity in creation order, or per row in tuple order.

#### Scenario: Command count does not grow with kept rows
- **WHEN** a `keep Neighbor(a, b)` pass over an 85×85 grid selects 28,564 rows in one activation
- **THEN** that pass adds exactly one structural command to the activation's command buffer

#### Scenario: New rows keep tuple order
- **WHEN** one keep run creates rows for the tuples `(a, c)`, `(b, a)` and `(b, c)` in that pass order
- **THEN** a later pass that reads the relation's rows in creation order sees them in that same order

#### Scenario: Lifecycle order is unchanged
- **WHEN** a trait keep pass adds a watched trait to entities `e2` and `e1`, in that tuple order, and removes it from `e3`
- **THEN** `on removed` and `on added` deliveries arrive in the same order as when each change is its own command

#### Scenario: Additions and removals interleave by creation order
- **WHEN** a trait keep pass removes a watched trait from `e1` and adds it to `e2`, where `e1` is older than `e2`
- **THEN** the `on removed` delivery for `e1` arrives before the `on added` delivery for `e2`

#### Scenario: Batched keep commits in place
- **WHEN** a keep pass runs between two handlers of the same activation that each queue `remove Tile` on different entities
- **THEN** the keep run is applied between those two removals at commit, as before

### Requirement: Reduced and kept pair passes use the pass plan

When a pair pass with `reduce` or a trait `keep` has an equality, relation-rows, union or grid-region plan, the cpp-entt backend SHALL feed the fold only the tuples that plan yields. It SHALL NOT fold the full directed product. Each group SHALL fold the same tuples, in the same left-binding-major creation order, and produce the same reducer results and kept set as a fold over the full product.

#### Scenario: A closure test walks rows from each heart
- **WHEN** a rule pairs 2 `Heart` tiles with 2,000 `Tile` entities, reads `where: Reach(heart, tile)`, and keeps `Connected on tile`, and `Territory` changed since the last pass
- **THEN** the pass runs at most 2 closure searches, checks no heart × tile pair outside the `Reach` rows, which include each heart with itself, and keeps `Connected` on the same tiles as the product fold

#### Scenario: Union with a closure test walks rows from each heart
- **WHEN** a `reduce per heart: n = count()` pass reads `where: Reach(heart, tile) or Reach(tile, heart)`
- **THEN** each heart's count equals the count from folding the full product, and the heart itself, which both branches yield, is counted once

#### Scenario: Equality-planned reduction matches the product
- **WHEN** a `reduce per tile: bridges = count()` pass joins tiles to bridges with `bridge == tile`
- **THEN** every tile's count equals the count from folding the full product

### Requirement: A derived relation test keys its search by the end that changes least often

When a pass tests `R(x, y)` per tuple, `R` is a `closure` or `shortest` relation, and the test does not drive the pass's plan, the cpp-entt backend SHALL key the cached search by the end whose argument stays fixed for more consecutive tuples: a constant or named entity first, then the outer (left) binding. It SHALL NOT always key by the `to` end. The test result SHALL be the same whichever end keys the search.

#### Scenario: Outer binding keys the search
- **WHEN** a product pass with left binding `heart` (2 members) and right binding `tile` (2,000 members) filters by `Reach(heart, tile)` after `Territory` changed
- **THEN** the pass builds at most 2 cached reach searches, not one per tile

#### Scenario: Named goal keys the search
- **WHEN** a pass with left binding `walker` tests `Route(walker, Goal)` where `Goal` is a named entity
- **THEN** the pass builds one cached search keyed by `Goal`

### Requirement: Binding membership order is reused while membership is unchanged

The cpp-entt backend SHALL reuse a binding's creation-ordered membership across passes and activations while no entity has gained or lost any trait the binding requires. A pass SHALL NOT sort a binding membership whose required traits have not changed since its last ordering. The order a pass observes SHALL remain stable creation order.

#### Scenario: Unchanged membership is not re-sorted
- **WHEN** ten activations run passes over the `Tile` + `Cell` membership and no entity gains or loses `Tile` or `Cell`
- **THEN** that membership is ordered once, and every pass iterates it in creation order

#### Scenario: Membership change is seen by the next pass
- **WHEN** an activation's commit adds `Tile` to a new entity
- **THEN** the next pass over that membership includes the entity at its creation-order position

### Requirement: Colors convert to 8 bits at 8-bit consumers
The cpp-entt backend SHALL keep a language `color` as four `float` channels in generated code and the runtime. Where a color enters a consumer that holds 8 bits per channel (the color or tint of a raylib draw call, a vertex color, an image pixel), the backend SHALL convert each channel once: clamp to 0..1, scale by 255 and round to nearest with halves away from zero. A NaN channel SHALL convert to 0. The conversion SHALL NOT change the stored color.

#### Scenario: Out-of-range channels at a draw call
- **WHEN** a sprite's color is `color(1.5, -0.2, 0.5, NaN)` and the renderer draws it
- **THEN** the draw call receives red 255, green 0, blue 128 and alpha 0, and the stored color still reads `1.5`, `-0.2`, `0.5`, NaN

#### Scenario: One rounding per consumer
- **WHEN** a color with channel 0.3 is drawn
- **THEN** the draw call receives 77, and no earlier operation has rounded the channel to a multiple of 1/255

### Requirement: Float consumers get raw colors
Where a color enters a consumer that holds floats (a shader uniform, a render-stage input, light data), the cpp-entt backend SHALL pass the channel values unchanged.

#### Scenario: Light brighter than white reaches the shader
- **WHEN** an enabled `PointLight` has color `#FFFFFFFF * 2.0`
- **THEN** the light data uploaded for that frame holds 2.0 in its red, green and blue lanes

### Requirement: Backend-implemented extern rules bind their filter traits by identity
When the cpp-entt backend implements an extern rule itself (a renderer, a light, text, transform propagation), the generated code SHALL read exactly the traits the rule's `each:` names, identified by their resolved module and name. A trait's short name SHALL NOT select it, so two imported traits with the same short name never stand in for each other.

#### Scenario: Sprites and meshes in one module
- **WHEN** a module imports both `std.render.sprites` and `std.render.meshes`, and declares one entity with `sprites.Renderer` and one with `meshes.Renderer`
- **THEN** the generated C++ compiles, the sprite is submitted as a sprite with its texture, and the mesh is submitted as a mesh with its mesh and material

#### Scenario: Each renderer reads its own trait's color
- **WHEN** the sprite's color is `#FF0000FF` and the mesh's color is `#0000FFFF` in that module
- **THEN** the sprite draw receives red and the mesh submission receives the blue tint

### Requirement: Flat and volume extern rules run side by side
A backend-implemented extern rule SHALL run over every entity that carries the traits its filter names, whatever transform kinds the rest of the program uses. A program that has both `std.transform.flat` and `std.transform.volume` entities SHALL draw and propagate both.

#### Scenario: 2D and 3D text labels in one program
- **WHEN** a program has one entity with `std.transform.flat.WorldTransform` and `TextLabel` and another with `std.transform.volume.WorldTransform` and `TextLabel`
- **THEN** in each frame the flat entity's label is drawn as 2D text and the volume entity's label is submitted as 3D text

#### Scenario: Flat hierarchy next to volume entities
- **WHEN** a program has a flat parent at `vec2(10.0, 0.0)` with a flat child at local `vec2(1.0, 0.0)`, and also a volume entity
- **THEN** after one frame the child's flat `WorldTransform.position` is `vec2(11.0, 0.0)`

#### Scenario: Single-kind programs are unchanged
- **WHEN** a program uses only flat transforms, or only volume transforms
- **THEN** every entity is drawn and propagated as before this change

### Requirement: Each extern rule has its own generated function
The cpp-entt backend SHALL give each extern rule it implements its own generated function, named from the rule's resolved identity. Two extern rules with the same short name from different modules SHALL get different functions.

#### Scenario: Both transform propagations are emitted
- **WHEN** a program links both `std.transform.flat.TransformPropagation` and `std.transform.volume.TransformPropagation`
- **THEN** the generated C++ defines two distinct propagation functions and calls each once per activation of its phase

### Requirement: cpp-entt lowers each drawing rule to a generated raylib shader pair
For each drawing rule (`dsl-drawing-rules`), the `cpp-entt` backend SHALL generate one GLSL vertex shader and one GLSL fragment shader translated from the rule's two stage handler bodies, load them once via raylib's `LoadShaderFromMemory`, and draw one quad per row of the rule's domain. The backend SHALL gather every value a stage reads on the CPU before the draw: once per draw for named entities, once per row for row fields and link reads.

#### Scenario: One shader pair per rule
- **WHEN** `cpp-entt` compiles a program with two drawing rules
- **THEN** the generated output contains two vertex and two fragment shaders, each derived from its own rule's handlers

#### Scenario: Fragment reads a row value
- **WHEN** a fragment handler reads `particle.age`
- **THEN** the generated code passes each row's age to the fragment shader and every sample of that quad sees it

### Requirement: cpp-entt draws a drawing rule at its place in each viewport
The draw step of a drawing rule SHALL run at the rule's place in the `core.render` schedule, inside each active viewport, and SHALL take part in the `effects: graphics` ordering like the stdlib renderers. A rule that writes `world_position` SHALL be drawn through that viewport's flat camera; a rule that writes `screen_position` SHALL be drawn in that viewport's pixels with no camera.

#### Scenario: Screen space ignores the camera
- **WHEN** a drawing rule writes `screen_position` and the viewport's flat camera moves
- **THEN** the generated draw step places the quad at the same pixels

#### Scenario: Draw order against a stdlib renderer
- **WHEN** a drawing rule declares `group: layers.sprites` and the program also draws `ScreenLabel`s
- **THEN** the generated render step draws the rule's quads before the labels in every viewport

#### Scenario: Ungrouped rule against a renderer
- **WHEN** a drawing rule of the game module has no group and no `after:` or `before:` that orders it against `std.render.shapes.DrawShapes`
- **THEN** the ordinary rule that runs an importing module's rule before an imported public group orders it, and the generated render step draws its quads before the shapes

#### Scenario: Over the window-space UI
- **WHEN** a drawing rule is scheduled after `ScreenLabelRender` or the standard UI, which draw after every viewport
- **THEN** the generated render step defers its draw to the end of the frame, after them, with the viewport's camera and rectangle

### Requirement: Commit rounds look up only carriers a command can give
The cpp-entt backend SHALL look up the carrier of a `single` trait `T` at the start of a commit round only when the linked program has a deferred command that can give `T`: a `spawn` of a template whose own traits include `T`, or an `add T`. For every other `single` trait, a commit round SHALL do no carrier lookup and SHALL record nothing.

#### Scenario: A trait only a named entity carries costs nothing per round
- **WHEN** a program spawns and destroys entities every tick, and its only `single` trait is `std.core.Pace`, carried by the named `Clock`
- **THEN** a tick does no carrier lookup

#### Scenario: A spawned singleton is still tracked
- **WHEN** a rule destroys the entity carrying `single trait Terrain` and spawns a template carrying `Terrain` every tick, in a program that also has `std.core.Pace`
- **THEN** a tick does exactly one carrier lookup, for `Terrain`

### Requirement: Untracked singletons keep their faults
When no `single` trait has a command that can give it, `destroy` commands SHALL NOT record their subject for the round. Skipping a trait SHALL NOT change any fault of `dsl-singleton-traits` "A second carrier is a fault".

#### Scenario: A second carrier still faults
- **WHEN** a rule spawns a template carrying `single trait Terrain` while another entity carries `Terrain` and stays
- **THEN** the spawn creates no entity and reports the second-carrier fault naming `Terrain`

### Requirement: Stdlib extern rule codegen — recognized patterns
The EnTT backend SHALL bind a recognized stdlib `extern rule` to its runtime library instead of emitting a project-local body. It SHALL recognize, by fully qualified trait names in the filter: the mesh renderer (`std.render.meshes.Renderer` with the volume `WorldTransform`), point lights, directional lights, hierarchy propagation over `Parent`, `LocalTransform` and `WorldTransform`, and cascade delete over `Parent`.

#### Scenario: Stdlib MeshRenderer binds to backend library implementation
- **WHEN** a program importing `std.render.meshes` is compiled with `cpp-entt` and the recognized `MeshRenderer` extern rule filter matches fully qualified `std.transform.volume.WorldTransform` plus `std.render.meshes.Renderer`
- **THEN** the generated EnTT project output binds to the standard cpp-entt mesh-submission implementation rather than generic user-extern callback scaffolding
- **AND** it does not declare or require a user-provided `MeshRenderer_update(...)` implementation

#### Scenario: hierarchy propagation binds to backend library implementation
- **WHEN** the stdlib propagation extern rule references `Parent`, `std.transform.flat.LocalTransform`, and `std.transform.flat.WorldTransform`
- **THEN** the generated EnTT project output binds to the standard Cactus EnTT backend/runtime library implementation for hierarchy propagation

#### Scenario: Non-stdlib traits do not use backend-library stdlib binding
- **WHEN** `extern rule MyRule: filter: Position as pos, MyCustomTrait as c` is compiled and `MyCustomTrait` is user-defined
- **THEN** the backend does not treat the rule as a stdlib backend-library implementation

### Requirement: Imported stdlib extern rules join the program output
When a program imports a stdlib module containing `extern rule` declarations (e.g., `use std.render.meshes`), the backend SHALL include those extern rules in the generated output automatically. The author does not need to explicitly include them.

#### Scenario: MeshRenderer included from module import
- **WHEN** a program uses `use std.render.meshes` and applies `std.render.meshes.Renderer` together with `std.transform.volume.WorldTransform`
- **THEN** the backend includes the recognized `MeshRenderer` rule in the generated system schedule automatically without requiring the author to redeclare it locally

### Requirement: EnTT backend runtime adapters realize mesh rendering through Raylib-backed frame passes
The cpp-entt backend SHALL route recognized stdlib mesh render-rule bindings through backend-owned Raylib render-frame passes rather than stopping at asset validation and debug counters. The backend SHALL have no sprite or shape submission path: those are drawing rules.

#### Scenario: Mesh renderer participates in backend-owned 3D Raylib rendering
- **WHEN** a program importing `std.render.meshes` is compiled with `cpp-entt` and the recognized `MeshRenderer` extern rule runs for a visible entity with resolvable mesh/material assets
- **THEN** the generated/runtime path queues or submits mesh draw work into the standard cpp-entt Raylib-backed 3D render pass

#### Scenario: No sprite or shape adapter
- **WHEN** a program draws sprites and shapes with `cpp-entt`
- **THEN** the generated code draws them through drawing-rule batches and calls no runtime sprite or shape submit function

### Requirement: Projected traits no entity can own are tracked frame by frame
The cpp-entt backend SHALL find each projected trait that no archetype, `add` command, durable write, native creation or `single` declaration can give an entity, and SHALL keep its projections with no per-entity record of a previous value, dropping all of them in bulk when the frame ends. A projected trait an entity can own SHALL still restore that entity's own value; when every projection of a frame was of an entity without its own value, its projections SHALL also be dropped in bulk.

#### Scenario: The flat picture
- **WHEN** a program draws 5000 sprites and an effect changes the pose of some of them
- **THEN** the generated code tracks `DrawnPose`, `DrawnColor`, `PoseChange` and `ColorChange` frame by frame, and the frame removes no projection one by one

#### Scenario: A trait an entity can own
- **WHEN** a trait is both added by a rule and projected by another
- **THEN** a projection over an entity's own value restores that value when the frame ends

### Requirement: Rule functions of two modules with one name are distinct
When two linked modules declare rules with the same name, the cpp-entt backend SHALL give each its own generated function, named with its module.

#### Scenario: Same rule name
- **WHEN** modules `left` and `right` both declare `rule Step` and a program uses both
- **THEN** the generated code defines `left_step_on` and `right_step_on`, and no bare `step_on`

### Requirement: Order by reads each row's creation order once
A rule with `order by:` SHALL break ties between rows equal on every key by creation order. It SHALL read each row's creation order at most once, before sorting. It SHALL read none when the storage it walks holds creation order (`ordered-row-iteration`).

#### Scenario: Equal layers
- **WHEN** 5000 sprites share one `layer`
- **THEN** the sort reads 5000 creation ordinals, not one pair per comparison

#### Scenario: Equal layers in storage order
- **WHEN** 5000 sprites share one `layer` and the walked storage holds creation order
- **THEN** the pass reads no creation ordinal

### Requirement: Relation-tested pair passes walk relation rows
For a pair handler whose `where:` has a row-stage conjunct `R(x, y)` whose two ends are the rule's two entity bindings, and which has no spatial or equality plan, the cpp-entt backend SHALL, for each left snapshot member, read `R`'s rows at that member's end. It SHALL keep only partners that satisfy the right binding's traits and filter, and SHALL dispatch them in right-binding creation order. Every candidate SHALL still be checked against the full `where:` clause. The pass SHALL execute exactly the tuples the directed-product pass would execute, in the same left-binding-major creation order, including targeted delivery, `order by:` and `limit:`.

#### Scenario: Relation rows match the product
- **WHEN** a pair rule over walkable tiles `a` and `b` filters by `Neighbor(a, b)`
- **THEN** the generated program executes the same tuples, in the same order, as the same rule compiled with `--no-indexed-joins`

#### Scenario: Either binding direction
- **WHEN** the conjunct is written `R(b, a)` instead of `R(a, b)`
- **THEN** the pass reads rows at the matching end and the tuple order still matches the product

### Requirement: Disjunctive pair passes plan a union of branches
For a pair handler whose only planned predicate is a disjunction in which every branch has its own plan (binding identity `x == y`, an equality key, or relation rows), the cpp-entt backend SHALL gather candidates from each branch, remove duplicate tuples, sort them into left-binding-major creation order, and check each against the full `where:` clause. The pass SHALL execute exactly the tuples the directed-product pass would execute, in the same order.

#### Scenario: Identity or relation
- **WHEN** a pair rule's `where:` is `tile == heart or Reach(heart, tile)`
- **THEN** the pass visits the heart's own tile and its `Reach` rows only, and executes the same tuples in the same order as the product

#### Scenario: Tuple in both branches runs once
- **WHEN** a tuple satisfies both branches of the disjunction
- **THEN** the pass executes it once

### Requirement: Ranged cell bindings plan grid region passes
When one binding of a pair handler requires a trait whose integer `let` fields are ranged (`in range(...)`) with a range bound that is fixed per owning entity, such as `voxel.Cell.x/y/z` per `volume`, the cpp-entt backend SHALL keep a dense slot index for that trait over its ranged fields. When the `where:` clause, after inlining pure functions, bounds those fields by values of the other binding (with `<=`, `<`, `>=`, `>` comparisons, or a squared-distance bound from a point), the pass SHALL visit only the slots inside the bounds. Every candidate SHALL still be checked against the full `where:` clause. The pass SHALL execute exactly the tuples the directed-product pass would execute, in the same left-binding-major creation order. The index SHALL follow trait addition, removal and commit like other derived indexes, and SHALL be rebuilt after world restore.

#### Scenario: Rectangle designation
- **WHEN** a pair rule pairs a selector with `voxel.Cell` cells and its `where:` calls a pure function testing `lo.x <= cell.x and cell.x <= hi.x` and the same for `z`
- **THEN** the pass visits only cells inside that rectangle and executes the same tuples, in the same order, as the product

#### Scenario: Sight radius
- **WHEN** a pair rule's `where:` bounds the squared distance from a unit's position to a cell's center by 36.0
- **THEN** the pass visits only cells whose slots lie within the radius' bounding square

### Requirement: Index structures are fixed at compile time
The cpp-entt backend SHALL choose each persistent pair-binding index's structure at compile time, from the facts semantic analysis records about the pass, without author annotations. It SHALL NOT switch between structures at runtime. Runtime values SHALL only size the chosen structure.

#### Scenario: Ranged coordinates get a dense index
- **WHEN** a pair rule equates `cell[Cell].x`, `.y` and `.z` with group values, and `Cell.x`, `.y` and `.z` are `let` fields declared in range of their volume
- **THEN** the backend indexes the cells densely within each volume and emits no diagnostic for that rule

#### Scenario: A full voxel world indexes compactly
- **WHEN** the 196,608-cell robot sandbox has built every binding index its rules use
- **THEN** all binding indexes together occupy at most 16 MB

### Requirement: Equality key parts are addressed by their value domain
For an equality join, the cpp-entt backend SHALL address each key part by the value domain analysis records for it. An `enum` or `bool` is addressed directly over the type's values, an `entity_id` by entity index, and an `int` `let` field declared `in range(...)` against a container densely within each container. Any other `int` is hashed, and the backend SHALL then emit an informational diagnostic that names the rule and the key part and says a declared range would allow dense addressing.

#### Scenario: An unranged int key is hashed and reported
- **WHEN** a pair rule's equality key is an `int` `let` field with no declared range
- **THEN** the backend hashes that key and emits an informational diagnostic naming the rule and the field

### Requirement: Static spatial indexes share one store
Spatial indexes over static members whose bounds come from the same code SHALL share one store when their member archetypes can overlap. Each index SHALL still offer only its own members.

#### Scenario: Same-shaped spatial indexes share a store
- **WHEN** three pair rules index solid cells, all cells and bedrock cells through the same box-collider bounds
- **THEN** one static store holds each cell once, and each rule sees only its own members

#### Scenario: Mixed collider sizes are indexed exactly
- **WHEN** a level's static walls range from 0.5 to 29.5 units long and a body's pass queries them
- **THEN** every wall overlapping the query is a candidate exactly as without an index

### Requirement: Forced index alternatives agree
Every index choice SHALL keep the results, candidate order and handler effects of the unindexed pass. The compiler SHALL offer test-only switches that force each alternative, so the alternatives can be compared.

#### Scenario: Forced alternatives agree
- **WHEN** the same program and inputs run with the chosen structures, with each forced alternative, and without indexes
- **THEN** every observable result is identical

### Requirement: Pass plans are made before code is printed
The cpp-entt backend SHALL decide every access method of a pass before printing its code, from the analysis facts alone. The same decision SHALL be reported by `--report-cost` and `--explain-rule`. Changing only the order in which rules are printed SHALL NOT change any pass's method.

#### Scenario: Report without code generation
- **WHEN** the user runs `--report-cost` on a program
- **THEN** each pass's method is reported, and no C++ is printed

#### Scenario: Plans do not depend on print order
- **WHEN** the same program is compiled twice with its rules in another file order
- **THEN** every pass has the same method in both builds

### Requirement: A joined row pass drops outer rows that no stored relation row can match
When a `where:` conjunct of a two-row join is a positive test `R(x, y)` of a stored or kept relation, one end reads only the outer (driving) row, and the other end reads the inner row, the cpp-entt backend SHALL check that R has a row at the outer end before it searches the inner rows for that outer row. An outer row without such an R row SHALL cost no inner lookup and no derived-relation search. The rows the pass selects, their order and its limits SHALL stay the same.

#### Scenario: Units without work skip their route search
- **WHEN** a pair rule joins `place: Located` with `route: Route` (a `shortest` relation) on `route.from == place.to` and tests `CanWork(place.from, route.to)`, and only one of 64 units has a `CanWork` row
- **THEN** the other 63 units run no route search and check no candidate, and the unit with work still claims its nearest tile

#### Scenario: A derived relation test is not used as a guard
- **WHEN** the tested relation is a `closure` or `shortest` relation
- **THEN** the backend adds no guard for it, because asking whether such a row exists is itself a search

### Requirement: Standalone builds omit proven unreachable drawing rules
For a standalone executable, cpp-entt SHALL omit a drawing rule's C++ body, shader sources, and scheduled or deferred calls when linked-program analysis proves the rule unreachable. Reachability SHALL include supported native producers. Compiler diagnostics and explanations SHALL continue to describe the source rule.

#### Scenario: Rectangles use the shapes module
- **WHEN** a program imports the shapes module and its only reachable drawable entities are rectangles
- **THEN** its generated C++ contains the rectangle renderer and omits the line rule's body, shaders and dispatch entries
- **AND** rendering a frame performs no shader preparation or submission for the line rule

#### Scenario: A line can appear after startup
- **WHEN** a line can be created by a reachable spawn or a contracted external handler after the first frame
- **THEN** the line rule is retained and draws eligible lines in the specified order in each selected viewport

#### Scenario: Diagnostics and alternate schedules
- **WHEN** the compiler explains an unreachable drawing rule or generates tracing and alternate schedules for the standalone program
- **THEN** the explanation still identifies the rule and its unreachable domain, executable schedules omit its callbacks, and all ordering constraints between surviving handlers remain satisfied

### Requirement: Standalone builds link rendering services according to reachable use
The backend SHALL derive required rendering services from reachable operations and their dependencies. Frame setup, viewport flush, frame completion and resource release SHALL use only the selected services. A flat rectangle-only executable SHALL have no native link dependency on Cactus model, mesh, 3D lighting or voxel services or the raylib model loader. Authors SHALL receive this behavior without feature switches.

#### Scenario: A flat game starts, draws and exits
- **WHEN** a standalone game with a flat camera, colored rectangles and keyboard input uses no 3D services
- **THEN** its Release link map excludes the model loader and the Cactus model and voxel implementations, and its render lifecycle performs no work on 3D queues or caches

#### Scenario: A required 3D service stays available
- **WHEN** a reachable operation can submit an animated model, lit mesh or voxel surface, including one created after startup
- **THEN** its required services and dependencies are available from the first use through shutdown, with the established viewport order, visible output and resource lifetime

#### Scenario: Supported host entry points remain usable
- **WHEN** a supported native host creates or modifies entities through its existing integration contract, or an external adapter captures and restores a world
- **THEN** rendering permitted by that contract remains available, and the existing schema, snapshot and restore interfaces continue to work

### Requirement: The world digest includes relation rows
When the world digest is enabled it SHALL include the rows of every stored and kept relation in row position order, with each end and each field value. Derived relations SHALL NOT be included.

#### Scenario: A row order difference changes the digest
- **WHEN** two runs end with the same entities and the same kept rows in different position orders
- **THEN** their world digests differ

### Requirement: Differential builds apply host edits as host-clock activations
In a build with the reference comparison enabled, the cpp-entt backend SHALL generate an entry point that applies a host edit given by names, creation ranks and values. It SHALL run the edit as one host-clock activation: its commands in the given order as the first commit round, then the commit, lifecycle delivery and cascade of a handler's commands, then the host drain's delayed entries. Builds without the reference comparison SHALL contain none of this code.

#### Scenario: A host add fires its trigger natively
- **WHEN** the harness applies a host edit that adds a watched trait to an entity in a differential build
- **THEN** the `on added` handler runs in that activation, and the world dump equals the interpreter's after the same edit

#### Scenario: A stale rank stays stale
- **WHEN** a host edit sets an `entity_id` field to the creation rank of a destroyed entity
- **THEN** the native field holds a handle that is not valid, and the dump writes that rank marked stale

### Requirement: The differential dump writes asset handles by name
In a build for the differential comparison, the generated world visit SHALL write an asset-handle field as the canonical name of the `asset` declaration its number stands for, and number 0 as `none`, using a table generated from the program's asset declarations. The world digest SHALL be unchanged, and builds outside the differential comparison SHALL NOT contain this table.

#### Scenario: A texture field is dumped by name
- **WHEN** a differential build dumps an entity whose texture field holds the handle of `asset game.Ground`
- **THEN** the dump writes `asset game.Ground`

#### Scenario: A release build has no name table
- **WHEN** the same program is built without the differential comparison
- **THEN** the generated code does not contain the table that the dump reads

### Requirement: A host edit follows state and range rules
In a build with the reference comparison enabled, the `add` and `remove` commands of a host edit SHALL follow the same state transition rules and the same range checks as a handler's commands.

#### Scenario: A host edit keeps one variant
- **WHEN** a host edit adds `EnemyMode.Chasing` to an entity in `Idle`
- **THEN** the entity carries `Chasing` and no other variant, and the triggers of a handler's transition fire

#### Scenario: A host edit out of range does nothing
- **WHEN** a host edit adds a ranged trait with a value outside its range
- **THEN** the entity is unchanged and the runtime reports the range fault
