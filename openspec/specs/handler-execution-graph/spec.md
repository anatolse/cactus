# handler-execution-graph Specification

## Purpose
Define canonical handler execution-graph nodes and the deterministic dependency, event-flow, phase, conflict, and commit edges backends use to schedule handlers.

## Requirements

### Requirement: Canonical handler graph nodes
The compiler SHALL produce one execution-graph node per handler with canonical identity composed from module, owning rule, and resolved trigger. A rule MUST NOT declare more than one handler for the same trigger.

#### Scenario: Separate rule handlers become separate nodes
- **WHEN** Player declares `on fixed_tick` and `on Damaged`
- **THEN** the graph contains distinct Player.fixed_tick and Player.Damaged nodes

#### Scenario: Duplicate trigger is rejected
- **WHEN** one rule declares two handlers for fixed_tick
- **THEN** semantic analysis reports a duplicate handler trigger

### Requirement: Relation cardinality does not multiply graph nodes
A selectionless, unary, or pair handler SHALL each occupy one canonical execution-graph node. Runtime entities and pair tuples SHALL execute within that node and MUST NOT alter canonical identity or create dynamic graph nodes.

#### Scenario: Pair tuple count is graph-independent
- **WHEN** a pair handler's snapshots produce one thousand tuples
- **THEN** the graph contains one node for that rule and trigger

### Requirement: Phase and event flow edges
The graph SHALL include phase barrier edges from upstream phase completion to downstream phase handlers and event-flow edges from a handler that may emit an event to every handler consuming that event. Event-handler nodes SHALL be activated per event occurrence within the current activation along immediate edges, and in a later activation along delayed edges, as defined by "Every event cycle passes through a delay".

#### Scenario: Event producer activates consumers
- **WHEN** NativeMovement declares `emits: EntityMoved` and Player handles EntityMoved
- **THEN** the graph records an event-flow edge from NativeMovement.fixed_tick to Player.EntityMoved

#### Scenario: Fixed barrier covers all repetitions
- **WHEN** tick follows fixed_tick
- **THEN** tick handler nodes depend on completion of the entire fixed_tick repetition batch

### Requirement: Event-flow edges are recipient-independent
The graph SHALL connect an event producer to every consumer of that event regardless of whether a runtime occurrence is broadcast or targeted. Recipient-aware relation restriction SHALL occur during delivery without changing the static event-flow graph.

#### Scenario: Targeted occurrence uses existing event edge
- **WHEN** DetectContacts may emit Contact to a body and ResolveContact consumes Contact
- **THEN** one static event-flow edge connects the handlers and runtime routing selects the recipient

### Requirement: Pair contracts participate in conservative conflicts
Graph conflict construction SHALL use the conservative trait-field reads, durable writes, projected outputs, commands, and effects inferred for pair handlers. Binding-qualified reads SHALL be retained as provenance but SHALL NOT weaken correctness by removing conservative conflicts.

#### Scenario: Pair reader follows unary writer
- **WHEN** a unary handler writes Transform and a pair handler reads Transform on either binding in the same activation
- **THEN** the graph adds the same writer-before-reader dependency required for unary consumers

#### Scenario: Pair reader of another field does not conflict
- **WHEN** a unary handler writes only `Collider.mask` and a pair handler reads only `Collider.radius` in the same activation
- **THEN** no data conflict edge is added between them

### Requirement: Explicit handler ordering
A handler SHALL accept an optional leading `after:` block naming canonical or qualified handler nodes. The referenced node MUST be eligible under the same trigger or activation context. Existing rule-level `after:` SHALL remain compatibility shorthand that creates edges only between matching triggers on the referenced and dependent rules.

#### Scenario: Handler-level edge resolves
- **WHEN** `SpriteRenderer.render` declares after `TransformInterpolation.render`
- **THEN** the graph records that explicit handler edge

#### Scenario: Rule shorthand applies to matching phase
- **WHEN** rule B is after rule A and both have tick and Damaged handlers
- **THEN** B.tick follows A.tick and B.Damaged follows A.Damaged without adding cross-trigger edges

### Requirement: Graph validation and deterministic execution
The compiler SHALL reject cycles in the phase graph and in each handler scheduling graph after combining explicit ordering and contract-conflict edges, and SHALL report a handler-level cycle path. Event-flow and lifecycle edges SHALL be validated separately and MAY be cyclic, because every such cycle passes through a delayed edge. A sequential backend SHALL use a stable topological order whose ties do not depend on declaration order, link order or source position; a parallel backend MAY execute nodes in the same dependency level concurrently while preserving activation commit semantics.

#### Scenario: Handler cycle is diagnosed
- **WHEN** combined ordering creates A.tick -> B.tick -> A.tick
- **THEN** semantic analysis reports the canonical handler cycle

#### Scenario: Event feedback is not a scheduling cycle
- **WHEN** an A consumer may emit B and a B consumer may emit A
- **THEN** semantic analysis accepts the event-flow cycle, and both edges of the cycle are delayed

#### Scenario: Independent nodes remain parallelizable
- **WHEN** two nodes have no dependency or conflict edge
- **THEN** the graph preserves them in the same executable dependency level

### Requirement: An activation denotes a trace
The meaning of one activation SHALL be defined independently of any backend's handler order. Each handler run is a step. Two handlers *commute* when neither writes a trait field the other reads or writes, they share no observable effect domain, and they do not both append to one event queue or one structural command list in an order that a later reader can observe; otherwise they *depend*. For every pair of co-eligible handlers that depend, the graph SHALL hold a schedule edge between them.

The result of an activation SHALL be the result of running its handlers in any order that respects the schedule edges (a linear extension). Every such order SHALL give the same world, the same queued events and commands, and the same effect calls. This holds for each set of handlers dispatched together: the phase handlers of an activation, the consumers of one event occurrence, and the lifecycle consumers of one commit round. The stable topological order is one linear extension; a backend SHALL NOT rely on any property of it that other linear extensions lack.

#### Scenario: Commuting handlers give one result in either order
- **WHEN** two `tick` handlers write disjoint traits and read nothing the other writes
- **THEN** the graph holds no edge between them, and running either first gives the same world

#### Scenario: Every linear extension gives the same world
- **WHEN** an activation's handlers admit several orders that respect its schedule edges
- **THEN** running the activation in each of those orders, from the same initial world, gives identical worlds, queued events and commands

#### Scenario: The stable order is not special
- **WHEN** a backend runs an activation in a linear extension other than the stable topological order
- **THEN** the result is the same as with the stable topological order

### Requirement: Dependency levels are the canonical form of the trace
For each activation, dependency level 0 SHALL contain the handlers with no incoming schedule edge, and level k SHALL contain the handlers whose longest incoming path of schedule edges has length k. Every schedule edge SHALL go from a lower level to a higher one, so no two handlers in one level depend. The levels SHALL be determined by the handlers and edges alone, not by declaration order; declaration order MAY only order handlers inside one level for display and for the stable topological order. Running the handlers of one level concurrently, then the next level, SHALL be a correct execution by definition.

#### Scenario: Levels follow the longest path
- **WHEN** an activation has edges A → B and B → C, and handler D has no edges
- **THEN** A and D are in level 0, B is in level 1 and C is in level 2

#### Scenario: Handlers in one level do not depend
- **WHEN** two handlers are in the same dependency level
- **THEN** the graph holds no schedule edge between them in either direction

#### Scenario: Declaration order does not change levels
- **WHEN** the declarations of two rules in one activation are swapped in the source
- **THEN** every handler keeps its dependency level

### Requirement: Every schedule edge carries one reason
Every schedule edge SHALL record exactly one reason for its direction, from this closed set:

- **explicit**: an `after:`, `before:` or group ordering the author wrote;
- **writer before reader**: only one side writes what the other reads;
- **derivation after writers**: a derived trait's computation runs after the handlers that write its inputs;
- **importer before public group**: the direction rule for a handler against a `pub group` of a module it imports.

Every reason SHALL follow from what the definition says. Declaration order, link order and source position SHALL NOT be a reason: a conflict that no reason orients is rejected as "Unorientable conflicts are compile errors" describes. The graph, the module artifact, and the linked program SHALL preserve each edge's reason.

#### Scenario: Explicit order is recorded as explicit
- **WHEN** rule B declares `after: A` and their `tick` handlers conflict
- **THEN** the edge from `A.tick` to `B.tick` records the reason explicit

#### Scenario: One-way data flow is recorded
- **WHEN** one `tick` handler writes `Transform.position` and another only reads it, with no explicit order
- **THEN** the edge records the reason writer before reader

#### Scenario: No edge is ordered by declaration order
- **WHEN** two `tick` handlers both assign `Score.value` and nothing else orders them
- **THEN** no edge is created, and the compiler reports the unorientable conflict naming both handlers

#### Scenario: Reasons survive linking
- **WHEN** a module is compiled to an artifact and linked into a program
- **THEN** each of its schedule edges has the same reason in the linked program as in the module's own graph

### Requirement: Contract conflict edges are oriented only by meaningful rules
Handlers eligible in the same activation SHALL be serialized when they conflict. They conflict on data when one writes a trait field the other reads or writes, unless the two writes commute (see "Commuting writes add no edge"). They conflict on a channel as defined in "Channel conflicts". Two handlers conflict on a trait only when their field accesses to it overlap; an access that covers all fields of a trait overlaps every field of it. A projected output SHALL keep producing a conflict with a handler that selects or reads the projected trait, as before, whatever fields it names, because it can also create the entry with the defaults of the others. Two projected outputs conflict as defined in "Two projections conflict only where their patches can meet". Filters alone SHALL NOT create conflict edges. A data conflict edge SHALL name each overlapping trait and, for each, the overlapping fields or that the overlap covers all fields.

Pair direction SHALL be chosen only by a meaningful orientation, in this order:

1. **Derivation after writers**: a derivation handler runs after the handlers that write what it derives from.
2. **Explicit order**: handler, rule or group `after:`/`before:` edges, directly or transitively.
3. **Importer before public group**: when exactly one handler of the pair is a member of a `pub group` declared in module M and the other handler's module imports M directly or transitively, the direction SHALL be decided against the whole group, so every conflict between that handler and the group's members points the same way: when the handler and the group's members together conflict in both directions, or only through shared effects or channels, the importing module's handler SHALL run first; when only one side writes what the other reads, the writer SHALL run first.
4. **Writer before reader**: when only one handler of the pair writes what the other reads, the writer SHALL run first.

Declaration order, link order and source position SHALL NOT orient a conflict. A conflict that none of these orients SHALL be rejected as described in "Unorientable conflicts are compile errors".

#### Scenario: Writer precedes reader
- **WHEN** one fixed_tick handler writes Transform and another reads Transform with no reverse hazard or explicit order
- **THEN** the graph orders the writer before the reader

#### Scenario: Importing module runs before another module's public group
- **WHEN** a game rule writes `CharacterBody.velocity` in `fixed_tick`, a member of `std.physics.volume`'s `pub group solve` reads and writes `CharacterBody.velocity`, and neither declares an order against the other
- **THEN** the graph orders the game rule's handler before the group member

#### Scenario: The whole group decides the direction
- **WHEN** a game rule writes `CharacterBody.velocity` and reads `WorldTransform.position`, one `solve` member only writes `WorldTransform.position`, and another reads and writes `CharacterBody.velocity`
- **THEN** the graph orders the game rule's handler before both members, with no cycle

#### Scenario: Explicit order overrides the group rule
- **WHEN** the same game rule declares `after: physics.solve`
- **THEN** the graph orders every group member before the game rule's handler

#### Scenario: One-way reader still follows the writer
- **WHEN** a game rule only reads `CharacterBody.grounded` in `fixed_tick` and a member of `solve` writes it
- **THEN** the graph orders the group member before the game rule's handler

#### Scenario: Same-module reciprocal conflict needs an explicit order
- **WHEN** two rules of one module conflict reciprocally, one is a member of that module's `pub group`, and neither declares an order against the other
- **THEN** compilation fails with an unorientable-conflict error naming both handlers

#### Scenario: Independent reads can share a graph level
- **WHEN** two handlers only read disjoint or identical traits and act on no effect domain the other uses
- **THEN** no conflict edge is added between them

#### Scenario: Shared graphics effects need an explicit order
- **WHEN** two render handlers declare `effects: graphics` and nothing orders them
- **THEN** compilation fails with an unorientable-conflict error naming both handlers and the `graphics` domain

#### Scenario: Shared graphics effects follow explicit order
- **WHEN** two render handlers declare `effects: graphics` and one declares `after:` naming the other
- **THEN** the graph records an effect conflict edge in that direction

#### Scenario: Disjoint fields of one trait do not conflict
- **WHEN** in the same activation one handler writes `Match.over`, a second writes `Match.score`, and a third reads `Match.over`
- **THEN** the graph adds exactly one data conflict edge, from the `Match.over` writer to the `Match.over` reader

#### Scenario: Whole-trait access conflicts with every field
- **WHEN** one handler writes `Match.score` and an `extern rule` handler in the same activation lists `Match` under `reads:`
- **THEN** the graph orders the writer before the extern reader

#### Scenario: Edge names overlapping fields
- **WHEN** a handler writes `Match.over` and `Match.score` and another reads only `Match.over`
- **THEN** the conflict edge names `Match` with the field `over` only

#### Scenario: Moving a rule to another file does not change the schedule
- **WHEN** a program compiles, and one of its rules is moved to another module or its imports are reordered without changing any contract or explicit order
- **THEN** the program still compiles and every schedule edge keeps its direction

### Requirement: Commuting writes add no edge
Two handlers' writes to the same trait field SHALL commute when both have kind Accum, or both have kind Join with the same operator. A field on which the two handlers' only accesses are commuting writes SHALL NOT contribute to a data conflict between them. Every other overlap on that field, and every overlap on other fields, SHALL conflict as before.

#### Scenario: Two damage sources share a level
- **WHEN** in one activation handler A runs `h.hp -= burn` and handler B runs `h.hp -= poison`, both Accum, and they share no other conflicting access
- **THEN** no schedule edge connects A and B

#### Scenario: Same Join operator commutes
- **WHEN** handler A runs `actor.grounded = true` and handler B runs `actor.grounded = actor.grounded or touching`
- **THEN** no schedule edge on `Actor.grounded` connects A and B

#### Scenario: Different Join operators conflict
- **WHEN** handler A runs `actor.grounded = false` and handler B runs `actor.grounded = true`, and nothing orders them
- **THEN** compilation fails with an unorientable-conflict error naming `Actor.grounded`, with kinds Join `and` and Join `or`

#### Scenario: Accum against Assign conflicts
- **WHEN** handler A runs `t.x += 1.0` and handler B runs `t.x = 0.0`, and nothing orders them
- **THEN** compilation fails with an unorientable-conflict error naming `T.x`, with kinds Accum and Assign

#### Scenario: Accum writer precedes a reader
- **WHEN** handler A runs `h.hp -= 5` and handler B only reads `h.hp`
- **THEN** the graph orders A before B as writer before reader

#### Scenario: A delta that reads the other's write still conflicts
- **WHEN** handler A runs `p.x += p.v` and handler B runs `p.v = 0.0` and `p.x += 1.0`
- **THEN** `P.x` adds no conflict, and the overlap on `P.v` orders B before A as writer before reader

### Requirement: Channel conflicts
Handlers eligible in the same activation SHALL also conflict through shared channels, using the same orientation rules as data conflicts and recording an edge that names the channel:

- **Commands**: per canonical trait, `add` of a marker trait (a trait with no fields) commutes with another `add` of it, and `remove` commutes with `remove`. `destroy` and `spawn` add no command conflict except on the hierarchy parent as specified below, and as "A row add conflicts with an add of its end trait" and "A range check conflicts with loss of its container" require. `add` of a trait with fields conflicts with another `add` of that trait. `add` and `remove` of one trait conflict. `set` of a trait conflicts with `add` or `remove` of that trait, and with another `set` of it when their patched fields overlap.
- **Hierarchy**: a command *reads the parent links* when it is a `destroy` (its cascade follows them) or an `add` of the trait that supplies the hierarchy's parent link (its cycle check follows them). A command *changes a parent link* when it is an `add` or `remove` of that trait, or a `spawn` that can attach a created entity to an entity outside its tree. Two commands SHALL conflict when one reads the parent links and the other changes one, with two exceptions. A `destroy` and an `add` or `remove` SHALL NOT conflict when both can only target the same single named entity. A `spawn` SHALL conflict only with `destroy`, because no other handler can name the entity it creates. Use the resolved hierarchy trait, including a local `Parent` when it supplies the link. All possible targets of both commands count. An unknown target, an implicit target with no identity information, a binding or `self` cannot establish the exception. This rule applies equally to inferred commands and declared command capabilities.
- **Occurrences**: two handlers P1 and P2 conflict when there is a position (see "Occurrences are delivered in generations"), counted from the position at which P1 and P2 run, where a run reached from P1 and a run reached from P2 do not commute under the data, command and effect rules here. A run is *reached* from P through emitted events, through lifecycle triggers delivered by commands P issues, and transitively through the runs those reach. Two runs of one handler count as two runs. Runs reached through a delayed edge SHALL be treated as sharing one position with every other run reached through a delayed edge from P1 or P2, whatever activation they land in. Positions that a merged delivery can take count too, as "Merged deliveries take part in occurrence conflicts" requires. Two runs of a handler that spawns do not commute, as "Repeated spawns need ordered senders" requires. Runs reached from one handler alone never conflict through this rule, because their order is that handler's production order.
- **Effects**: two handlers that carry the same effect domain conflict when at least one of them acts on it. Two handlers that only observe a domain do not conflict through it.

#### Scenario: Marker adds commute
- **WHEN** two unordered handlers both `add Stunned` and `Stunned` has no fields
- **THEN** no edge connects them through that command

#### Scenario: Add against remove conflicts
- **WHEN** one handler runs `add Stunned` and another `remove Stunned`, and nothing orders them
- **THEN** compilation fails with an unorientable-conflict error naming the `Stunned` commands

#### Scenario: Destroy commutes
- **WHEN** one handler runs `destroy` and another runs `set Health on target:`
- **THEN** no edge connects them through commands

#### Scenario: Disjoint set patches commute
- **WHEN** one handler's `set Health` patches only `hp` and another's patches only `max_hp`
- **THEN** no edge connects them through commands

#### Scenario: Order-insensitive event consumer allows unordered producers
- **WHEN** handlers A and B both emit `Damaged` and the only consumer of `Damaged` runs `h.hp -= amount`
- **THEN** no edge connects A and B through `Damaged`

#### Scenario: Order-sensitive event consumer needs ordered producers
- **WHEN** handlers A and B both emit `Spoke` with no order between them and the consumer of `Spoke` runs `log.last = line`
- **THEN** compilation fails with an unorientable-conflict error naming A, B, `Spoke` and the consumer

#### Scenario: Different events with conflicting consumers need ordered producers
- **WHEN** unordered handlers A and B emit `Hit` and `Heal` to the same entity, the `Hit` handler runs `h.hp = 0` and the `Heal` handler runs `h.hp = 10`
- **THEN** compilation fails with an unorientable-conflict error naming A, B, `Hit`, `Heal` and both consumers

#### Scenario: Consumers at different generations do not race
- **WHEN** unordered handlers A and B emit `E1` and `E2`, the `E1` handler emits `E3`, the `E2` handler runs `h.hp = 10` and the `E3` handler runs `h.hp = 0`
- **THEN** no edge connects A and B through these events, and the program compiles

#### Scenario: Different lifecycle triggers with conflicting consumers need ordered producers
- **WHEN** unordered handlers A and B run `add Burning` and `add Wet` on the same entity, the `on added Burning` handler runs `t.temp = 100.0` and the `on added Wet` handler runs `t.temp = 0.0`
- **THEN** compilation fails with an unorientable-conflict error naming A, B, both triggers and both consumers

#### Scenario: One producer's emissions never race with each other
- **WHEN** one handler emits `Hit` and then `Heal`, the `Hit` handler runs `h.hp = 0` and the `Heal` handler runs `h.hp = 10`
- **THEN** the program compiles and the `Heal` handler's write is the final value

#### Scenario: A same-event chain still conflicts at its deeper generation
- **WHEN** unordered handlers A and B both emit `Ping`, the `Ping` handler only emits `Pong`, and the `Pong` handler runs `log.last = line`
- **THEN** compilation fails with an unorientable-conflict error naming A, B, the `Pong` handler and the path through `Ping` and `Pong`

#### Scenario: Observing effect calls add no edge
- **WHEN** two handlers of one activation both only call `input.pressed`, and nothing else conflicts
- **THEN** no edge connects them

#### Scenario: Observing and acting conflict
- **WHEN** one handler calls `input.pressed(Fire)`, another calls `input.consume(Fire)`, and nothing orders them
- **THEN** compilation fails with an unorientable-conflict error naming both handlers and the `input` domain

#### Scenario: An unordered detach can save a child
- **WHEN** Detach removes Parent from C and DeleteRoot destroys R on the same trigger, R is C's parent and no rule or dependency orders them
- **THEN** compilation fails in either declaration order, naming both handlers, destroy and removal of Parent and suggesting either direction of `after:`

#### Scenario: The author chooses whether to save the child
- **WHEN** Detach and DeleteRoot are the only commands, C starts under R and an explicit order places Detach first
- **THEN** R is destroyed and C survives without Parent
- **AND** reversing the explicit order destroys both R and C

#### Scenario: Both commands name one entity
- **WHEN** two handlers only destroy R and remove Parent from that same named R respectively
- **THEN** the commands alone add no conflict, even if R has children

#### Scenario: Multiple targets defeat the exception
- **WHEN** one handler removes Parent from R and C and another destroys R
- **THEN** the pair conflicts even though one of the removals targets R

#### Scenario: Extern capabilities have unknown recipients
- **WHEN** an external rule can destroy an unspecified entity and another handler can remove the hierarchy parent on the same trigger
- **THEN** their command capabilities conflict even if the second handler names a single entity

#### Scenario: A local trait provides the hierarchy
- **WHEN** a program uses its local Parent for the hierarchy and two handlers destroy R and remove that Parent from C respectively
- **THEN** their commands conflict as they would with std.core.Parent

#### Scenario: The trait has a different identity
- **WHEN** std.core.Parent supplies the hierarchy and one handler removes a different trait also named Parent
- **THEN** the removal adds no hierarchy conflict with a destroy

#### Scenario: Two deletions or two detachments
- **WHEN** the only commands are two destroys or two removals of Parent
- **THEN** the pair adds no command conflict, even for nested subtrees

#### Scenario: Reached consumers can detach and destroy
- **WHEN** two unordered producers emit different events whose consumers run at the same delivery position and issue conflicting destroy and detach commands
- **THEN** the producers conflict through the two deliveries and an unresolved order is a compile error

#### Scenario: Repeated runs can disagree
- **WHEN** unordered producers reach two runs of a single consumer at the same position, and its payload chooses between destroying R and removing Parent from C
- **THEN** those runs require an order between the producers

#### Scenario: The conflict crosses modules
- **WHEN** Detach and DeleteRoot are in different modules, have a common trigger and lack a meaningful order after linking
- **THEN** the final link reports the unresolved hierarchy conflict

#### Scenario: Attaching a child races with destroying its parent
- **WHEN** one handler runs `add Parent to C` with `parent = R`, another destroys R on the same trigger, and nothing orders them
- **THEN** compilation fails in either declaration order, naming both handlers, both commands and the hierarchy trait and suggesting either direction of `after:`

#### Scenario: The author chooses whether the attached child survives
- **WHEN** an explicit order places the attachment of C to R before the destruction of R
- **THEN** R and C are both destroyed
- **AND** reversing the explicit order destroys R and leaves C alive

#### Scenario: Attaching and destroying one entity
- **WHEN** two handlers only destroy R and run `add Parent to R` for that same named R respectively
- **THEN** the commands alone add no conflict

#### Scenario: Spawning an attached child races with destroying its parent
- **WHEN** one handler spawns a template whose body gives its root `Parent`, another handler destroys an entity on the same trigger, and nothing orders them
- **THEN** compilation fails with an unorientable-conflict error naming both handlers

#### Scenario: The spawn block attaches the child
- **WHEN** the template has no `Parent` and the `spawn` block adds `Parent: parent = R`
- **THEN** the `spawn` conflicts with a `destroy` as if the template carried `Parent`

#### Scenario: Spawning a root is free
- **WHEN** one handler spawns a template that names no `Parent`, with or without `children:`, and another destroys entities on the same trigger
- **THEN** no edge connects them through commands

#### Scenario: A spawned child does not disturb other links
- **WHEN** one handler spawns an attached child and another runs `add Parent` or `remove Parent` on an existing entity
- **THEN** no edge connects them through commands

#### Scenario: Attaching two entities to each other
- **WHEN** A and B are roots matched by disjoint selections, one handler runs `add Parent to self` with `parent = B` on A, another runs it with `parent = A` on B, and nothing orders them
- **THEN** compilation fails with an unorientable-conflict error naming both handlers and the hierarchy trait

### Requirement: Own-row accesses on disjoint domains do not conflict
An access is an *own-row access* when a handler of a unary rule reads or writes a trait field through `self` or an `each:` alias, or issues `add`, `remove`, `set` or `destroy` on `self`. Every other access SHALL NOT be an own-row access: a named entity read or write, a read through a link or a relation end, a pair binding, a world query, and a command on any other entity.

The domains of two unary rules SHALL be *disjoint* when no reachable archetype (`archetype-reachability`) carries every trait of both rules' `each:` clauses and none of the traits of their `without:` clauses. Two domains that require different variants of the same state SHALL be disjoint without consulting reachability. A `without:` trait that one of the two handlers projects SHALL NOT count, because the projection can move an entity from one domain to the other between the two runs. `where:` SHALL NOT take part in this test.

When the domains of two handlers' rules are disjoint, a trait field that both handlers touch only through own-row accesses SHALL NOT contribute a data conflict between them, and their own-row commands SHALL NOT contribute a command conflict between them except for the pairs on parent links that “Channel conflicts” orders and the pairs that "A row add conflicts with an add of its end trait" and "A range check conflicts with loss of its container" order. Disjoint selections SHALL NOT suppress those pairs. Every other overlap SHALL conflict as before, and occurrence conflicts SHALL be decided as before. When the domains are not proven disjoint, nothing SHALL change.

#### Scenario: Different archetypes write one field
- **WHEN** `HealHero` over `each: Hero, Health` assigns `h.hp = 10`, `HurtEnemy` over `each: Enemy, Health` assigns `h.hp = 1`, both on `fixed_tick`, and no reachable archetype carries `Hero` and `Enemy`
- **THEN** compilation succeeds and no schedule edge connects the two handlers

#### Scenario: Variants of one state
- **WHEN** three rules over `Alert.Calm`, `Alert.Curious` and `Alert.Hunting` each run `add Alert.<another variant>` on `self` and write fields of their own variant
- **THEN** compilation needs no `after:` between them

#### Scenario: Without proves the split
- **WHEN** one rule declares `each: Unit` with `without: Frozen` and another declares `each: Unit, Frozen`, and both assign `Unit.speed`
- **THEN** no conflict is reported between them

#### Scenario: An archetype carries both
- **WHEN** an entity or template of the program carries `Hero` and `Enemy` together
- **THEN** the unorientable-conflict error on `Health.hp` is reported as before

#### Scenario: A read through another route
- **WHEN** the domains are disjoint but one handler also reads `Boss[Health].hp` by name
- **THEN** the overlap on `Health.hp` conflicts as before

#### Scenario: Observable order still conflicts
- **WHEN** two handlers over disjoint domains each run `add Marked` on `self`, and an `on added Marked` handler assigns one shared field from the entity that fired it
- **THEN** the occurrence conflict is reported as before

#### Scenario: Both linearizations agree
- **WHEN** a program accepted by this requirement is run with the two handlers in either order
- **THEN** the resulting world is the same

#### Scenario: A projected trait proves no split
- **WHEN** `Make` with `each: Node` and `without: Mark` runs `project Mark`, and `Read` with `each: Mark as m` reads `m.glow` in the same phase, with no explicit order
- **THEN** `Make` runs before `Read`, in either order of their declarations

#### Scenario: A cascade reaches a different selection
- **WHEN** DeleteRoot destroys `self` on Root and Detach removes Parent from `self` on Child, the selections are disjoint and neither handler has an ordering reason
- **THEN** the compiler reports the same unresolved command conflict as for named targets

#### Scenario: A detachment on another selection opens a path
- **WHEN** C is under A, one handler attaches A to C through `self`, another removes Parent from C through `self`, the selections are disjoint and nothing orders them
- **THEN** the compiler reports the unresolved command conflict, because the attachment applies only if C is detached first

### Requirement: Unorientable conflicts are compile errors
When two handlers conflict and no meaningful orientation from "Contract conflict edges are oriented only by meaningful rules" orders them, compilation SHALL fail. The diagnostic SHALL be located at one of the two handlers and SHALL name both canonical handlers; for a data conflict, each overlapping field with both handlers' write kinds (or "read", or "project"); for a command or effect conflict, the commands or effect domain; for an occurrence conflict, the two reached runs that do not commute, and the events or lifecycle triggers through which each producer reaches its run. It SHALL suggest adding `after:` naming either handler to the other. The compiler SHALL report every unorientable conflict in the program, not only the first. A conflict that crosses modules SHALL be reported when the program is linked.

#### Scenario: Diagnostic names both sides and both fixes
- **WHEN** `Regen/on tick` assigns `h.hp = h.max_hp` and `Poison/on tick` runs `h.hp -= 1`, and nothing orders them
- **THEN** the error names `Regen/on tick` and `Poison/on tick`, `Health.hp` with kinds Assign and Accum, and suggests `after: Regen/on tick` in Poison or `after: Poison/on tick` in Regen

#### Scenario: All ambiguities are reported
- **WHEN** a program has three unrelated unorientable conflicts
- **THEN** compilation reports three errors

#### Scenario: Cross-module ambiguity is a link error
- **WHEN** two modules that don't import each other each have a rule that assigns `Score.value` in `tick`
- **THEN** linking the program fails with an unorientable-conflict error naming both handlers

#### Scenario: Occurrence conflict names the path to each run
- **WHEN** unordered `A/on tick` and `B/on tick` emit `Hit` and `Heal`, whose handlers both assign `Health.hp`
- **THEN** the error names `A/on tick` reaching the `Hit` handler through `Hit`, `B/on tick` reaching the `Heal` handler through `Heal`, `Health.hp` with kinds Assign and Assign, and suggests `after:` between A and B

#### Scenario: A projection is named as one
- **WHEN** `Paint/on render` and `Grow/on render` both project `Mark` with `glow` to one entity, and nothing orders them
- **THEN** the error names `Mark.glow` with "project" for both handlers and suggests `after:` in either direction

### Requirement: A trigger with no producer is a compile error
After linking, the compiler SHALL report an error for every handler in a non-stdlib module whose trigger has no producer of any kind. Producers SHALL be counted only from reachable handlers and reachable archetypes: an `emits:` in an unreachable handler produces nothing, and `on added T` / `on removed T` has a commit-synthesized producer only when a reachable archetype can gain or lose `T`. The diagnostic SHALL name the handler and its trigger. A stdlib handler with no producer SHALL NOT be an error; it is recorded as unreachable, like a stdlib rule whose domain matches nothing.

#### Scenario: Event nobody emits
- **WHEN** a user rule declares `on Exploded` and no reachable handler emits `Exploded` and `Exploded` is not `extern`
- **THEN** compilation fails with an error naming the handler and `Exploded`

#### Scenario: Lifecycle trigger on a trait nothing gains
- **WHEN** a user rule declares `on added Dying` and no reachable archetype can gain `Dying`
- **THEN** compilation fails with an error naming the handler and `added Dying`

#### Scenario: Extern event always has a producer
- **WHEN** a user rule declares `on frame` and `frame` is `pub extern event`
- **THEN** no missing-producer error is reported

#### Scenario: Emitter that is itself dead does not count
- **WHEN** the only handler emitting `Hit` is a stdlib handler recorded as unreachable, and a user rule declares `on Hit`
- **THEN** compilation fails with a missing-producer error for the user handler

#### Scenario: Unproduced stdlib trigger is not an error
- **WHEN** a stdlib rule declares `on SaveRequested` and the program never emits `SaveRequested`
- **THEN** compilation succeeds and the stdlib handler is recorded as unreachable

### Requirement: Every event cycle passes through a delay
The compiler SHALL build a delivery graph over the linked program's handler nodes with two kinds of edges:

- an event-flow edge from each handler that may emit an event to each handler consuming that event;
- a lifecycle edge from each handler whose contract may add trait `T` (an `add T`, a `spawn` whose template's composed trait set or own additions include `T`, a `keep` of `T`, or a state transition into variant `T`) to each `on added T` handler, and from each handler whose contract may remove `T` (a `remove T`, a `keep` of `T`, or a state transition out of variant `T`) to each `on removed T` handler.

The compiler SHALL compute the strongly connected components of this graph. A component is cyclic when it has more than one handler or its single handler has an edge to itself. An edge whose producer and consumer are in the same cyclic component SHALL be a delayed edge; every other edge SHALL be an immediate edge. Each event-flow edge SHALL record whether it is delayed. The classification SHALL be computed on the whole linked program, so a cycle that spans modules is found, and SHALL depend only on resolved canonical identities, never on rule names, import aliases, source spelling, or declaration order.

#### Scenario: A self-emitting handler has a delayed self edge
- **WHEN** `Answer` handles `Knock` and emits `Knock`
- **THEN** the event-flow edge from `Answer.Knock` to `Answer.Knock` is delayed

#### Scenario: A two-handler event cycle delays both edges
- **WHEN** an `A` consumer may emit `B` and a `B` consumer may emit `A`
- **THEN** both event-flow edges between the two handlers are delayed

#### Scenario: Edges leaving a cycle stay immediate
- **WHEN** `Answer` emits `Knock`, which `Answer` and `Logger` both consume, and `Logger` emits nothing
- **THEN** the edge from `Answer.Knock` to `Answer.Knock` is delayed and the edge from `Answer.Knock` to `Logger.Knock` is immediate

#### Scenario: A lifecycle self-loop is delayed
- **WHEN** an `on added Offspring` handler spawns a template that carries `Offspring`
- **THEN** the lifecycle edge from that handler to itself is delayed

#### Scenario: A mixed event and lifecycle cycle is delayed
- **WHEN** an `on added Burning` handler emits `Ignite` and an `Ignite` handler issues `add Burning`
- **THEN** both the event-flow edge and the lifecycle edge of that cycle are delayed

#### Scenario: An acyclic program has no delayed edge
- **WHEN** no handler can reach itself through event-flow and lifecycle edges
- **THEN** every edge is immediate

#### Scenario: A cycle across modules is found after linking
- **WHEN** a handler in module `a` emits an event consumed by a handler in module `b` that emits an event consumed by the first handler
- **THEN** the linked program's graph marks both edges delayed

### Requirement: Delayed cycles are reported
For each connected group of delayed edges in the linked program, the compiler SHALL report one `info` diagnostic that says its deliveries are delayed to the next activation, and lists the canonical identity of every handler in the group in sorted order. The diagnostic SHALL be located at the first handler in that order that is declared outside the standard library. A group with no such handler SHALL NOT be reported. The diagnostic SHALL NOT change the exit status, delivery timing or generated code, and SHALL NOT depend on declaration order or module link order.

#### Scenario: A two-handler cycle is reported once
- **WHEN** one handler on `Ping` emits `Pong`, and one handler on `Pong` emits `Ping`
- **THEN** the compiler reports one `info` diagnostic that names both handlers

#### Scenario: A self-loop is reported
- **WHEN** a handler on `Knock` emits `Knock`
- **THEN** the compiler reports one `info` diagnostic that names that handler

#### Scenario: A lifecycle cycle is reported
- **WHEN** an `on added X` handler runs `remove X`, and an `on removed X` handler runs `add X`
- **THEN** the compiler reports one `info` diagnostic that names both handlers

#### Scenario: A cycle across modules is reported once
- **WHEN** a cycle spans two modules of a linked program
- **THEN** the compiler reports one `info` diagnostic that names its handlers from both modules

#### Scenario: A stdlib cycle is not reported
- **WHEN** every handler of a cycle is declared in the standard library
- **THEN** the compiler reports nothing for that cycle

#### Scenario: An acyclic program reports nothing
- **WHEN** a program has no delayed edge
- **THEN** the compiler reports no cycle diagnostic

#### Scenario: Two separate cycles are reported separately
- **WHEN** a program has two cycles that share no delayed edge
- **THEN** the compiler reports two `info` diagnostics

#### Scenario: Reporting does not depend on source layout
- **WHEN** a module's rules are reordered, or the modules are linked in another order, with no other change
- **THEN** the diagnostic lists the same handlers in the same order

#### Scenario: A cycle does not fail the build
- **WHEN** a program has a delayed cycle and no error or warning
- **THEN** the compiler generates output and exits with zero status

### Requirement: Cycles that can multiply are warned
For a handler on a delayed cycle, its gain SHALL be the largest number of deliveries to handlers of that cycle, along delayed edges, that one run can cause. Gain SHALL be computed from the handler body with every guard ignored:

- Statements in sequence add their gains.
- Branches of an `if` or a `match` take the largest gain of any branch.
- A branch that always returns SHALL be an alternative to the statements after it in its block, not added to them.
- A `for` loop whose body has a gain above zero SHALL have a gain of many.
- An `emit` feeds each consumer of its event on the cycle once.
- A broadcast `emit` to a consumer with an entity domain SHALL feed it many times, unless that domain is bounded to one named entity.
- A `spawn`, `add` or `remove` feeds each lifecycle consumer on the cycle that its change can trigger once.

The compiler SHALL report a warning for every cycle with a handler of gain above 1. The warning SHALL say the cycle can multiply its work each activation and SHALL name a handler of gain above 1. It SHALL be located at the first such handler in sorted canonical order that is declared outside the standard library, or at the first handler of the cycle in that order that is declared outside the standard library when no such handler exists. A cycle with no handler declared outside the standard library SHALL NOT be reported. A cycle in which every handler has a gain of 1 or less SHALL NOT be warned. The warning SHALL NOT change delivery or generated code.

#### Scenario: Two emits in one body
- **WHEN** a handler on `Knock` runs `emit Knock` twice
- **THEN** the compiler warns and names that handler

#### Scenario: One emit in a simple cycle
- **WHEN** a handler on `Ping` emits `Pong` once, and a handler on `Pong` emits `Ping` once
- **THEN** no multiplication warning is reported

#### Scenario: Exclusive branches do not add
- **WHEN** a handler on `Knock` has `if` and `else` branches that each run `emit Knock` once
- **THEN** its gain is 1 and no multiplication warning is reported

#### Scenario: A guard does not lower the gain
- **WHEN** a handler on `Knock` runs `emit Knock` twice inside an `if`
- **THEN** the compiler warns

#### Scenario: A returning branch does not add to the rest
- **WHEN** a handler on `Knock` runs `emit Knock` and `return` inside an `if`, and `emit Knock` after it
- **THEN** its gain is 1 and no multiplication warning is reported

#### Scenario: An emit in a loop
- **WHEN** a handler on `Knock` runs `emit Knock` inside `for x in items:`
- **THEN** the compiler warns

#### Scenario: One event reaches two handlers on the cycle
- **WHEN** a handler emits `Knock` once, and two handlers of the same cycle consume `Knock`
- **THEN** the compiler warns

#### Scenario: A broadcast reaches many rows
- **WHEN** a rule with `each: Unit` on `Ping` runs `emit Ping` with no target, and spawned entities carry `Unit`
- **THEN** the compiler warns

#### Scenario: A targeted emit reaches one row
- **WHEN** a rule with `each: Unit` on `Ping` runs `emit Ping to` one entity
- **THEN** no multiplication warning is reported

#### Scenario: A spawn feeds a lifecycle cycle twice
- **WHEN** an `on added Offspring` handler spawns two templates that carry `Offspring`
- **THEN** the compiler warns

#### Scenario: An emit off the cycle does not count
- **WHEN** a handler on a cycle emits once into the cycle and once to a logger off the cycle
- **THEN** its gain is 1 and no multiplication warning is reported

#### Scenario: Multiplication does not fail the build by default
- **WHEN** a program has a multiplying cycle and no error
- **THEN** the compiler generates output and exits with zero status

### Requirement: Activation cascade depth is static
After delayed edges are removed, the delivery graph is acyclic. For every activation root — each phase, each event that can start an activation of its own, the load and unload boundaries, and the startup arrival activation — the compiler SHALL record the longest chain of immediate edges that can run in one activation started by that root, counting the root's own handlers as depth 1. Handlers that can receive a delayed occurrence in an activation of that root SHALL count as starting handlers of it. The recorded depth SHALL be finite for every program and SHALL NOT depend on any configured bound.

#### Scenario: An acyclic chain records its length
- **WHEN** a `tick` handler emits `A`, an `A` handler emits `B`, and nothing else in the program emits or consumes events or triggers lifecycle handlers
- **THEN** the recorded cascade depth for the `tick` activation is 3

#### Scenario: A cycle adds no depth beyond one hop
- **WHEN** a `fixed_tick` handler emits `Knock` and the `Knock` handler emits `Knock` to itself
- **THEN** the recorded cascade depth for the `fixed_tick` activation is 2

### Requirement: Occurrences are delivered in generations
Within one activation, occurrences SHALL be delivered in generations. The handlers dispatched at the activation's start (phase handlers, the host event's handlers, or the arrival deliveries) form generation 0. Occurrences emitted by runs of generation d form generation d + 1. Every occurrence of generation d SHALL be delivered before any occurrence of generation d + 1. Within one generation, occurrences SHALL be delivered in the order they were produced. Delayed occurrences delivered at the start of an activation's cascade SHALL belong to generation 1 of that activation, ahead of the occurrences its generation 0 produces.

Each commit round SHALL start a new cascade: its lifecycle deliveries form generation 0 of that round and are ordered as "Deterministic delivery order" in `dsl-trait-lifecycle-triggers` defines. A run's *position* is the pair (commit round, generation), with the activation's own cascade as round 0. Positions are ordered lexicographically. A run at an earlier position SHALL complete before any run at a later position starts.

#### Scenario: Generations do not interleave
- **WHEN** a `tick` handler emits `A` and then `B`, and the `A` handler emits `C`
- **THEN** the `A` handler runs, then the `B` handler, then the `C` handler

#### Scenario: Emission order inside one handler is kept
- **WHEN** one handler emits `DrawDebugLine2D`, then `DrawDebugTriangle2D`, then `DrawDebugLine2D`
- **THEN** the three renderer runs happen in that order

### Requirement: A drawing rule is one render rule with a synthetic rasterization edge
A drawing rule SHALL be ordered against other `core.render` rules by its `group:`, `after:`, `before:` and its contract, like any rule. Inside it the graph SHALL hold one synthetic, non-authored rasterization node between its vertex-stage handler and its fragment-stage handler, attributed to backend rasterization and not to any `HandlerIdentity`. No other handler SHALL depend on that node or on one stage handler alone. The rule's contract SHALL hold every read of both handlers and the `graphics` effect, and no write or command.

#### Scenario: Vertex output reaches fragment through the synthetic node
- **WHEN** a drawing rule has vertex-stage handler `V` and fragment-stage handler `F`
- **THEN** the graph contains edges `V → synthetic rasterization node → F`, and no direct edge `V → F`

#### Scenario: Ordered as one rule
- **WHEN** a render rule declares `after: Fire` and `Fire` is a drawing rule
- **THEN** it is ordered after both of `Fire`'s stage handlers

#### Scenario: Reads order against writers
- **WHEN** a drawing rule's fragment handler reads `particle.age` and another `core.render` rule writes `Particle.age`
- **THEN** the two rules are ordered by the ordinary conflict rules, as if the read were in an ordinary handler

#### Scenario: No structural interaction
- **WHEN** the graph is validated for a drawing rule
- **THEN** it has no structural-command producer or consumer edges, since its stage handlers issue no commands

### Requirement: Two projections conflict only where their patches can meet
Two handlers of one activation that project the same trait SHALL conflict on it exactly when their blocks name a common field and one entity can be the target of both. The conflict SHALL cover the common fields, in both directions, so that only an order rule that does not depend on who reads can orient it: a derivation, an explicit order, a public group, or an observer of the trait that also projects it. The rule SHALL be the same for `each:`, `pairs:` and row rules, for events and for phases.

One entity can be the target of both unless the compiler proves otherwise from their target classes:

- The target `self` has the domain of the rule's `each:` and `without:`. A pair binding has the traits it requires and excludes. Two such targets always meet when one domain contains the other. Otherwise they never meet when the domains are disjoint as "Own-row accesses on disjoint domains do not conflict" defines it, or when no reachable entity matches one of them.
- Two different named entities never meet.
- Any other target can be any entity.

`where:` SHALL NOT take part in this test. While more modules are still to be linked, a conflict that only reachability can decide SHALL be left to the final link.

#### Scenario: Different targets of two pair rules
- **WHEN** one `pairs:` rule projects `Mark.glow` to a binding that requires `Node`, another projects it to a binding that requires `Other`, and no reachable archetype carries both traits
- **THEN** no edge connects them through `Mark`

#### Scenario: One archetype joins the targets
- **WHEN** the same program also declares an entity with `Node` and `Other`
- **THEN** compilation fails with an unorientable-conflict error that names both handlers and that entity's traits

#### Scenario: Flat and volume effects in one program
- **WHEN** a program uses the `Tint` channel of `std.render.effects` on flat and on volume targets, and no entity has a `WorldTransform` of both dimensions
- **THEN** the two folds, which both project `ColorChange.tint`, need no order

#### Scenario: Effect folds of different channels
- **WHEN** a program uses the `Shift`, `Turn` and `Scale` channels of `std.render.effects.flat`
- **THEN** no edge connects their folds, which project different fields of `PoseChange`

#### Scenario: An explicit order settles it
- **WHEN** two `pairs:` rules project `Mark.glow` to one entity and one declares `after:` the other
- **THEN** the program compiles and the later rule's value is read, in either order of their declarations

#### Scenario: A game rule beside a public group
- **WHEN** a rule outside `layers.picture`, in a module that imports `std.render.layers`, projects `PoseChange.shift` to targets that `std.render.effects.flat` also shifts
- **THEN** the game rule runs before the group's fold, as for any conflict with an imported public group

#### Scenario: Both linearizations agree
- **WHEN** an accepted program has two unordered projectors of one trait
- **THEN** it gives the same world with the two handlers in either order

### Requirement: Row adds to one relation conflict
Two handlers that can add rows to the same relation SHALL conflict, whether or not the relation has fields, because rows keep the order of their creation and readers can see it. Disjoint selections SHALL NOT suppress this conflict. The conflict SHALL NOT depend on which readers the program has.

#### Scenario: A fieldless relation
- **WHEN** two unordered handlers of one trigger run `add Link(A, A)` and `add Link(B, B)`, and `Link` has no fields
- **THEN** compilation fails naming both handlers and `Link`, and suggests `after:` in either direction

#### Scenario: The author chooses the first row
- **WHEN** an explicit order places the add of `Link(A, A)` first and a rule reads one row with `limit: 1`
- **THEN** the program compiles and the reader sees the row of A

#### Scenario: Different relations
- **WHEN** two unordered handlers add rows to two different relations and nothing else conflicts
- **THEN** no edge connects them through commands

### Requirement: A row add conflicts with an add of its end trait
An `add` of a relation row checks that each end carries its end trait when the command applies. It SHALL therefore conflict with an `add` of that trait by another handler. Disjoint selections SHALL NOT suppress this conflict.

#### Scenario: A row needs its end trait
- **WHEN** both ends of `Link` require `Node`, and two unordered handlers run `add Node to A` and `add Link(A, B)`
- **THEN** compilation fails naming both handlers, `Link` and `Node`

#### Scenario: The author chooses whether the row exists
- **WHEN** only B carries `Node` at first and an explicit order places `add Node to A` before `add Link(A, B)`
- **THEN** the row exists after the commit
- **AND** reversing the explicit order leaves no row

#### Scenario: Loss of an end trait
- **WHEN** one handler removes `Node` from an entity or destroys it, and another adds a `Link` row to that entity
- **THEN** no edge connects them through these commands, because the row is absent after either order

### Requirement: A range check conflicts with loss of its container
An `add` or `spawn` of a trait with ranged fields checks the range containers when it applies. It SHALL therefore conflict with a command of another handler that can take a container trait away: a `remove` of that trait, or a `destroy` that can delete an entity carrying it, directly or through its parent. Disjoint selections SHALL NOT suppress this conflict.

#### Scenario: A ranged add loses its container
- **WHEN** `Spot.x` is ranged by `board[Board].size`, and two unordered handlers run `add Spot to Token` and `destroy Field`, where `Field` carries `Board`
- **THEN** compilation fails naming both handlers, `Spot` and `Board`

#### Scenario: A spawned cell loses its container
- **WHEN** one handler spawns a template that carries `Spot` and another, with no order between them, destroys an entity that can carry `Board`
- **THEN** compilation fails naming both handlers

#### Scenario: The container dies with its parent
- **WHEN** a handler destroys an entity that cannot carry `Board`, but a reachable entity with `Board` can have a parent, and another handler runs `add Spot`
- **THEN** the two handlers conflict

#### Scenario: The destroyed entity is no container
- **WHEN** a handler destroys entities that can never carry `Board`, no entity with `Board` can have a parent, and another handler runs `add Spot`
- **THEN** no edge connects them through these commands

### Requirement: A row end that surely carries its trait adds no conflict
An `add` of a row SHALL NOT conflict with an `add` of an end trait when every end that needs the trait surely carries it and no handler of the program can take it away. An end surely carries the trait when it is a binding whose selection requires the trait, or an end of a bound row whose relation requires it there. A handler can take a trait away by `remove`, by keeping it or by projecting it.

#### Scenario: The selection proves the end
- **WHEN** a pair rule binds `tile: Tile` and keeps `Seen(unit, tile)`, another rule runs `add Tile to node`, and nothing removes `Tile`
- **THEN** no edge connects them through these commands

#### Scenario: A bound row proves the end
- **WHEN** a rule over `each: InSight as sight` adds `Explored(sight.from, sight.to)`, both relations require `Tile` on `to`, another rule runs `add Tile to node`, and nothing removes `Tile`
- **THEN** no edge connects them through these commands

#### Scenario: An unknown end
- **WHEN** an end is an `entity_id` field or a named entity, and another handler runs `add` of its end trait
- **THEN** the two handlers conflict

#### Scenario: A third rule removes the trait
- **WHEN** the selection proves the end, but some handler of the program runs `remove Tile`
- **THEN** the `add` of the row and the `add` of `Tile` conflict, because the row's fate depends on where the add of `Tile` falls after the removal

### Requirement: Merged deliveries take part in occurrence conflicts
When several commands cause one lifecycle change, the change is delivered once, and one immediate cause makes the delivery immediate. The occurrence check SHALL therefore treat a delayed lifecycle delivery as possibly immediate, one commit round later, whenever another handler can cause the same change through an immediate edge. It SHALL consider both routes. The check SHALL end for every program without skipping a position the program can reach.

#### Scenario: Another cause makes the delivery immediate
- **WHEN** unordered Loop and Paint add `Mark` and `Blue`, Loop's own route to the `on added Mark` handler is delayed, Other also adds `Mark` through an immediate route, and the handlers of both changes assign `Log.last`
- **THEN** compilation fails naming Loop, Paint, both triggers and `Log.last`

#### Scenario: The author orders the causes
- **WHEN** the same program orders Loop before Paint
- **THEN** the program compiles and the `on added Blue` handler writes last

#### Scenario: No other cause exists
- **WHEN** every handler that can add `Mark` reaches the `on added Mark` handler through a delayed edge
- **THEN** its delivery is compared only with other delayed deliveries, as before

### Requirement: Repeated spawns need ordered senders
Two runs of one handler that can create entities, through `spawn` or a native call, SHALL NOT commute in the occurrence check. Two unordered handlers that reach such a handler at one position SHALL therefore conflict. One sender alone SHALL need no order, because its emissions keep the order in which it made them.

#### Scenario: Two senders and one spawner
- **WHEN** unordered SendOne and SendTwo both emit `Make`, and the `Make` handler spawns `Coin(kind = m.kind)`
- **THEN** compilation fails naming SendOne, SendTwo, `Make` and the spawning handler

#### Scenario: The author orders the senders
- **WHEN** SendTwo declares `after: SendOne`, they send kinds 1 and 2, and a rule reads the oldest coin with `limit: 1`
- **THEN** the program compiles and the rule reads kind 1

#### Scenario: One sender
- **WHEN** one handler emits `Make` twice and no other handler reaches the spawning handler
- **THEN** the program compiles
