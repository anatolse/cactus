# reference-differential-testing Specification

## Purpose
Check the native backend against the reference interpreter on the existing headless fixtures, so that any difference between the two implementations of the activation semantics is found by the normal test suite and explained by a recorded finding.
## Requirements
### Requirement: Every headless fixture is compared with the reference interpreter
Each headless-behavior test executable, except one built with the linearization harness, SHALL contain one comparison test case for its fixture, with no further C++ build than the one the headless test already makes. The comparison SHALL run the fixture natively and in the reference interpreter with the same scenario and compare the two observations after each step.

#### Scenario: A new headless test is compared without extra setup
- **WHEN** a headless-behavior test is registered for a fixture that the reference interpreter loads
- **THEN** its executable runs the comparison test case, and no `.cactus` file, scenario or list entry had to be written for it

#### Scenario: Matching worlds pass
- **WHEN** the native world and the interpreter world are equal after every step
- **THEN** the comparison test case passes

### Requirement: One scenario drives every fixture
The comparison SHALL use one scenario for every fixture: startup arrivals and `load`, then 120 frames with `dt = 1/60` s, then `unload`. Each frame SHALL activate the program's phases as `phase-activation-model` defines for one root frame. Before each frame after the first, the harness SHALL decide from the fixture's seed whether to submit one host edit of one to three commands to both sides, then drain the host on both sides, then run the frame. No input is pressed and no host event is posted.

#### Scenario: Steps are compared in order
- **WHEN** the comparison runs
- **THEN** the observations are compared after `load`, after each of the 120 frames and after `unload`, in that order

#### Scenario: The first frame is quiet
- **WHEN** the comparison runs any fixture
- **THEN** no host edit is submitted before frame 1

#### Scenario: Host edits reach most fixtures
- **WHEN** a fixture has at least one entity carrying a trait the fixture declares
- **THEN** at least one host edit is submitted during the 120 frames

### Requirement: The observation is the canonical world dump
Both sides SHALL be observed as the canonical world dump of the reference interpreter: live entities in creation order with their traits and field values, identities written as creation ranks with stale handles marked, floats written exactly, and the delayed entries of each clock with their occurrence and recipient. A handle to a destroyed entity SHALL be written with the rank that entity had.

#### Scenario: A stale handle compares by rank
- **WHEN** a field on both sides holds a handle to an entity destroyed earlier
- **THEN** both dumps write that field as the destroyed entity's creation rank marked stale

#### Scenario: Delayed entries are observed
- **WHEN** an occurrence waits on a clock at the end of a step
- **THEN** both dumps list it under that clock

### Requirement: A difference names its first step and line
When the observations differ, the comparison test case SHALL fail and report the fixture, the first step whose observations differ, the first differing line of each side, and the step before it as context.

#### Scenario: A field differs after a frame
- **WHEN** a field value differs between the sides for the first time after frame 3
- **THEN** the failure names frame 3 and shows the native line and the interpreter line for that field

### Requirement: Fixtures outside the fragment are skipped with the reason
When the reference interpreter rejects the fixture, the comparison test case SHALL be skipped, not failed, and SHALL name the first rejected construct with its location.

#### Scenario: A pair rule skips the comparison
- **WHEN** the fixture has a reachable rule with `pairs:`
- **THEN** the comparison test case is reported as skipped with the message that pair rules are not supported by the reference interpreter and the rule's location

### Requirement: Known differences are listed with their finding
The repository SHALL keep a list of known differences. Each entry SHALL name the fixture, the first differing step, the first differing line of each side and the finding that explains it. A difference that matches its entry SHALL pass. A listed difference that no longer occurs, or occurs at another step or line, SHALL fail and ask for the entry to be updated or removed. A difference with no entry SHALL fail.

#### Scenario: A listed difference passes
- **WHEN** the first difference of a fixture equals its entry naming §10 F7
- **THEN** the comparison test case passes

#### Scenario: A fixed difference asks to remove its entry
- **WHEN** a fixture has an entry but both sides now give equal observations
- **THEN** the comparison test case fails and says the entry is stale and should be removed

### Requirement: Relation rows are part of the observation
Both sides SHALL write the rows of every stored and kept relation in row position order, each end as a creation rank and each field exactly, as part of the canonical world dump. Derived relations SHALL NOT be observed, so that observing does not change which derived results the native side keeps.

#### Scenario: Row positions are compared
- **WHEN** the native side holds a kept relation's rows in a different position order than the interpreter
- **THEN** the comparison fails at the first step where the orders differ and shows both rows

### Requirement: Perf fixtures are compared at a small declared size
Every perf fixture SHALL declare a world size small enough for the reference interpreter to run the comparison scenario, with each changed input still below a quarter of its keep domain. A perf benchmark SHALL set the size it measures from the host before `load` and SHALL NOT depend on the declared default.

#### Scenario: A benchmark keeps its measured size
- **WHEN** a perf fixture declares `size = 16` and its benchmark measures `4096` movers
- **THEN** the benchmark sets `4096` before `load`, and the comparison runs the fixture with `16`

### Requirement: Churn fixtures change keep inputs every frame
The repository SHALL provide fixtures whose own rules change the inputs of kept traits, kept relations and derived relations in most frames from a seeded generator, without host input, so that the comparison scenario reaches runs after the first one. Together they SHALL change trait fields, add and remove stored rows, and spawn and destroy relation ends.

#### Scenario: A kept fact changes after the first run
- **WHEN** a churn fixture runs the comparison scenario
- **THEN** at least one kept trait is added or removed after frame 1, and both sides agree in every frame

### Requirement: Host edits stay within what the compiler relies on
The harness SHALL build each host edit only from commands a rule of the fixture could legally issue, on traits and relations the fixture's own modules declare. It SHALL NOT write a kept, projected or derived trait or relation, write a `let` field except by `add T:`, give a `single` trait a second carrier, add a second row at a `one` end, or leave an entity with a trait set its origin cannot reach.

#### Scenario: A kept trait is never edited
- **WHEN** a fixture keeps `LowHealth` and carriers of `Health` exist
- **THEN** no host edit adds, removes or sets `LowHealth`, while edits may set `Health.current`

#### Scenario: An unreachable trait set is never made
- **WHEN** no origin of the fixture can carry `Tile` and `Player` together
- **THEN** no host edit adds `Player` to a carrier of `Tile`

### Requirement: Host edit values look like the fixture's own
A value in a host edit SHALL come from the same field, trait or relation of another entity or row where one exists, and otherwise from a small change of the current value.

#### Scenario: A copied value
- **WHEN** two carriers of `Tile` hold `weight` 2 and 5 and the harness sets the first one's `weight`
- **THEN** the new value is 5 or a small change of 2

### Requirement: The host edit sequence is reproducible
The harness SHALL derive each fixture's seed from its test name, and SHALL use a seed from the environment instead when one is set. The same seed and fixture SHALL give the same host edits on every run and platform. A failing comparison SHALL report the seed and every host edit submitted before the first difference.

#### Scenario: A failure can be replayed
- **WHEN** a comparison fails after host edits
- **THEN** the failure message names the seed, and running the test again with that seed in the environment reproduces the same difference
