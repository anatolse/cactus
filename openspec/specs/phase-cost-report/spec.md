## Purpose

Show the shape of each step's cost as terms in entity populations, so authors can see which handlers grow with which part of the world without running the game.

## Requirements

### Requirement: The CLI reports cost terms per root
The CLI SHALL accept `--report-cost`. With it, the CLI SHALL print, for every phase and host-event root of the linked program (an event no handler emits), each handler the root can activate, in that root's canonical schedule order, with its canonical identity and its cost term. The canonical schedule order SHALL follow schedule edges and immediate deliveries and break ties by canonical identity. The report SHALL depend only on the linked program and SHALL NOT change the generated output. Without the option, nothing SHALL be printed.

#### Scenario: Report for a small game
- **WHEN** the user runs `cactus game.cactus --report-cost` on a program with one `tick` rule over `each: Unit`
- **THEN** the output lists the `tick` root and that handler with the term `N(Unit)`

#### Scenario: Output is stable
- **WHEN** the same program is compiled twice with `--report-cost`, once with its rules in another file order
- **THEN** both reports are identical

### Requirement: Cost terms name populations and factors
A handler's term SHALL be the product of its pass's rows and the world scans one row runs: scans in sequence add, and a scan inside a loop over another scan multiplies. The rows SHALL be `N(T)` for a unary domain driven by trait `T`, `N(*)` for a unary domain that requires no trait, `N(A)·k` for an accelerated pair join, `N(A)·N(B)` for a pair product, `1` for a selectionless or lifecycle handler, `cells(T)` per carrier for a rule over the cells of `T`, and `live(T: f)` per carrier when the rule keeps rest over the cell fields `f`; a pair of cells adds `·k`. A rule with `repeat: N` SHALL carry the factor `×N`. An event handler's term SHALL start with `per event:` and a lifecycle handler's with `per delivery:`. A population SHALL be shown as the number of named carriers when only named entities carry the trait, as `1` for a `single` trait, and SHALL be marked `never destroyed` when the compiler warned that a template carrying the trait is spawned repeatedly and never destroyed. The report SHALL NOT call a population unbounded.

#### Scenario: Accelerated join
- **WHEN** a `fixed_tick` pair rule joins `Unit` to `Tile` through a key lookup
- **THEN** its term is `N(Unit)·k`

#### Scenario: Per-row scan
- **WHEN** a `tick` rule over `each: Unit` calls `physics.query_overlap_all(self, MASK, self)` in its body
- **THEN** its term is `N(Unit)·N(*)`

#### Scenario: A rule that requires no trait
- **WHEN** an `unload` rule selects with only `without: KeepOnLoad`
- **THEN** its term is `per event: N(*)`

#### Scenario: A population that is never destroyed
- **WHEN** a recurring rule spawns `Spark` with no destroyer and another rule has `each: Spark`
- **THEN** that rule's term shows `N(Spark)` marked `never destroyed`

#### Scenario: A repeating rule
- **WHEN** a pair rule with an accelerated join declares `repeat: 3`
- **THEN** its term is `N(A)·k ×3`

#### Scenario: Rules over cells
- **WHEN** one rule over the cells of a `single` trait `Room` keeps rest over `gas` and another visits every cell
- **THEN** their terms are `live(Room: gas)` and `cells(Room)`

### Requirement: Keep rules show their evaluation level
The line of a keep rule SHALL show its evaluation level. A rule evaluated by changes SHALL show `keep delta` and a term in changed entities, written `Δ(T)`. A rule evaluated over its whole domain SHALL show `keep full`, its term in `N`, and the construct that forces full evaluation: a read beyond the row's own bindings, an unbound relation test, a derived relation, or a pair plan with no lookup from either binding. The report SHALL say once that any keep rule is skipped when none of its inputs changed.

#### Scenario: A delta keep
- **WHEN** a unary keep rule reads only fields of its own row
- **THEN** its line shows `keep delta` and the term `Δ(Unit)`

#### Scenario: A full keep names its reason
- **WHEN** a keep rule's `where:` reads the named entity field `Door[Gate].open`
- **THEN** its line shows `keep full` and names that named entity read

#### Scenario: One added term changes the level
- **WHEN** a delta keep rule gains a `where:` term that reads a derived relation
- **THEN** the next report shows it as `keep full` and names the derived relation

### Requirement: Each root lists its depth and delayed cycles
For each root the report SHALL print its static cascade depth and each delayed cycle group it reaches, by the canonical identities of the group's handlers.

#### Scenario: A delayed cycle
- **WHEN** a `fixed_tick` root reaches two handlers that emit events to each other
- **THEN** the report lists one delayed cycle group with both handlers under `fixed_tick`

### Requirement: Phase handlers show their evaluation level
The line of a handler that a frame phase activates and that is not a keep rule SHALL show its evaluation level. A handler evaluated by changes SHALL show `delta` and a term in changed entities, written `Δ(T)`. A handler skipped only when nothing changed SHALL show `full`, its term in `N`, and the construct that prevents delta evaluation. The report SHALL say once that delta and full handlers are skipped when none of their inputs changed.

#### Scenario: A delta appearance rule
- **WHEN** a `tick` rule over `each: Tile` sets `cell.texture` from `tile.kind`
- **THEN** its line shows `delta` and the term `Δ(Tile)`

### Requirement: Phase handlers that run every activation show why
The line of a phase handler that runs on every activation and assigns a field SHALL show `every activation` and the first construct that forces it. That construct is one of these: an emit, a spawn, a destroy, a trait or relation change, a write outside its own rows, a phase payload read, an input read, a clock, randomness, a world scan, a call that is not pure, a read of a field it writes other than by a join write, or a read of a trait a user extern rule writes.

#### Scenario: A handler that emits
- **WHEN** a `tick` rule assigns a field and emits an event to each of its rows
- **THEN** its line shows `every activation` and names the emit

#### Scenario: One added read changes the level
- **WHEN** a delta handler's body gains a read of `tick.dt`
- **THEN** the next report shows it as `every activation` and names the `dt` read

#### Scenario: A read of a stdlib extern write is no reason
- **WHEN** a `tick` rule sets `camera.target` from the `WorldTransform` of its own rows, and only stdlib extern rules write `WorldTransform`
- **THEN** its line does not name an extern rule, and shows `delta` or `full` unless another construct forces every activation

#### Scenario: A join write is no reason
- **WHEN** a `tick` rule only sets `draw.visible = false` on its own rows
- **THEN** its line shows `delta`, not `every activation`

### Requirement: Each pass shows the access method the backend chose
The line of each handler SHALL show, after its cost term, the access method the backend chose for its pass: how rows are found (such as storage walk, sort, relation rows or cells), and for a pair pass the join method (such as SAP, grid, shared static store, dense index, hashed index, union or nested loop). The cost term SHALL stay the same whichever method the backend chose. The method text SHALL be the one the generated code uses.

#### Scenario: A spatial join run by SAP
- **WHEN** a pair rule joins bodies to walls by overlapping colliders, and the walls can move
- **THEN** its line shows the term `N(Body)·k` and the method `SAP`

#### Scenario: A static spatial join uses an index
- **WHEN** a pair rule joins bodies to solid cells that no handler moves
- **THEN** its line shows the term `N(Body)·k` and the method `shared static store`

#### Scenario: An equality join on ranged keys
- **WHEN** a pair rule equates cell coordinates that are `let` fields declared in range of their volume
- **THEN** its line shows the method `dense index`

#### Scenario: The report and the code agree
- **WHEN** a program is compiled once with `--report-cost` and once to C++
- **THEN** each pass's reported method is the one its generated code runs

### Requirement: Phase handlers show their field fold
The line of a phase handler in a fold of several members SHALL show the fold's fields and the handler's position among the members, as `fold ModelRenderer.color 2/4`. A handler whose write would join a fold but cannot SHALL show the first reason on its line: a read of the field between two writers, an accumulation, or a construct that makes it run on every activation.

#### Scenario: Layered marker colors
- **WHEN** four `tick` rules set `draw.color` of map markers, ordered by `after:`
- **THEN** each of their lines shows `fold ModelRenderer.color` and its position from `1/4` to `4/4`

#### Scenario: A reader cuts the fold
- **WHEN** rule A sets `draw.color`, rule B reads it, and rule C sets it after B
- **THEN** the lines of A and C name B's read of `ModelRenderer.color` as the reason they are in no fold

### Requirement: Relation joins do not force a full keep
A relation test that links a pair's two bindings, a relation test whose end is a row binding's end, and a row binding of a stored or kept relation SHALL NOT make the report show `keep full`. A row binding of a derived relation SHALL show `keep full` and name the derived relation.

#### Scenario: A pair linked by a relation test
- **WHEN** a keep pairs `tile: Tile` with `owner: Player` under `where: OwnedBy(tile, owner)`
- **THEN** its line shows `keep delta`

#### Scenario: Pairs of relation rows
- **WHEN** a keep pairs `owner: OwnedBy` with `step: Walk` under `owner.from == step.from`
- **THEN** its line shows `keep delta`

#### Scenario: Rows of a derived relation
- **WHEN** a keep pairs `a: Tile` with `r: Reach` under `r.from == a`, with `Reach = closure(Territory)`
- **THEN** its line shows `keep full` and names the derived relation `Reach`

### Requirement: One-pass folds have their own term
The term of a pass that folds older or newer matches in one pass SHALL be `N(A) + N(B)`, or `N(A)` when both bindings have the same domain. Its method SHALL be `sibling fold` when the only join key is the parent of both bindings, else `prefix fold`. `--explain-rule` SHALL print the same method and the location of the `older` call. When a `reduce per` rule with `older` in its `where:` does not run this way, it SHALL name the clause that prevents it.

#### Scenario: One domain
- **WHEN** a `tick` rule over `item: Node` and `other: Node` counts the older nodes of the same lane
- **THEN** its line shows `N(Node)` and `via prefix fold`

#### Scenario: Siblings
- **WHEN** a `late_tick` rule counts the older nodes with the same parent
- **THEN** its line shows `via sibling fold`

#### Scenario: A clause prevents it
- **WHEN** a reducer input of such a rule reads `item`
- **THEN** the report shows the ordinary term, and `--explain-rule` names that reducer

### Requirement: The report marks tree walks
The line of a handler in a tree walk SHALL show, after its access method, `parents first` or `children first`. When the walk has several rules, each line SHALL also name the others. The cost term SHALL be the one of the same join without a walk.

#### Scenario: A sum over the subtree
- **WHEN** a rule projects to each node a sum over its children
- **THEN** its line shows `children first`

#### Scenario: Two rules
- **WHEN** rules `PlaceInStack` and `PlaceInGrid` form one walk
- **THEN** the line of each shows `parents first` and the name of the other
