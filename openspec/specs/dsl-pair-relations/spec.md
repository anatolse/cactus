# dsl-pair-relations Specification

## Purpose
Define the DSL surface, semantics, and validation rules for binary pair-relation domains in regular rules: the `pairs:` clause, pair bindings as entity identifiers and trait namespaces, directed and finite pair relation semantics, deterministic membership snapshots, read-only durable trait access through pair bindings, explicit-target-only handler behavior, and the one-node execution-graph shape of a pair handler.

## Requirements

### Requirement: Regular rules support a binary pair domain
A regular rule SHALL accept exactly two ordered, uniquely named bindings in `pairs:`. Entity bindings select one or more traits by qualified name with optional aliases. A relation-row binding selects one unaliased relation. An explicit cell binding uses `name in T`. Two cell bindings SHALL follow the bounded, same-trait and same-carrier rules of `dsl-trait-dimensions`.

#### Scenario: Available pair domains
- **WHEN** a pair domain is validated
- **THEN** each entity binding has at least one positive trait entry and the pair contains at most one relation-row binding
- **AND** `order by:` is allowed, while a rule-level `each:`, rule-level `without:`, or use on an extern rule is rejected

#### Scenario: Two-binding pair rule is accepted
- **WHEN** `DetectContacts` declares `pairs:` bindings `body` and `wall`, each with at least one declared trait
- **THEN** the rule has a binary pair domain in source binding order

#### Scenario: Pair and unary domains cannot be mixed
- **WHEN** one rule declares both `pairs:` and `each:`
- **THEN** semantic analysis reports that a rule must choose one execution domain

#### Scenario: Pair domain requires exactly two non-empty bindings
- **WHEN** a `pairs:` block has one or three bindings, or a binding has no trait entries
- **THEN** compilation reports an invalid pair domain

#### Scenario: Pairs rule may declare order by
- **WHEN** a `pairs:` rule also declares an `order by:` block
- **THEN** semantic analysis accepts the combination, unlike `each:` or `without:` combined with `pairs:`

#### Scenario: Row binding next to an entity binding
- **WHEN** a `pairs:` block declares `w: Walker` and `r: Route`, where `Route` is a relation
- **THEN** `w` is an entity binding and `r` is a row binding

#### Scenario: Relation mixed with traits in one binding
- **WHEN** a binding lists `Route` and `Tile`, where `Route` is a relation
- **THEN** the compiler reports that a row binding has exactly one relation entry

#### Scenario: Two carrier bindings of a dimensioned trait
- **WHEN** a rule declares `a: Stock` and `b: Stock`
- **THEN** a and b range over carrier entities and use ordinary entity-pair rules
- **AND** replacing them with `a in Stock` and `b in Stock` requires a bounded cell-pair predicate

### Requirement: Pair bindings are entity identifiers and trait namespaces
Each entity binding SHALL have type `entity_id` and SHALL select the traits listed under it. A row binding SHALL follow `dsl-relations` instead. `binding[Trait].field` SHALL access an unaliased selected trait, and `binding[module_alias.Trait].field` SHALL keep the imported qualification. The brackets SHALL contain exactly one trait reference, and it SHALL be a trait selected under that binding. A trait selected with `as alias` SHALL be accessed by the bare alias, `alias.field`, with no binding prefix. Aliases SHALL share one scope per rule: an alias name SHALL be unique across all bindings of the rule and SHALL NOT equal a binding name. An alias SHALL be visible wherever its binding is visible, so an alias of a binding that `reduce per` eliminates is not visible in the reduced handler.

#### Scenario: Binding is used as an entity target
- **WHEN** a pair handler executes `emit Contact to body`
- **THEN** `body` type-checks as the current tuple's left `entity_id`

#### Scenario: Unaliased trait is accessed through brackets
- **WHEN** binding `body` selects `Collider` and the handler reads `body[Collider].mask`
- **THEN** the access resolves to the `Collider` trait on `body`

#### Scenario: Qualified imported trait is accessed through a binding
- **WHEN** binding `body` selects `tf.WorldTransform` and the handler reads `body[tf.WorldTransform].position`
- **THEN** the access resolves to the canonical imported WorldTransform trait on `body`

#### Scenario: Binding-local alias shortens access
- **WHEN** binding `body` selects `tf.WorldTransform as transform`
- **THEN** `transform.position` resolves to that selected trait on `body`

#### Scenario: Unselected trait in brackets is rejected
- **WHEN** binding `body` selects only `Collider` and the handler reads `body[Health].hp`
- **THEN** semantic analysis reports that `body` does not select `Health`

#### Scenario: Duplicate alias across bindings is rejected
- **WHEN** binding `body` selects `tv.WorldTransform as transform` and binding `wall` also selects `tv.WorldTransform as transform`
- **THEN** semantic analysis reports that alias `transform` is declared twice in the rule

#### Scenario: Alias equal to a binding name is rejected
- **WHEN** binding `wall` selects `Collider as body`, and the rule also has a binding named `body`
- **THEN** semantic analysis reports that alias `body` clashes with a binding name

#### Scenario: Eliminated binding's alias is not visible after reduce
- **WHEN** a rule declares `reduce per team:` over bindings `team` and `player`, `player` selects `Score as score`, and the handler reads `score.points`
- **THEN** semantic analysis reports that `score` is not available in the reduced handler

### Requirement: Pair relation semantics are directed and finite
For bindings A and B, a pair handler SHALL execute over the directed Cartesian product of the live entities satisfying A and the live entities satisfying B. Self-pairs and reverse-role tuples SHALL be included when membership permits, unless excluded by `where:` or by a handler `if`/`return`. Handler `if` statements SHALL retain ordinary imperative semantics and, together with `where:` predicates, SHALL be the authored mechanisms for rejecting tuples. A `return` statement SHALL be an equally valid authored rejection mechanism and SHALL end only the current tuple's invocation — it SHALL NOT abort the remaining tuples in the pass.

#### Scenario: Same relation includes directed tuples
- **WHEN** both bindings select the same two entities `a` and `b`
- **THEN** the relation contains `(a,a)`, `(a,b)`, `(b,a)`, and `(b,b)`

#### Scenario: Imperative condition rejects a tuple
- **WHEN** the handler begins with `if body != wall:`
- **THEN** self-pair bodies do not execute while relation construction remains unchanged

#### Scenario: Early return rejects only the current tuple
- **WHEN** the handler begins with `if a == b: return` and the pass includes self-pairs interleaved with non-self-pairs
- **THEN** each self-pair tuple's invocation ends at the `return` while every other tuple in the pass still executes its full body

#### Scenario: where: rejects a tuple before the handler body runs
- **WHEN** a pair rule declares `where: a != b`
- **THEN** self-pair tuples are absent from the pass and never begin their handler body invocation

### Requirement: where: composes with the pair snapshot
`where:` predicates on a pair rule SHALL be evaluated per tuple, after the pair membership snapshot is taken and before that tuple's handler body executes, against the bindings' already-snapshotted values. `where:` SHALL only remove tuples from the directed Cartesian product described above; it SHALL NOT add tuples, and it SHALL NOT be re-evaluated mid-pass as a result of mutations, projections, or buffered structural commands performed by earlier tuples in the same pass. Left-binding-major tuple order is unaffected by which tuples `where:` subsequently rejects.

#### Scenario: where: does not reorder the remaining tuples
- **WHEN** a pair rule's `where:` predicate rejects some tuples from a left-binding-major snapshot ordering `(a,x), (a,y), (b,x), (b,y)`
- **THEN** the tuples that remain still execute in that same relative order

#### Scenario: where: cannot expand the pass
- **WHEN** an earlier tuple's invocation performs a mutation that would make a later tuple newly satisfy a `where:` predicate it previously failed
- **THEN** that later tuple's membership for the current pass is unaffected

### Requirement: Pair passes use deterministic membership snapshots
Before executing tuple bodies, the runtime SHALL snapshot both binding memberships in stable entity-creation order and SHALL iterate their product left-binding-major. Membership SHALL remain fixed for the complete handler pass; component values need not be copied. Projected traits and buffered structural commands produced during the pass SHALL NOT add or remove tuples from that pass.

#### Scenario: Left-binding-major order is stable
- **WHEN** left snapshot is `[a,b]` and right snapshot is `[x,y]`
- **THEN** tuple order is `(a,x)`, `(a,y)`, `(b,x)`, `(b,y)`

#### Scenario: Projection does not expand current pass
- **WHEN** an early tuple projects a trait required by one pair binding onto another entity
- **THEN** that entity is not added to the already-snapshotted pass

#### Scenario: Buffered removal does not shrink current pass
- **WHEN** an early tuple queues removal of a required trait from an entity appearing in later tuples
- **THEN** later snapshotted tuples still execute and the removal becomes visible only at activation commit

### Requirement: Pair-bound durable trait access is read-only
Pair handlers SHALL permit reads of selected durable traits. Assignment and compound assignment to them SHALL be rejected, UNLESS the binding is named by a `per` part of a `limit:` clause (`dsl-rule-limit`) whose count the compiler proves equal to `1`. Then the named bindings become writable, through `binding[Trait].field` and the bare aliases of their traits. All other bindings, and every row binding, remain read-only. Selection itself SHALL NOT count as a trait read.

#### Scenario: Pair trait field read is accepted
- **WHEN** a condition reads `body[Collider].mask` and `wall[Collider].layer`
- **THEN** both bracketed reads are accepted and inferred

#### Scenario: Pair trait field mutation is rejected
- **WHEN** a pair handler assigns `body[Transform].x += 1.0`
- **THEN** semantic analysis reports that pair-bound durable traits are read-only

#### Scenario: Mutation through a read-only alias is rejected
- **WHEN** binding `body` selects `Transform as pose`, and a pair handler assigns `pose.x += 1.0` with no `limit:` on `body`
- **THEN** semantic analysis reports that pair-bound durable traits are read-only

#### Scenario: Trait match cannot bypass read-only access
- **WHEN** a pair handler has `match body:` with an arm `Armor as armor =>`, and assigns `armor.value = 0` in it
- **THEN** semantic analysis reports that the alias is read-only in a pair handler

#### Scenario: Mutation through a provably-one-per-binding is accepted
- **WHEN** a rule declares `limit: 1 per actor` and a handler assigns `actor[KinematicActor].ground_surface = top`
- **THEN** semantic analysis accepts the mutation

#### Scenario: Alias write through a provably-one-per-binding is accepted
- **WHEN** a rule declares `limit: 1 per actor`, `actor` selects `KinematicActor as kinematic`, and a handler assigns `kinematic.grounded = true`
- **THEN** semantic analysis accepts the mutation

#### Scenario: The non-limited binding remains read-only under a per-binding limit
- **WHEN** a rule declares `limit: 1 per actor` with bindings `actor` and `surface`, and a handler assigns to `surface`
- **THEN** semantic analysis rejects the mutation, since `surface` is not the limited binding

#### Scenario: Mutation is rejected when the limit is not provably one
- **WHEN** a rule declares `limit: 2 per actor` and a handler assigns to `actor`
- **THEN** semantic analysis rejects the mutation, since `2` does not prove at most one tuple per `actor`

#### Scenario: Both bindings are writable under a two-sided limit of one
- **WHEN** a rule declares `limit: 1 per robot, 1 per task` and a handler assigns to fields of both `robot` and `task`
- **THEN** semantic analysis accepts both mutations

### Requirement: Pair handlers require explicit entity targets
A pair handler SHALL have no implicit current entity. `self` and statement forms that default to `self` SHALL be rejected. Explicit-target event emission, projection, add, remove, destroy, and spawn operations SHALL remain available subject to their ordinary typing, total-handle, buffering, and contract rules. Untargeted event emission SHALL remain a broadcast occurrence.

#### Scenario: Explicit-target projection is accepted
- **WHEN** a pair handler executes `project GroundContact to body`
- **THEN** the projection targets the tuple's `body` entity

#### Scenario: Implicit destroy is rejected
- **WHEN** a pair handler contains bare `destroy`
- **THEN** semantic analysis reports that pair handlers require an explicit target

#### Scenario: Untargeted event remains valid
- **WHEN** a pair handler emits an event without `to`
- **THEN** one broadcast occurrence is emitted for that tuple

### Requirement: One pair handler is one execution-graph node
A pair handler SHALL produce one static handler execution-graph node identified by its rule and trigger. Runtime tuples SHALL be invocations within that node and MUST NOT become graph nodes. The complete tuple pass SHALL finish before the dispatcher advances to another handler node or drains events emitted by the activation.

#### Scenario: Many tuples retain one node
- **WHEN** `DetectContacts.fixed_tick` executes for three body-wall tuples
- **THEN** the execution graph still contains one `DetectContacts.fixed_tick` node

#### Scenario: Emitted events wait for pass completion
- **WHEN** several tuples emit Contact occurrences
- **THEN** the complete pair pass finishes before the activation event cascade delivers those occurrences

### Requirement: Compact pair binding trait lists
Each binding inside `pairs:` SHALL accept `binding: TraitA, TraitB as alias` as an equivalent spelling of its existing indented positive trait list. Inline and block bindings SHALL preserve qualified references, rule-scoped aliases, and source order, and SHALL coexist in the same pair declaration. Each binding SHALL contain at least one trait; the domain SHALL still contain exactly two ordered, uniquely named bindings. An inline binding SHALL NOT have a block continuation.

#### Scenario: Compact aliases retain their binding namespace
- **WHEN** a binding declares `body: Health as health, tf.WorldTransform as pose`
- **THEN** `health.current` and `pose.position` resolve as they do for the equivalent block declaration

#### Scenario: Inline product retains deterministic behavior
- **WHEN** a compact pair domain selects the same entities as its block-form equivalent
- **THEN** both retain directed self/reverse tuples, stable membership snapshots, tuple order, access restrictions, and acceleration eligibility

#### Scenario: Compact cardinality errors remain errors
- **WHEN** a compact `pairs:` declaration has one or three bindings, duplicate binding names, or an empty binding
- **THEN** compilation rejects it under the existing pair-domain rules

#### Scenario: Extern compact pairs remain rejected
- **WHEN** an extern rule declares compact pair bindings
- **THEN** compilation rejects the pair domain and continues reporting later diagnostics

### Requirement: Dotted pair-binding access is rejected with a rename diagnostic
A member path that starts with a pair binding and continues with a trait selected under it, written with dots (`body.Collider.mask`, `body.tf.WorldTransform.position`), SHALL be a compile error whose diagnostic names the bracketed replacement (`body[Collider].mask`). A member path that starts with a pair binding and continues with one of its aliases (`body.pose.position`) SHALL be a compile error whose diagnostic says that aliases are written bare (`pose.position`). Each such access SHALL be reported once, in handler bodies and in every rule clause, and analysis SHALL continue as if the replacement had been written.

#### Scenario: Dotted unaliased access names the bracket form
- **WHEN** a pair handler reads `body.Collider.mask`
- **THEN** compilation reports one error that says to use `body[Collider].mask`

#### Scenario: Dotted imported access names the bracket form
- **WHEN** a pair rule's `where:` reads `body.tf.WorldTransform.position`
- **THEN** compilation reports one error that says to use `body[tf.WorldTransform].position`

#### Scenario: Binding-prefixed alias names the bare form
- **WHEN** binding `body` selects `tf.WorldTransform as pose` and a handler reads `body.pose.position`
- **THEN** compilation reports one error that says aliases are written bare, as `pose.position`

#### Scenario: Alias in brackets is rejected
- **WHEN** binding `body` selects `tf.WorldTransform as pose` and a handler reads `body[pose].position`
- **THEN** compilation reports that `pose` is an alias and says to use `pose.position`

### Requirement: A pair binding may exclude traits
A block-form entity binding inside `pairs:` SHALL accept, after its positive trait entries, one line `without:` followed by one or more dotted trait names separated by commas. The binding SHALL then select exactly the entities that carry every positive trait of the binding and none of the excluded traits, in the same membership snapshot and creation order as before. An excluded name MAY be a trait, a state, or a state variant, with the meaning of the unary `without:` clause.

An excluded trait SHALL NOT be readable through the binding and SHALL NOT take an alias. The following SHALL each be a source-located error: `without:` on a row binding; `without:` in the compact inline binding form, with help that names the block form; a second `without:` line in one binding; a trait that is both required and excluded by the same binding; an alias on an excluded trait.

The exclusion SHALL be part of the rule's domain for every analysis that reads domains: a pair binding whose `without:` excludes no reachable archetype that matches its positive traits SHALL be rejected as a unary `without:` that excludes nothing is; a binding that no reachable archetype matches SHALL be reported as a rule that never runs; `without: S.X` on a binding SHALL narrow the possible sources of an `add S.V` that acts on that binding as the unary clause does; and a keep rule whose binding excludes a kept trait SHALL depend on that trait's keeper.

Exclusion SHALL NOT change tuple order, the access rules of the binding, or which predicates are eligible for acceleration.

#### Scenario: Excluding a marker
- **WHEN** a pair rule binds `a: Unit` and `m: Unit` with `without: Shielded` under `m`, with `where: a != m` and `keep Targeted on m`
- **THEN** exactly the units without `Shielded` that have another unit carry `Targeted`

#### Scenario: Excluding a state variant
- **WHEN** a binding lists `Guard` and `without: Alert.Asleep`
- **THEN** guards in every other variant, and guards without `Alert`, are selected

#### Scenario: Membership follows commits
- **WHEN** an entity gains `Shielded` by a command in one activation
- **THEN** it leaves the binding's membership from the next pass after the commit, not during the pass in progress

#### Scenario: Exclusion that excludes nothing
- **WHEN** no reachable archetype carries both `Unit` and `Frozen` and a binding lists `Unit` with `without: Frozen`
- **THEN** the compiler reports an error naming `Frozen` as an exclusion that excludes nothing

#### Scenario: Reading an excluded trait
- **WHEN** the rule reads `m[Shielded].power`
- **THEN** the compiler reports an error saying `m` excludes `Shielded`

#### Scenario: Inline form
- **WHEN** a binding is written `m: Unit without: Shielded` on one line
- **THEN** the compiler reports an error whose help shows the block form

#### Scenario: Row binding
- **WHEN** a row binding `r: Claim` is followed by `without: Done`
- **THEN** the compiler reports an error saying a row binding selects rows, not entities

#### Scenario: Keep dependency through exclusion
- **WHEN** rule `AFact` keeps `A` and a keep rule's pair binding lists `without: A`
- **THEN** that rule depends on `AFact`, and a cycle through it is reported like any keep cycle

### Requirement: A pair handler matches on bindings without writing
A pair handler MAY use a binding as the subject of a trait match, also for traits that the binding does not select. In a pair handler, every alias of a trait match or a state match SHALL be read-only, whatever entity its subject names and whether or not a binding is writable. The error SHALL name the alias and say to use `binding[Trait].field` on a writable binding, a named entity, or `set`.

#### Scenario: A match reads an optional trait
- **WHEN** a pair handler has `match body:` with an arm `Armor as armor =>` that reads `armor.value`, and `body` does not select `Armor`
- **THEN** it compiles, and the arm runs only for the rows whose `body` carries `Armor`

#### Scenario: A local cannot bypass read-only access
- **WHEN** a pair handler has `let it: entity_id = body`, matches `it`, and assigns to a field of the arm's alias
- **THEN** semantic analysis reports the same error

#### Scenario: A writable binding
- **WHEN** a rule has `limit: 1 per actor`, and its handler assigns to a field through the alias of a `match actor:` arm
- **THEN** semantic analysis reports the same error, and `actor[Actor].field = ...` compiles
