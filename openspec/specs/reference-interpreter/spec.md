# reference-interpreter Specification

## Purpose
Run a linked Cactus program headless, by the activation semantics model and without generating or compiling C++, so language work and tests get results in seconds and the native backend later has an executable reference to be checked against.

## Requirements

### Requirement: A linked program runs without a C++ build
The reference interpreter SHALL run a program that the frontend has parsed, analyzed and linked, in the same process, with no generated C++, no C++ compiler call, no window and no graphics device.

#### Scenario: A rule runs in the test process
- **GIVEN** a program with `entity Counter` carrying `trait Count: var n: int = 0` and a rule `each: Count` with `on tick: n += 1`
- **WHEN** a test links it, runs startup and `load`, and requests three `tick` activations through the interpreter
- **THEN** the field `n` of `Counter` reads `3`, and no C++ source was generated, no compiler ran and no process was started

### Requirement: Execution follows the activation semantics model
Each activation SHALL produce the configuration that the transition rules of `spec/activation_semantics.md` §6 give, with the canonical linearization of the frontend's schedule: live reads and writes, exact accumulation flush, delivery in generations, stale-recipient drop, commit rounds with net lifecycle changes, and delayed delivery on the producing clock.

#### Scenario: A spawn is invisible until commit
- **WHEN** a handler spawns an entity and a later handler of the same activation selects the spawned entity's traits
- **THEN** the later handler does not see the new entity, and it is live after the activation commits

#### Scenario: An event cycle is delayed to its clock
- **WHEN** a `tick` handler emits an event whose consumer emits it again to the same handler, as in the trace of §8.4
- **THEN** the second emission is delivered in the next `tick` activation, not in the current one

#### Scenario: Float accumulation is exact
- **WHEN** several handlers of one activation add to one `float` field with `+=`
- **THEN** the committed value equals the value the exact accumulation rule of `dsl-numeric-semantics` gives, whatever the handler order

### Requirement: Time advances only by activation requests
The interpreter SHALL change the world only when the host makes an activation request of §5: startup arrivals, `load`, `unload`, a phase activation with the values of the phase's fields, a host event, or a host edit. A root frame request is a sequence of phase activations and one host drain, made for the host. The §6 model SHALL NOT depend on phase cadence.

#### Scenario: A phase activation carries its field values
- **WHEN** the host requests a `tick` activation with `dt = 0.25`
- **THEN** a handler `on tick:` that reads `tick.dt` reads `0.25`

#### Scenario: No request, no change
- **WHEN** the host requests nothing between two dumps
- **THEN** the two dumps are equal

### Requirement: A root frame follows the phase cadence
A root frame request with a given `dt` SHALL make exactly the phase activations, in the order and with the field values, that `phase-activation-model` defines for one root frame occurrence, including `every:` accumulation, `max:`, `rate:`, catch-up and `alpha`. After those activations the frame SHALL drain the host clock once, delivering the host occurrences delayed before the frame, as the native host drain does for the frame event.

#### Scenario: A frame runs the phases in dependency order
- **WHEN** a program uses the `std.core` phases and the host requests one frame with `dt = 1/60`
- **THEN** `input`, `fixed_tick`, `tick`, `late_tick` and `render` each activate once, in that order, and `tick.dt` equals the frame's `dt`

#### Scenario: A slow frame catches up to max
- **WHEN** the host requests one frame with `dt = 0.5` and `fixed_tick` declares `every: 1s / 60` and `max: 8`
- **THEN** `fixed_tick` activates 8 times in that frame

#### Scenario: A frame ends with one host drain
- **WHEN** a cycle started at `load` left one occurrence delayed on the host clock, and the host requests two frames
- **THEN** the cycle advances one hop in each frame

#### Scenario: The rate is read when the phase starts
- **WHEN** `Clock[Pace].scale` is `0` before a frame
- **THEN** `fixed_tick` does not activate in that frame, and `tick` still does

### Requirement: Built-in input-state calls are in the fragment
The interpreter SHALL accept the built-in calls `input.pressed`, `input.down` and `input.released` on a declared button input, and answer them from the host input state the same way it answers the `std.input` functions.

#### Scenario: A built-in pressed call loads and answers
- **WHEN** a program tests `input.pressed(Jump)` in an `on input:` handler and the host marks `Jump` as pressed before a frame
- **THEN** the program loads, and the handler sees `true` in that frame

### Requirement: Math and random natives match the native backend bit for bit
Calls to `extern func`s of `std.math`, `std.math.vec2`, `std.math.vec3`, `std.math.quat` and `std.random` SHALL return the same bits as the native backend returns for the same arguments, under the same floating-point mode.

#### Scenario: A math result is bit-identical
- **WHEN** a handler stores `math.lerp(a, b, t)` for arguments that are not exactly representable in decimal
- **THEN** the stored float has the same bit pattern as the native runtime function returns for those arguments

#### Scenario: A seeded generator gives the native sequence
- **WHEN** a program draws values from `random.seeded(7)`
- **THEN** the drawn values are the same, in the same order, as the native runtime draws from that seed

### Requirement: Input is host state read between activations
`std.input` queries SHALL read input state that the host sets between activations. During one activation every query of the same button SHALL return the same answer.

#### Scenario: A pressed button is seen in the next activation
- **WHEN** the host marks a button as pressed and then requests an `input` activation
- **THEN** a handler that tests `input.pressed` for that button sees `true`

### Requirement: The world dump is canonical
The interpreter SHALL write the world at an activation boundary as text determined by the `≈_ord` observation of §3.6: live entities in creation order with their traits and field values, the rows of every stored and kept relation in row position order with their ends and field values, every identity written as its creation rank with stale handles marked, floats written exactly, and the delayed entries of each clock. Raw handle values SHALL NOT appear. Derived relations SHALL NOT be written.

#### Scenario: Two runs give the same dump
- **WHEN** the same program is run twice with the same activation requests
- **THEN** the two dumps are byte-identical

#### Scenario: A stale handle is shown as stale
- **WHEN** a field holds the identity of an entity that was destroyed
- **THEN** the dump writes that field as the destroyed entity's creation rank marked stale

#### Scenario: Floats are exact
- **WHEN** a field holds a float that has no short decimal form
- **THEN** the dump writes a form that reads back to the same bits

#### Scenario: Relation rows are written in position order
- **WHEN** a stored relation holds rows `(B, C)` then `(A, B)` in creation position order, where `A` is older than `B`
- **THEN** the dump writes `(B, C)` before `(A, B)`, with each end as its creation rank

### Requirement: Interpreter tests are data
The repository SHALL provide one test executable that loads `.cactus` fixtures from the source tree at run time and checks them through the interpreter. Adding or changing a fixture SHALL NOT require building any C++.

#### Scenario: A changed fixture needs no rebuild
- **WHEN** a fixture's rule is edited and the test executable is run again without a build
- **THEN** the test runs the edited program

### Requirement: A pair pass runs the directed product
The interpreter SHALL run a pair rule's handler once per tuple `(a, b)` of the directed product of its two bindings' members, self-tuples included, in left-binding-major creation order. A binding's members SHALL be the live entities that carry every trait it requires and none it excludes.

#### Scenario: Tuples run left-binding-major
- **GIVEN** a pair rule whose bindings both select `Unit`, and two `Unit` entities `A` then `B` in creation order
- **WHEN** the rule's handler appends each tuple to a recorder
- **THEN** the recorder holds `(A,A)`, `(A,B)`, `(B,A)`, `(B,B)` in that order

#### Scenario: A binding without excludes members
- **WHEN** a binding declares `without: Shielded` and one of its candidate entities carries `Shielded`
- **THEN** no tuple of the pass names that entity in that binding

### Requirement: Pair bindings read and write traits
A handler SHALL read a selected trait's fields through a binding as `b[T].f` and through the binding's aliases. A write through a binding SHALL be accepted only where the program's analysis made that binding writable, and SHALL behave as a write to that entity's field.

#### Scenario: A binding read sees the live value
- **WHEN** a pair handler reads `b[Score].value` after an earlier handler of the same activation wrote that field
- **THEN** it reads the written value

#### Scenario: A provably-one binding is written
- **WHEN** a rule with `limit: 1 per actor` runs `actor[Actor].ground = surface[Surface].code`
- **THEN** the actor's `ground` field holds the selected surface's code after the pass

### Requirement: A pass follows the clause pipeline
For unary and pair rules, the interpreter SHALL run a pass as domain, then `where:`, then `reduce:`, then `order by:`, then `limit:`, then the handler. Sort keys SHALL be evaluated before the first invocation; equal keys SHALL keep domain order. A pass with `limit:` or `reduce:` SHALL evaluate `where:` before its first invocation; any other pass SHALL evaluate it at the start of each invocation.

#### Scenario: Order by sorts with stable ties
- **WHEN** a rule orders three entities by a key whose values are `2`, `1`, `2` in creation order
- **THEN** the handler runs for the second entity, then the first, then the third

#### Scenario: An unlimited where reads live values
- **WHEN** a unary rule without `limit:` has `where: Game[Budget].left > 0` and its handler decrements `Game[Budget].left` from `1`
- **THEN** the handler runs for the first matching entity only

#### Scenario: A two-sided limit picks a greedy matching
- **WHEN** a pair rule with `limit: 1 per a, 1 per b` and `order by:` has tuples whose order puts `(A,X)` first and `(B,X)` before `(B,Y)`
- **THEN** the handler runs for `(A,X)` and `(B,Y)` only

### Requirement: Reductions fold before the handler
The interpreter SHALL fold `count`, `sum`, `product`, `min`, `max`, `any` and `best` over the rows that pass `where:`, in stable fold order, before any handler of the pass runs. It SHALL follow `dsl-rule-reduce` for group and row filters, empty groups, defaults and numeric edges. Without `per`, the handler SHALL run once, even for empty input; with `reduce per b:`, once per group in `b`'s creation order.

#### Scenario: A handler's write does not change an aggregate of its pass
- **GIVEN** two `Team` entities with `total` `1` and `2`, and a rule with bindings `team: Team` and `other: Team`, `reduce per team:` with `all = sum(other[Team].total)`, whose handler sets `team[Team].total = all`
- **WHEN** the rule runs once
- **THEN** both teams' `total` is `3`, because the second group's sum was folded before the first handler wrote

#### Scenario: An empty group gets identity values
- **WHEN** a `reduce per team:` group has no row that passes `where:`
- **THEN** its handler runs with `count()` equal to `0` and `any(...)` equal to `false`

#### Scenario: A float sum is exact
- **WHEN** a reduction sums the floats `1e8`, `1.0` and `-1e8`
- **THEN** the aggregate is `1.0`

### Requirement: When gates a pass once
The interpreter SHALL evaluate a rule's `when:` once per pass, before its first row or tuple, and SHALL NOT evaluate it again during that pass.

#### Scenario: Closing the gate mid-pass does not stop the pass
- **WHEN** a unary rule over two entities has `when: Game[Flag].open` and its handler sets `Game[Flag].open = false`
- **THEN** the handler runs for both entities in that pass

### Requirement: A repeated pass runs N times
For a rule with `repeat: N`, the interpreter SHALL run the whole pass `N` times in each activation, each time evaluating `when:`, `where:` and the groups again from the field values the previous pass left.

#### Scenario: Each repetition sees the previous one's writes
- **WHEN** a rule with `repeat: 3` increments `x` of every row whose `x` is below a marker's value `2`, starting from `0`
- **THEN** after one activation `x` is `2`

### Requirement: Templates with parameters build entities
The interpreter SHALL build an entity declared from a template, and a `spawn` with template arguments, from the template's traits with its parameters bound to the given or default values, then apply the entity's or spawn's own overrides.

#### Scenario: A spawn argument fills a field
- **WHEN** a template `Ball(speed: float = 1.0)` sets `Mover.speed = speed`, and a handler runs `spawn Ball(speed = 3.0)`
- **THEN** after commit the new entity's `Mover.speed` is `3.0`

#### Scenario: An entity from a template takes the defaults
- **WHEN** a program declares `entity First from Ball` with no arguments
- **THEN** `First`'s `Mover.speed` is `1.0` after load

### Requirement: Range loops run as the DSL defines them
The interpreter SHALL run `for i in range(begin, end, step)` by evaluating the `int` bounds and step once, then counting from `begin` toward `end`, excluding `end`. It SHALL run the body zero times when the step is `0` or points away from `end`, and SHALL never step past the `int` limits.

#### Scenario: A range loop sums its indices
- **WHEN** a handler adds `i` to a field for each `i` in `range(0, 5)`, starting from `0`
- **THEN** the field holds `10` after the activation

#### Scenario: A stride stops before the int limit
- **WHEN** a handler counts the iterations of `range(2147483640, 2147483647, 4)`
- **THEN** the count is `2`

#### Scenario: A zero or backward step runs nothing
- **WHEN** a handler counts the iterations of `range(0, 5, 0)` and of `range(5, 0, 1)`
- **THEN** both counts are `0`

### Requirement: Text formatting matches the native backend
The interpreter SHALL evaluate `std.text.format` over `int`, `float`, `bool` and `string` arguments to the same text the native backend produces, byte for byte. A call with an `entity_id` or asset-handle argument SHALL be outside the fragment and rejected at the call, because its text is a raw backend handle.

#### Scenario: Scalars format like the native backend
- **WHEN** a handler stores `text.format("{} {} {} {}", 3, 0.1, true, "x")` in a field
- **THEN** the field holds the text the native backend's formatting produces for those values

#### Scenario: An entity handle argument is rejected
- **WHEN** a program calls `text.format("{}", e)` where `e` is an `entity_id`
- **THEN** loading fails with a diagnostic at that call saying it is not supported by the reference interpreter

### Requirement: Template uses build the composed archetype
The interpreter SHALL build an entity whose entity or template body uses other templates from the composed archetype that the compiler produces: the used templates' traits, values and children, then the body's own entries.

#### Scenario: A template that uses a template
- **WHEN** template `Knight` uses template `Unit` and adds a trait of its own, and a handler spawns `Knight`
- **THEN** the new entity carries `Unit`'s traits with their values and `Knight`'s own trait

### Requirement: Child trees are created parent-first
The interpreter SHALL create the entities of a `children:` tree, whether declared in an entity, a template or a `spawn` site with child overrides, parent first and then each child's subtree in source order. Each child SHALL get the next creation ordinal and a `Parent` whose `parent` is the entity created for its parent node, and SHALL take its node's override values.

#### Scenario: A spawned tree gets ordinals in preorder
- **WHEN** a handler spawns a template whose children are `left` (with a child `leaf`) and then `right`
- **THEN** after commit the creation order is root, `left`, `leaf`, `right`, and each child's `Parent.parent` is the entity of its parent node

#### Scenario: A child override sets a child's field
- **WHEN** a spawn overrides child `left`'s `Size.value` to `5`
- **THEN** after commit the `left` entity's `Size.value` is `5` and the other children keep their template values

### Requirement: Destroy cascades to descendants
At a commit round, the interpreter SHALL apply `destroy t` to `t` and every live descendant of `t` in the world at that command's position. A destroyed descendant SHALL fire no lifecycle trigger, and an entity that stopped being a descendant before the command SHALL survive.

#### Scenario: A destroyed root takes its subtree
- **WHEN** a handler destroys the root of a three-level tree
- **THEN** after commit no entity of that tree is live, and every handle to them is stale

#### Scenario: A reparent earlier in the round saves a child
- **WHEN** one commit round applies `add Parent: parent = other` to child `c` of `r`, and then `destroy r`
- **THEN** `c` is live after the round and its parent is `other`

### Requirement: Reparenting never closes a cycle
At a commit round, the interpreter SHALL apply `add Parent to e: parent = p` as an ordinary `add`, except that it SHALL do nothing when `p` is `e` or a descendant of `e` in the world at that command's position; such a command SHALL change no field and fire no lifecycle trigger.

#### Scenario: The second of two crossing reparents does nothing
- **WHEN** roots `A` and `B` are live and one commit round applies `add Parent to A: parent = B` and then `add Parent to B: parent = A`
- **THEN** after the round `A`'s parent is `B`, and `B` is still a root

### Requirement: Programs outside the fragment are rejected before they run
Before it runs anything, the interpreter SHALL reject a program whose reachable rules, handlers, statements or expressions use a construct outside the fragment of `spec/activation_semantics.md` §1. Each rejection SHALL be a diagnostic located at the construct, naming it and saying it is not supported by the reference interpreter. Stdlib rules the linked program records as unreachable SHALL NOT cause a rejection.

#### Scenario: A first_hit reducer is rejected
- **WHEN** a program contains a reachable rule whose `reduce:` uses `first_hit`
- **THEN** loading it fails with a diagnostic at that reducer saying `first_hit` is not supported by the reference interpreter, and no activation runs

#### Scenario: Unreachable stdlib rules are ignored
- **WHEN** a program uses `std.core` and contains only fragment constructs
- **THEN** it loads, and stdlib rules outside the fragment that no archetype of the program reaches cause no diagnostic

### Requirement: Stored relation commands apply at their commit position
The interpreter SHALL apply `add R(x, y)` and `remove R(x, y)` as commit commands in command order. An `add` of a new pair SHALL append a row with the next position; an `add` of an existing pair SHALL replace its fields and keep its position; an `add` with a stale end or an end without its end trait SHALL do nothing. A `remove` SHALL delete every matching row, `_` matching any entity.

#### Scenario: A replaced row keeps its position
- **WHEN** one round adds `Walk(a, b)` with `cost = 1`, a later round adds `Walk(c, d)`, and a third round adds `Walk(a, b)` with `cost = 3`
- **THEN** `Walk` holds `(a, b)` with `cost = 3` before `(c, d)`

#### Scenario: Add then remove in one round
- **WHEN** one handler adds `Claim(r, t)` and a later handler of the same activation removes `Claim(r, t)`
- **THEN** after the commit `Claim` holds no row `(r, t)`

### Requirement: A row ends with its ends
At the position of a command that destroys an entity, the interpreter SHALL delete every row with that entity or one of its destroyed descendants at either end. At the position of a command that removes a relation's end trait from an entity, it SHALL delete every row with that entity at that end.

#### Scenario: Losing the end trait removes the row
- **WHEN** a commit removes `DigTask` from `t` while `Claim` holds `(r, t)`
- **THEN** after that commit `Claim` holds no row for `t`

#### Scenario: A later add in the same round sees the removal
- **WHEN** one command destroys `t` and a later command of the same round adds `Claim(r, t)`
- **THEN** the add does nothing

### Requirement: Relation tests read the pass snapshot
The interpreter SHALL evaluate `R(x, y)` in `where:` and `when:` against the rows as of the start of the pass, `_` matching any entity. Commands queued during the pass SHALL NOT change the result.

#### Scenario: A queued add is not seen in the same pass
- **WHEN** an early tuple of a pass adds `Claim(r, t)` and a later tuple tests `Claim(r, _)`
- **THEN** the later test is false

### Requirement: Row bindings run in row order
The interpreter SHALL run a unary row rule once per row of its relation snapshot, and a pair rule with row bindings over the directed product in left-binding-major order. Stored and kept rows SHALL be taken in position order, derived rows in creation order of `from`, then of `to`. A row binding SHALL expose `from`, `to`, its fields and the end trait reads `r.from[F].g`.

#### Scenario: A unary row rule follows positions
- **WHEN** `Claim` holds `(r2, t1)` then `(r1, t2)` in position order and a rule `each: Claim as c` records `c.from`
- **THEN** it records `r2`, then `r1`

#### Scenario: Two row bindings join by an endpoint
- **WHEN** a pair rule binds `w: Walk` and `d: Door` with `where: w.to == d.from`
- **THEN** its handler runs once for each ordered pair of rows whose named ends are equal, left-row-major

### Requirement: Endpoint limit keys allocate rows
The interpreter SHALL apply a `limit:` part keyed by a direct row endpoint, `n per r.from` or `n per r.to`, with the allocation of `dsl-rule-limit`, counting rows per end entity in the pass's sorted order.

#### Scenario: Each end takes at most one row
- **WHEN** a unary row rule with `limit: 1 per c.from, 1 per c.to` sees rows `(r1, t1)`, `(r1, t2)`, `(r2, t1)`, `(r2, t2)` in that order
- **THEN** its handler runs for `(r1, t1)` and `(r2, t2)` only

### Requirement: Derived relations are computed from the snapshot
The interpreter SHALL compute `closure`, `shortest` and `components` rows from the source relation's snapshot rows and the end trait's carriers, as `dsl-relations` defines them, so that every read in one pass sees the same derived rows.

#### Scenario: A closure sees a committed row
- **WHEN** a keep run adds `Walk(b, c)` and a later activation's rule tests `Reach(a, c)` while `Walk` holds `(a, b)`
- **THEN** the test is true

#### Scenario: Shortest breaks ties by creation order
- **WHEN** two chains from `a` to `d` cost the same, one through `b` and one through `c`, and `b` is older than `c`
- **THEN** a row binding of `Route(a, d)` reads `next` as `b`

#### Scenario: Components name the oldest member
- **WHEN** a link joins a group whose oldest member is `t3` with a group whose oldest member is `t9`
- **THEN** every member of both groups maps to `t3`

### Requirement: A keep run is a creation-ordered pass of commands
The interpreter SHALL run `keep T` as a pass over the domain's recipients and the carriers of `T` in creation order, issuing at the keeper's position `add T` with this run's values for each recipient that holds and `remove T` for each carrier that does not. A relation keep SHALL issue `add R` per supporting tuple in logical order, then `remove R` for each row with no support.

#### Scenario: An exit before an entry follows creation order
- **GIVEN** `keep LowHealth`, whose `on added` handler emits `Note(kind = 1)` and whose `on removed` handler emits `Note(kind = 2)`, and an `on Note` handler that sets `seq = seq * 10 + kind` from `seq = 1`
- **WHEN** in one run an older entity leaves the fact and a newer one enters it
- **THEN** `seq` is `121`

#### Scenario: A paused keeper changes nothing
- **WHEN** a keeper's `when:` is false and its inputs changed
- **THEN** no command is issued, and every kept trait and row keeps its presence, values and position

### Requirement: Keep rules run at their depth
The interpreter SHALL run a keep rule of depth 0 in its group's place, and a keep rule of depth `d >= 1` in the keep step of commit round `d` of the same activation, after that round's commands and before its lifecycle deliveries, using the depths the compiler records for the phase.

#### Scenario: A chain settles in one activation
- **WHEN** `HeldFact` keeps `Held(m, root)` over roots with `Anchored`, and `FloatingFact` keeps `Floating` where `not Held(self, _)`, in one phase, and every cell is joined to bedrock
- **THEN** after the first activation no cell carries `Floating`, and `on added Floating` has fired for no cell

### Requirement: Host edits run as host-clock activations
The interpreter SHALL accept a host edit, a list of `set`, `add T:`, `remove T`, `add R` and `remove R` commands naming entities by creation rank, and queue it in `R` after any host event already queued. At the next host drain it SHALL run each queued edit as its own activation: an empty first dispatch set, the edit's commands as the first commit round in the given order, then lifecycle delivery and the cascade as §6 defines.

#### Scenario: Commands apply in the given order
- **WHEN** one host edit adds `Mark` to `e` and then removes `Mark` from `e`
- **THEN** after the drain `e` lacks `Mark`, and no lifecycle trigger for `Mark` fires on `e`

#### Scenario: An edit and an event keep their order
- **WHEN** the host posts event `Ping`, then submits a host edit that sets `Counter.n = 5`, then drains, and `on Ping` adds 1 to `Counter.n`
- **THEN** `Counter.n` is `5` after the drain

### Requirement: Illegal host edits are rejected
The interpreter SHALL reject, before running any of it, a host edit that `set`s a `let` field, writes a kept, projected or derived trait or relation, adds a container trait of a range, moves an entity between two variants with no declared arrow in a state that has arrows, adds a state without naming a variant, removes one variant instead of its state, or names a trait, field, relation or entity the program does not have.

#### Scenario: A let write is rejected
- **WHEN** a host edit sets a `let` field
- **THEN** the interpreter reports that a `let` field changes only by `add T:` and runs nothing

#### Scenario: A transition with no arrow is rejected
- **WHEN** a state declares arrows, none of them from `Idle` to `Attacking`, and a host edit adds `EnemyMode.Attacking` to an entity in `Idle`
- **THEN** the interpreter reports the missing arrow and runs nothing

#### Scenario: A container trait is not added
- **WHEN** `Volume` is a container trait of a range and a host edit adds `Volume` to an entity
- **THEN** the interpreter reports that a container trait is given only when its entity is made, and runs nothing

### Requirement: The host can read the world's structure
The interpreter SHALL let the host list the live entities in creation order with each entity's creation rank, origin and carried traits, read any field of a carried trait, and list the rows of every stored and kept relation in position order. Reading SHALL NOT change the world or any later result.

#### Scenario: An entity's origin is its template
- **WHEN** a handler spawns `Lane(lane = 2)` and the host lists the entities
- **THEN** the new entity is listed after every older entity, with origin `Lane` and the traits that template gives

### Requirement: The dump writes projected traits and asset handles
The world dump SHALL write a projected trait like a durable trait, from its current table. It SHALL write an asset handle as the canonical name of its `asset` declaration, and the empty handle as `none`.

#### Scenario: A projected trait is in the dump
- **WHEN** a `render` handler projects `Glow` to an entity and the frame ends
- **THEN** the dump after that frame lists `Glow` with its field values on that entity

#### Scenario: An asset field is written by its declaration's name
- **WHEN** a field holds the value of `asset Ground: texture = "ground.png"` declared in module `game`
- **THEN** the dump writes that field as `asset game.Ground`

### Requirement: A projected table starts empty at each activation of its producing phase
The interpreter SHALL hold one table per projected trait and SHALL empty it at the initial world and at the start of each activation of the trait's producing phase, before any handler of that activation runs, including each repetition of a periodic phase. Every other step, including a frame boundary and a phase that does not run, SHALL carry the table forward.

#### Scenario: A tick with no projection ends the entry
- **WHEN** an `on Hit` handler reached only from `tick` projects `Flash` in one tick, and the next tick has no hit
- **THEN** after the next tick the entity has no `Flash`

#### Scenario: A table survives the frame boundary
- **WHEN** a `render` handler projects `Glow` and the next frame's `input` and `tick` handlers read `Glow`
- **THEN** they see the value projected in the previous frame's `render`

### Requirement: A project statement patches the target's entry at once
A `project T` statement to a live target SHALL write the entry at once: a target with no entry gets one with the field defaults, then the fields the block names are written and the other fields keep their values. Later reads in the same handler and in later handlers SHALL see the entry. A pass SHALL fix its rows at pass start, so a projection never changes which rows of that pass run.

#### Scenario: Two projections to one entity write different fields
- **WHEN** one handler projects `PoseChange` with `shift = s` and a later handler of the same activation projects `PoseChange` with `scale = k` to the same entity
- **THEN** the entity's `PoseChange` holds `shift = s` and `scale = k`

#### Scenario: A projection does not add rows to its own pass
- **WHEN** a unary pass over `each: Node` without `Seen` projects `Seen` to each node it visits
- **THEN** every node that lacked `Seen` at pass start is visited once

### Requirement: A projection to a stale target does nothing
A `project T` statement whose target is not live SHALL leave the table unchanged. Destroying an entity SHALL drop its entries from every projected table when the destruction takes effect.

#### Scenario: A destroyed entity loses its projection
- **WHEN** an entity with a projected `Glow` is destroyed by a command that takes effect before the frame ends
- **THEN** the dump after that frame does not list `Glow` for any entity

### Requirement: World-neutral steps leave the world unchanged
The interpreter SHALL accept drawing rules and extern rules whose contracts have no writes, projections, emits or commands, and SHALL run them as steps that leave the world unchanged. Their `effects:` SHALL NOT change any observation.

#### Scenario: A sprite program loads
- **WHEN** a program draws stdlib sprites with `std.render.sprites` and has no other construct outside the fragment
- **THEN** it loads, and its dump after each frame equals the dump of the same program with the drawing rules and renderers removed

### Requirement: Transform propagation is a parent-first fold
The interpreter SHALL run `std.transform.flat.TransformPropagation` and `std.transform.volume.TransformPropagation` as a fold over the `Parent` forest, each parent before its children. An entity with `LocalTransform` and `WorldTransform` whose parent has no `WorldTransform`, or which has no parent, SHALL get its local values. Otherwise position adds per axis, scale multiplies per axis, and rotation adds (flat) or composes as `compose(parent, local)` (volume).

#### Scenario: A child follows its moved parent
- **WHEN** a parent at world position `(10, 0)` has a child with local position `(1, 2)` and `late_tick` runs
- **THEN** the child's world position is `(11, 2)`

#### Scenario: A reparented child uses its new parent
- **WHEN** a child is reparented to an entity created after it, and `late_tick` runs
- **THEN** the child's world transform is composed from the new parent's world transform computed in the same activation

### Requirement: The screen size is host state read between activations
The screen size SHALL be host state that the host sets between activations, like input. `std.camera.viewport.MeasureScreen` SHALL write it into every `ScreenSize` its pass visits. During one activation every read of the screen size SHALL return the same value.

#### Scenario: The measured size is the host's size
- **WHEN** the host sets the screen size to `(800, 600)` and then requests an `input` activation
- **THEN** the `Screen` entity's `ScreenSize.size` is `(800, 600)` after it

### Requirement: Asset values are references to declarations
An asset constant SHALL evaluate to a reference to its `asset` declaration. Asset values SHALL be copied, stored and compared for equality only. Two asset values SHALL be equal exactly when they refer to the same declaration. A field of an asset-handle type that no initializer sets SHALL hold the empty handle.

#### Scenario: Two sprites share a texture
- **WHEN** two entities set their texture field to the same asset constant
- **THEN** an equality test of the two fields is `true`

### Requirement: Extern rules without a reference step are rejected
The interpreter SHALL reject a program that reaches an extern rule whose contract writes, projects, emits or commands, unless the extern rule is one the interpreter defines a reference step for. Reachable extern functions with no reference implementation, and `text.format` of an asset handle, SHALL also be rejected.

#### Scenario: Body following is rejected
- **WHEN** a program reaches `std.physics.volume.FollowBodies`
- **THEN** loading it fails with a diagnostic at that rule saying the extern rule is not supported by the reference interpreter

### Requirement: Match runs its first matching arm
The interpreter SHALL run a `match` statement and a `match` expression as `dsl-trait-pattern-match` and `dsl-exclusive-states` define them: the subject is read once, the arms are tested in declaration order, and only the first matching arm runs. An arm alias SHALL read and write the live trait value of the matched entity.

#### Scenario: A trait arm writes another entity
- **WHEN** a handler runs `match target:` with an arm `Boss as b =>` that adds 1 to `b.phase`, and `target` carries `Boss`
- **THEN** `Boss.phase` of `target` is one greater after the handler

#### Scenario: A stale subject runs no trait arm
- **WHEN** the subject of a trait match is the handle of a destroyed entity
- **THEN** no trait arm runs

### Requirement: A state holds one variant
The interpreter SHALL give each carrier of a state exactly one variant. `add S.V`, `remove S` and `set S.V` SHALL apply at their commit position as `dsl-exclusive-states` defines them, also when the entity is in a `final` variant.

#### Scenario: A swap fires removed then added
- **WHEN** an entity in `Idle` gets `add EnemyMode.Chasing`, and rules handle `on removed EnemyMode.Idle` and `on added EnemyMode.Chasing`
- **THEN** the entity is in `Chasing` only, and the `on removed` handler runs first

#### Scenario: A final variant absorbs later commands
- **WHEN** one round applies `add EnemyMode.Dying`, where `Dying` is `final`, and then `add EnemyMode.Attacking` on one entity
- **THEN** the entity is in `Dying`, and no trigger for `Attacking` fires

### Requirement: A ranged value is checked before it is made
The interpreter SHALL check the ranged fields of every trait value that load, `spawn`, `add`, `project` or a keep run makes, against the world at that position, as `dsl-ranged-let-fields` defines. A failed check SHALL make the whole operation leave the world unchanged. In a keep run each recipient SHALL be an operation of its own.

#### Scenario: A child out of range stops the whole spawn
- **WHEN** a `spawn` creates a parent and a child, and a ranged field of the child is outside its range
- **THEN** neither entity exists after the commit, and no lifecycle trigger fires for them

#### Scenario: A container made earlier in the commit counts
- **WHEN** one commit spawns a volume and then a cell ranged against it, inside the range
- **THEN** both entities exist after the commit

#### Scenario: One kept value out of range
- **WHEN** a keep run gives a ranged trait to two entities, and only the first value is outside its range
- **THEN** the first entity is unchanged, and the second carries the trait with this run's value

### Requirement: A lifecycle trigger binds its trait value
`on added T as t` SHALL bind `t` to the live value of `T` on the recipient. `on removed T as t` SHALL bind `t` to the value `T` had just before it was removed.

#### Scenario: The removed value is readable
- **WHEN** a rule removes `Burning` with `damage == 3`, and `on removed Burning as b` copies `b.damage` to `Log.last`
- **THEN** `Log.last` is `3`

### Requirement: The dump writes the variant of a state
The dump SHALL write a carried state as its slot with the declaration index of the current variant, and the variant with its field values, in the same form as the native dump.

#### Scenario: A state in the dump
- **WHEN** an entity is in the second variant of `EnemyMode`
- **THEN** the dump lists `EnemyMode` on it with variant index 1, and that variant with its fields

### Requirement: Clamped fields are projected when a value is complete
When load, `spawn`, `add`, `project` or a keep run makes the value of a trait, the interpreter SHALL first set every field, defaults included, and then project every clamped field of the trait onto its bounds, read from that value. When bounds cross, the whole operation SHALL leave the world unchanged, as a failed range check does.

#### Scenario: A default is projected onto given bounds
- **WHEN** a trait declares `let cap: int = 10` and `var fill: int clamped(max = cap) = 100`, and a handler runs `add` of it with only `cap = 200`
- **THEN** `fill` is 100 after the commit

#### Scenario: Crossed bounds stop a spawn
- **WHEN** a `spawn` gives `lo = 5` and `hi = 1` to a trait whose field declares `clamped(min = lo, max = hi)`
- **THEN** no entity exists for it after the commit

#### Scenario: Native and interpreter agree on clamped keeps
- **WHEN** the same program keeps a trait with clamped fields in both, with host edits
- **THEN** the worlds are equal after every step

### Requirement: A single trait keeps one carrier
In a commit round the interpreter SHALL refuse a `spawn` or `add` that would give a `single` trait to an entity while its carrier stays, or after the round already gave it to another entity. A refused command SHALL change nothing and start no lifecycle trigger. A carrier that the round destroys, alone or with an owner, or whose trait it removes SHALL count as gone wherever that command falls. After every round at most one live entity SHALL carry the trait.

#### Scenario: Move in either order
- **WHEN** one round removes `Terrain` from its carrier and adds it to another entity, in either command order
- **THEN** only the other entity carries `Terrain`

#### Scenario: A second spawn does nothing
- **WHEN** an entity carries `Terrain` and a handler spawns a template whose child carries `Terrain`
- **THEN** no entity of that tree exists after the commit

#### Scenario: A detached carrier stays
- **WHEN** one round detaches the carrier from its owner, then destroys the owner, and gives `Terrain` to another entity
- **THEN** the old carrier is the only one, and the last command does nothing

### Requirement: Sums into clamped fields are projected once
`+=` and `-=` into a clamped field SHALL be summed exactly until the field is written or the cascade ends, and moved into the bounds once. A read SHALL give the value that the sum so far has inside the bounds, and SHALL NOT change the result.

#### Scenario: Overshoot is not lost
- **WHEN** a field clamped to at most 10 holds 9, and one cascade adds 5, reads the field and subtracts 5
- **THEN** the read gives 10, and the field holds 9 after the cascade

### Requirement: Position, conversion and pointer functions are in the fragment
The interpreter SHALL answer `world_position` of `std.transform.flat` and `std.transform.volume` as the native backend does, also for an entity without a world transform. It SHALL run the conversions `float` and `duration`, and answer `std.input.axis` and `std.input.mouse_position` from host input state. A call that names a function through a module alias SHALL reach the same function as in the native backend.

#### Scenario: The mouse position is the host's
- **WHEN** the host sets the mouse to `(30, 40)` before a frame
- **THEN** every call of `input.mouse_position()` in that frame gives `(30, 40)`

#### Scenario: A call through an alias
- **WHEN** a program has `use std.math.vec3 as v3m` and calls `v3m.length(v)` in a `where:`
- **THEN** the program loads and the call gives the length of `v`

### Requirement: The interpreter evaluates `older`
The interpreter SHALL evaluate `older` by the creation order of its own world. It SHALL evaluate folds over older or newer matches by testing every match for every item, without the one-pass method of the backend.

#### Scenario: Agreement with the native build
- **WHEN** the differential test runs a fixture that sums over older siblings, destroys a sibling and spawns another
- **THEN** the interpreter and the native build agree after every activation

### Requirement: The interpreter runs tree walks by depth
The interpreter SHALL run a tree walk level by level of the `Parent` forest of its own world, and at each level the rules of the walk in their order. It SHALL NOT use creation order as the order of the walk.

#### Scenario: Agreement with the native build
- **WHEN** the differential test runs a fixture with a walk up and a walk down, and reparents, destroys and spawns nodes between activations
- **THEN** the interpreter and the native build agree after every activation
