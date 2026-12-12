# incremental-shortest-relations Specification

## Purpose
Keep the cached searches of a `shortest` relation current while its source relation changes, so a small change to the graph costs work near the change, not a new search per goal or source.

## Requirements
### Requirement: A repaired search equals a full search
After the source relation of `shortest(R, by = f)` changes, every row a pass reads from a kept search SHALL equal the row a full search over the pass's snapshot would give: the same rows, the same `distance`, the same `next` (including the oldest-first tie-break), and the same row order. No program SHALL behave differently because a search was repaired.

#### Scenario: A tie decided by a new edge
- **WHEN** a goal's search has a source whose two cheapest chains start at the same cost, and a new row of `R` adds a third chain of that cost whose first step is older than both
- **THEN** the next pass reads that older step as `next`, as a full search would give

#### Scenario: Zero-cost rows
- **WHEN** `R` holds rows with cost `0` or a negative cost, including a cycle of them, and rows are added and removed between passes
- **THEN** every read row equals the full search's row

### Requirement: Added rows and lower costs repair only improved entities
When rows of `R` are added, or a row's cost goes down, the backend SHALL update a kept search by visiting only the entities whose least cost or first step improves, and the neighbours it reads to decide that. It SHALL NOT run a full search for that key.

#### Scenario: A dug tile
- **WHEN** a goal on an 85 × 85 grid is cached and one tile opens, adding its links to its four neighbours
- **THEN** the next pass that reads the goal runs no full search, and its rows give the new shorter distances through the tile

#### Scenario: A row that improves nothing
- **WHEN** an added row leads into an entity that no chain reaches the goal from
- **THEN** the goal's rows stay as they were and no entity is visited beyond that row's ends

### Requirement: A removed row changes only the searches whose chains used it
When a row of `R` is removed, or its cost goes up, the backend SHALL leave a kept search unchanged if the row was not the chosen step of any entity's least-cost chain in it. A chosen step is the step `next` names toward a goal, or the step a source's chain reached an entity by. A search whose chosen chain used the row SHALL be computed again in full. Other kept searches SHALL still be repaired.

#### Scenario: A row no chain used
- **WHEN** a removed row was not the chosen step of any entity in a goal's search
- **THEN** the goal's rows do not change and the goal's search is not computed again

#### Scenario: A door closes on a path
- **WHEN** two goals are cached, a removed row lies on a chosen chain of the first goal's search only
- **THEN** the first goal's search is computed again in full, the second goal's search runs no full search, and both equal full searches

### Requirement: Only searches read since the last change are kept
On a change of `R`, the backend SHALL repair the searches that some pass read since the previous change of `R`, and SHALL drop every other search. A dropped search SHALL be computed in full on its next read.

#### Scenario: A walker that moved on
- **WHEN** a source's search was read on one frame, the walker moved to another tile, and `R` then changes
- **THEN** the old tile's search is dropped, not repaired

#### Scenario: A goal read every tick
- **WHEN** a goal's search is read by a pass on every tick and `R` changes between two ticks
- **THEN** the search is repaired and stays cached

### Requirement: Unknown or large changes fall back to full searches
When the change feed of `R` reports that everything may have changed, the backend SHALL drop every search, as before this change. This happens when `R` is itself a derived relation, after a restore, and after a change larger than the change-feed threshold. The rows a pass reads SHALL be the same either way.

#### Scenario: A rebuilt source
- **WHEN** `R` is a `closure` or `components` relation and its rows change
- **THEN** the next read of a `shortest(R)` search computes it in full

#### Scenario: Restore
- **WHEN** a world is restored
- **THEN** the first read of every search computes it in full from the restored rows

### Requirement: The check build proves every repair
In the check build of `change-feeds`, every repaired search SHALL also be computed in full and compared. A difference SHALL fail and name the relation, the key and the first differing row.

#### Scenario: A wrong repair
- **WHEN** a repair leaves one row's `next` different from the full search's
- **THEN** the check-mode test fails and names the relation, the key and that row
