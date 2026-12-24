# semantic-proofs Specification

## Purpose

Give contributors a repeatable way to check mathematical claims about Cactus and see exactly which assumptions each proof needs.

## Requirements

### Requirement: Independent proof check

The repository SHALL provide a documented command that checks every published theorem and example with a pinned Lean toolchain. It SHALL fail on an incomplete proof or a theorem that depends directly or indirectly on an axiom outside the documented allowlist. Building Cactus and running games SHALL remain independent of Lean.

#### Scenario: Clean proof build

- **WHEN** a contributor with the pinned toolchain runs the check from a clean checkout
- **THEN** it checks the full proof set without building the compiler or fetching third-party proof libraries

#### Scenario: A helper hides a gap

- **WHEN** a published theorem depends on a helper proved using a placeholder or a new axiom
- **THEN** the check fails even if the theorem itself contains no placeholder

### Requirement: State commands have a normal form

The proofs SHALL establish the result of any finite ordered list of accepted state additions and whole-state removals on one surviving entity. An initially final slot stays unchanged. Otherwise the first addition of a final variant wins, including its payload. If none occurs, the last command wins. An empty list preserves its input. Every present result SHALL have exactly one variant.

#### Scenario: The first final payload survives

- **WHEN** the commands enter final Dying with payload 3, enter Dying with payload 9 and remove the state
- **THEN** the proof check confirms that an initially empty slot ends in Dying with payload 3

#### Scenario: Order matters without final variants

- **WHEN** an empty slot receives an ordinary addition and a removal
- **THEN** the proofs distinguish the empty result in that order from the present result in reverse order

### Requirement: Guarded writes preserve validity at creation

The proofs SHALL establish that a kept trait with a valid history retains it through a guarded replacement, removal or unchanged slot. Validity means that each stored value passed the check when written. A failed replacement preserves the entire old slot. A candidate that always passes SHALL reduce to ordinary replacement.

#### Scenario: Half-open upper bound

- **WHEN** the candidate is 4 for the range [0, 4)
- **THEN** an existing 3 stays 3 and an empty slot stays empty

#### Scenario: A container disappears

- **WHEN** the first write passes and the container disappears before a second check of the same value
- **THEN** the original value can remain valid at creation even though the second check fails

### Requirement: Exact condition for skipping a repeated write

For a fixed candidate and a surviving recipient with no intervening slot change, the proofs SHALL establish that skipping the second guarded write preserves the slot for every starting value if and only if second success implies first success. They SHALL derive this implication for fixed bounds and settled container handles whose immutable bounds can disappear but cannot appear or change.

#### Scenario: A failed check can become successful

- **WHEN** a pending handle first fails to resolve and then supplies valid bounds for the same candidate
- **THEN** a checked counterexample shows that an initially empty slot stays empty on a skip and becomes present on a full run

#### Scenario: A different candidate recovers

- **WHEN** 4 fails for [0, 4) and the next candidate is 2
- **THEN** the model stores 2 and the repeated-candidate theorem gives no permission to skip that write

### Requirement: Proof scope is traceable

Each published law SHALL identify its Lean declaration, source claim, observations and assumptions. The documentation SHALL separate facts checked in the model from obligations on the compiler and runtime. A proof about a proposed behavior SHALL identify that status until the behavior is independently established.

#### Scenario: Guarded keep is still proposed

- **WHEN** a contributor looks up the repeated-write theorem while F13 is open
- **THEN** its entry identifies the proposed guard and excludes backend conformance, diagnostic counts and delivery order from the claim

### Requirement: Range checks survive renaming of fresh handles

For two permutations of the same distinct creation labels, match fresh handles by label and fix old handles. The proofs SHALL establish that a ranged keep accepts the same candidates when each checked integer is preserved, each checked reference is renamed, and each container's availability and bounds follow its handle.

#### Scenario: Swapped containers have different ranges

- **WHEN** containers with ranges [0, 4) and [0, 2) exchange handles and a candidate of 3 follows the first container
- **THEN** the check passes in both orders

#### Scenario: A reference still uses the original handle

- **WHEN** the same containers exchange handles but the candidate of 3 still uses the original handle
- **THEN** a checked counterexample shows that the check changes from success to failure

### Requirement: A full ranged keep run commutes with renaming

Under the same renaming and field conditions, the proofs SHALL establish for every initial slot table that moving recipients, slot contents and commands before a full run gives the same slots as moving the result afterwards. This law SHALL cover accepted and rejected writes, removal and skipping.

#### Scenario: A rejected write preserves the renamed slot

- **WHEN** a candidate of 4 follows the container with range [0, 4) to a new handle
- **THEN** the write leaves any renamed slot unchanged, including an empty slot

### Requirement: A narrowed ranged keep run respects renamed recipients

Under the same renaming, the proofs SHALL equate a full first run and a masked second run on renamed inputs with two full runs followed by renaming of the result. The mask follows recipients. Each omitted recipient must repeat its previous action with no intervening slot change. A repeated write uses the same candidate and settled references whose bounds can disappear but cannot appear or change. Equality covers stored slots only.

#### Scenario: A selected removal and an omitted write after container loss

- **WHEN** two fresh recipients exchange handles, both first receive 3 in [0, 4), and the second run selects one for removal and omits the other's repeated write after its container disappears
- **THEN** the selected recipient's renamed slot is empty and the other retains its renamed value, exactly as in the renamed result of two full runs
