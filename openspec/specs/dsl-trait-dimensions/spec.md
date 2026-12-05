## Purpose

Let a trait declare dimensions so that each of its `var` fields holds one value per carrier and per cell of those dimensions, with cell access, rules over cells, and a compile-time proof that lets a rule skip cells that hold their defaults.

## Requirements

### Requirement: Dimension declaration
A trait body SHALL accept one to four lines `dim name: type`, where the type is an enum or `int in range(a, b)`. An `int` range SHALL be half-open, with the meaning of a ranged `let` field, and each bound SHALL read only literals, constants and `let` fields of the same trait. A trait with at least one dimension is a *dimensioned trait*; the entity that carries it is the *carrier*; one choice of a value for every dimension is a *cell*. `dim` SHALL be a contextual word: it starts a dimension only at the start of a line in a trait body when an identifier and `:` follow, and stays an ordinary identifier elsewhere. A dimensioned trait MAY be `single` and MAY be `pub`.

In a dimensioned trait a `let` field SHALL belong to the carrier, and every `var` field SHALL be a *cell field*: one value per cell. A cell field SHALL have type `bool`, `int`, `float`, `duration`, an enum or a vector type, and a default that is a constant expression.

The following SHALL each be a source-located error: `dim` in a state variant, a relation, a struct or an event; a fifth dimension; a dimension of another type; an `int` dimension without a range; a bound that reads a `var` field, another trait or a call; two dimensions or a dimension and a field with one name; a cell field without a default, with a non-constant default, or of another type; `persist` on a cell field; a dimensioned trait as the target of `project` or `keep`; a dimensioned trait with no cell field.

#### Scenario: An enum dimension
- **WHEN** a trait declares `dim item: Item` and `var count: int = 0`, and `Item` has three values
- **THEN** compilation accepts it and each carrier has three cells

#### Scenario: Two ranged dimensions on a single trait
- **WHEN** a `single trait Room` declares `dim x: int in range(0, 64)`, `dim y: int in range(0, 48)` and `var gas: float = 0.0`
- **THEN** compilation accepts it and the one carrier has 64 by 48 cells

#### Scenario: A duration cell field
- **WHEN** a dimensioned trait declares `dim x: int in range(0, 16)` and `var regrow: duration = 0s`
- **THEN** compilation accepts it and every cell's `regrow` starts at zero units

#### Scenario: Bounds from let fields
- **WHEN** a trait declares `let width: int = 4` and `dim x: int in range(0, width)`, and one entity is spawned with `width = 8`
- **THEN** that entity has eight cells along `x` and an entity with the default has four

#### Scenario: A cell field without a default
- **WHEN** a dimensioned trait declares `var count: int`
- **THEN** the compiler reports an error saying a cell field needs a constant default

#### Scenario: The word stays an identifier
- **WHEN** a trait declares `var dim: int = 0` and a handler reads it
- **THEN** compilation accepts it

### Requirement: Cells always hold a value
When a value of a dimensioned trait is made (a declared entity, `spawn`, `add`), every cell of every cell field SHALL hold the field's default. An entity body, template body or override block SHALL assign only `let` fields of a dimensioned trait; assigning a cell field there SHALL be an error. `add T:` on a carrier SHALL replace the trait whole, so every cell returns to its default. `remove T` and destroying the carrier SHALL drop every cell. A cell SHALL NOT be created or destroyed on its own.

Each `int` range SHALL hold at most 1048576 values. When the bounds of a made value break that limit, the operation SHALL do nothing and report a fault that names the trait and the dimension, as a failed ranged check does. A range with `a >= b` SHALL give no cells.

A save SHALL NOT record cell fields. After a restore every cell of a restored carrier SHALL hold its default.

#### Scenario: Fresh carrier
- **WHEN** an entity with `Stock` is spawned and no handler has written it
- **THEN** every read of `count` for that entity gives 0

#### Scenario: Replacing the trait
- **WHEN** a handler runs `add Stock` on an entity whose `count` for `Item.Key` is 2
- **THEN** every `count` of that entity is 0 after the commit

#### Scenario: Cell field in an entity body
- **WHEN** an entity body writes `Stock: count = 5`
- **THEN** the compiler reports an error saying cells are written by handlers

### Requirement: Cell access
A cell field SHALL accept `e[T][keys].field` on a supported carrier, and `T[keys].field` or `alias[keys].field` for a visible selected carrier trait in a unary scope. Without a visible carrier binding of that name, the existing single-trait lookup SHALL apply. Selected-trait indexing SHALL obey the binding's normal visibility and write permissions.

#### Scenario: Carrier and key validation
- **WHEN** a cell access names its carrier explicitly
- **THEN** the carrier must be `self`, a pair or filter binding that requires T, or a named entity declaring T
- **AND** the keys must match all dimensions in order and type, while `e[T].name` can read a carrier let field

#### Scenario: Cell access contexts
- **WHEN** a handler or clause reads a cell
- **THEN** it may do so wherever it may read the carrier field, and a handler may write wherever the field is writable
- **AND** a cell access in a function, constant, template body or entity body is an error

#### Scenario: Cell values and writes
- **WHEN** a handler uses an out-of-range integer coordinate
- **THEN** a read returns the field default and a write does nothing
- **AND** an in-range write is immediately visible to later reads

#### Scenario: Contracts and incremental evaluation
- **WHEN** a handler accesses a cell field
- **THEN** its contract records the trait field and ordinary read or write kind, including exact merging for float and vector addition and subtraction, and contract audit checks every access
- **AND** self, selected carrier and unary cell alias access are own-row, while global singleton and pair cell access are not
- **AND** a field write invalidates that carrier for dependent keeps. A keep reading through its own binding keeps its level, and a keep reading global singleton cells uses full evaluation with that trait as its reason
- **AND** global singleton indexing retains its existing requirement and contract semantics

#### Scenario: Taking one item
- **WHEN** a unary rule over `Stock` carriers runs `self[Stock][Item.Grenade].count -= 1`
- **THEN** only that entity's grenade count changes

#### Scenario: Short form for a single trait
- **WHEN** a unary rule over sources runs `Room[grid.cell(tf.position.x, 0.0, STEP), grid.cell(tf.position.y, 0.0, STEP)].gas += src.rate * t.dt`
- **THEN** the gas at the source's cell grows by that amount

#### Scenario: Two writers of one cell
- **WHEN** two unordered handlers each add to the same cell in one activation
- **THEN** compilation needs no order between them and the cell holds the exact sum

#### Scenario: Outside a range
- **WHEN** a handler writes `Room[-5, 0].gas = 1.0`
- **THEN** no cell changes and no fault is reported

#### Scenario: Cell read in where
- **WHEN** a unary keep rule over guards declares `where: Room[grid.cell(tf.position.x, 0.0, STEP), grid.cell(tf.position.y, 0.0, STEP)].gas > 0.3` and `keep InGas`
- **THEN** exactly the guards whose cell holds more than 0.3 carry `InGas` after the run

#### Scenario: Wrong number of values
- **WHEN** a handler reads `Room[3].gas` and `Room` has two dimensions
- **THEN** the compiler reports an error naming both dimensions

#### Scenario: Disjoint carriers write one cell field
- **WHEN** two cell rules over `h in Heat` each run `h.value += 1.0`, one with `each: h in Heat, Hot` and one with `each: h in Heat, Cold`, and no reachable archetype carries both `Hot` and `Cold`
- **THEN** compilation needs no order between the two handlers

#### Scenario: A keep reads its carrier's cells
- **WHEN** a keep rule over `Stock` carriers keeps `HasKey` with `where: self[Stock][Item.Key].count > 0`, and a handler adds a key to one carrier
- **THEN** after the next commit only that carrier gains `HasKey`, and the keep is recorded at the delta level

#### Scenario: A keep reads a single trait's cells
- **WHEN** a keep rule over guards reads `Room[i, j].gas` in its `where:`
- **THEN** the keep is recorded at the full level with the read of `Room` as its reason, and it does not run in an activation where no handler wrote `Room.gas`

#### Scenario: Audit of a cell write
- **WHEN** an audited fixture runs a handler that writes a cell field its contract does not list
- **THEN** the audited test fails and names the handler and the field

#### Scenario: Selected carrier and alias
- **WHEN** two entities with Stock start with zero keys and a rule uses `each: Stock` and `Stock[Item.Key].count += 1`
- **THEN** each entity gains one key and its other counts stay zero
- **AND** using `each: Stock as stock` and `stock[Item.Key].count` gives the same result and field contract as explicit access through `self`

#### Scenario: Selected singleton and global singleton
- **WHEN** a rule selects Room and indexes its selected name, while a rule over guards indexes the unselected single trait Room
- **THEN** only the first access is own-row and the second keeps the existing global singleton dependency

#### Scenario: Unselected ordinary trait
- **WHEN** a rule with no Stock binding indexes `Stock[Item.Key].count` and Stock is not single
- **THEN** the compiler reports a source-located error

### Requirement: Unary rules over cells
A dimensioned trait in `each:` SHALL select carriers with or without an alias. Only `c in T` SHALL enumerate cells. The alias in `T as t` names the carrier trait. A unary domain SHALL accept at most one cell entry, whose source must be a dimensioned trait. Its cell binding exposes writable cell fields, read-only dimensions, and the carrier ID. Other positive and negative filters SHALL select carriers.

#### Scenario: Row order and current entity
- **WHEN** a unary cell rule visits its rows
- **THEN** carriers run in creation order and cells run in dimension order, first dimension major and enums in declaration order
- **AND** a targeted event selects only its recipient's rows and self denotes the carrier in scopes that retain it

#### Scenario: Group and pass boundaries
- **WHEN** a cell rule uses a reduction or repeats
- **THEN** global reduction folds all rows into one group, and reduction per self includes a group for every carrier even if all its rows were filtered out, with one handler invocation per group
- **AND** each permitted repeat pass derives its rows and rest classification from the world left by the previous pass

#### Scenario: Unsupported cell-rule operations
- **WHEN** a cell rule declares order by, limit, keep, a lifecycle trigger or a drawing stage
- **THEN** the compiler reports a source-located error. Reading a cell in a stage handler is also an error

#### Scenario: Decay in every cell
- **WHEN** a cell rule over `c in Room` declares `where: c.gas > 0.0` and its handler lowers `c.gas`
- **THEN** each cell with gas is lowered once per activation

#### Scenario: Total per carrier
- **WHEN** a cell rule over `s in Stock` declares `reduce per self: total = sum(s.count)` and its handler stores `total` in another trait of `self`
- **THEN** each carrier gets the sum of its own counts, and a carrier with nothing gets 0

#### Scenario: Requirement without alias
- **WHEN** a rule lists `Stock` in `each:` with no alias
- **THEN** its handler runs once per carrier

#### Scenario: Two aliased dimensioned traits
- **WHEN** `each:` lists `Matter as m` and `Heat as h`, both dimensioned
- **THEN** the rule selects their common carriers once each and both aliases name traits

#### Scenario: Repeated spread
- **WHEN** the spreading cell pair rule of the next requirement declares `repeat: 2`, and it is the only rule that writes `Room.gas`
- **THEN** after one activation every cell holds the value it holds after two activations of the same rule without `repeat:`

#### Scenario: Cells in a render pass
- **WHEN** a drawing rule declares `each: c in Room`
- **THEN** the compiler reports an error saying a drawing rule draws entities

#### Scenario: Cell access in a stage
- **WHEN** a fragment handler reads `Room[2, 3].gas`
- **THEN** the compiler reports an error saying a stage handler does not read cells

#### Scenario: Too many cell sources
- **WHEN** a rule declares `each: m in Matter, h in Heat`
- **THEN** the compiler reports the second cell source at its location

#### Scenario: Alias with no cell member reads
- **WHEN** a carrier has three cells and a handler emits one event without using its declared alias
- **THEN** `each: Stock as s` emits once and `each: s in Stock` emits three times

#### Scenario: Carrier alias used as a cell
- **WHEN** `each: Stock as s` is followed by `s.count` and count is a cell field
- **THEN** the diagnostic identifies the missing cell selection and suggests indexing the trait or writing `s in Stock`

### Requirement: Pair rules over cells
A `c in T` pair entry SHALL bind cells of dimensioned trait T. A colon binding listing T SHALL select carrier entities. A cell pair SHALL contain two explicit cell bindings of the same trait on the same carrier. Each cell binding exposes its cell fields, dimension values and `.carrier` entity ID. Rows SHALL follow left-binding-major order.

#### Scenario: Bounded cell-pair predicate
- **WHEN** the compiler checks the top-level conjuncts of the pair's where clause
- **THEN** it requires either `adjacent(a, b)` or `b.carrier == a.carrier` together with equalities fixing every dimension of b from values independent of b
- **AND** an or of and-chains qualifies only when every branch fixes all dimensions
- **AND** fixing the second carrier to another entity, mixing cell and entity or relation-row bindings, or using different dimensioned traits is a source-located error

#### Scenario: Meaning of adjacent
- **WHEN** a top-level cell-pair conjunct calls `adjacent(a, b)`
- **THEN** it holds exactly when both cells have the same carrier and differ by one in exactly one integer dimension while matching in every other dimension
- **AND** use elsewhere is a source-located error

#### Scenario: Scoped carrier exclusions
- **WHEN** the first binding opens a block with `here in T:` and declares one indented `without:` clause
- **THEN** that clause excludes carriers with any listed trait, with the same exclusion semantics as an entity binding

#### Scenario: Retained cell writes
- **WHEN** a pair rule reduces per its first cell binding
- **THEN** it computes aggregates from a single snapshot before running any handlers and permits writing the retained cell's fields
- **AND** all other cell bindings are read-only

#### Scenario: Spreading to neighbours
- **WHEN** a cell pair rule over `here in Room` and `there in Room` declares `where: adjacent(here, there)`, `reduce per here: net = sum((there.gas - here.gas) * 0.1)` and its handler runs `here.gas += net`
- **THEN** after one activation a single cell of gas 1.0 holds 0.6 and each of its four neighbours holds 0.1

#### Scenario: Edge of a range
- **WHEN** the same rule runs for the cell at `x = 0`, `y = 0`
- **THEN** its group folds two rows

#### Scenario: Walls in the same trait
- **WHEN** `Room` also declares `var wall: bool = false` and the rule adds `where: not there.wall and not here.wall`
- **THEN** no gas moves into or out of a wall cell

#### Scenario: Cells of different carriers
- **WHEN** two entities carry `Heat` and a cell pair rule uses `adjacent`
- **THEN** no row pairs a cell of one entity with a cell of the other

#### Scenario: Unbounded pair
- **WHEN** a cell pair rule has no `adjacent` and no equalities over the dimensions
- **THEN** the compiler reports an error saying a pair of cells must be bounded

#### Scenario: Excluding frozen carriers
- **WHEN** two entities carry `Heat`, one of them also carries `Frozen`, and a cell pair rule with `where: adjacent(here, there)` declares `without: Frozen` in the `here` binding
- **THEN** heat moves only between cells of the entity without `Frozen`

#### Scenario: Without on the second binding
- **WHEN** the `there` binding of a cell pair rule declares `without: Frozen`
- **THEN** the compiler reports an error at that line that points to the first binding

#### Scenario: Cells of another carrier by equality
- **WHEN** a cell pair rule bounds `there` with `there.carrier == Furnace`, where `Furnace` is a named entity, and equalities on every dimension
- **THEN** the compiler reports an error saying both cells of a pair must have one carrier

### Requirement: A cell is not an entity
A cell alias or cell binding SHALL NOT be usable as an `entity_id`. Using one as an `emit ... to` target, a command target, a relation argument or a link value SHALL be a source-located error that says a cell is not an entity and names `self` or `.carrier`. Lifecycle triggers of a dimensioned trait SHALL fire for the carrier only.

#### Scenario: Emit to a cell
- **WHEN** a cell rule handler runs `emit Alarm to c`
- **THEN** the compiler reports an error that suggests `self`

#### Scenario: Lifecycle of the carrier
- **WHEN** an entity with `Stock` is spawned and a rule without a cell alias declares `on added Stock:`
- **THEN** the handler runs once for that entity

### Requirement: The rest law
A row of a cell rule SHALL be *at rest* when every cell field that the rule reads or writes, in every cell the row binds, holds exactly its default, bit for bit. Cell fields the rule does not name SHALL NOT matter. A cell rule SHALL *keep rest* when rows at rest change nothing. The compiler SHALL try to prove it by folding the rule with each cell field read of its cell alias or cell bindings replaced by the default, with constants evaluated as at run time and every other read unknown. The proof SHALL hold when:

- a `where:` predicate folds to `false`; or
- the rule has no `reduce:`, and on every path of the folded handler body each write to a cell field of the row stores a value that folds to that field's default, and there is no `emit`, command, `spawn`, call with effects or other write; or
- the rule has `reduce:` or `reduce per self:`, and every reducer is a `sum` whose argument folds to zero or an `any` whose argument folds to `false`; or
- the rule has `reduce per` a cell binding, every reducer passes the previous test, and the handler body folded with those aggregates at their identities passes the test for a rule without `reduce:`.

A condition that folds to a constant SHALL select its branch, and one that stays unknown SHALL require both branches to pass.

The observable result of a cell rule SHALL be the same as running it for every row of its domain, proven or not. When a rule is not proven and its trait has an `int` dimension, the compiler SHALL warn at the rule: it names the first statement or reducer that is not proven, says the rule visits every cell, and suggests a `where:` condition that is false at the defaults. A rule whose trait has only enum dimensions SHALL get no such warning.

#### Scenario: Diffusion is proven
- **WHEN** a cell pair rule reduces `sum((there.gas - here.gas) * RATE)` with a constant `RATE` and its handler runs `here.gas += net`
- **THEN** compilation reports no warning

#### Scenario: Decay by an unknown amount
- **WHEN** a cell rule over `c in Room` runs `c.gas -= t.dt * 0.1` with no `where:`
- **THEN** the compiler warns, naming that statement and suggesting `where: c.gas > 0.0`

#### Scenario: Guarded decay
- **WHEN** the same rule declares `where: c.gas > 0.0`
- **THEN** compilation reports no warning

#### Scenario: Other fields do not wake a rule
- **WHEN** a trait declares `var block: Block = Block.Air` and `var water: float = 0.0`, most cells hold `Block.Stone`, and a cell rule reads and writes only `water` under `where: c.water > 0.0`
- **THEN** compilation reports no warning, and a cell of stone without water is a row at rest for that rule

#### Scenario: Enum dimensions only
- **WHEN** a cell rule over `s in Stock` emits an event for every cell with `s.count < 5`
- **THEN** compilation reports no warning and the handler runs for every item kind of every carrier

#### Scenario: A cell that returns to rest
- **WHEN** a cell field is written back to its exact default
- **THEN** later passes behave as if that field of the cell had never been written

### Requirement: Grid helpers in the standard library
`std.grid` SHALL provide `cell(coordinate: float, origin: float, step: float) int`, the index of the cell that holds a coordinate, equal to `floor((coordinate - origin) / step)` under the total conversion, and `center(index: int, origin: float, step: float) float`, the coordinate of a cell's centre. Both SHALL be pure.

#### Scenario: Coordinate to cell and back
- **WHEN** `step` is 0.5 and `origin` is 0.0
- **THEN** `grid.cell(1.3, 0.0, 0.5)` is 2 and `grid.center(2, 0.0, 0.5)` is 1.25
