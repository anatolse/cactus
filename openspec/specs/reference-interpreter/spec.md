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

### Requirement: Constructs outside the fragment are rejected
Before it runs anything, the interpreter SHALL reject a program whose reachable rules, handlers, statements or expressions use a construct outside the fragment of `spec/activation_semantics.md` §1. Each rejection SHALL be a diagnostic located at the construct, naming it and saying it is not supported by the reference interpreter. Stdlib rules the linked program records as unreachable SHALL NOT cause a rejection.

#### Scenario: A pair rule is rejected
- **WHEN** a program contains a reachable rule with `pairs:`
- **THEN** loading it fails with a diagnostic at that rule's `pairs:` line saying pair rules are not supported by the reference interpreter, and no activation runs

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
