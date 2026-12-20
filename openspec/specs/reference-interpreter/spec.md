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
The interpreter SHALL change the world only when the host makes an activation request of §5: startup arrivals, `load`, `unload`, a phase activation with the values of the phase's fields, or a host event. A root frame request is a sequence of phase activations and one host drain, made for the host. The §6 model SHALL NOT depend on phase cadence.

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

### Requirement: Programs outside the fragment are rejected
Before it runs anything, the interpreter SHALL reject a program whose reachable rules, handlers, statements or expressions use a construct outside the fragment of `spec/activation_semantics.md` §1. Each rejection SHALL be a diagnostic located at the construct, naming it and saying it is not supported by the reference interpreter. Stdlib rules the linked program records as unreachable SHALL NOT cause a rejection.

#### Scenario: A relation is rejected
- **WHEN** a program contains a reachable rule whose handler runs `add R(a, b)` for a declared relation `R`
- **THEN** loading it fails with a diagnostic at that statement saying relations are not supported by the reference interpreter, and no activation runs

#### Scenario: Unreachable stdlib rules are ignored
- **WHEN** a program uses `std.core` and contains only fragment constructs
- **THEN** it loads, and stdlib rules outside the fragment that no archetype of the program reaches cause no diagnostic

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
The interpreter SHALL write the world at an activation boundary as text determined by the `≈_ord` observation of §3.6: live entities in creation order with their traits and field values, every identity written as its creation rank with stale handles marked, floats written exactly, and the delayed entries of each clock. Raw handle values SHALL NOT appear.

#### Scenario: Two runs give the same dump
- **WHEN** the same program is run twice with the same activation requests
- **THEN** the two dumps are byte-identical

#### Scenario: A stale handle is shown as stale
- **WHEN** a field holds the identity of an entity that was destroyed
- **THEN** the dump writes that field as the destroyed entity's creation rank marked stale

#### Scenario: Floats are exact
- **WHEN** a field holds a float that has no short decimal form
- **THEN** the dump writes a form that reads back to the same bits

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
