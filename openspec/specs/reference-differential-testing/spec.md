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
The comparison SHALL use one scenario for every fixture: startup arrivals and `load`, then 120 frames with `dt = 1/60` s, then `unload`. Each frame SHALL activate the program's phases as `phase-activation-model` defines for one root frame. No input is pressed and no host event is posted.

#### Scenario: Steps are compared in order
- **WHEN** the comparison runs
- **THEN** the observations are compared after `load`, after each of the 120 frames and after `unload`, in that order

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
