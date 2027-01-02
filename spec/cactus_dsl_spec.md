# Cactus DSL Language Specification

**Version:** 0.7.0
**Status:** Draft

## 1. Overview

Cactus DSL is a declarative, data-oriented notation for interactive simulations that compiles to an engine backend. Games come first: entities, state, reactions, spawning, scene flow, and their timing. UI applications and tools, such as a game editor, are built from the same primitives. Language constructs describe data, relations, time and reactions, never genres or widgets; genre and UI vocabulary lives in stdlib modules.

Rules describe how the world evolves. Render stages describe how that world becomes visible.

The central thesis is that a small, analyzable notation can make complex systems concise to describe while supporting mathematical proofs of correctness and efficient implementation. The frontend exposes data, relations, state transitions and timing; the backend uses that structure to preserve behavior while optimizing execution. Language correctness, the correctness of an authored model, and compilation and resource-cost guarantees are separate obligations. Cost guarantees require explicit workload and execution assumptions. These are design goals, not a claim of completed formal verification; see the language philosophy's "Concise definitions support mathematical reasoning" requirement. This thesis adds no grammar or author annotations.

The language is taught through a **gameplay-core profile** that is sufficient for authoring things like:

- platformers: movement, gravity, jumping, collectibles, enemies, camera follow
- shooters: fire input, projectile spawning, hit/damage flow, cleanup, enemy defeat

A **tools profile** covers UI applications and editors with the same primitives plus stdlib modules, and adds no syntax of its own.

Engine plumbing — rendering submission, audio playback, physics integration, input devices — belongs to stdlib/backend layers. Application logic does not: a UI or tool that can only be built by moving its logic into `extern` code marks a language gap.

Authored code cannot make three classes of error: memory management (no authored construct allocates or frees memory), lifetime management (entity handles are total and structural changes commit at defined boundaries), and data races (handler contracts are derived and conflicting handlers are ordered by the compiler). See `openspec/specs/language-philosophy/spec.md`.

### 1.1 Layered Language Story

The language should be understood in layers:

```text
┌──────────────────────────────────────────────┐
│ Gameplay core                               │
│ modules, traits, entities, templates, rules,   │
│ events, inputs, assets, spawn, destroy,     │
│ add/remove, scene flow                      │
└──────────────────────────────────────────────┘
                    │
                    ▼
┌──────────────────────────────────────────────┐
│ Stdlib / backend-facing surface             │
│ std.input, rendering, camera, physics,      │
│ audio, extern funcs, extern rules            │
└──────────────────────────────────────────────┘
                    │
                    ▼
┌──────────────────────────────────────────────┐
│ Deferred / unsupported ideas                │
│ not part of the current normative profile   │
└──────────────────────────────────────────────┘
```

### 1.2 Current Core Commitments

The current gameplay-core profile includes:

- `module`, `use`, `const`
- `struct`, `enum`, `trait`
- `entity`, `template`
- `rule`, `extern rule`, `event`, `extern event`, `phase`, `func`, `extern func`
- `asset`, `input`
- `rule` selection domains: selectionless, unary `each:`/`without:`, and binary `pairs:` relations, with `order by:` and `limit:` available to either non-selectionless domain
- handlers triggered by declared phases or ordinary events, such as `on input:`, `on fixed_tick:`, `on tick:`, and `on PlayerDamaged:`
- statements: `let`, `var`, assignment, `if`, bounded `for ... in ...:`, `emit` (broadcast or targeted with `to`), `spawn`, `destroy`, `load`, `add`, `remove`, `project`, `return`

### 1.3 Deferred / Non-Normative Items

The following are **not part of the current normative gameplay-core profile**:

- `view`
- `interface`
- legacy `apply:` / `config:` archetype syntax
- legacy `enable` / `disable` trait toggling as the documented runtime mutation model

If older notes or examples mention them, treat those references as migration history or future work rather than active grammar.

## 2. Lexical Structure

### 2.1 Character Set

Source files are UTF-8 encoded. Identifiers and keywords are ASCII. Non-ASCII text is allowed inside string literals.

### 2.2 Indentation

Cactus uses significant indentation with spaces only. Tabs are rejected. The lexer emits explicit `INDENT` and `DEDENT` tokens.

```cactus
trait Player:
    var health: int
```

### 2.3 Comments

Single-line comments start with `#` and extend to the end of the line.

### 2.4 Keywords

```text
module  use     const   struct  enum    trait   entity  template
rule    event   phase   func    extern  asset   input   relation
let     var     persist pub
on      emit    if      else    match   return
order   by      after   as      every   max
reads   writes  emits   commands effects
spawn   destroy load    add     remove  project for     in
to      from    self
true    false   and     or      not
fixed_tick late_tick
```

`set` is a contextual keyword: it starts a `set_stmt` (§3.16) only at statement start when followed by a trait reference, and is an ordinary identifier everywhere else.

`one` is contextual: it marks a relation end (§3.6.2) only right after the end's trait name.

`state` and `final` are contextual words too. `state` starts a state declaration (§3.6.1) only at top-level declaration position when an identifier follows. `final` marks a variant only right after a variant name or its arrows. Both stay ordinary identifiers elsewhere, so a field named `state` keeps working.

`added`, `removed` and `lost` are contextual only directly after `on` (§4.4), so a field or local named `lost` keeps working.

`dim` is contextual: it starts a dimension (§3.6) only at the start of a line in a trait body when an identifier and `:` follow. Elsewhere it is an ordinary identifier, so a field or local named `dim` keeps working. `adjacent` is a built-in condition of a pair of cells (§3.8.8), not a reserved word.

### 2.5 Literals

- integers: `0`, `42`
- floats: `3.14`, `0.5`
- durations: `5s`, `120ms`, `3min`, `2h`, `0.5s` — a number followed directly by `ms`, `s`, `min` or `h`
  (§3.14). `5 s` with a space is not a literal. The number is read exactly; a literal that is not a
  whole number of time units (`0.001ms`) or is out of range is an error that names the nearest values
  that fit.
- strings: `"Hello"`
- hex colors: `#FF0000`, `#FF000080`
- booleans: `true`, `false`

## 3. Grammar

### 3.1 Program Structure

```ebnf
program         = { declaration } EOF ;
declaration     = module_decl | use_decl | const_block | struct_decl
                | enum_decl | trait_decl | state_decl | entity_decl | template_decl
                | rule_decl | extern_rule_decl | event_decl | phase_decl
                | group_decl | func_decl | extern_func_decl | asset_decl
                | input_decl ;
```

### 3.2 Module and Imports

```ebnf
module_decl     = "module" dotted_name NEWLINE ;
use_decl        = "use" dotted_name [ "as" IDENTIFIER ] NEWLINE ;
dotted_name     = IDENTIFIER { "." IDENTIFIER } ;
```

```cactus
module enemies.walker
use std.input
use std.math.vec2 as v2
use gameplay.player as player
```

### 3.3 Const Blocks

```ebnf
const_block     = "const" ":" NEWLINE INDENT
                  { const_assign }
                  DEDENT ;
const_assign    = IDENTIFIER [ ":" type ] "=" expression NEWLINE ;
```

A constant's value is a *const expression*: literals, enum variants, other constants, unary and binary operators, the `vec2`/`vec3`/`color`/`quat` constructors, struct construction (§3.4), list literals, and calls to functions proven pure (user `func`s and pure stdlib functions such as `std.math`, but not `std.ui.text_size`, whose font loads later). A trait or field read, an entity name, `self`, a world query, `spawn`, or a call whose effects are not known to be empty is a compile error at the offending sub-expression. A string literal may be a whole constant value or a struct field value; string operators are not const expressions. A value may span several lines inside parentheses or brackets.

```cactus
use std.math as math

const:
    HALF_PI = math.PI * 0.5
    STEER = math.radians(40.0)
    ROBOT = UnitDef(speed = 4.0, health = 3)
    WAVES: list[UnitDef] = [
        ROBOT,
        UnitDef(speed = 2.5, health = 6),
    ]
    NONE: list[UnitDef] = []
```

- **Order.** A constant may read any constant of its own module, in any declaration order; the compiler evaluates constants in dependency order. A reference cycle is a compile error naming every constant in the cycle.
- **Types.** `NAME: type = expression` declares the constant's type, and the value must match it. Without a type, the constant has its value's type. A value whose type cannot be inferred, such as an empty list, needs a type.
- **Module scope.** A constant belongs to the module that declares it. That module reads it by its bare name; other modules read it through their import alias (`math.PI`, `units.ROBOT`). Every constant is visible to importers, two modules may use the same name, and a bare name never reaches another module's constant.
- **Tables.** A constant may hold a struct or a `list[T]`. Handlers read struct fields with `.field` and iterate a list constant with bounded `for`. Constants are immutable; reading one into a local copies it.
- **Drawing rules.** A stage handler of a drawing rule (§3.11.1) may read a constant only when its type is `int`, `float`, `bool`, `vec2`, `vec3`, `color` or an enum and its value, including every constant and `func` it reads, uses only GLSL-translatable operations. Any other constant is a compile error naming it.

### 3.4 Structs

```ebnf
struct_decl     = "struct" IDENTIFIER ":" NEWLINE INDENT
                  { struct_field }
                  DEDENT ;
```

Structs are value objects used for grouped data. A struct value is built by naming every field once, in any order:

```cactus
struct Squad:
    lead: entity_id
    size: int

r.squad = Squad(size = 3, lead = other)
```

```ebnf
struct_construction = dotted_name "(" [ named_argument { "," named_argument } [ "," ] ] ")" ;
```

The struct may be local or reached through an import alias (`units.UnitDef(...)`). A missing, unknown, or repeated field, or a positional argument, is a compile error naming the struct and the field, and each value must match its field's type. Construction works anywhere an expression does: handler and `func` bodies, `add`/`set`/`spawn` field blocks, template and entity bodies, trait field defaults, and constants (where every field value must itself be a const expression). Arguments are evaluated in source order. Struct values are copied on assignment, on passing, on storing into a trait field, and on reading from a constant.

### 3.5 Enums

```ebnf
enum_decl       = "enum" IDENTIFIER ":" NEWLINE INDENT
                  { enum_variant }
                  DEDENT ;
```

An enum names values that rules only read. When rules select entities by the value or react to it changing, use a state (§3.6.1) instead.

### 3.6 Traits

Traits are data-only. They represent ECS-style gameplay state attached to entities.

```ebnf
trait_decl      = [ "pub" ] [ "single" ] "trait" IDENTIFIER
                  [ ":" NEWLINE INDENT
                    { field_decl | dimension_decl }
                    DEDENT ] ;
dimension_decl  = "dim" IDENTIFIER ":" type_ref [ field_range ] NEWLINE ;

field_decl      = field_modifiers ( "let" | "var" ) IDENTIFIER ":" type_ref
                  [ field_range ] [ field_clamp ] [ "=" expression ] NEWLINE ;
field_range     = "in" "range" "(" expression "," expression ")" ;
field_clamp     = "clamped" "(" clamp_bound [ "," clamp_bound ] ")" ;
clamp_bound     = ( "min" | "max" ) "=" expression ;
field_modifiers = { "persist" | "pub" } ;
```

Marker traits have no body:

```cactus
trait Frozen
pub trait PlayerTag
```

Data traits carry fields:

```cactus
trait Health:
    let max_health: int = 100
    persist pub var health: int = 100
```

A `let` field gets its value only when a value of its trait is made: from the field default, an entity or template body, a template argument, a `spawn` or `children:` override block, an `add T:` block (attaching `T` or replacing a carried `T` whole), or a `project T:` block. Every other write is a compile error, through any alias, binding or named entity: plain and compound assignment, a member write into a `let` vector or struct field (`h.pos.x = 1.0`), and a `set` that names the field (§3.16). The error names the field and suggests `add T:` or declaring the field `var`. A `var` field can also be written by handlers.

A `let` field of type `int` may declare a *range*: `let x: int in range(a, b)`. The range is half-open, with the same meaning as the loop `range` (§3.16): a value `v` is in range when `a <= v` and `v < b`. A range on a `var` field, on any other type, or with a `step` argument is a compile error, and a field declares at most one range.

Each bound is an `int` expression that reads only literals, constants, `let` fields of the same trait (bare names), and *container reads* `f[T].g`, where `f` is a `let entity_id` field of the same trait and `g` is a `let` field of trait `T`. Operators are allowed and follow the total `int` rules (§3.15). Calls, `var` fields, named entities and any other read are compile errors that name the bound. Each `T` read this way is a *container trait*:

```cactus
trait Volume:
    let min_x: int = 0
    let max_x: int = 15

trait Cell:
    let volume: entity_id
    let x: int in range(volume[Volume].min_x, volume[Volume].max_x + 1)
```

A container trait gets its value only when its entity is made: from an entity or template body, a `spawn` override block, or a `children:` override block. An `add T:`, `project T:` or `keep T` of a container trait anywhere in the program, including an extern rule's `add` capability, is a compile error that names the trait and a ranged field that reads it. So the bounds a range reads never change. Removing a container trait or destroying its entity stays allowed and leaves values already made unchanged.

A ranged value is checked whenever a value of its trait is made (§4.4, §5.3). A range is a domain fact, not a performance control; the backend may use it to choose storage.

A `var` field of type `int`, `float` or `duration` may declare *bounds*: `var hp: float clamped(min = 0.0, max = max_hp)`. At least one side is given; a missing side is the type's own limit. `clamped` and `min`/`max` are contextual words. Each bound is a constant expression or a `let` field of the same trait (a bare name), of the field's type, so the bounds stay fixed for the field's life. A bound reading a `var` field or anything else, `clamped` on a `let` field (which uses `in range`), on another type, on a cell field or on a state variant field, and constant bounds with `min > max` are compile errors. `in range` rejects a value; `clamped` moves it.

Every value read from a clamped field is inside its bounds. A value from creation (a declared entity, `spawn`, `add`, `project`), from a keep run (§3.8.6), from an Assign, General or Join write, or from `set` is *projected*: below `min` it becomes `min`, above `max` it becomes `max`, and NaN becomes `min`, or `max` when there is no `min`. A made value is projected when all its fields are set, those with defaults included. When `let` bounds give `min > max` as a value is made, the operation does nothing (a keep run leaves that recipient as it was) and reports a fault naming the trait and field, as a failed range does.

`+=` and `-=` written with the Accum kind are projected once per activation, not once per write. During an activation the field has an exact value: the value it held when the activation began plus the exact sum of its deltas so far, with no rounding, wrapping or projection between them. A read gives the projection of the exact value (rounded once for `float`); an Assign or General write replaces the exact value with its projected value. When the activation ends, the field holds the projection of the exact value. So the result depends neither on the order of unordered writers nor on a reader between them:

```cactus
trait Health:
    let max_hp: float = 100.0
    var hp: float clamped(min = 0.0, max = max_hp) = 100.0

# hp is 100; in one activation A runs hp += 50.0, R reads hp, B runs hp -= 50.0.
# R reads 100 and hp is 100 afterwards, as it is without R.
```

Clamping changes no write kind and adds no schedule edge (§3.8). An `int` or `duration` sum never wraps: a clamped `int` at its type's maximum stays there after `+= 1`. Bounds are part of the field's meaning in the save schema (§7.6).

A `single` trait states that at most one live entity carries it, in every committed world. `single` is a modifier only directly before `trait`; elsewhere it is an ordinary identifier, and a state cannot be `single`.

```cactus
pub single trait Terrain
```

At a commit round, a `spawn` or `add` that would give `T` to a second entity fails: it has no effect, fires no lifecycle trigger, and reports a fault that names `T`. A failed `spawn` creates no entity, including its children, so its handle is stale. A carrier that leaves in the same round has already left, wherever its command falls: a `destroy` of it or of an owner it is destroyed with, or a `remove T`. So replacing or moving the one carrier in one round works in either command order. `add T` on the carrier itself replaces its fields like any `add`.

Two handlers of one activation that can each give `T`, through `add T` or a `spawn` whose tree carries `T`, conflict and need an order (§3.8). It is a compile error for two named entities to carry `T`, for one template or entity tree to carry `T` on more than one node, and for `T` to be the target of `project` or `keep`. Restoring a save with two carriers is rejected (§7.6). A pair binding, domain or query filter that requires `T` counts as bounded to one entity in query cost diagnostics. Like a range, `single` is a domain fact, not a performance control.

**Dimensions.** A trait may declare one to four dimensions, `dim name: Enum` or `dim name: int in range(a, b)`. Such a trait is a *dimensioned trait*, the entity that carries it is its *carrier*, and one value for every dimension is a *cell*. Its `let` fields belong to the carrier; each `var` field is a *cell field* and holds one value per cell. Dimensions belong to the trait: two dimensioned traits on one entity are two tables, not a product.

```cactus
enum Item:
    Key
    Grenade
    Rope

trait Stock:
    dim item: Item
    var count: int = 0

single trait Room:
    dim x: int in range(0, 64)
    dim y: int in range(0, 48)
    var gas: float = 0.0
    var wall: bool = false
```

A range has the meaning of a ranged `let` field: half-open, with bounds that read only literals, constants and `let` fields of the same trait, fixed when the value is made, so every carrier can have its own size and a table never resizes. A cell field has type `bool`, `int`, `float`, `duration`, an enum or a vector, and a constant default. Each of these is a compile error: `dim` in a state variant, relation, struct or event; a fifth dimension; another dimension type or an `int` dimension without a range; a bound that reads a `var` field, another trait or a call; two dimensions, or a dimension and a field, with one name; a cell field without a constant default, of another type, or `persist`; a dimensioned trait with no cell field; a dimensioned trait as the target of `project` or `keep`.

Every cell always has a value: when a value of the trait is made, every cell holds its field's default. An entity, template or override body, `add T:` and `set T on e:` give only `let` fields; a cell field there is an error that says cells are written by handlers. `add T` on a carrier replaces the trait whole, so every cell returns to its default; `remove T` and destroying the carrier drop every cell. A range holds at most 1048576 values: a made value whose bounds break that does nothing and reports a fault that names the trait and the dimension. A range with `a >= b` gives no cells. A save records no cells; after a restore every cell of a restored carrier holds its default.

The runtime stores, per carrier and cell field, only the values that differ from the default, bit for bit, so writing a cell back to its default is the same as never having written it. Rules over cells (§3.8.8) visit the cells that hold other values when the compiler proves the rest law.

`persist` marks a field as durable game-save state; it carries no format, storage, or scene-survival meaning of its own — see §7.6 for what it makes eligible and how a save is produced.

**Required links.** A field of a trait or of a state variant, and a template parameter, may have a trait type. Such a field is a *required link* to that *target trait*: whenever a rule can read it, it names a live entity carrying the trait. The target may be a durable trait or a state variant, local or through an import alias.

```cactus
state Order:
    Auto
    Attack:
        let target: Unit

template Recruit(bed: RoomTile):
    Birth:
        bed = bed
```

A link field has no default, and every place that makes a value of its trait assigns it. A link type is a compile error on a `persist` field, a relation, event or phase field, a `func` return type, a struct field and a `const`. A trait type on a `func` parameter is a read-only trait parameter, not a link. A projected trait can't be a target, and a trait that holds a link can't be projected.

A link value comes only from a source the compiler proves carries the target trait: a pair binding that requires it, `self` in a rule whose `each:` requires it, a named entity that declares it, another link of the same target, or a `best(b, by = ...)` over a binding `b` that requires it. A variant `S.V` satisfies only a link to `S.V`. Any other value, such as an `entity_id` local, event field or call result, is a compile error whose help suggests joining the target in `pairs:`. A link stands wherever an `entity_id` value is accepted: `emit ... to`, a relation argument, `==`, an `entity_id` field.

A rule reads the target's declared trait through a link of its own row: `order.target[Unit].health`, where `order` is an `each:` alias. Only the target trait can be read this way, and only for reading; a write suggests `set Unit on order.target:`, and another trait still needs a `pairs:` join. A link is checked, lost and resolved as §4.4 describes.

#### 3.6.1 States

A state is a set of variants. An entity that carries the state is in exactly one of them.

```ebnf
state_decl    = [ "pub" ] "state" IDENTIFIER ":" NEWLINE INDENT
                state_variant { state_variant }
                DEDENT ;
state_variant = IDENTIFIER [ "final" | variant_exits ]
                ( ":" NEWLINE INDENT { field_decl } DEDENT | NEWLINE ) ;
variant_exits = "->" IDENTIFIER { "," IDENTIFIER } ;
```

```cactus
state EnemyMode:
    Idle -> Chasing, Dying
    Chasing -> Attacking, Idle, Dying:
        let target: entity_id
    Attacking -> Chasing, Dying:
        var windup: float = 0.3
    Dying final:
        var elapsed: float = 0.0
```

- Each variant `V` of state `S` is a trait, written `S.V` (or `m.S.V` through a module alias). A bare `V` names nothing. `S.V` works wherever a trait does: `each:`, `without:`, `on added`, `on removed`, `set S.V on e:`, field access through an alias, trait-match arms and query type arguments.
- A variant body holds only field declarations, with the same rules as a trait body. Variant names in one state must be unique, and a state needs at least one variant. A trait and a state cannot share a name.
- `each: S as m` selects every entity that carries `S` and binds `m` to its slot. `without: S` excludes every carrier. The slot `m` is only a `match` subject (§3.17).
- An entity or template body places an archetype in a variant by naming `S.V` (with an optional field block), or the bare `S`, which means the first declared variant with its field defaults. An archetype names at most one variant of each state. An entity's variant replaces its template's.
- `add S.V` swaps the variant, `remove S` drops the whole state, and `remove S.V` is an error (§4.4). A `final` variant is never left.
- Variants cannot declare `persist` fields, and cannot be targets of `project` or `keep`. A save does not record states.
- Outside the standard library, a variant that no entity or template starts in and no reachable `add` enters is a compile error.

**Transitions.** A variant may list its exits after `->`: the other variants of the same state it may move to, written bare. A state where any variant has arrows is a *state with arrows*; a state with none allows any order. In a state with arrows:

- Every variant that is not `final` declares at least one arrow, and a `final` variant declares none. An arrow cannot name its own variant, an unknown variant, or the same variant twice.
- `add S.V` compiles only if every *possible source* of the command has an arrow to `V`. The possible sources are every variant except `V` and the `final` ones, narrowed when the `add` acts on the row's own entity or on a pair binding: a domain that requires `S.W` (through `each:`, `on added S.W` or the binding's traits) leaves only `W`; `without: S.X` or `on removed S.X` removes `X`; a state `match` arm on `S.W` leaves only `W`, and its `_` arm removes the variants named by earlier arms. An `add` to any other entity, and an `extern rule` command, is not narrowed. Narrow with `each:` or a `match` arm; an `if` does not narrow.
- An entity without `S` enters `V` with no source, so `without: S` makes any `add S.V` legal. `remove S` is an exit, not a transition: the entity can enter again later.
- Outside the standard library, an arrow that no reachable `add` can take is a compile error.

Arrows are a fact about the model, like a field's range: the compiler checks the handlers against them and derives everything else.

Use a state when rules select by it or react to entering and leaving it. Use an enum field when the value is only read.

#### 3.6.2 Relations

A relation is a set of rows. Each row links two entities and is keyed by the ordered pair `(from, to)`, so a relation holds at most one row per pair. A row has no identity of its own: it carries no traits, receives no events, and cannot be spawned, destroyed or emitted to.

```ebnf
relation_decl = [ "pub" ] "relation" IDENTIFIER ":" NEWLINE INDENT
                "from" ":" dotted_name [ "one" ] NEWLINE
                "to" ":" dotted_name [ "one" ] NEWLINE
                { field_decl }
                DEDENT ;
```

```cactus
relation Walk:
    from: Tile
    to: Tile
    let cost: float = 1.0

# A robot claims at most one task, and a task has at most one robot.
relation Claim:
    from: Robot one
    to: DigTask one
```

- Each end names exactly one durable trait; a state variant or a projected trait is rejected. Fields are `let` only: to change a row, replace it with `add R(a, b):`. `persist` is rejected on a relation field.
- A row lives only while both ends are valid. It is removed at the commit position of the command that destroys an end or removes its end trait (§4.4), so no row ever names a dead entity.
- A self row `R(a, a)` is allowed. `R(a, b)` and `R(b, a)` are different rows. Rows are ordered by creation: the commit position of the command or keep run that created them. Replacing a row keeps its position.
- A relation is **kept** when a `keep R(a, b)` clause names it (§3.8.6), and **stored** otherwise. A stored relation changes only through `add R` and `remove R` (§4.4). A program has at most one keeper per relation, and `add`/`remove` of a kept relation is an error.
- **`one` ends.** An end marked `one` holds at most one row per entity on that end; no mark means many. The compiler accepts an `add R(x, y)` of such a relation only when it proves the limit: the end argument is `self` of a unary entity rule, an entity pair binding limited to one, or a direct row endpoint with an exactly matching statically-one partition key (§3.8.3); the other argument is an entity binding, a direct bound row endpoint, `self`, a named entity or a constant; the handler runs on a phase; the rule's `where:` holds `not R(e, _)` (from end) or `not R(_, e)` (to end) as a top-level conjunct; and no other rule adds `R` in the same phase. Any other `add` is an error that names the failing condition and shows the proven form. A kept relation can't mark an end `one`, except the end that the `per` binding fills in a reduced relation keep (§3.8.6): each `per` entity has one group and each group at most one winner, so the compiler proves the limit. The winner's end can repeat across groups and can't be `one`.

**Reading relations.** `R(x, y)` is a pure `bool` test, true when `R` holds the row `(x, y)` in the snapshot of the current pass. Either argument may be `_`, which matches any entity; `R(_, _)` is rejected. Tests are allowed only in `where:` and `when:`; `and`, `or` and `not` compose them into intersection, union and difference. A rule can also bind rows (§3.8.1): `r: R` in `pairs:`, or `each: R as r`. A row binding exposes `r.from`, `r.to` and `r.<field>`, is read-only, and can't be used with brackets or as a command or `emit` target. An end reads the fields of its declared trait: `r.from[F].g` and `r.to[T].g`, where `F` and `T` are the relation's `from` and `to` traits (both ends of a derived relation carry its source's end trait). The read is safe because a row lives only while both ends carry their end traits. It is read-only; another trait through an end is an error that names the end's trait, and a write suggests `set T on r.to:`. The read enters the handler's contract as a read of that trait's field on another entity, so a writer of the field is ordered against it. Both `pairs:` bindings may name rows when a top-level endpoint equality joins them, such as `a.to == b.from`; each binding still names only one relation.

```cactus
rule AssignTasks:
    pairs:
        robot: Robot
        task: DigTask
    order by:
        abs(robot[Robot].x - task[DigTask].x) asc
    where:
        not Claim(robot, _)
        not Claim(_, task)
    limit: 1 per robot, 1 per task

    on fixed_tick:
        add Claim(robot, task)

rule FinishClaims:
    each: Claim as claim

    on fixed_tick:
        emit Finished to claim.to
```

Use a relation for a link between two entities instead of an entity with `entity_id` fields: rows can't duplicate, can't outlive their ends, and the backend sees the graph.

**Derived relations.** Three questions about links need recursion, which authors can't write: what can I reach, what is the cheapest way there, and which connected group am I in. Cactus answers them with built-in derived relations, declared from a relation `R` whose two ends name the same trait:

```ebnf
derived_relation = [ "pub" ] "relation" IDENTIFIER "=" derived_form NEWLINE ;
derived_form     = "closure" "(" dotted_name ")"
                 | "shortest" "(" dotted_name "," "by" "=" IDENTIFIER ")"
                 | "components" "(" dotted_name ")" ;
```

The three forms are one family. Each reads the paths over `R`: chains of zero or more `R` rows between entities that carry `R`'s end trait. A chain of zero rows, the empty path, leads from an entity to itself.

- `relation Reach = closure(R)` asks whether a path exists. It holds `(a, b)` exactly when a chain of `R` rows leads from `a` to `b`, or when `b` is `a` and `a` carries the end trait. So every carrier reaches itself; an entity without the trait reaches nothing. To ask whether `a` lies on a cycle, write `R(a, n) and Reach(n, a)`.
- `relation Route = shortest(R, by = cost)` asks for the cheapest path. It holds `(a, b)` for every `b ≠ a` that a chain reaches with total cost at most `2147483647`. `cost` must be an `int` field of `R`; a negative cost counts as `0`. A row has fields `distance: int`, the least total cost, and `next: entity_id`, the first step of a cheapest chain. When several cheapest chains start with different steps, `next` is the oldest of them (lowest creation order).
- `relation Room = components(R)` asks which connected group an entity is in. It treats `R`'s rows as two-way links over every entity that carries `R`'s end trait, and holds one row `(m, root)` per such entity, where `root` is the oldest member of `m`'s connected group; an entity with no rows is its own group. The `from` end is `one`. When groups merge, the older name survives; when a group splits, the part without the old root takes its own oldest member.

They differ on purpose in three ways:

| | `closure` | `shortest` | `components` |
|---|---|---|---|
| Identity rows | `(a, a)` for every carrier | none | `(a, a)` when `a` is its group's oldest |
| Path witness | none | `next` and `distance` | none |
| Grouping | none | none | one `root` per group, links taken both ways |

`shortest` has no `(a, a)` row because the empty path has no first step for `next`. A missing route from a walker's position to its goal therefore means it has arrived.

A derived relation has both ends on `R`'s end trait. It is read-only (`keep`, `add` and `remove` of it are errors), it is never saved, and every pass reads it as a function of `R`'s rows in that pass's snapshot, including right after a restore. `R` may itself be derived. A row binding of a `closure` or `shortest` relation must fix one end with a top-level `where:` conjunct `r.from == e` or `r.to == e`, where `e` doesn't read the row, so a pass never lists all pairs; `components` row bindings and every relation test need no such conjunct. Derived rows are ordered by the creation order of their `from` end, then of their `to` end.

In a two-row join, a stored, kept or `components` relation can supply the first
rows. A `closure` or `shortest` binding can then use an endpoint from an
available row as its key. Alternatively, a named entity or another expression
independent of both rows can fix its first key. Two derived bindings that only
refer to each other's endpoints have no starting key and are rejected as
unanchored. Reversing an equality or the authored binding order does not change
whether these bounds are valid.

For keep loops, contracts and ordering, reading a derived relation is a read of `R` (and, for `shortest`, of its cost field). A keep rule that reads one therefore depends on `R`'s keeper, and like any read of a kept relation it sees the rows that keeper committed: in the same activation when both run in one phase, otherwise its last run's (§3.8.6, "Chains settle in one activation").

```cactus
relation Walk:
    from: Tile
    to: Tile
    let cost: int = 1

relation Reach = closure(Walk)
relation Route = shortest(Walk, by = cost)
relation Room = components(SameRoom)

# Territory connected to the heart.
rule ConnectedFact:
    each: Tile
    group: links
    where:
        Reach(Heart, self)
    keep Connected

# Each walker takes the first step of a cheapest route to its target.
rule FollowRoute:
    pairs:
        walker: Walker
        r: Route
    where:
        r.to == walker[Walker].target
        r.from == walker[Walker].at
    limit: 1 per walker
    on fixed_tick:
        walker[Walker].at = r.next

# Each room's size, kept on its oldest tile.
rule RoomSizes:
    pairs:
        root: Lair
        member: Lair
    group: links
    where:
        Room(member, root)
    reduce per root:
        n = count()
    keep RoomSize on root:
        size = n
```

The backend computes only the rows that rules ask for: a reach set per fixed end for `closure`, a cheapest-route table per goal (for `r.to ==`) or per source for `shortest`, and one union-find for `components`. A `closure` or `components` cache is kept until `R` or the set of end-trait carriers changes. A `shortest` table is kept current as `R` changes, as long as passes read it: a change repairs the tables some pass read since the previous change and drops the others. Rows are the same either way.

### 3.7 Entities and Templates

The four load-time and runtime constructs and how they differ:

| Construct | Time | Purpose |
|---|---|---|
| `entity Name:` | module/scene load | declare one pre-existing entity directly |
| `entity Name from Template:` | module/scene load | declare one pre-existing entity from a template plus overrides |
| `template Name:` | declaration-time | declare a reusable entity blueprint |
| `spawn Template:` | runtime handler execution | dynamically create an entity from a template |

`entity` declares an entity archetype that is instantiated automatically for the owning module/scene. When the optional `from TemplateName` clause is present, the entity starts from the referenced template's flattened archetype and applies the body's nested trait override entries field-by-field. `template` declares a reusable blueprint that is instantiated by `spawn` (at runtime) or by `entity … from Template:` (at load time).

Both `entity` and `template` use archetype bodies. An archetype body can contain nested trait entries and body-level `use TemplateName` entries. Body-level `use` composes another template into the current archetype at compile time; it is distinct from top-level module `use` and does not create an entity.

Legacy `unit` is no longer valid; use `entity` instead.

```ebnf
entity_decl     = [ "pub" ] "entity" IDENTIFIER [ "from" template_ref ] ":" NEWLINE INDENT
                  { archetype_entry }
                  DEDENT
                | [ "pub" ] "entity" IDENTIFIER "from" template_ref NEWLINE ;

template_decl   = [ "pub" ] "template" IDENTIFIER [ template_parameters ] ":" NEWLINE INDENT
                  { archetype_entry }
                  DEDENT ;

archetype_entry = template_use_entry | archetype_trait_entry ;
template_use_entry = "use" template_ref NEWLINE ;
template_ref    = dotted_name | template_application ;
template_application = dotted_name "(" [ named_argument { "," named_argument } [ "," ] ] ")" ;
named_argument  = IDENTIFIER "=" expression ;
template_parameters = "(" [ template_parameter { "," template_parameter } [ "," ] ] ")" ;
template_parameter = IDENTIFIER ":" type_ref [ "=" expression ] ;

archetype_trait_entry = IDENTIFIER NEWLINE
                      | IDENTIFIER ":" NEWLINE INDENT
                        { field_assignment }
                        DEDENT ;

field_assignment = IDENTIFIER "=" expression NEWLINE ;
```

```cactus
pub entity Player:
    Position:
        pos = vec2(100.0, 300.0)
        velocity = vec2(0.0, 0.0)
    Health:
        health = 3
    PlayerTag

template Bullet:
    Position:
        velocity = vec2(24.0, 0.0)
    Bullet:
        damage = 1
        lifetime = 1.0

template EnemyBase:
    Health:
        health = 3

template WalkerEnemy:
    use EnemyBase
    Position:
        velocity = vec2(2.0, 0.0)

# Inline entity: body-level use composes the template at compile time
entity FirstWalker:
    use WalkerEnemy
    Position:
        pos = vec2(400.0, 568.0)

# Template-backed entity: `from` clause provides the base archetype;
# the body contains per-entity override fields only
entity SecondWalker from WalkerEnemy:
    Position:
        pos = vec2(800.0, 568.0)
```

Composition rule: body-level `use` composes a new shape and may add traits; `entity X from T:` places an instance of an existing shape and may only override fields.

`WalkerEnemy` is a composed blueprint: it receives `EnemyBase`'s trait initializers before applying its own `Position` block. `FirstWalker` uses a body-level `use` (compile-time composition). `SecondWalker` uses the `from` clause (template-backed entity): it starts from `WalkerEnemy`'s flattened archetype and overrides only `Position.pos`. Neither performs a runtime spawn.

Template-backed entities (`entity Name from Template:`) are the declarative load-time counterpart to runtime `spawn Template:`. Use `entity … from …` for pre-placed authored scene content; use `spawn` for entities created dynamically during gameplay.

Deferred grouped syntax (`entities from Template:` with multiple named instances in one block) is not part of this version of the language.

**An entity's name is a value.** In handler bodies, rule clauses, and archetype-body override values, the name of an `entity` declaration is an `entity_id` expression bound to that entity's current instance (§4.3): `set text.ScreenLabel on CrosshairHud:`, `emit Hit to Boss`, `target == Boss`, or an override such as `Rival: rival = Boss`. A `pub entity` is reachable from importing modules through the module qualifier (`hud.CrosshairHud`). Every entity of a module has its handle allocated before any of the module's initializers run, so override values may name entities declared later in the module, or each other. Children declared under `children:` have no name of their own. A `template` name is not a value; `spawn` it instead. Named field access through an entity's name is described in §4.2.

Templates may declare typed immutable parameters. Applications bind named arguments only; parameter names are not arbitrary trait fields. Parameter and argument lists may span lines. Explicit arguments evaluate exactly once in source order, followed by omitted defaults in parameter declaration order. Defaults are pure expressions using constants and earlier parameters; later or cyclic references are errors.

Bound values are reused by the root, composed templates, and descendants. Trait and child structure remains static. Instance override bodies win field-by-field after binding, even when an override makes an argument's value unused; every supplied argument is still evaluated once.

Spawn arguments may read handler locals, selected trait values, and event or phase data. Load-time arguments cannot capture handler state. All arguments must be pure. Parameters take precedence over module symbols within the template and cannot conflict with child roles in the same scope. Templates and template applications are not ordinary values.

Existing parameterless declarations and colon bodies remain valid. An application with parentheses may omit its override body, including an empty `()` application when all parameters have defaults. A bare parameterless `entity ... from Template` or `spawn Template` still requires its existing colon body.

#### Hierarchical children (`children:` blocks)

Archetype bodies may contain a contextual `children:` block that declares a tree of related entities. `children` is recognized only inside archetype bodies (an identifier named `children` directly followed by `:`); neither `child` nor `children` is a reserved keyword elsewhere.

```ebnf
archetype_entry = template_use_entry | archetype_trait_entry | children_block ;

children_block  = "children" ":" NEWLINE INDENT
                  { child_decl }
                  DEDENT ;

child_decl      = "entity" IDENTIFIER [ "from" template_ref ] ":" NEWLINE INDENT
                  { archetype_entry }        (* overrides when `from` is present *)
                  DEDENT
                | "entity" IDENTIFIER "from" template_ref NEWLINE ;

(* In template-backed entity bodies and spawn bodies, `children:` entries are
   overrides addressing existing roles instead of declarations: *)
child_override  = IDENTIFIER ":" NEWLINE INDENT
                  { archetype_trait_entry | children_block(child_override) }
                  DEDENT ;
```

```cactus
template PlayerRig:
    LocalTransform
    WorldTransform

    children:
        entity WeaponSocket:
            LocalTransform:
                position = vec3(0.4, 1.0, 0.0)
            WorldTransform

            children:
                entity Sword from SwordTemplate:
                    LocalTransform
```

Creation semantics (all creation paths — `spawn`, `entity … from …`, and the editor template palette):

- Creating a hierarchical archetype creates one entity per node and returns/exposes the **root** entity. Descendants are implementation-owned; child role names do not introduce global entity declarations or `entity_id` constants.
- Every non-root node receives a generated `Parent` relation whose `parent` field references the entity created for its **immediate** containing node (grandchildren point at their parent, not the root).
- Creation order is deterministic parent-first preorder: the root, then each child in source order, each child's descendants before the next sibling.
- Hierarchical archetypes are pure syntactic sugar for the equivalent hand-written flat archetypes plus `Parent` traits plus sequential creation. They do not synthesize lifecycle events or whole-tree deferral.

Rules:

- Child role names are **sibling-scoped**: duplicates within one `children:` block are rejected; the same role may appear under different parents.
- A manual `Parent` trait entry inside a child declaration is rejected — the `children:` nesting itself assigns the parent relation.
- A child declared `from SomeTemplate` splices that template's fully flattened tree (traits **and** descendants) at that node, then applies the child body as overrides. Roles inherited this way are override-addressable through that child.
- Body-level `use OtherTemplate` merges the used template's traits and child declarations into the current node, merging same-role children field-by-field.
- Template dependency cycles through child `from` references (direct or indirect) are rejected, like `use` cycles.
- Hierarchical syntax requires the standard `Parent` trait (from `std.core`) to be resolvable; the compiler reports an error otherwise.

Template-backed entities and spawn sites override nested children by role, mirroring the declaration structure. Unknown roles, traits not present on the child, unknown fields, and unsatisfied required fields are semantic errors:

```cactus
entity Player1 from PlayerRig:
    LocalTransform:
        position = vec3(0.0, 0.0, 0.0)

    children:
        WeaponSocket:
            LocalTransform:
                position = vec3(0.5, 1.1, 0.0)

            children:
                Sword:
                    Renderer:
                        material = BlueSwordMaterial
```

The four composition/creation constructs at a glance:

| Construct | What it does | When |
|---|---|---|
| `use Template` (body-level) | merges another template's traits and children into **this node** — no extra entity | compile time |
| `children:` | declares **separate child entities** created with this archetype, wired via `Parent` | creation time |
| `entity Name from Template:` | one load-time instance of a template (whole tree if hierarchical) plus overrides | module/scene load |
| `spawn Template:` | one runtime instance of a template (whole tree if hierarchical) plus overrides; evaluates to the root | handler execution |

Hierarchy syntax creates parent-child **relations only**. It does not by itself imply transform propagation, rendering, or physics attachment: a child follows its parent's transform only when the child carries the transform traits (`LocalTransform`/`WorldTransform`) required by the active transform propagation system. Propagation runs in `late_tick` and composes such a child onto its parent's `WorldTransform`, whether or not the parent has a `LocalTransform`. An entity with `WorldTransform` and no `LocalTransform` is a *pose root*: rules write its world pose and propagation never overwrites it. Every other `late_tick` rule that writes `WorldTransform` runs before propagation, so a child reflects a pose root moved in the same `late_tick`. Destroying a root uses the existing `Parent`-based recursive destroy, so generated descendants are destroyed with it on backends that support the cascade. The cascade destroys children before their parent and siblings in creation order, and it handles a hierarchy of any depth.

**The hierarchy is a forest.** Following `Parent.parent` from any entity ends, after finitely many steps, at an entity without `Parent` or at a stale handle. `std.core.Parent.parent` is a `let` field, so a field write or `set Parent` is a compile error; the parent changes only when `Parent` is added. Creating an entity with a parent (a `children:` node, a `Parent` entry in an entity or template body, or a `spawn` override), `remove Parent` and `destroy` can't close a cycle. Reparenting an existing entity is an `add Parent` command, checked at commit (§4.4). An `add Parent` whose target and `parent` value the program text pins to the same entity (`add Parent to self: parent = self`, or the same pair binding or local on both sides) is a compile error, because it can never act.

When a declared entity's `Parent` entry names another declared entity, that entity is created first at load, whatever their declaration order; declared entities that don't name each other keep their order. A cycle among declared entities' `Parent` entries, including an entity that names itself, is a compile error that names every entity in the cycle.

After linking, the compiler records what the program does with `Parent`: each reachable source is *structural* (`children:`), *attached* (a `Parent` entry in a body or spawn override), *detach* (`remove Parent`) or *reparent* (`add Parent`, including an extern `add Parent` command capability). With no reachable reparent, every parent is created before its children, so creation order is a topological order of the hierarchy. A backend may pick its propagation, destroy and query strategy from these facts; every strategy gives the same results.

### 3.8 Rules

Rules contain gameplay logic over filtered entities. A regular rule has exactly one execution domain: **selectionless** (no `each:`/`without:`/`pairs:`), **unary** (`each:`/`without:`), or **binary pair** (`pairs:`). `pairs:` is mutually exclusive with `each:` and `without:`. `order by:`, `limit:` and `reduce:` belong to no single domain — each may accompany either a unary `each:` domain or a binary `pairs:` domain, and each requires one of them.

```ebnf
rule_decl       = "rule" IDENTIFIER ":" NEWLINE INDENT
                  ( unary_domain | pairs_clause )
                  [ order_by_clause ]
                  [ group_clause ]
                  [ after_clause ]
                  [ before_clause ]
                  [ where_clause ]
                  [ reduce_clause [ order_by_clause ] ]
                  [ keep_clause ]
                  [ limit_clause ]
                  [ when_clause ]
                  [ repeat_clause ]
                  { event_handler }
                  DEDENT ;

unary_domain    = [ filter_clause ] [ exclude_clause ] ;

filter_clause   = "each" ":" clause_list(filter_entry) ;

filter_entry    = dotted_name [ "as" IDENTIFIER ]
                | IDENTIFIER "in" dotted_name ;            (* a cell binding, §3.8.8 *)

exclude_clause  = "without" ":" clause_list(dotted_name) ;

order_by_clause = "order" "by" ":" clause_list(sort_key) ;

sort_key        = expression [ "asc" | "desc" ] ;

group_clause    = "group" ":" dotted_name NEWLINE ;

after_clause = "after" ":" clause_list(dotted_name) ;

before_clause = "before" ":" clause_list(dotted_name) ;

group_decl      = [ "pub" ] "group" IDENTIFIER ":" NEWLINE INDENT
                  "phase" ":" dotted_name NEWLINE
                  [ after_clause ]
                  DEDENT ;

limit_clause    = "limit" ":" ( expression | limit_part [ "," limit_part ] ) NEWLINE ;
limit_part      = expression "per" limit_key ;
limit_key       = IDENTIFIER [ "." ( "from" | "to" ) ] ;

repeat_clause   = "repeat" ":" expression NEWLINE ;
```

`each:` and `without:` are the only unary selection spellings. `each` and `without`
are contextual only at unary clause positions; they remain ordinary identifiers
elsewhere. `filter` and `exclude` are not reserved and can name traits, fields,
parameters and locals. At a unary clause position, the removed spellings `filter:` and
`without:` are errors that name `each:` and `without:` instead. Declaring a selection
clause twice is a duplicate error. Positive selection precedes negative selection, and
neither can accompany `pairs:`; a pair binding has its own `without:` line (§3.8.1).

The parameterized `clause_list(entry)` notation means the same typed entries in
either layout:

```ebnf
clause_list(entry) = entry { "," entry } [ "," ] NEWLINE
                  | NEWLINE INDENT { entry NEWLINE } DEDENT ;
```

| Clause position | Entry grammar |
|---|---|
| `each:` and each pair binding | dotted trait name with optional `as` alias |
| `without:` | dotted trait name, without alias |
| Rule `after:` / `before:`, group `after:`, phase `after:` | existing dotted rule, group, or phase reference |
| Leading handler `after:` | `Rule/on trigger` reference |
| `where:` / `when:` | pure expression |
| `order by:` | expression with optional `asc` or `desc` |
| External `reads:`, `writes:`, `projects:`, `emits:`, `effects:` | existing dotted capability reference |
| External `commands:` | existing structured command capability |

Inline lists are nonempty, end at the line boundary, and allow one trailing comma
and a trailing comment. Calls, constructors, list literals, and conditional
expressions keep their internal commas and colons. Each entry retains its own
source location. Empty entries, repeated commas, bracket-style selection lists,
and an indented continuation after an inline list are errors. Existing block
emptiness checks still apply. Malformed lists report errors and recover to later
handlers and declarations.

Each external handler declares each of `reads:`, `writes:`, `projects:`,
`emits:`, `commands:`, and `effects:` at most once. Repeating a clause is an
error in either list layout; different handlers have independent contracts.

List layout does not change clause placement, scope, contracts, ordering, or
commit timing. Each pair binding chooses its own layout independently. Phase
`from:`, scalar clauses, payload blocks, and reducer declaration blocks retain
their existing grammar. Inline notation does not make external contracts valid
inside ordinary handlers or add `before:` to groups or phases.

A sort key is a pure expression of the same class as a `where:` predicate (§3.8.2) — literals and constants, reads through in-scope bindings, operators, and calls to functions proven pure — and must type-check as scalar-comparable (`int`, `float`, or `bool`). A bare `alias.field` path is simply the trivial case of that grammar. Direction defaults to `asc` when omitted; multiple sort keys order lexicographically, each breaking the preceding key's ties.

Sort keys use a total order, so sorting is defined for every value. `false` sorts before `true`. A NaN `float` key sorts after every number for both `asc` and `desc`, and all NaNs tie; `-0.0` ties `0.0`. Rows equal on every key run in stable creation order (for a pair domain, the left-binding-major snapshot order of §3.8.1), with or without `limit:`.

`order by:` requires an `each:` or `pairs:` domain and may reference only that domain's bindings — an `each:` alias for a unary rule, or either binding for a pair rule (so a pair sort key may read across both). On a pair domain it reorders the tuple pass only; it never changes which tuples run or how many.

```cactus
rule Patrol:
    each:
        Position as pos
        EnemyAI as ai
    without:
        Frozen

    on tick:
        pos.pos = pos.pos + vec2(ai.patrol_speed * ai.direction * tick.dt, 0.0)
```

A rule group names an ordering point inside one phase. `group` and `before` are contextual words: they start a group declaration or a rule clause only in those positions and stay ordinary identifiers elsewhere. `after:` and `before:` list rule names and group names; `group:` names the one group the rule joins. Their meaning is in §4.7.

```cactus
# std.physics.volume
pub group solve:
    phase: fixed_tick

rule MoveAndSlide:
    group: solve
    on fixed_tick: ...

# game
use std.physics.volume as phys

rule MovePlayer:
    before:
        phys.solve
    on fixed_tick: ...
```

#### 3.8.1 Pair Relations

`pairs:` declares a binary iteration domain over two ordered, uniquely named entity bindings, each with its own positive trait requirements and, in the block form, an optional `without:` line. `pairs` is recognized contextually at the rule-clause position (like `children` inside archetype bodies); it is not a reserved keyword elsewhere and does not appear in the global keyword list. `pairs:` is rejected on `extern rule` declarations. It is mutually exclusive with a rule-level `each:` and `without:`, but may be combined with `order by:` (§3.8) to fix the tuple pass's invocation order.

```ebnf
pairs_clause    = "pairs" ":" NEWLINE INDENT
                  pair_binding pair_binding
                  DEDENT ;

pair_binding    = IDENTIFIER ":" ( filter_entry { "," filter_entry } [ "," ] NEWLINE
                                   | NEWLINE INDENT { filter_entry NEWLINE } [ binding_without ] DEDENT )
                | IDENTIFIER "in" dotted_name ( NEWLINE      (* a cell binding, §3.8.8 *)
                                              | ":" NEWLINE INDENT binding_without DEDENT ) ;
binding_without = "without" ":" dotted_name { "," dotted_name } NEWLINE ;
```

Each binding requires at least one positive trait entry; a `pairs:` block always has exactly two bindings. A binding whose only entry is a relation name (`r: R`, no alias) is a **row binding**: it iterates the rows of `R` instead of entities, and follows §3.6.2. A `where:` conjunct `r.from == <expr>` or `r.to == <expr>`, where `<expr>` reads only the other binding, makes the pass look rows up by that end instead of walking the product.

Two row bindings require a top-level `where:` equality between one endpoint
of each row. All four `from`/`to` combinations work, including equality in
either orientation inside top-level `and` chains. An equality only under `or`
or `not`, or only between row fields such as `a.cost == b.cost`, does not bound
the join. The relations may be stored, kept or derived; they may also be the
same relation under two names. Every ordered row pair runs at most once.

```cactus
rule FollowGoal:
    pairs:
        place: Located
        route: Route
    where:
        route.from == place.to
        route.to == Goal
    on fixed_tick:
        emit Step to place.from:
            tile = route.next
            distance = route.distance
```

This reads the robot-to-tile link from `Located` and the matching path row
without copying the location into a trait. The result's logical order is
left-row-major, then right-row order. Stored/kept rows use row creation order;
derived rows use endpoint creation order. A physical lookup may start from
either side while preserving that logical order. `where:`, `order by:` and a
global `limit:` filter, sort and limit the result in that order. Row values and
membership come from the pass snapshot; queued changes appear after commit.

Row joins have no implicit entity recipient. Phases and untargeted ordinary
events run them; a targeted occurrence selects no tuples. They can emit to an
endpoint explicitly, as above. Rows remain read-only and cannot be recipients
of trait `keep`, reductions, per-row limits or lifecycle handlers. Direct endpoint
relation keeps are allowed (§3.8.6). An endpoint reads its declared end trait,
read-only, such as `place.to[Tile].x` when `Located` declares `to: Tile` (§3.6.2).
`self`, any other trait through an endpoint, and using a row as an entity are errors.
A direct row endpoint limited to statically one can prove that endpoint unique for a relation claim (§3.8.3). It grants no further trait access and no mutation.

```cactus
rule DetectContacts:
    pairs:
        body:
            DynamicBody
            Transform
            Collider

        wall:
            Solid
            tf.WorldTransform as transform
            Collider

    on fixed_tick:
        if body != wall and body[Collider].mask == wall[Collider].layer:
            emit Contact to body:
                other = wall
```

**A binding may exclude traits.** In the block form, one `without:` line after the trait entries lists traits, states or state variants, as the unary `without:` clause does. The binding then selects the entities that carry every listed trait and none of the excluded ones:

```cactus
rule Strike:
    pairs:
        a: Unit
        m:
            Unit
            without: Shielded, Dead
    where:
        a != m
    on fixed_tick:
        emit Hit to m
```

The exclusion is part of the domain, not a filter on its rows. An excluded entity is no member of the binding: it has no `reduce per` group, no `limit: … per` partition, and a trait kept `on` the binding leaves an entity that gains an excluded trait, as it leaves one that loses a required trait. Membership follows commits as for any trait: an entity that gains an excluded trait leaves from the next pass after the commit. Every domain analysis reads the exclusion like the unary clause: an exclusion that no reachable archetype matching the binding carries is an error, a binding no reachable archetype matches never runs, `without: S.X` narrows the sources of an `add S.V` on that binding, and a keep rule depends on the keeper of a trait its binding excludes. It is an error to write `without:` on a row binding, in the inline form (the error shows the block form), twice in one binding, or before a trait entry; to give an excluded trait an alias; to exclude a trait the binding requires; and to read an excluded trait through the binding. A rule-level `without:` next to `pairs:` stays an error, since it would not say which binding it filters.

**Bindings are entity identifiers and trait namespaces.** Each binding name has type `entity_id` and also namespaces the traits selected for that entity. The trait is written in square brackets after the binding:

- `body` — the binding itself, usable as an `entity_id` (comparison, event target, `to`/`from` argument)
- `body[Collider].mask` — an unaliased local trait, reached as `binding[Trait].field`
- `body[tf.WorldTransform].position` — an imported trait, reached as `binding[module_alias.Trait].field` (the authored `use ... as` qualification is kept inside the brackets)
- `transform.position` — an alias declared with `as` under a binding, written bare as `alias.field`

The brackets hold exactly one selected trait reference; `not`, commas and aliases are rejected there. Aliases share one scope per rule: an alias must be unique across both bindings and must not equal a binding name. An alias is visible wherever its binding is, so after `reduce per b:` the aliases of the eliminated binding are gone too. The dotted forms `body.Collider.mask`, `body.tf.WorldTransform.position` and `wall.transform.position` are rejected with a diagnostic that names the replacement.

**The relation is a directed Cartesian product.** For bindings A and B, the handler executes once per pair `(a, b)` where `a` is a member of A (it carries every trait A requires and none A excludes) and `b` is a member of B. The product is directed and finite: self-pairs (`a == b`, when one entity satisfies both bindings) and reverse-role tuples are included whenever membership permits, unless excluded by a `where:` clause (§3.8.2) or by an ordinary `if`/`return` in the handler body — both are equally valid authored mechanisms for rejecting tuples, as with `if body != wall:` above or `where: body != wall`.

**`older(a, b)` tells which binding was created first.** `std.core.older` takes the two entity bindings of the rule, in `where:`, reducer inputs and handler bodies. It is true exactly when the entity of `a` was created before the entity of `b`, so it is false when both bindings hold the same entity. A parent is older than its children, a slot reused by a new entity changes nothing, and a restore keeps the order. Any other argument is an error, because only the two bindings are sure to be alive. There is no `newer(a, b)`: write `older(b, a)`.

```cactus
rule StackChildren:
    pairs:
        item: Slot, Parent
        other: Slot, Parent
    where:
        item[Parent].parent == other[Parent].parent
        older(other, item)
    reduce per item:
        before = sum(other[Slot].height)
    on tick:
        item[Slot].offset = before
```

**Passes snapshot membership, not values.** Before executing any tuple body, the runtime records both bindings' live membership in stable, creation-order-sorted snapshots (a monotonic per-entity creation ordinal, assigned at load time and at spawn commit, defines this order independently of backend storage layout) and lazily iterates their product left-binding-major: for `left = [a, b]` and `right = [x, y]`, tuple order is `(a,x)`, `(a,y)`, `(b,x)`, `(b,y)`. Membership is fixed for the whole pass; component values are read live from storage when each tuple executes. Projected traits and buffered structural commands issued mid-pass cannot add or remove tuples from the pass already in progress — they become visible only in a later pass or at the next activation commit.

**Pair-bound durable trait access is read-only.** A pair handler may read any trait it selected (`body[Collider].mask`, `transform.position`), but assignment and compound assignment to it are rejected during semantic analysis. Selecting a trait does not itself count as a read. The exceptions are a binding named by a provably-one `limit: ... per` (§3.8.3) and the retained binding of `reduce per b:` (§3.8.5), which admit assignment through `binding[Trait].field` and through the bare aliases of that binding's traits.

A pair handler may `match` on a binding (§3.17) to read a trait that the binding does not select, such as an optional one. In a pair handler, the alias of every trait or state match is read-only, whatever entity it names, also on a writable binding. Write through `binding[Trait].field`, a named entity, or `set`.

**There is no implicit current entity.** `self` and any statement form that defaults to `self` (bare `destroy`, bare `remove`, `add`/`project` with no `to`) are rejected in pair handlers. Every entity-targeting operation must name a binding explicitly:

```cactus
emit Contact to body:
    other = wall
project GroundContact to body
add PendingDestroy to wall
remove Triggered from body
destroy wall
```

Untargeted `emit` remains valid and is a broadcast occurrence (one per tuple, not privileged to any binding). `spawn` remains valid because it creates a new entity rather than acting on an implicit one.

**One pair handler is one execution-graph node.** `DetectContacts.fixed_tick` is a single node in the handler execution graph regardless of how many tuples it processes at runtime; tuples are invocations inside that node, not graph nodes. The complete tuple pass finishes before the dispatcher advances to another node or drains events the pass emitted. Handler contracts record binding-qualified reads precisely (for diagnostics and future relation-aware scheduling) while still contributing to the same conservative canonical-trait conflict analysis used by unary handlers, so pair and unary/selectionless handlers touching the same traits are still ordered safely.

#### 3.8.2 Where Clause

`where:` declares a pure boolean predicate list that restricts an existing unary (`each:`) or pair (`pairs:`) domain, independent of any particular execution strategy. `where` is recognized contextually at the rule-clause position (like `pairs`); it is not a reserved keyword elsewhere. `where:` is rejected on rules that declare neither `each:` nor `pairs:`, and on `extern rule` declarations.

```ebnf
where_clause = "where" ":" clause_list(expression) ;
```

At least one predicate line is required. Multiple lines form an unordered logical conjunction: every line must evaluate to `true` for the entity or tuple to remain in the domain.

```cactus
rule DetectBallContact:
    pairs:
        a:
            Ball
            SphereCollider
            tv.WorldTransform
        b:
            Ball
            SphereCollider
            tv.WorldTransform
    where:
        a != b
        collision.spheres_overlap(a[tv.WorldTransform].position, a[SphereCollider].radius, b[tv.WorldTransform].position, b[SphereCollider].radius)

    on fixed_tick:
        # only overlapping, distinct pairs reach the handler body
        ...
```

**Predicates must be pure and type-check as `bool`.** A `where:` predicate may contain literals and constants, filter/pair-binding reads, entity identity comparisons, arithmetic and boolean operators, and calls to functions whose complete call graph is proven pure (the same purity analysis applied to `func` bodies). It must not mutate traits, emit events, spawn or destroy entities, add, remove, or project traits, execute world queries, or call a function whose effects are opaque or unknown. Each predicate expression must have static type `bool`.

**Evaluation order is unspecified.** Because every predicate is pure, the compiler is free to reorder, combine, inline, or otherwise replace the predicate list with an equivalent restriction; no observable short-circuit behavior is guaranteed.

**`where:` evaluates once per pass, against the already-selected domain.** It runs once per entity or tuple. In a pass with `limit:` or `reduce:`, every member is evaluated before the first handler invocation, because those clauses must see all survivors before choosing or folding; otherwise each member is evaluated at the start of its own invocation. Either way it runs against the membership `each:`/`without:`/`pairs:` already snapshotted for the pass. It can only shrink that membership — never add to it — and is not re-evaluated mid-pass as a result of mutations, projections, or buffered structural commands from earlier invocations in the same pass. On a pair rule, rejected tuples never begin their handler body invocation, and the tuples that do remain keep the same left-binding-major relative order described in §3.8.1. A predicate whose inputs no invocation of the pass can change gives the same result at any point of the pass, so it may be evaluated once per activation (when it reads no binding) or once per binding member (when it reads one pair binding) instead; the entities or tuples that run, and their order, are the same.

`where:` and a leading `if`/`return` in the handler body are equally valid, freely interchangeable ways to reject an entity or tuple: `where: body != wall` and `if body == wall: return` (§3.8.1) admit the same tuples. `where:` exists to make that rejection declarative and analyzable — the reads it touches fold into the handler's contract with the same precision as an equivalent body read.

**Recognized overlap predicates may be backend-accelerated.** A pair rule's `where:` predicate is eligible for broad-phase acceleration by a conforming backend, whatever traits its two bindings require, if it matches one of two recognized shapes. Recognition is by resolved canonical identity, so an aliased import (`use std.collision.volume as foo`) is recognized the same as an unaliased call:

- a direct, unwrapped call to a recognized overlap function: `std.collision.flat.circles_overlap(a_position, a_radius, b_position, b_radius)`, `std.collision.volume.spheres_overlap(a_position, a_radius, b_position, b_radius)`, `std.collision.volume.sphere_box_overlap(sphere_position, sphere_radius, box_position, box_size, box_rotation)`, `std.collision.volume.boxes_overlap(a_center, a_size, b_center, b_size)`, or `std.collision.volume.ray_hits_box(origin, direction, max_distance, box_center, box_size)`, whose ray is bounded by its segment. The arguments of one shape (the `a_*`, `b_*`, `sphere_*` or `box_*` arguments) must read exactly one pair binding between them, and the two shapes must read different bindings; either binding may supply either shape. Each argument is a pure expression: it may use that shape's binding, literals, constants, named entity reads and pure calls (`a.Actor.radius + PROBE`, `inflate(a.Actor.radius)`, or just `BULLET_RADIUS`), but not the other binding; or
- an equivalent manual expression built from the same primitives those functions use internally: a `<` or `<=` comparison whose left side is a dot product of a position delta with itself (`dot(b.position - a.position, b.position - a.position)`) and whose right side is the square of the two bindings' summed radii (`(a.radius + b.radius) * (a.radius + b.radius)`), with every position/radius operand a member-chain rooted at one of the rule's two pair bindings.

**Collider queries are eligible without any bound.** A pair rule is also broad-phase eligible when its two collider arguments are its two different pair bindings and it uses either form:

- a direct, unwrapped `where:` predicate `std.physics.volume.touching(a, b)`;
- a `reduce:` aggregate `first_hit(std.physics.volume.sweep(subject, delta, target))`, where `delta` reads no pair binding but `subject`, and every other aggregate of the clause is a `first_hit` over the same sweep; or
- a `reduce:` aggregate `sum(std.physics.volume.push_out(a, b))`, where every other aggregate of the clause is a `sum` over the same push-out.

Any other reducer counts or sums rows, so pruning would change it. The bound comes from the colliders themselves: each entity's shape and, for a sweep, the subject's motion over `delta`. A pruned row can only have been a miss or a zero push, the identities of `first_hit` and `sum`, so the aggregates don't change.

This is purely an optimization: it never changes which entities or tuples satisfy the rule, or the order in which they run, including a self-tuple `(e, e)` when an entity belongs to both bindings, `order by:`, and `limit:`. Every other shape — wrapped in `not`, combined with `or`, an argument reading both bindings, component-wise arithmetic (`dx*dx + dy*dy`) in place of the dot-product form, a check split across intermediate `let` bindings, or a call to any other function — remains fully supported as an ordinary predicate, evaluated exactly as written. No backend is required to implement this acceleration, and its absence is never a compile error or a behavior difference. Write the exact test in `where:`: when it is a recognized shape, the backend derives the broad phase from it, so authors write no separate looser bound. A looser recognized predicate paired with an exact test in the handler (for example an inflated radius) is still valid, but it is a stopgap for exact tests that are not yet recognized, not the intended form (see `language-philosophy`: acceleration bounds are derived, not written).

**Equality joins are indexed.** Any pair rule — a plain handler rule, a keep rule with or without `reduce:`, or a reduced rule — is an equality join when the operands of the top-level `and` chains of its `where:` predicates include an `==` between the looked-up binding itself, or one of its `let` fields of type `int`, `bool`, enum or `entity_id`, and a value that reads nothing of that binding. The looked-up binding is one whose lookup keeps the pass's order: the binding `reduce per` does not group by, and the right binding of every other pair rule. The other side may be computed, such as `a[Cell].x + 1`. A member never changes those values, so a backend may look up each entity's matching members instead of checking every pair. Every predicate is still evaluated per looked-up row, and the order and results are the same.

An `or` of `and` chains is a join key too, when every branch holds such an equality and all branches, together with the rule's other key equalities, key the same fields. Each entity then looks up one key per branch, and a tuple two branches find still runs, or folds, once. A branch without a key, branches keying different fields, or an `or` nested inside a branch make that predicate an ordinary filter. Neighbors on a grid of cells with `let x` and `let y` fields:

```cactus
rule CountNeighbors:
    pairs:
        a: Cell
        b: Cell
    where:
        (b[Cell].x == a[Cell].x + 1 and b[Cell].y == a[Cell].y) or (b[Cell].x == a[Cell].x - 1 and b[Cell].y == a[Cell].y) or (b[Cell].y == a[Cell].y + 1 and b[Cell].x == a[Cell].x) or (b[Cell].y == a[Cell].y - 1 and b[Cell].x == a[Cell].x)
    reduce per a:
        n = count()
    on fixed_tick:
        a[Cell].neighbors = n
```

Each pass looks up at most four cells per `a` instead of checking every cell. Every branch keys `x` and `y`, so one index serves all four lookups.

A backend may keep such indexes, and the broad phase of members whose bounds no handler can change after construction, between passes. It derives which members those are from the whole program's handler contracts, follows committed membership changes, and rebuilds after a restore; none of this changes which rows run or their order. The language states only the facts a backend may use: each key's value domain (an `enum` or `bool` type, an `entity_id`, an `int` `let` field and its declared `in range(...)`) and which members can change. Which structure indexes a pass is the backend's choice; the cpp-entt backend's choices are in its spec (`backend-cpp-entt`), and `--report-cost` shows the method each pass uses.

**An unaccelerated pair rule produces a warning.** When a pair rule has no recognized predicate in `where:`, no eligible `first_hit` sweep or `sum` push-out in `reduce:` and no equality join, including a pair rule with neither clause, the compiler warns at its `pairs:` clause: `pair rule '<Rule>' is not accelerated: no recognized overlap predicate in where:, so every (<left>, <right>) tuple is checked`. Unary rules never get this warning.

**An unaccelerated linear-distance predicate produces a more specific warning.** When a pair rule's `where:` predicate calls the unaccelerated linear-distance function (`std.math.vec2.distance`, `std.math.vec3.distance`) with two pair-binding-rooted position arguments and compares the result with `<`, `<=`, `>`, or `>=` against a sum of two pair-binding-rooted radius-like reads — the same computation as the recognized shapes above, but using linear rather than squared distance — the compiler emits a warning naming the dimension-appropriate recognized alternative (`circles_overlap`/`spheres_overlap`, or the equivalent squared dot-product expression). It replaces the unaccelerated pair rule warning, so the rule gets one warning. Neither warning is an error or changes compilation output.

#### 3.8.3 Limit Clause

`limit:` bounds how many rows or tuples of an existing unary (`each:`) or pair (`pairs:`) domain produce a handler activation. `limit` is recognized contextually at the rule-clause position (like `pairs` and `where`); it is not a reserved keyword elsewhere, and neither is `per`. `limit:` is rejected on rules that declare neither `each:` nor `pairs:`, and on `extern rule` declarations. A rule carries at most one `limit:`.

**It applies after `where:` and `order by:`.** The logical pipeline is `filter → where → order by → limit`: `limit:` bounds the already-filtered and, if present, ordered domain. It never changes which rows survive `where:` or their relative order — only how many of them run. In particular, a row rejected by `where:` never occupies a slot; the bound counts survivors, so a rule under `limit: 1 per actor` whose top-ranked candidate fails `where:` activates on the next-ranked survivor rather than not at all.

```cactus
rule GroundActor:
    pairs:
        actor:
            KinematicActor
        surface:
            Solid
    order by:
        actor[KinematicActor].feet_y - surface[Solid].top asc
    where:
        surface[Solid].top <= actor[KinematicActor].feet_y
    limit: 1 per actor

    on fixed_tick:
        actor[KinematicActor].ground_surface = surface[Solid].top
```

**The global form bounds total count; the `per` form bounds each partition.** `limit: N` with no `per` admits at most `N` rows (unary) or `N` tuples in total (pair), and guarantees nothing about how often any single entity occurs among them. `limit: N per <binding>` is accepted only on a `pairs:` rule without `reduce:` (each group is already one row) and only when `<binding>` names one of that rule's two entity bindings; it admits at most `N` tuples for each distinct value of that binding. A binding value with no surviving tuples produces no activation at all.

**A two-sided limit picks a greedy matching.** `limit: n per a, m per b` names two different partition keys: entity pair bindings or direct row endpoints, including both endpoints of a unary row domain. The tuples that pass `where:` are walked once in the rule's order (`order by:` keys, then left-binding-major snapshot order), and a tuple is kept when its `a` value has fewer than `n` kept tuples and its `b` value fewer than `m`. Each part follows the count rules below on its own binding, and each entity-key part whose count is provably `1` makes its binding writable. A bare row binding is not a key; use its direct `.from` or `.to` endpoint.

```cactus
rule AssignTasks:
    pairs:
        robot: Robot
        task: DigTask
    order by:
        abs(robot[Robot].x - task[DigTask].x) asc
    limit: 1 per robot, 1 per task

    on fixed_tick:
        robot[Robot].busy = true
        task[DigTask].taken = true
```

**The count expression is pure, `int`-typed, and narrowly scoped.** It has the same purity class as a `where:` predicate (§3.8.2) and must type-check as `int`. A global `limit:`'s count may reference only constants. A `limit ... per <binding>`'s count may additionally read `<binding>`'s own trait fields — evaluated once per distinct binding value — but must not reference the rule's other binding, whose value varies across the very tuples the count bounds.

**A limited pass's filters can't see its own writes.** In a rule with `limit:`, a `where:` predicate or a limit count must not read a field that the rule's handler writes, unless the read and every handler write of that field go through the row's own entity: the selected entity of a unary rule, or one pair binding the limit makes writable. Such a read is a compile error at the read, naming the field and one write. The filters run before the first invocation (§3.8.2), so a live read would give a different answer than the same rule without `limit:`.

```cactus
rule Hit:
    pairs:
        a: Unit
        b: Unit
    where:
        b[Unit].hp > 0       # error: the handler writes Unit.hp through a
    limit: 1 per a
    on tick:
        a[Unit].hp = 0
```

**Selection is deterministic.** With `order by:`, sort keys are evaluated against the rule's snapshot and equal keys break ties by stable creation order. Without `order by:`, `limit:` takes the domain's existing stable iteration order — for a pair domain, the left-binding-major snapshot order of §3.8.1. Each partition of a `per` limit resolves independently of every other. A conforming backend's physical strategy must not change which rows this selects.

**A constant count of one supplies a uniqueness proof.** A literal `1`, a named constant equal to one, or an arithmetic constant expression such as `2 - 1` proves that each key occurs at most once. Constant arithmetic follows Cactus integer wrapping and floor division. A runtime count never supplies this proof, even when its current value happens to be one. An entity key with this proof becomes writable through `binding[Trait].field` or the bare aliases of its selected traits; the alias of a `match` on that binding remains read-only. The writes enter the normal handler contract. An endpoint key supplies only the exact endpoint's relation `one` proof: it does not make the row writable or allow endpoint trait access beyond the read of the end's declared trait. Equalities in `where:` do not transfer a proof to another endpoint.

**Relation endpoints are capacity keys.** A unary row rule (`each: Candidate as candidate`) or a pair rule can use `limit: 1 per candidate.from, 2 per candidate.to`. Mixed domains can combine `1 per actor` with `2 per offer.to`; two-row joins can combine `1 per place.from` with `1 per route.to`. The count of an endpoint part must be a pure constant `int` expression. Row fields, endpoint traits and other entity fields cannot supply it. Existing dynamic counts for entity keys remain valid. Two parts must name different resolved keys; bare rows, fields, unknown names, entity endpoints and nested paths are errors. Endpoint limits preserve every existing join-bound and row restriction.

Think of allocation in three steps: `where:` defines eligibility, `order by:` defines preference, and `limit:` defines capacity. Endpoint-bearing domains walk the filtered/sorted sequence once. A candidate is retained only when all its key counters have space, then all counters increase. A skipped candidate consumes nothing. Each key role has its own counters, even when handles coincide. Distinct witness tuples count separately. An early return from the selected handler still consumes its capacity.

Capacities apply only to this pass. They are not persistent occupancy; filter existing claims in `where:`. Queued row changes and destruction become visible after commit. Every later pass and restored world recomputes allocation; selection counters are never saved.

Stored rows use row creation order for ties, derived rows use their existing endpoint order, and joins use authored left-major order. Endpoint-bearing limits preserve that domain order; they never sort by endpoint handles. Entity-only one-sided limits retain their existing partition traversal order.

This is greedy allocation, not optimal assignment. With candidates `(r1,t1,1)`, `(r2,t1,2)`, `(r1,t2,3)` in that preference order and capacity one on both ends, greedy retains only `(r1,t1)`. A different assignment could retain two candidates. There is no maximum-cardinality or minimum-total-cost promise.

See `examples/relation_endpoint_limits.cactus` for scored rows, mixed domains, and a bounded `Located`/`Route` join that establishes unique robot-to-tile claims. A robot already at its goal uses the separate arrival rule: `shortest` has no self row, and no distance sentinel or copied location fact is needed.
#### 3.8.4 When Clause

`when:` switches a whole rule on or off from game-wide state. It holds one or more pure `bool` predicates that form a conjunction; when any predicate is false, a handler pass does nothing — no entity or tuple is visited, the body does not run, and no writes or commands are produced. `when` is recognized contextually at the rule-clause position, after `where:` and `limit:`; it is not a reserved keyword elsewhere. It applies to every handler of the rule, including event handlers and rules with no `each:` or `pairs:`, and it is rejected on `extern rule` declarations.

```ebnf
when_clause = "when" ":" clause_list(expression) ;
```

```cactus
rule SeekPlayer:
    each:
        Enemy as enemy
        tv.WorldTransform as transform
    when:
        not Game[Match].over

    on fixed_tick:
        ...
```

**`when:` reads only game-wide values.** A predicate may use literals, constants, named field reads (`Game[Match].over`, §4.2), entity names as values (§4.3), operators, and calls to functions proven pure. It must not read a filter, pair, or `self` binding, an event or phase payload, or a handler local — a condition on the current entity or tuple belongs in `where:`. It has the same purity rules as `where:` (§3.8.2).

**`when:` evaluates once per pass.** A pass is one phase activation of a handler, or one delivered event occurrence. The runtime evaluates `when:` after the implicit named-entity requirement holds (§4.2) and before the first entity or tuple. It sees immediate writes made earlier in the same activation by handlers scheduled before it, and it is not re-evaluated during the pass: a write that closes the gate mid-pass affects only later passes.

**Its reads count as named field access.** Every named field read in `when:` adds the same requirement and the same contract read as a read in the handler body, for every handler of the rule.

#### 3.8.5 Reduce Clause

`reduce:` turns the rows of an existing unary (`each:`) or pair (`pairs:`) domain into aggregate rows. `reduce` is a keyword at the rule-clause position. `reduce:` is rejected on rules that declare neither `each:` nor `pairs:`, and on `extern rule` declarations. With `reduce:`, `order by:` is written after it, because it ranks aggregate rows.

```ebnf
reduce_clause   = "reduce" [ "per" IDENTIFIER ] ":" NEWLINE INDENT
                  reducer_decl { reducer_decl }
                  DEDENT ;

reducer_decl    = IDENTIFIER "=" reducer NEWLINE ;

reducer         = "count" "(" [ IDENTIFIER ] ")"
                | "sum" "(" expression ")"
                | "product" "(" expression [ "," "default" "=" expression ] ")"
                | "min" "(" expression [ "," "default" "=" expression ] ")"
                | "max" "(" expression [ "," "default" "=" expression ] ")"
                | "any" "(" expression ")"
                | "first_hit" "(" expression ")"
                | "best" "(" IDENTIFIER "," "by" "=" expression ")" ;
```

```cactus
rule TeamTotals:
    pairs:
        team:
            Team
        player:
            Player
    where:
        team[Team].active
        player[Player].team == team
    reduce per team:
        players = count(player)
        total = sum(player[Player].points)
        best = max(player[Player].speed, default = -1.0)
        has_star = any(player[Player].star)
    order by:
        total desc
    limit: 2

    on tick:
        team[Team].total = total
```

`reduce per body:` groups by the `body` binding; `reduce:` makes one global group.
Grouping is written only in the header. A `per: body` line inside the reducer block is
an error that names `reduce per body:` instead. `per` remains contextual, so
`per = count()` is a valid reducer declaration. Grouping still requires a declared pair
binding and a nonempty reducer block.
Sorting follows the reduction, and empty-group identities, retained writes, and
`keep` commit visibility are unchanged.

**Reducers are typed and pure.** `count()` counts rows; `count(binding)` also counts rows (not distinct entities) and requires a pair binding. `sum` takes `int`, `float`, `duration`, `vec2`, `vec3` or `color` and keeps that type; a vector or color sum adds per component with no clamp, and an `int` or `duration` sum wraps like `+`. `product` takes `int`, `float` or `color` and keeps that type; a color product multiplies per channel with no clamp, and an `int` product wraps like `*`. It needs no default: an empty group gives `1`, `1.0` or white (`#FFFFFFFF`), and `default =` overrides that. `min` and `max` take `int`, `float` or `duration` and keep that type; a `default` has exactly that type (`default = 0s` for a duration). `any` takes `bool` and yields `bool`. `first_hit` takes and yields `std.physics.volume.SweepHit` (§7.7): it ignores misses and keeps the hit with the smallest `t`, and on equal `t` the row that comes first in fold order. `best(binding, by = key)` names a pair binding other than the `per` binding and an `int`, `float` or `duration` key, and yields `entity_id`: that binding's entity in the row with the highest key, the earlier row in fold order on a tie; rows whose key is NaN are skipped. Reducer inputs have the purity class of a `where:` predicate (§3.8.2) and read the domain's bindings, constants and named entity fields. Reducer names are unique and must not reuse a pair binding name.

**Defaults only where an empty group is read.** A `min` or `max` needs `default =` unless every read of it is a field of a keep whose recipients are only groups with rows: `keep T on b` without `if`, or a reduced relation keep (§3.8.6). Any other read, in a handler, a sort key, a keep condition or a field under `if`, can see an empty group, so a missing default there is an error at the reducer that names that read. A global `reduce:` always has a group that may be empty.

**Every reducer is read.** A reducer must be read by a handler body, a sort key, a keep field or a keep condition. A reducer that nothing reads is an error at its declaration. When a keep rule reads none of its reducers, the error asks to remove `reduce:`, so the trait is kept while any row matches (§3.8.6).

**Groups are outer.** Without `per`, the whole domain is one group, so the handler runs exactly once, even for empty input. `reduce per binding:` names a pair binding and creates one group for every entity in that binding's membership snapshot that passes the group filters, whether or not any row survives for it. An empty group gets identity values: `count` and `sum` are `0` (the zero vector for a vector `sum`, `#00000000` for a color `sum`), `product` is `1` (white for a color `product`) or its default, `min`/`max` their default (unread without one), `any` is `false`, `first_hit` is the miss value `sweep` itself returns (`hit = false`, `t = 1.0`), and `best` is a stale `entity_id`. Defaults apply only to empty input.

**`where:` splits into group and row filters.** With `reduce per b:`, a `where:` predicate whose pair-binding reads all root at `b` filters groups: an entity that fails it gets no group and no activation. Every other predicate filters rows. Without `per`, every predicate filters rows. The split is syntactic.

**Pipeline.** The logical order is domain → `where:` → `reduce:` → `order by:` → `limit:` → handler. All aggregates are computed from one snapshot of the input before any handler of the pass runs, so a handler's write can't change an aggregate of the same pass. Rows fold in stable order (pair rows left-binding-major, unary rows by creation order); groups follow the `per` binding's creation order, and sort ties keep it. A global `limit:` bounds aggregate rows.

**Scope after reduction.** Handlers and sort keys see the aggregates as immutable values and, with `reduce per b:`, the binding `b`. Every other binding, filter alias and implicit filter field is eliminated and can't be named; there is no `self`. The retained binding `b` is writable: the handler runs exactly once per `b` entity, so assignment through `b[Trait].field` or a bare alias of `b`'s traits is accepted and recorded as a contract write, as for a provably-one `limit: … per` (§3.8.3). A targeted event keeps only the recipient's group; a global reduction ignores the target. Lifecycle triggers are rejected on reduced rules.

**Numbers.** No reducer result depends on the schedule. Integer `count`, `sum` and `product` wrap (§3.15), so their order doesn't matter. A `float` `sum` is the exact sum of its inputs rounded once to the nearest `float`, ties to even, so `1.0e8`, `1.0` and `-1.0e8` sum to `1.0` in any order; a vector or color `sum` does this per component. A `float` or color `product` rounds after each step, so it folds in the stable row order, and a backend must not split or reorder it, as for `first_hit` and `best`. A `float` `sum` is NaN when any input is NaN or the inputs hold both `+inf` and `-inf`, `±inf` when they hold only that infinity or the exact sum rounds beyond the `float` range, and `-0.0` only when every input is `-0.0`. Floating `min`/`max` yield NaN when any input is NaN.

#### 3.8.6 Keep Clause

`keep T` defines a fact as a trait: the compiler keeps `T` on each recipient exactly while the rule's rows say so. Entering and leaving the fact are then ordinary lifecycle triggers, `on added T` and `on removed T as old`. A keep rule is a definition only: it has no handler. `keep` is a contextual word at the rule-clause position, written after `reduce:`.

```ebnf
keep_clause     = "keep" dotted_name [ "(" keep_key "," keep_key ")" ]
                  [ "on" IDENTIFIER ] [ "if" expression ]
                  ( ":" NEWLINE INDENT { IDENTIFIER "=" expression NEWLINE } DEDENT | NEWLINE ) ;
keep_key        = IDENTIFIER [ "." ( "from" | "to" ) ] ;
```

The forms depend on the domain:

| Form | Recipient | Present while |
|---|---|---|
| `each:` + `keep T` | each entity of the domain | it passes `where:` |
| `pairs:` + `keep T on b` | each entity of `b` | it has at least one row after `where:` |
| `pairs:` + `reduce per b:` + `keep T on b [if c]` | each group entity `b` | its group has rows, or `c` is true |
| `pairs:` + `keep R(a, b)` | one row of relation `R` per tuple | the tuple passes `where:` |
| `pairs:` + `reduce per b:` + `keep R(b, t)` | one row of `R` per group, from `b` to its `best` winner `t` | the group's `t` names an entity |
| unary row or `pairs:` containing rows + `keep R(k1, k2)` | one row per distinct projected pair | at least one passing tuple supports the pair |

`keep R(a, b)` keeps a relation (§3.6.2) instead of a trait. `a` and `b` are the rule's two entity bindings, in either order; the one passed for `from` must select `R`'s `from` end trait, and the one passed for `to` its `to` end trait. The field block may read both bindings, constants and named entity fields. Each run makes `R` hold exactly the rows of that run's tuples, added, updated and removed at its commit; `when:` false leaves every row as it was. The rule can't declare `if`, and with `reduce:` only the form below. A keep rule that tests or binds its own relation is a keep loop. `R` may come from an imported module that doesn't keep it, such as `std.render.visibility.HiddenIn`, if it marks no end `one`; the linked program still has one keeper per relation, and no other rule of any module may `add` or `remove` its rows.

**Reduced relation keep.** With `reduce per b:`, `keep R(b, t)` or `keep R(t, b)` names the `per` binding and a `best` reducer `t` over the other binding. `b` must select the end trait of the end it fills, and the binding `t` ranges over the end trait of the other end. Each run makes `R` hold one row per group whose `t` names an entity, with the field values the block assigns from the aggregates, `b`, constants and named entity fields; a group whose `t` is stale holds no row. When a group's winner changes, its old row is removed and the new row added at the commit, so the new row goes to the end of the creation order; a row whose winner stays keeps its position, even when its fields change. Changes apply in the `per` entities' creation order. `if` is rejected. The end `b` fills may be marked `one` (§3.6.2). Rows have no lifecycle triggers: to react when a player enters a checkpoint, keep a marker trait as well.

A row-domain relation keep means: keep every output pair supported by the query. Keys are direct row endpoints (`edge.from` or `edge.to`) or entity bindings of a mixed pair; at least one is a row endpoint. Both keys may name the same endpoint when its declared trait fits both target ends. Bare rows, payload fields, nested paths and arbitrary expressions are rejected. Typing uses source declarations, without assuming extra runtime traits.

Duplicate witnesses produce one row. A surviving row keeps its creation position; new rows follow first-witness logical query order, independent of physical lookup direction. Removing the final witness removes the row at the next keeper commit. Row-domain fields use defaults or pure expressions independent of domain bindings and aliases. Constants and named entity fields are allowed; witness-dependent values are rejected. Required fields still need assignments.

These keeps require a phase group and reject handlers, `reduce:`, `on`, `if`, `order by:` and `limit:`. Trait keeps on rows remain invalid. Existing join bounds, single-writer checks, keep-cycle checks and kept `one` restrictions remain. A false `when:` or an inactive phase preserves rows. Kept rows are unsaved and rebuild when their keeper next runs after restore. See `examples/relation_row_projection.cactus`.

```cactus
rule WalkLinks:
    pairs:
        a:
            Tile
            Floor
            physics.Collider
        b:
            Tile
            Floor
            physics.Collider
    group: physics.contacts
    where:
        a != b
        physics.touching(a, b)
    keep Walk(a, b):
        cost = 1.0 + (a[Tile].id + b[Tile].id) * 0.5
```

```cactus
trait LowHealth:
    var missing: float = 0.0

rule LowHealthFact:
    each:
        Health as hp
    group: facts
    where:
        hp.current < 30.0
    keep LowHealth:
        missing = 100.0 - hp.current

rule CatchPlayer:
    pairs:
        player:
            Player
        hurtbox:
            Hurtbox
    group: physics.contacts
    where:
        physics.touching(hurtbox, player)
    keep Caught on player

trait InLava:
    var zones: int = 0
    var dps: float = 0.0

rule TouchLava:
    pairs:
        body:
            Health
            physics.Collider
        lava:
            Lava
            physics.Collider
    group: physics.contacts
    where:
        physics.touching(body, lava)
    reduce per body:
        n = count()
        damage = sum(lava[Lava].damage_per_second)
    keep InLava on body:
        zones = n
        dps = damage

rule EmptyInventoryFact:
    pairs:
        owner:
            Inventory
        item:
            Item
    group: facts
    where:
        item[Item].owner == owner
    reduce per owner:
        n = count()
    keep EmptyInventory on owner if n == 0

rule Burn:
    each:
        Health
    on added InLava:
        emit StartBurning to self
    on removed InLava as old:
        emit StopBurning to self
```

**Shape.** `T` is a trait of the rule's own module with no `persist` field, and not a state variant. The block assigns fields of `T` from pure expressions; a field it leaves out takes its declared default, so a field without a default must be assigned. What the fields read depends on the form:
- Unary: the rule's filter traits and aliases, constants and named entity fields. `on` is rejected; the entity itself is the recipient, so `keep T on self` is an error that asks to remove `on self`.
- Unreduced pair: only `b`, constants and named entity fields. `on b` is required. Reading the other binding is an error; to keep a value from it, add `reduce per b:` and store `best(other, by = ...)`.
- Reduced: the aggregates, `b`, constants and named entity fields. `b` must be the `per` binding.

`keep` is rejected on selectionless, globally reduced and extern rules.

**Condition.** `if c` is allowed only with `reduce per b:`. `c` is a pure `bool` over the same scope as the fields. It is checked for every group, including a group with no rows, and replaces the default "the group has rows": `keep EmptyInventory on owner if n == 0` keeps the trait on an owner with no items, and `keep Supported on unit if allies >= 3` keeps it from the third ally on. On the unary and unreduced pair forms `if` is an error; narrow the rows with `where:` instead.

**Presence follows rows.** At each run, every recipient that is present by its form gets `T` with this run's field values: added at the commit round after the run, which fires `on added T`, or patched in place, which fires nothing. A clamped field gets this value moved into its bounds (§3.6). Every other carrier of `T`, including an entity that has left the domain or `b`'s membership, loses it at the commit, which fires `on removed T` with the last kept value. Changes apply in the recipients' creation order. A destroyed carrier fires nothing (§4.4). The set of carriers is the previous run's result, so a restored world reconciles at the next run.

**Ranged fields.** When `T` has a ranged field (§3.6), a run checks each recipient's value at the commit, as `add T:` does (§4.4). A recipient whose value fails stays as it was: a carrier keeps its earlier value, and any other entity does not get `T`. No trigger fires for it, and the other recipients are not affected. A carrier that is no longer a recipient still loses `T`. The runtime reports each failed value it evaluates; a run or a recipient that a backend skips, because nothing it reads changed, reports nothing.

**No handler.** A keep rule runs once per activation of its `group:`'s phase; one without a `group:` is rejected. Every handler on a keep rule is an error that names `T` and asks to move the body to another rule and react with `on added T` / `on removed T` or a filter on `T`. `order by:` and `limit:` are errors too: they have no effect on `keep T`; narrow the rows with `where:` or store `best(...)` in a kept field.

**`when:` pauses updates.** While `when:` is false the rule doesn't run, and kept traits keep their presence and values until it runs again. A frame with no activation of the phase changes nothing.

**No loops.** A keep rule depends on another keep rule when any of its clauses reads the trait the other keeps: the domain (`each:`, `without:`, a pair binding's traits), `where:`, a reducer input, a field, the condition or `when:`, including named entity reads. These dependencies must form no cycle, so a kept trait is always a function of other data. A rule that reads its own kept trait is an error that names it; a longer cycle is one error that names every rule in it. A chain, such as a keeper of `CanEscape` that filters on `LowHealth`, is accepted.

**Chains settle in one activation.** Within one phase, a keep rule's *depth* is 0 when it depends on no keep rule of that phase, and otherwise one more than the greatest depth among the keep rules of that phase it depends on. A rule of depth 0 runs in its group's place. A rule of depth `d` runs in commit round `d` of the same activation (`spec/activation_semantics.md` §6.6): after that round's commands apply and before its lifecycle triggers, so it reads what the rules it depends on kept in this activation. Its own changes apply in the next round, where `on added` / `on removed` fire. A chain of any length is therefore consistent at the end of one activation, each rule still runs once, and `on added CanEscape` fires in the activation that computed `LowHealth`. Rules of one round run in canonical-name order, whatever the declaration or link order. A deeper rule's `group:` still names its phase; a group's `after:` and `before:` order only its depth-0 members. A dependency on a keep rule of another phase adds no depth: the rule reads that keeper's last commit. When a keeper's `when:` is false, its rows stay and the rules that depend on it still run. See `examples/keep_chains.cactus`.

**Cost.** A kept fact costs what changes, not the world's size: a run whose inputs did not change since the last run evaluates no rows, and a keep whose `where:`, reducers and fields read only its own bindings (and, for `pairs:`, joins them by equality) evaluates only the rows of entities whose inputs changed. Any other keep evaluates every row, but only in a run where an input changed; the compiler records which case a keep is in and, for a full one, the construct that makes it so.

The same holds for a handler that a frame phase activates and that only assigns fields of its own rows from unchanged state: after its first run it runs only for the entities whose inputs or written fields changed, or not at all. An emit, a structural command, a phase payload read, an input read such as `input.down(...)`, a world scan, a call that is not pure, a read of a field it writes or a read of a trait a user `extern rule` writes makes it run on every activation; `--report-cost` names the construct. A user extern rule does not say which entities it changed, so after each call every reader of what it writes treats every entity as changed. The stdlib extern rules report each entity whose written field took a new value, as Cactus code does, so reading what they write, such as `WorldTransform`, leaves a handler incremental.

**One writer.** At most one `keep` clause names a trait. Every other change to a kept trait is a compile error in any module: field assignment, `set`, `add`, `remove`, `project`, and declaring an entity or template with it. Reading it, filtering on it and reacting to it with `on added` / `on removed` are allowed. `best` names a winning entity; keep it as a relation, so the link can't outlive either end. For example, the checkpoint of highest order a player stands in:

```cactus
relation AtCheckpoint:
    from: Player one
    to: Checkpoint

rule StandOnCheckpoint:
    pairs:
        player:
            Player
            physics.Collider
        point:
            Checkpoint
            physics.Collider
    group: physics.contacts
    where:
        physics.touching(player, point)
    reduce per player:
        top = best(point, by = point[Checkpoint].order)
    keep AtCheckpoint(player, top)
```

#### 3.8.7 Repeat Clause

`repeat: N` runs the rule's pass `N` times in each activation of its phase. It is for a
step that needs several fresh world queries in one tick, such as a body that moves to a
contact and then slides on; one rule replaces copies that differ only in `after:`.
`repeat` is recognized contextually at the rule-clause position, after `when:` and
before the handler; it is not a reserved keyword elsewhere.

```cactus
rule Slide:
    pairs:
        body:
            CharacterBody
            Collider
            tv.WorldTransform
        other:
            Collider
            Solid
    group: solve
    after:
        Lift
    reduce per body:
        hit = first_hit(sweep(body, body[CharacterBody].motion, other))
    repeat: 3

    on core.fixed_tick:
        ...
```

**The count is a constant.** `N` is a constant expression (§3.3) of type `int` with a
value of at least 2. A count that reads a field, a binding or anything else that is not a
constant, a count that is not an `int`, and a count below 2 are errors at the count. So
the cost of the rule is `N` passes, known at compile time; `repeat:` is bounded
repetition, not a general loop.

**Every pass runs the whole domain.** Pass `k + 1` computes `when:`, `where:` and the
`reduce per` groups again, for every row, from the world pass `k` left. Field writes of a
pass are visible to the next pass. There is no early exit: a row with nothing left to do
runs a cheap pass.

**Passes differ only in field values.** A repeating rule has exactly one handler, and a
phase triggers it. The handler may not `emit`, `spawn`, `destroy`, `load`, `add`,
`remove`, `set` or `project`, and may not call a function that acts on an effect domain
or creates entities; observing calls are allowed. The rule may not declare `keep`,
`limit:` or `order by:`. Each of these is an error at the construct that says a
repeating rule may only write fields. Because structural commands apply only at commit,
the domain is the same in every pass.

**The repetition is one schedule node.** The schedule orders the whole repetition before
or after other handlers, never between two passes, and its contract is one pass's
contract. An accumulated (`+=`) write of the rule never meets a read of the same field in
the rule, because a handler that reads a field writes it plainly; so the rule's deltas
merge as any handler's do (§6.4 of `spec/activation_semantics.md`). `repeat:` is not
valid on an `extern rule`.

#### 3.8.8 Rules over Cells

A dimensioned trait in `each:` selects carriers, with or without an alias: one row per carrier. The alias in `Stock as stock` names the carrier's trait, so an unused alias changes nothing; `stock[k].count` and `Stock[k].count` index the carrier's own cells (§3.15), while `stock.count` of a cell field or `stock.item` of a dimension is an error that suggests indexing or a cell binding. The cell binding `c in T` makes the rule run over **cells**: one row per carrier and cell. The binding reads and writes each cell field and reads each dimension (`c.gas`, `c.x`); `c.carrier` is the carrier's `entity_id`. `self` is the carrier with every operation it has in a unary rule; other `each:` entries and `without:` filter carriers. `each:` holds at most one cell binding, its trait must be dimensioned, and an `extern rule` takes none. Rows run carriers in creation order and the cells of one carrier in dimension order, first dimension major. A targeted event selects the rows of its recipient.

```cactus
rule Snap:
    each: c in Room
    where:
        c.gas > 0.0 and c.gas < TRACE

    on tick:
        c.gas = 0.0
```

`reduce:` folds every row into one group. `reduce per self:` makes one group per carrier, including a carrier with no surviving row, and its handler runs once per carrier with `self` and the aggregates. `order by:`, `limit:`, `keep` and a lifecycle trigger are errors on a rule over cells, and so is a cell binding in the `each:` of a drawing rule (a drawing rule draws entities); a carrier alias there is fine. `repeat: N` is allowed (§3.8.7); each pass takes its rows from the world the previous pass left.

**Pairs of cells.** The pair binding `here in T` is a *cell binding*: `here.gas`, `here.x`, `here.carrier`. A colon binding that lists `T` (`a: Stock`) is an ordinary entity binding of the carriers. Both bindings of a pair of cells are cell bindings of one trait, and every pair of cells has one carrier. The first binding may open a block with one `without:` line (`here in Heat:` then `without: Frozen`), which excludes carriers; a `without:` on the second binding is an error that points to the first. A pair of cells must be bounded by a top-level `where:` conjunct: `adjacent(a, b)` (same carrier, one `int` dimension differs by exactly one, every other dimension equal), or `b.carrier == a.carrier` with equalities that fix every dimension of `b` from values that don't read `b`, where an `or` of `and` chains counts when every branch fixes them all. An unbounded pair, a cell binding next to an entity or row binding, bindings of two traits, `b.carrier` fixed to anything but `a.carrier`, and `adjacent` anywhere else are errors. Cell bindings are read-only, except the binding of `reduce per` (which must be the first binding); a pair of cells has no `self`. A cell is not an entity: using an alias or cell binding as an `emit ... to` target, a command target or a relation argument is an error that suggests `self` or `.carrier`.

```cactus
rule Spread:
    pairs:
        here in Room
        there in Room
    where:
        adjacent(here, there)
        not here.wall and not there.wall
    reduce per here:
        net = sum((there.gas - here.gas) * SPREAD)

    on tick:
        here.gas += net
```

Heat that moves only inside carriers without `Frozen`:

```cactus
rule Conduct:
    pairs:
        here in Heat:
            without: Frozen
        there in Heat
    where:
        adjacent(here, there)
    reduce per here:
        net = sum((there.value - here.value) * RATE)

    on tick:
        here.value += net
```

**Migration from aliased cells.** Before explicit cell bindings, `each: T as c` with a dimensioned `T` ran over cells, and a `pairs:` binding whose only entry was a dimensioned trait was a cell binding. Write `each: c in T` and `here in T` for those rules. The old spelling still compiles but now visits each carrier once, so a rule whose alias was unused emits once per carrier instead of once per cell; a rule that reads `c.field` of a cell field through the old alias reports an error that suggests the new form. Rebuild module artifacts from the migrated source.

**The rest law.** A row is *at rest* when every cell field the rule reads or writes holds its default, bit for bit, in every cell the row binds; other cell fields don't matter. The compiler folds the rule with those reads replaced by the defaults, constants evaluated as at run time and every other read unknown. The rule keeps rest when a `where:` predicate folds to `false`; or, without `reduce:`, every path of the handler writes only the row's own cell fields with their defaults and has no `emit`, command or call with effects; or, with `reduce:` or `reduce per self:`, every reducer is a `sum` that folds to zero or an `any` that folds to `false`; or, with `reduce per` a cell binding, the reducers pass and the handler passes with the aggregates at their identities. A constant condition selects its branch; an unknown one needs every branch to pass. A proven rule visits only cells that hold other values (and, for `adjacent`, their neighbours); the result is the same as visiting every cell. An unproven rule visits every cell, and when its trait has an `int` dimension the compiler warns, naming the first statement or reducer it could not prove and suggesting a `where:` condition that is false at the defaults. A trait with only enum dimensions never warns.

### 3.9 Event Handlers

Handlers are parameter-free in the current profile. Handler-local phase/event data is accessed through the trigger binding itself or through an explicit alias.

```ebnf
event_handler   = "on" ( lifecycle_trigger | event_name ) [ "as" IDENTIFIER ] ":" NEWLINE INDENT
                  [ handler_after_clause ]
                  { statement }
                  DEDENT ;

lifecycle_trigger = ( "added" | "removed" | "lost" ) dotted_name ;  (* `lost` names a link field H.f *)

event_name      = dotted_name ;

handler_after_clause = "after" ":" clause_list(handler_reference) ;
handler_reference = dotted_name "/" "on" dotted_name ;
```

`added` and `removed` are trigger words only when a trait name follows them; `on added:` still names an event called `added`. `on added T` and `on removed T` react to a durable trait's arrival and departure (§4.4). `render.vertex` and `render.fragment` are the stage triggers of drawing rules (§3.11.1).

```cactus
on tick:
    pos.pos = pos.pos + vel.value * tick.dt

on fixed_tick as ft:
    vel.value = vel.value + gravity.value * ft.dt

on PlayerDamaged:
    hp.health = hp.health - PlayerDamaged.amount

on PlayerDamaged as dmg:
    hp.health = hp.health - dmg.amount
```

### 3.10 Extern Rules

`extern rule` is an advanced backend-facing declaration. Its implementation is provided by a compiler-owned adapter or by a user library, but every extern rule still declares one or more triggered handlers. Handler contracts are mandatory and shape both scheduling and the generated callback ABI.

```ebnf
extern_rule_decl   = "extern" "rule" IDENTIFIER ":" NEWLINE INDENT
                     [ filter_clause ]
                     [ exclude_clause ]
                     [ order_by_clause ]
                     [ group_clause ]
                     [ after_clause ]
                     [ before_clause ]
                     { extern_handler }
                     DEDENT ;

extern_handler      = "on" event_name ":" NEWLINE INDENT
                      [ handler_after_clause ]
                      { contract_clause }
                      DEDENT ;

contract_clause     = ( "reads" | "writes" | "emits" | "effects" | "projects" ) ":"
                      clause_list(dotted_name)
                    | "commands" ":" clause_list(command_capability) ;

command_capability  = "spawn" dotted_name
                    | "destroy"
                    | "add" dotted_name
                    | "remove" dotted_name
                    | "set" dotted_name ;
```

```cactus
extern rule NativeMovement:
    each:
        Position
        Velocity
    on fixed_tick:
        reads:
            Velocity
        writes:
            Position
        effects:
            physics

extern rule InputSource:
    on input:
        writes:
            PlayerInput
        effects:
            input
```

An extern handler is **selectionless** when its owner has neither `each:` nor `without:` and therefore runs once per trigger occurrence. Any `each:` or `without:` clause creates an entity-selection pass. Selection does not itself grant read access: every component access by an extern handler must appear in `reads:` or `writes:`. `writes:` includes read access to the same trait.

`projects:` declares, per trait, that the handler's generated callback capability object exposes a target-safe projection call for that trait with the same phase and lifetime rules that `project_stmt` (§3.16) gives authored Cactus code, but reachable from a native/compiler-owned callback instead. A trait entry cannot appear in both `writes:` and `projects:` on the same handler, and duplicate entries within `projects:` are rejected. This is a generic capability for external producers (e.g. a future pointer/render-adjacent native adapter); Standard UI's own layout rules project `DesiredSize`/`ComputedLayout` through ordinary authored `project` statements and do not need it.

A `set Trait` command capability exposes a queue-only patch operation for that trait (the `set_stmt` semantics of §3.16). It grants no read or write access to the trait; a handler that also needs to read it must list it in `reads:` or `writes:`. For regular handlers, `set Trait` is inferred into `commands` and does not add the trait to `reads` or `writes`.

An extern handler may not list `std.core.Parent` in `writes:` or as a `set` command capability; either is a compile error that points to the `add Parent` command capability. An `add Parent` capability is checked at commit like an authored `add Parent` (§4.4), so the hierarchy stays a forest (§3.7).

### 3.11 Events and Phases

Events are typed gameplay messages.

```ebnf
event_decl       = [ "pub" ] [ "extern" ] "event" IDENTIFIER
                   [ ":" NEWLINE INDENT
                     { event_field_decl }
                     DEDENT ] ;

event_field_decl = IDENTIFIER ":" type_ref NEWLINE ;

phase_decl       = [ "pub" ] "phase" IDENTIFIER ":" NEWLINE INDENT
                   ( from_clause | phase_after_clause )
                   [ every_clause ] [ max_clause ] [ rate_clause ]
                   { phase_field_decl }
                   DEDENT ;

from_clause      = "from" ":" NEWLINE INDENT { dotted_name NEWLINE } DEDENT ;
phase_after_clause = "after" ":" clause_list(dotted_name) ;
every_clause     = "every" ":" constant_expression NEWLINE ;
max_clause       = "max" ":" INTEGER_LITERAL NEWLINE ;
rate_clause      = "rate" ":" [ IDENTIFIER "." ] IDENTIFIER "[" dotted_name "]" "." IDENTIFIER NEWLINE ;
phase_field_decl = IDENTIFIER ":" type_ref "=" expression NEWLINE ;
```

```cactus
event PlayerDamaged:
    amount: int

pub extern event frame:
    dt: float
    delta: duration

pub phase fixed_tick:
    from:
        frame
    every: 1s / 60
    max: 8

pub phase tick:
    after:
        fixed_tick
    dt: float = frame.dt
    delta: duration = frame.delta

pub phase render:
    after:
        fixed_tick
    alpha: float = fixed_tick.alpha
```

Ordinary events may be emitted by handlers. External events are injected only by the host/runtime and cannot be authored with `emit`. A phase is a typed activation barrier, not an event. `from:` declares a runtime source lineage; `after:` declares completed upstream phases. A phase must resolve to one unambiguous external-event root lineage.

Non-periodic phase fields are initialized from the current root occurrence or completed upstream phase results. A periodic phase's `every:` is a positive constant `duration` or `float`. The phase synthesizes `dt: float`, its interval in seconds, and `delta: duration`, the same interval as a duration: with a duration interval `dt` is `seconds(every)`, and with a `float` interval `delta` is `duration(every)`. It also produces `alpha` after its repetition barrier; `alpha` is available to downstream phases, not to the periodic phase's own handlers. A phase without `every:` synthesizes nothing; `std.core.tick` and `std.core.late_tick` declare `dt` and `delta` from the root `frame`, whose `delta` the host fills with `duration(dt)`. A timer counts down with `step.delta`; `step.dt` stays a `float` for arithmetic in seconds.

A periodic phase may declare `rate: Entity[Trait].field` (with an optional module prefix): a read of one `float` field of a named entity. It scales the phase's game time against real time; §5.1 gives the accumulation. The field may be `clamped`. It is a compile error to declare `rate:` on a phase without `every:`, to give it a constant, any other expression or a field of another type, to read a cell field of a dimensioned trait, or to declare `rate:` twice. Changing the rate is an ordinary write, so it is saved, restored and replayed with the world.

#### 3.11.1 Drawing Rules

A drawing rule draws one quad per row with its own vertex and fragment stages, written in Cactus and compiled to GLSL. Detailed rules live in the `dsl-drawing-rules` capability spec; this section summarizes them.

**Stage triggers.** `std.core.render` has two stage triggers, `render.vertex` and `render.fragment`, used with the ordinary `on ... as alias:` handler syntax. The alias is required, since the stage's built-in fields are reached through it. They are recognized by the phase's identity, so an aliased import works the same; no other phase has them, and `on tick.vertex:` is an error. No keyword or field type marks a drawing rule.

**Shape.** A rule with a handler on either trigger is a drawing rule. It has exactly one handler on each and no other handler. It needs a unary `each:` and may use `without:`, `where:`, `order by:`, `group:`, `after:` and `before:` with their ordinary meaning. `pairs:`, `reduce:`, `limit:`, `repeat:`, `keep` and an aliased dimensioned trait in `each:` are errors: a drawing rule draws each entity of its domain once. A program may have any number of drawing rules.

**Domain and order.** Each entity of the domain is drawn as one quad, and no other entity is: the domain is what an ordinary unary rule with the same clauses has. Quads are drawn in `order by:` order, else in creation order, so a later quad covers an earlier one. The rule is a rule of `render` with the `graphics` effect: `group:` puts it in a layer of `std.render.layers`, and `after:`/`before:` order it against other render rules. It draws at that place in each active viewport, after the render rules ordered before it and before those ordered after it. A rule of the importing module without a group runs before the standard layers, so it draws under them.

**Reads.** Both handlers read like a handler of a unary rule with the same domain: the fields of the `each:` traits through their aliases, named entities (`vp.Screen[vp.ScreenSize].size`), links of the row (`beam.sink[tf.WorldTransform].position`) and constants. A value read from the row, a link or a named entity is the same for every vertex and sample of that row's quad; the compiler decides whether it is gathered once per draw or once per row. A read must be an `int`, `float`, `bool`, `vec2`, `vec3`, `color` or enum; any other type is an error that names it, and a `duration` suggests `seconds(...)`. A `texture_id` read (a row field, a link, a named entity or an `asset` constant) is accepted only as the texture argument of `textures.sample` or of a `func`'s `texture_id` parameter. A whole `std.camera.viewport.Surface` trait (`GameView[vp.Surface]`, `row.link[vp.Surface]` or the row's own `Surface` alias) is accepted only as the `surface` argument of `textures.sample_surface`; any other use in a stage is an error. A cell access is an error. A rule reads at most 14 distinct row values (fields of the row or read through its links; textures, named entities and constants do not count); more is an error that names the rule.

**Cost.** The rows of a rule are drawn in their draw order, in one draw call per run of consecutive rows that sample the same textures, so the number of draw calls does not grow with the number of rows.

**Built-in stage fields**, reached through the trigger alias:

| Stage | Read | Write |
|---|---|---|
| vertex | `corner: vec2`, `uv: vec2`, `vertex_index: int` | `world_position: vec2`, `screen_position: vec2`, `uv_out: vec2`, `tint_out: color` |
| fragment | `uv: vec2`, `tint: color`, `frag_coord: vec2` | `frag_color: color`, `light: color` |

The fragment stage's `uv` and `tint` are the vertex stage's `uv_out` and `tint_out`, interpolated across the quad. `uv_out` defaults to `uv` and `tint_out` to `#FFFFFFFF`. The vertex handler assigns exactly one of `world_position` and `screen_position` on every path: `world_position` goes through the viewport's flat camera, so such a quad is drawn only in viewports that have one; `screen_position` is in pixels of the viewport, from its top-left corner, with no camera, and is drawn in every viewport. The fragment handler assigns at least one of its two outputs on every path; an output it does not assign is transparent. `frag_color` covers what is under it by its alpha, and `light` adds to it, scaled by its alpha. For each color channel the drawn pixel is `under × (1 − c.a) + c × c.a + l × l.a`, with `c` the cover and `l` the light, so one rule can glow while young and turn to smoke when old. The sum `c × c.a + l × l.a` is clamped to 0..1 before it meets `under`, so a negative channel subtracts nothing. No clause selects a blend mode. Colors stay unclamped inside both stages; each output's alpha is clamped to 0..1 before the blend, and only the drawn pixel clamps its color channels. A light brighter than 1 is spelled with color channels above 1 (`#FF8000FF * 3.0`).

**Textures.** `std.render.textures.sample(texture, uv)` returns a texture's straight (not premultiplied) color at `uv`, with (0, 0) the image's top-left and (1, 1) its bottom-right; a `uv` outside reads the nearest edge. Only a fragment handler, or a `func` that only fragment handlers call, may call it; a call from a vertex handler or an ordinary rule is an error. Rows of one rule may sample different textures. A texture that does not resolve reads as `#00000000` and is noted once as a missing asset. `textures.sample_surface(surface, uv)` reads the picture of a viewport surface (§7.1) the same way, with (0, 0) the picture's top-left and `uv` clamped to the picture; the same stages may call it. A surface read through a named entity is bound once per draw, one read through a link or the row once per run of rows.

**Statement subset.** A stage handler body is translated to GLSL, so it accepts only: `let`/`var` locals; assignment and compound assignment to locals and to the stage's outputs; `if`/`else`; value `match`; a bounded `for` over `range(...)` whose bounds are constants; and calls to any pure `func` a shader can run (§3.12), to an `extern func` of `std.math`, `std.math.vec2` or `std.math.vec3`, or, in the fragment stage, to `textures.sample` and `textures.sample_surface`. A loop bound that is not constant is an error, since the cost of each sample must be known when the program compiles. A stage writes nothing else: `spawn`, `destroy`, `add`, `remove`, `set`, `project`, `emit`, `load`, a trait write, `return`, trait `match`, world queries and `self` are rejected. Operators and operand types are the same as in any other handler (§3.15).

**Arithmetic in a stage.** An `int` or enum is a 32-bit integer in the shader too, so every `int` result is exactly the CPU's: wrapping, floor division, division by zero and float-to-int conversion (§3.15). A `float` result may differ from the CPU's in its last bits, because the GPU may round differently. That is safe, since a stage only writes pixels and no rule reads them. Don't compute the same noise in a rule and in a stage and expect them to meet without a seam: compute it once and pass it.

```cactus
use std.color as color
use std.transform.flat as tf
use std.render.layers as layers

rule Sparks:
    each:
        tf.WorldTransform as xf
        Spark as spark
    group: layers.sprites

    on render.vertex as v:
        v.world_position = xf.position + v.corner * spark.radius

    on render.fragment as f:
        let d = f.uv - vec2(0.5, 0.5)
        f.frag_color = color.with_alpha(spark.tint, 1.0 - (d.x * d.x + d.y * d.y) * 4.0)
```

`examples/drawing_rules.cactus` shows layers, screen space, a named read, a link read, a flame that glows and then smokes, and a spark shaped by a texture; `examples/gradient-square` and `examples/particle-burst` are the other maintained examples.

### 3.12 Functions

Regular `func` declarations are pure. `extern func` declarations are runtime/backend-provided.

A `func` body may use `let`/`var` locals, assignment to its locals and parameters, `if`, value `match`, bounded `for` over a list or a `range` (§3.16), and `return`. Parameters are copies, so assigning one never changes the caller's value. A body cannot read or change world state: `self`, trait access other than a field read of its own trait or event parameter, world queries, `exists()`, `emit`, `spawn`, `destroy`, `add`, `remove`, `set`, `project` and `load` are errors. It may call only functions proven pure: other `func`s and `extern func`s with an empty effect summary, such as `std.math`; a call to any other `extern func` is an error. A `func` cannot call itself, directly or through other functions, even inside a loop.

A `func` with a return type must return a value on every path. An `if` returns on every path only when it has an `else` and every branch returns; a value `match` returns when every arm returns. A loop never counts, because it may run zero times, so a `func` that returns inside a loop also needs a `return` after it. Bounded loops always finish, but a large bound can still be expensive.

A stage handler of a drawing rule (§3.11.1) can call any `func` of any module whose body uses only locals, assignment, `if`, value `match`, `return`, a bounded `for` over a `range` of constants, structs whose fields are `int`, `float`, `bool`, `vec2`, `vec3`, `color` or enum values, and calls to functions that qualify the same way, including the `std.math`, `std.math.vec2` and `std.math.vec3` externs. `std.noise` and `std.math.ease` qualify. A `func` with a trait or event parameter, a string, a duration, a loop with a bound that is not constant, or a call to another `extern func` does not. The call is rejected at the stage with the innermost cause, such as "`f` calls `g`, which uses a string". Such a `func` may take `texture_id` parameters and pass them only to `textures.sample` or to another `texture_id` parameter; it may not read an `asset` itself or return a `texture_id`. A `func` that calls `textures.sample`, directly or through other functions, runs only in a fragment stage.

**Trait and event parameters.** A `func` parameter may name a trait or an event, local or through an import alias; a state variant (`EnemyMode.Chase`) counts as a trait. The parameter is a read-only reference to a trait or event the caller can already read, not a value:

```cactus
func is_low(h: Health) bool:
    return h.current < 30.0

func is_critical(hit: Hit) bool:
    return hit.damage > 50

rule Warn:
    each:
        Health as hp
    where:
        is_low(hp)
    on tick:
        emit LowHealth
```

- In the body, the parameter can only be read field by field (`h.current`, `camera.position.x`) or passed to another `func` parameter of the same type. Assigning it or its fields, storing it in a local, returning it, comparing it, or using it in any other expression is an error.
- A trait argument is an `each:` alias, a pair alias, `binding[T]`, a named read `Entity[T]`, a trait-match arm alias, or a trait parameter of the enclosing `func`. It is legal exactly where reading one of its fields would be legal at the call, so `when:`, a binding removed by `reduce`, and the other inline-read rules apply unchanged. An `each:` trait without an alias gets one (`each: Health as hp`).
- An event argument is the alias of the handler's triggering event, or an event parameter of the enclosing `func`.
- Marker traits, state slots, relations and phases can't be parameter types. A trait or event is not a value type anywhere else: not a return type, local annotation, or struct or trait field type. An `extern func` can't take a trait or event parameter.
- The compiler derives which fields each trait parameter reads, through every `func` it is passed on to. A call adds exactly those fields to the handler's contract, as if they were written inline at the call, with the same binding and named-entity precision; an event argument adds no trait read. The callee sees the values an inline read would see at that point of the handler, including the handler's own earlier writes, and the argument is passed without a copy.

```ebnf
func_decl        = [ "pub" ] "func" IDENTIFIER
                   "(" [ param_list ] ")" [ type_ref ]
                   ":" NEWLINE INDENT
                   { statement }
                   DEDENT ;

extern_func_decl = [ "pub" ] "extern" "func" IDENTIFIER
                   "(" [ param_list ] ")" [ type_ref ] NEWLINE ;
```

### 3.13 Assets and Inputs

```ebnf
asset_decl  = [ "pub" ] "asset" IDENTIFIER ":" asset_type "=" STRING_LITERAL NEWLINE ;
asset_type  = "mesh" | "texture" | "sound" | "music" | "font" | "material" ;

input_decl  = [ "pub" ] "input" IDENTIFIER ":" ( "button" | "axis" ) NEWLINE INDENT
              { input_prop }
              DEDENT ;
input_prop  = IDENTIFIER "=" expression NEWLINE ;
```

```cactus
asset PlayerSprite: texture = "sprites/player.png"

input MoveX: axis
    negative = Key.A
    positive = Key.D

input Fire: button
    mouse = MouseButton.Left
```

### 3.14 Types

```ebnf
type_ref        = IDENTIFIER [ "[" type_ref "]" ] ;
```

Built-in types include:

- `int` (32-bit two's complement), `float` (IEEE-754 binary32), `bool`, `string`
- `duration`: an exact span of time, a whole number of one fixed unit (see "Durations" below)
- `vec2`, `vec3`, `quat`, `color`
- `entity_id`
- asset handles: `mesh_id`, `texture_id`, `sound_id`, `music_id`, `font_id`, `material_id`
- input handles: `InputButton`, `InputAxis`
- `list[T]`

### 3.15 Expressions

```ebnf
expression      = or_expr ;
or_expr         = and_expr { "or" and_expr } ;
and_expr        = equality_expr { "and" equality_expr } ;
equality_expr   = comparison_expr { ( "==" | "!=" ) comparison_expr } ;
comparison_expr = additive_expr { ( "<" | ">" | "<=" | ">=" ) additive_expr } ;
additive_expr   = multiplicative_expr { ( "+" | "-" ) multiplicative_expr } ;
multiplicative_expr = unary_expr { ( "*" | "/" | "%" ) unary_expr } ;
unary_expr      = ( "not" | "-" ) unary_expr | postfix_expr ;
postfix_expr    = primary_expr { "." IDENTIFIER | call_args | trait_access } ;
trait_access    = "[" dotted_name "]" ;
call_args       = "(" [ call_argument { "," call_argument } [ "," ] ] ")" ;
call_argument   = [ IDENTIFIER "=" ] expression ;
primary_expr    = literal | IDENTIFIER | "self" | "(" expression ")"
                | match_expr | if_expr | list_literal | spawn_expr ;
```

A `trait_access` follows an identifier, `self` or a member on the same line. A bracket list followed directly by `(` is a query call's filter list instead (§3.15.1). The brackets hold exactly one trait reference: `Game[Match, Score]` and `Game[not Match]` are errors. Only a named entity (§4.2) or a pair binding (§3.8.1) may carry a trait access, and a field must follow it.

The operands of `and`, `or` and `not` must be `bool`. There is no implicit truthiness: `if t.hp:` is an error, write `if t.hp > 0:`.

The operands of `+`, `-`, `*`, `/`, `%` and unary `-` must not be `bool`. There is no conversion from `bool` to a number: `1 + true` and `-ready` are errors. `==` and `!=` still compare `bool` values.

**Numbers.** Every numeric operation has one defined result, the same on every backend and platform:

- `int` arithmetic wraps: `+`, `-`, `*`, unary `-` and the compound assignments compute the exact result modulo 2³². `2147483647 + 1` is `-2147483648`.
- `/` and `%` on `int` round toward minus infinity, so for `b > 0` the remainder is in `[0, b)`: `-7 / 2` is `-4`, `-7 % 2` is `1` and `-1 % 8` is `7`. `a / 0` is `0` and `a % 0` is `a`, so `a == (a / b) * b + a % b` always holds. `-2147483648 / -1` is `-2147483648`.
- `float` operations round once to the nearest binary32 value, ties to even, in source order. No backend fuses `a * b + c`, reorders float operations, or uses approximate math. Float division by zero and invalid operations give the IEEE-754 results (`±inf`, NaN). A mixed `int`/`float` operation first converts the `int` to the nearest `float`.
- Comparisons follow IEEE-754: any comparison with NaN is false except `!=`, and `-0.0 == 0.0`.
- Float-to-int conversion (`math.floor`, `math.ceil`, `math.round`) is total: NaN gives `0`, and values beyond the `int` range clamp to its bounds.
- `std.math` functions return the same bits on every platform: `sqrt`, `sin`, `cos`, `atan2` and `pow` are correctly rounded.
- A constant has exactly the value its expression has at runtime.

Stage handlers of drawing rules (§3.11.1) run on the GPU: their `float` results follow GLSL precision, but integer `/` and `%` keep the rules above.

**Durations.** A `duration` is a whole number of one fixed time unit, 1/705,600,000 of a second, kept in 64
bits. The unit divides a millisecond and the steps of 24, 25, 30, 48, 50, 60, 90, 100, 120 and 144 Hz, so
`1s / 60` and `100ms` are exact and a `100ms` countdown at 60 Hz ends after exactly 6 steps.

- `d + d`, `d - d`, `-d`, `d * n` and `n * d` (with `n` an `int`), `math.min` and `math.max` give a
  duration and wrap modulo 2⁶⁴. `d / n` rounds down and is zero for `n == 0`, like `int` division.
  Comparisons give `bool`.
- `d / d` gives a `float`: the ratio of the two counts, and `0.0` for a zero divisor.
- There is no `%` and no scaling by a `float`: write `duration(seconds(d) * k)`.
- A `float` never becomes a duration implicitly, not even a constant: `t.left = 0.5` is an error that
  suggests `0.5s`. `duration(x)` converts `float` seconds to the nearest unit (halves away from zero;
  NaN gives `0s`; values beyond the range clamp). `seconds(d)` gives the `float` number of seconds.
- `+=` and `-=` on a duration field are accumulating writes, and `d = math.max(d, e)` is a join, as for
  `int` (§3.8.1).
- A stage handler of a drawing rule can't use a duration; convert it with `seconds(...)` before the stage.

**Colors.** A `color` holds four `float` channels, `r`, `g`, `b` and `a`, that follow the number rules
above. Channels are sRGB codes, and alpha is straight (not premultiplied).

- A hex literal gives each channel its byte divided by 255: `#808080FF.r` is the binary32 value of
  128/255. A six-digit literal has alpha 1.
- `color(r, g, b, a)` takes four `float` (or `int`) channels and keeps them as given.
- `c + c`, `c - c` and `c * c` work channel by channel; `c * k`, `k * c` and `c / k` scale every channel
  by a `float`. Nothing else combines with a `color`: `c + 1.0` and `c / c` are errors.
- No color operation clamps or rounds. A channel may go below 0 or above 1 while a program computes with
  it, so `a + (b - a) * t` blends toward a darker color and `c * 0.99` each frame fades to zero.
  `#FFFFFFFF * 2.0` is twice as bright as white.
- Drawing clamps each channel to 0..1 and rounds it to 8 bits once, where the color reaches an 8-bit
  consumer (a sprite, shape, text or UI draw). The stored value does not change. A shader input or a light
  gets the channels as they are, so a light's brightness is its color.
- A rule and a stage handler give the same channels for the same color expression.

Two expressions choose a value:

```ebnf
if_expr        = "if" expression ":" expression
                 { "else" "if" expression ":" expression }
                 "else" ":" expression ;
match_expr     = "match" expression ":" NEWLINE INDENT
                 match_expr_arm { match_expr_arm }
                 DEDENT ;
match_expr_arm = value_pattern "=>" expression NEWLINE ;
value_pattern  = dotted_name | [ "-" ] INTEGER | "true" | "false" | "_" ;
```

```cactus
let tier = if hp <= 0: 0 else if hp < 50: 1 else: 2

let speed = match ai.mode:
    Mode.Idle => 0.0
    Mode.Chase => 4.0
    _ => 1.5
body.velocity = body.forward * speed
```

An `if` expression is written on one line. `else` is required, and every condition must be `bool`. A `match` expression's subject must be an enum, `int` or `bool`. Its arm block ends the expression, so the next line starts a new statement. Patterns follow the value match rules in §3.17.

All branches of an `if` expression, and all arms of a `match` expression, must have the same type; that is the expression's type. There is no conversion between branches, so `if ready: 1 else: 2.0` is an error. The condition or subject is evaluated once, and only the chosen branch is evaluated. A conditional expression whose parts are all pure is pure, so it may appear in `const` values, clause predicates and template arguments.

A call's argument list may span lines and end with a comma. Arguments are positional for function calls and named for struct construction (§3.4); using the other form is a compile error.

`spawn` is both an expression and a statement surface:

```ebnf
spawn_expr      = "spawn" template_ref [ ":" NEWLINE INDENT
                  { archetype_trait_entry }
                  DEDENT ] ;
```

A creation site that omits the argument list passes zero arguments: `spawn Spark`, `let spark = spawn Spark` and `entity TorchSpark from Spark` mean the same as `spawn Spark()`, `let spark = spawn Spark()` and `entity TorchSpark from Spark()`, with the same parameter defaults, required-parameter and required-field errors, and creation time. A name that is not a template, such as an entity, is an error. An override block is optional after either form and belongs to that creation.

`spawn TemplateName:` is runtime entity creation. It creates an `entity_id` from the named template's already-composed archetype, then applies the spawn body's nested trait override blocks. Unlike body-level `use TemplateName`, `spawn` can run inside handlers and creates a new entity at the activation commit boundary.

#### 3.15.1 Hierarchy Queries

`std.query` exposes bounded, snapshot-returning hierarchy operations as query-call expressions:

```ebnf
query_call_expr = postfix_expr "." IDENTIFIER "[" [ query_filter { "," query_filter } ] "]"
                   "(" [ named_arg { "," named_arg } ] ")"
                 | postfix_expr "." IDENTIFIER "(" [ named_arg { "," named_arg } ] ")" ;
query_filter    = [ "not" ] dotted_name ;
named_arg       = IDENTIFIER "=" expression ;
```

`std.query` declares:

```cactus
pub extern func parent(of: entity_id) entity_id
pub extern func children(of: entity_id) list[entity_id]
pub extern func hierarchy_preorder() list[entity_id]
pub extern func hierarchy_postorder() list[entity_id]
```

A bracketed trait filter holds positive trait names, or `not TraitName` to exclude. `parent`/`children` take a live `of: entity_id`; `children` additionally accepts a filter. `hierarchy_preorder`/`hierarchy_postorder` take a bracketed filter and no other arguments — they walk the *complete* structural forest (via generated `Parent` edges from `children:` archetypes or runtime `add`), restricted to the filter, rather than one entity's direct children.

No query lists, counts or picks entities by a filter alone or by a place. A rule does that: `each:` visits every match, `reduce: n = count()` counts them, and a pair rule finds partners by a test from `std.collision`, or the nearest one with `order by:` the distance and `limit: 1 per` the asking entity (§3.8).

```cactus
for item in query.hierarchy_postorder[Node]():
    ...

for child in query.children[Node](of = item):
    ...

let parent = query.parent(of = item)
```

Every query call returns an immutable, finite snapshot taken once at the call site — not a live view. `children`/`hierarchy_preorder`/`hierarchy_postorder` order matching entities by stable creation ordinal (siblings and, for preorder/postorder, roots too); a missing, stale, or non-matching structural parent makes a matching node a traversal root instead of erroring. Each matching entity appears exactly once in a hierarchy traversal, and a traversal handles a hierarchy of any depth.

**Native results have a declared order.** Every stdlib function whose result picks one entity among several or returns a list declares its order, and no result follows backend storage order, so destroys, removed-and-re-added traits and a world restore never change it. `children` uses stable creation order; the hierarchy traversals use the order above. `std.physics.flat`'s `query_cast_nearest` and `query_overlap_deepest` give an exact tie to the earliest-created entity, whatever the collider shapes, and `query_overlap_all` returns its contacts in creation order of the hit entities. Native emitters declare their order too: one frame's pointer events come as leave, enter, press, release, click, and one tick's animation events come in owner creation order.

### 3.16 Statements

```ebnf
statement       = let_decl | var_decl | var_assign | emit_stmt | destroy_stmt
                | load_stmt | add_stmt | remove_stmt | set_stmt | return_stmt
                 | project_stmt | foreach_stmt | expr_stmt | if_stmt | match_stmt ;

let_decl        = "let" IDENTIFIER [ ":" type_ref ] "=" expression NEWLINE ;
var_decl        = "var" IDENTIFIER [ ":" type_ref ] "=" expression NEWLINE ;
var_assign      = assign_target ( "=" | "+=" | "-=" | "*=" | "/=" ) expression NEWLINE ;
assign_target   = IDENTIFIER { "." IDENTIFIER }
                | dotted_name trait_access "." IDENTIFIER { "." IDENTIFIER } ;

emit_stmt       = "emit" IDENTIFIER [ "to" expression ] NEWLINE
                | "emit" IDENTIFIER [ "to" expression ] ":" NEWLINE INDENT
                  { field_assignment }
                  DEDENT ;

destroy_stmt    = "destroy" [ expression ] NEWLINE ;
load_stmt       = "load" dotted_name NEWLINE ;

add_stmt        = "add" IDENTIFIER [ "to" expression ] NEWLINE
                | "add" IDENTIFIER [ "to" expression ] ":" NEWLINE INDENT
                  { field_assignment }
                  DEDENT ;

remove_stmt     = "remove" IDENTIFIER [ "from" expression ] NEWLINE ;

set_stmt        = "set" dotted_name "on" expression ":" NEWLINE INDENT
                  field_assignment { field_assignment }
                  DEDENT ;

project_stmt    = "project" IDENTIFIER [ "to" expression ] NEWLINE
                | "project" IDENTIFIER [ "to" expression ] ":" NEWLINE INDENT
                  { field_assignment }
                  DEDENT ;

foreach_stmt    = "for" IDENTIFIER "in" expression ":" NEWLINE INDENT
                  { statement }
                  DEDENT ;

if_stmt         = "if" expression ":" NEWLINE suite
                  { "else" "if" expression ":" NEWLINE suite }
                  [ "else" ":" NEWLINE suite ]
                | "if" expression ":" statement ;

suite           = INDENT statement { statement } DEDENT ;

return_stmt     = "return" [ expression ] NEWLINE ;
expr_stmt       = expression NEWLINE ;
```

```cactus
let speed = 5.0
var timer: float = 0.0

emit PlayerJumped:
    position = p.pos
    jumps_remaining = phys.jumps_remaining

emit Ping
emit Ping to self

let bullet = spawn PlayerBullet:
    Position:
        pos = p.pos
        velocity = vec2(24.0, 0.0)

add Invincible:
    duration = 1.5

project DamageFlash:
    color = #FF3333

set Health on target:
    current = 1

remove Frozen
destroy bullet
load levels.level2

if hp.health <= 0:
    add Dying
else if hp.health < 25:
    ai.mode = Mode.Fleeing
else:
    ai.mode = Mode.Attacking

if shooter.cooldown > 0.0: return
```

An `if` chain evaluates its conditions top to bottom and runs only the first branch whose condition is true; the terminal `else` runs when none is. Every `if` and `else if` condition must be `bool`. `else if` and `else` align with their `if`. An `else if` after the terminal `else`, a second `else`, or an empty branch is a compile error. The one-line form `if condition: statement` takes no `else`. Detailed rules live in the `dsl-parser` capability spec.

`let` declares an immutable local and `var` declares a mutable one, in handler and `func` bodies alike. Reassigning a `let` local, including a compound assignment or a member write such as `v.x = 1.0`, is an error. An `entity_id` local has no trait namespace: `e.Health.hp` is an error whether read or written (§4.2). Assignment never declares a local: assigning to an undeclared name is an error, and declaring the same name twice in one block is an error. An optional type annotation must match the initializer's type.

Stage handler bodies of drawing rules accept only a fixed subset of these statements, because they compile to GLSL (§3.11.1).

`emit` (like `add` and `project`) may omit the `:` payload block entirely when the event has no fields to set (e.g. a zero-field `pub event StartBump`) or when every field should take its default; `to expression` is still allowed without a block for a targeted zero-field emit.

`set T on e:` queues a patch of the named fields of trait `T` on entity `e`, applied at the activation commit (§5.3). It is allowed only inside rule event handlers (including pair handlers, against either binding) of programs that use the graph-driven phase scheduler. The `on` target is required and must be an `entity_id`; `set T on self` is valid and still deferred. The block needs at least one field, `T` must declare fields, each value must match its field type, and no named field may be a `let` field (§3.6); use `add T:` to give a `let` field a new value. When applied, the patch overwrites only the named fields of `e`'s existing durable `T`. It does nothing if `e` is stale or does not carry `T` durably; it never attaches `T`, fires no lifecycle notifications, and does not change the persistence construction baseline. If any reachable handler projects `T`, `set T` is a compile error (§4.1.1). Use `add` to attach a trait and `set` to change fields of a trait an entity may or may not carry.

Field values and the target expression of `add`, `spawn` override blocks (including `children:` overrides), and `set` are evaluated exactly once, in source order, when the statement runs — the same as `emit` payloads — even though the command applies later at the activation commit. Later writes in the same activation, and calls to extern functions that read world state, do not change the values the command applies.

Bounded foreach is allowed inside rule event handlers and `func` bodies (§3.12). The iterable expression is evaluated once before the loop and must have type `list[T]` or be a direct `range(begin, end, step = 1)` call; the loop variable is a read-only binding scoped to the loop body. A list loop iterates a snapshot of the list. A range loop evaluates its `int` bounds and step once, counts from `begin` toward `end` (excluding `end`), and runs zero times when the step is `0` or points away from `end`; it never steps past the `int` limits, so `range(2147483640, 2147483647, 4)` runs twice. `range` is valid only as a loop iterable and builds no list. `return` inside a loop leaves the whole handler or function, not one iteration. Cactus still does not support `while`, numeric/indexed `for`, `break`, or `continue`.

`project T` uses `add` field-initialization syntax and defaults to `self` where that binding exists. It patches the target's entry in the table of `T` for this activation of its producing phase (§4.1.1): a target with no entry gets one with the field defaults, then the named fields are written and the other fields keep their values. This differs from `add T:`, which replaces a carried `T` whole. Later reads see the entry immediately. Two handlers that project a common field to an entity they may share need an order (§3.8). Within one activation, a handler that projects a trait runs before every other handler that observes its membership through `each:`, `without:`, a pair binding or a query filter, positive or negated. An `after:` that puts an observer ahead of its projector is a handler cycle. An observer that also writes what its projector reads is a compile error until an `after:` runs it after the projector. Two handlers that each observe what the other projects are a compile error, and an `after:` between them is a handler cycle too. A unary pass that projects a trait it observes fixes its rows at pass start, so a projection never changes which rows of that pass run. Rules that read what they project one `Parent` step away form a tree walk, described below. Use:

- `emit` for occurrence-oriented messages, especially when multiple occurrences matter;
- `add` / `remove` for durable entity state;
- `set` to change fields of a trait on an entity the handler did not select;
- `project` for facts computed anew each time their phase runs such as grounded/contact facts, interaction availability, tint overrides, damage flashes, outlines, or other render/VFX hints.

Traits with `persist` fields cannot be projected because that modifier describes durable storage behavior.

**Tree walks.** A pair rule on a phase may read a trait it projects, when it projects only to one binding, the target, and reads the trait only through the other binding, and a top-level `and` operand of `where:` equates `Parent.parent` of one binding with the other. If the other binding is the parent, the rule runs parents first. If it is the child, the rule runs children first and needs `reduce per` the target. The compiler derives the direction; there is no syntax for it.

```cactus
trait Total:
    var size: int = 0

rule SumUp:
    pairs:
        item: Node
        child: Node, Parent, Total
    where: child[Parent].parent == item
    reduce per item:
        below = sum(child[Total].size)
    on late_tick:
        project Total to item:
            size = item[Node].size + below
```

- Each target runs after the entities it reads, so it sees their final entries. A leaf of `SumUp` folds no row and gets its own size.
- Several rules of one phase form one walk when they read each other's projections and all these reads go one step in the same direction. At each target they run in schedule order. Two that project a common field to an entity they may share need an `after:`.
- For every other handler a walk is one step: what the walk reads is projected before it, and its readers run after it. A handler that would have to run between two rules of a walk is a handler cycle.
- A rule of a walk may only project, and only to its target. `emit`, commands, assignments of stored fields, calls that act, `limit:`, `order by:` and `keep` are compile errors in it.
- A target that requires a trait keeps it, so a rule that only patches that trait on its target reads nothing of its own projection through this requirement.
- Any other read of an own projection by a pair rule is a compile error: a read through the target, of a sibling, or along another link. So are reads in both directions. The error lists the reads.

`--report-cost` shows `parents first` or `children first` after the method, and `--explain-rule` shows the reads and the `where:` operand that decide it.

The compiler may compute a projection inside the rules that read it instead of storing it, and a program cannot tell the difference.

### 3.17 Match Statements

```ebnf
match_stmt     = "match" expression ":" NEWLINE INDENT
                 match_stmt_arm { match_stmt_arm }
                 DEDENT ;
match_stmt_arm = stmt_pattern "=>" NEWLINE suite ;
stmt_pattern   = dotted_name [ "as" IDENTIFIER ] | [ "-" ] INTEGER | "true" | "false" | "_" ;
```

The subject's type decides what a `match` statement does. An enum, `int` or `bool` subject makes a **value match**. An `entity_id` subject makes a **trait match**. A state slot (§3.6.1) makes a **state match**. Any other subject type is an error.

A value match runs the body of the first arm whose pattern equals the subject. It is allowed in rule handlers and in `func` bodies.

```cactus
match ai.mode:
    Mode.Idle =>
        body.velocity = vec2(0.0, 0.0)
    Mode.Chase =>
        steer_toward(target)
    Mode.Flee =>
        steer_away(target)
```

Value patterns, in both the statement and the expression form:

- A pattern is an enum variant, an `int` or `bool` literal, a constant of the subject's type, or `_`. It must have the subject's type.
- `_` matches anything. It must be the last arm.
- Two arms with the same value are an error.
- Value arms cannot declare an `as` alias.

A value match must be exhaustive. On an enum it names every variant or ends with `_`. On a `bool` it names `true` and `false` or ends with `_`. On an `int` it ends with `_`. A missing variant is a compile error that names it, so adding a variant to an enum points at every `match` that must handle it.

A trait match tests which traits the entity has. The first arm whose trait is attached runs; `as` binds that trait's data. If no arm matches and there is no `_` arm, nothing happens, and a stale handle matches no arm. A trait match is allowed only in rule event handlers. In a pair handler its alias is read-only (§3.8.1).

```cactus
match collision.other:
    PlayerTag =>
        emit PlayerDamaged:
            amount = 1
    Collectible as col =>
        let points = col.point_value
    _ =>
        let ignored = 0
```

A state match runs the arm of the entity's current variant. Each arm names a variant of the subject's state; `as` binds that variant's data like a filter alias, but read-only in a pair handler (§3.8.1), and a marker variant cannot declare an alias. A state match must be exhaustive like a value match: it names every variant or ends with `_`, and a missing variant is a compile error that names it. The `match` expression accepts a slot subject with the same patterns, without `as`. A state match is allowed only in rule handlers.

```cactus
rule Think:
    each:
        EnemyMode as m
    on tick:
        match m:
            EnemyMode.Chasing as c =>
                steer_toward(c.target)
            EnemyMode.Attacking as a =>
                a.windup -= tick.dt
            _ =>
                pass_time()
```

## 4. Semantic Model

### 4.1 Core Data Model

- **traits** define entity data
- **entities** define pre-existing load-time entity instances
- **templates** define spawnable blueprints
- **rules** define behavior over filtered entities
- **events** define typed gameplay messages

Every value has three layers. Its *meaning* is the set of values it can hold and how operations on it round; the program states it (type, range) and this spec fixes it. Its *memory* is how a backend stores it; the backend may pick any storage, from any whole-program fact, that keeps the meaning bit for bit. Its *format* is how a save or any other message outside the program encodes it, and depends on the meaning alone (§7.6). The compiler never derives a value's meaning from how the program uses it. Integers wrap rather than saturate for this reason: wrapping keeps unordered `+=` writes to one field giving one result in any order.

Template composition is static blueprint reuse: a body-level `use TemplateName` inside an `entity` or `template` is resolved and flattened before runtime. Runtime `spawn TemplateName:` is separate; it creates an entity from the flattened template and applies spawn-site overrides.

#### 4.1.1 Mathematical foundations

**World and identity.** At any observation point let `E` be the set of live entity identities. A trait `T` denotes a partial function `P_T : E ⇀ Value(T)`. Its domain gives exactly the entities that match `each: T`. Its complement in `E` gives the entities that pass `without: T`. A marker has one possible value, so its domain describes it completely. A binary relation has rows keyed by pairs of identities. An event is an occurrence with a payload and recipients. Two identical emissions still produce two occurrences.

**Time and change.** A run is a sequence of activations driven by phase and host clocks (§5). A phase activation is one step of its clock, including each repetition of a periodic phase. A durable trait carries its value forward until an operation changes it. A projected trait gets a fresh table each time its producing phase runs. For a projected `T`, apply these transitions in execution order:

| Transition | Effect on `P_T` |
|---|---|
| Initial world, successful restore, or start of an activation of the producing phase | Start with the empty table before any handler runs. |
| `project T to e` with a live target | Patch the entry at `e` (§3.16): start from the field defaults when there is none, then write the named fields. A stale target leaves the table unchanged. |
| Destruction of `e` takes effect | Drop the entry at `e`. A newly spawned entity has its own identity. |
| Other steps, including a frame boundary or a skipped repetition | Carry the table forward. |

For example, an `on Hit` handler reached only from `tick` can project `DamageFlash`. A tick with no hits produces an empty table. The flash therefore ends even if the handler never runs again.

**Order and observation.** Statement order, traversal order, phase barriers, delivery and handler dependencies determine which updates precede a read (§3.8, §5). Each read sees the table at that point. A pass fixes its rows at pass start, except in a tree walk. There each target runs after the entities it reads, so a child can read the layout its parent just projected. After the phase completes, other phases can read its final table. For the same initial state and external inputs, the permitted orders must agree on what the program can observe. The compiler must establish an order or prove independence for potentially conflicting projections. If it can do neither, it rejects the program and identifies the conflicting producers.

**One definition per projected trait.** The compiler infers one producing phase from all reachable authored and external projectors, including event and lifecycle delivery paths. A delayed edge retains the producing clock. Two distinct clocks are an error even when both paths reach the same handler. Cactus admits only phase clocks for projections and diagnoses a host-clock path. A projected trait cannot also be supplied by an entity, template, native creation, `single`, `keep`, `add`, `set`, `remove`, a field assignment or an external capability for those mutations. These checks apply across the linked program.

**Preserving meaning.** A backend may store a table or compute its entries at their readers. Both must give the same membership, values and iteration order at each observation, including the world digest when enabled. Recomputing from inputs that have since changed requires proof that the observed result is unchanged. The explanatory model in [Activation semantics](activation_semantics.md) gives scoped arguments for termination and order independence for its stated fragment.

### 4.2 Field Access and Handler Bindings

Trait fields in rules are accessed through:

- `alias.field` if a filter alias is declared
- `TraitName.field` if no alias is declared

Phase and event payloads are accessed through:

- the declared trigger name, such as `input`, `fixed_tick`, `tick`, or `PlayerDamaged`
- or a handler alias declared with `on ... as alias:`

```cactus
rule Move:
    each:
        Position as pos
        Velocity as vel

    on tick:
        pos.pos = pos.pos + vel.value * tick.dt

rule Damage:
    each:
        Health as hp

    on PlayerDamaged as dmg:
        hp.health = hp.health - dmg.amount
```

Bare (unqualified) trait-field access is accepted when it resolves to exactly one selected trait; `alias.field`/`TraitName.field` remain the preferred style for handlers filtering multiple substantial traits.

Pair handlers (§3.8.1) put the trait in brackets after the binding instead: `binding[Trait].field` or `binding[module_alias.Trait].field`. A trait selected with `as alias` is written bare, `alias.field`, like a filter alias. Pair-bound access is read-only, except through a binding a provably-one `limit: ... per` made writable (§3.8.3).

**An `entity_id` value carries no fields.** Trait access through any other `entity_id` value (except a required link or a relation row's end reading its declared trait) — a `let`/`var` local, a `for` loop variable, a `func` parameter, an event field, `self`, or a call result — is an error, whether written with brackets (`e[Health].hp`) or dots (`e.Health.hp`), in handler bodies, `func` bodies and rule clauses alike. A read reports `can't read trait '<T>' through entity_id '<e>'; read another entity's traits in a pairs: rule`; a write or compound write reports `can't write trait '<T>' through entity_id '<e>'; use 'set <T> on <e>:'`. Read another entity's traits by joining it in a `pairs:` rule, and change them with `set T on e:` (§3.16).

**Named field access** reaches a declared entity's traits by name, with the trait in brackets: `Game[Match].over`, `Game[Transform].position.x`, `Hud[text.ScreenLabel].visible` for an imported trait, or `hud.Hud[text.ScreenLabel].visible` for an entity of another module. The brackets hold exactly one trait reference, a field must follow them, and the entity's archetype must declare the trait. The dotted form `Game.Match.over` is rejected with a diagnostic that names the bracketed replacement. A read returns the current value; `=` and compound assignment write immediately, like a write through `self`. Named field access is allowed in rule handlers and rule clauses, and rejected in `func` bodies, `const` blocks, and archetype bodies. This is how game-wide state works: keep it on an ordinary named entity.

```cactus
entity Game:
    Match

rule CollectCoins:
    each:
        Coin as coin

    on tick:
        Game[Match].score += coin.value
```

**Named access is an implicit requirement.** For every `(Name, Trait)` a handler accesses by name — in its body or in any clause of its rule — the handler runs a pass only while `Name` is alive and carries `Trait`. The runtime checks this once per pass, before `when:` and before any entity or tuple; when it fails the pass does nothing, and no error is raised. The requirement covers the **whole handler**, even when the name appears only in one branch: move such a branch into its own rule if the rest of the handler must keep running. Because `destroy` and `remove` apply at the activation commit, a requirement that holds at the start of a pass holds for the whole pass. A handler that writes a named entity runs as one sequential pass over its domain; a backend never splits it per entity.

**Cell access.** `e[T][k1, ..., kn].field` names a cell field of carrier `e`, with one value per dimension in declaration order, each of the dimension's type. `e` is `self` in a rule whose `each:` requires `T`, a pair binding that requires `T`, or a named entity that declares `T`. In a unary rule that selects `T` in `each:`, `T[k1, ..., kn].field` and, for `T as t`, `t[k1, ..., kn].field` mean `self[T][k1, ..., kn].field`; a handler local of the alias's name hides the alias. Otherwise, for a `single` trait the short form `T[k1, ..., kn].field` names the cell of its one carrier; a missing carrier reads the default and takes no write. `e[T].name` with one bracket reads a `let` field of the carrier; a cell field with one bracket, a `let` field with two, and a wrong number or type of values are errors. Cell access works in handler bodies and rule clauses, wherever the carrier's fields may be read or written, and is an error in `func` bodies, constants and archetype bodies. A value outside its range reads the default, and a write there does nothing. A write is visible to later reads at once; unordered `+=` and `-=` on a `float` or vector cell field merge exactly. A cell access enters the handler's contract as an access of that field of `T` with the statement's write kind. Through `self`, a selected trait or its alias, or a unary cell binding it is an own-row access; the short form of an unselected single trait and a pair cell binding are not. A keep that reads cells through `self` or a selected trait keeps its level; a keep that reads the short form is full, with the single trait read as its reason.

```cactus
rule Pick:
    each: Stock, Picks

    on tick:
        Stock[Item.Key].count += 1

rule Throw:
    each: Grenade as g

    on tick:
        Room[grid.cell(g.pos.x, 0.0, STEP), grid.cell(g.pos.y, 0.0, STEP)].gas += g.rate
```

`std.grid` turns a coordinate into a cell index and back: `cell(coordinate, origin, step)` is `floor((coordinate - origin) / step)`, and `center(index, origin, step)` is the coordinate of the cell's centre.

### 4.3 `entity_id` Semantics

`entity_id` is an opaque handle. There is no null sentinel in the language surface. `==` and `!=` are its only operators: `<`, `<=`, `>` and `>=` with an `entity_id` are errors, and in a pair rule `older` (§3.8) compares the age of two bindings. Operations using `entity_id` are total: stale handles produce safe no-ops or no-match behavior rather than forcing author-side null checks. A stale handle stays stale for the life of its world: it never names an entity created later. An `entity_id` field with no initializer starts stale.

A required link (§3.6) is an `entity_id` with a target trait. A rule that can read it sees only a live target that carries that trait; §4.4 describes how a link is checked, lost and resolved.

An entity's name (§3.7) is an `entity_id` bound to its current instance. It binds when its module's entities are instantiated (program start for the entry module), and after a restore it binds to the restored record whose origin is that declaration. Once the instance is destroyed — including by scene cleanup — or when a restored document has no record for it, the name is stale: `set` and `emit` targeting it do nothing, and handlers that access its fields by name do not run. Using a name only as a value adds no requirement.

### 4.4 Runtime Trait Mutation

The canonical documented runtime trait mutation model is:

- `add TraitName`
- `add TraitName:` with block initialization
- `remove TraitName`
- `set TraitName on e:` to patch fields of a trait `e` already carries

This is the preferred model for temporary gameplay states such as freeze, stun, invincibility, targeting, and similar state transitions.

For a state (§3.6.1):

- `add S.V` swaps the variant in one command: an entity in another variant `S.W` loses `S.W` and gains `S.V`. An entity already in `S.V` gets its field values replaced like `add T` on a carried trait. An entity without `S` gains `S` in `S.V`.
- `remove S` drops the whole state, with its current variant. `remove S.V` is a compile error that suggests `add` of another variant or `remove S`.
- Once an entity is in a `final` variant, every later `add S.*` and `remove S` on it does nothing, including `add` of the same variant, within the round and after it. `set S.V on e:`, field writes and `destroy` still apply.
- Conflicting transitions in one round resolve by command order (§5.3), except that a final variant is never left.

For the hierarchy (§3.7):

- `add Parent: parent = p` on an existing entity `e` reparents `e` when its command applies at the commit, in command order. Handlers earlier in the same activation still see the old parent.
- When `p` is `e` or one of `e`'s descendants in the state at that command's position, the command does nothing: no field changes and no trigger fires. Of two commands in one round that together would form a cycle, the second does nothing.
- Otherwise the ordinary `add` rules apply: a root that gains `Parent` fires `on added Parent`, and moving an entity that already carries `Parent` fires nothing. A stale `p` makes `e` a root that carries `Parent`.

Rules react to these changes with lifecycle triggers:

```cactus
rule BeginDeath:
    each:
        Enemy
    on EnemyHit:
        add Dying

rule StartDying:
    each:
        Enemy
    on added Dying as dying:
        dying.elapsed = 0.0

rule StopBurning:
    on removed Burning as old:
        emit Extinguished:
            heat = old.intensity
```

- `on added T` fires when `T` goes from absent to present on an entity; spawning an entity counts as the arrival of each of its traits. `on removed T` fires when `T` goes from present to absent.
- Firing is by net change per commit round (§5.3): replacing a trait the entity already carries, adding and removing it in the same round, or `set` fires nothing.
- A trigger is delivered only to the entity whose trait set changed, after the round that changed it. The handler runs if that entity matches the rule's `each:`, `without:` and `when:` in the committed state. `on added T` implies the entity carries `T`, and `on removed T` implies it does not; neither needs `T` in `each:` or `without:`.
- `on added T as x` binds `x` to the entity's live `T`, like a filter alias. `on removed T as old` binds a read-only copy of `T`'s value just before removal. Without `as`, the trigger binds nothing.
- Destroying an entity fires no trigger for it. To react to an entity's end, add a marker trait (for example `Dying`), react with `on added Dying`, then `destroy`.
- `T` must be a durable trait: a trait some handler projects is rejected, and so is a trigger in a `pairs:` rule. World restore fires no trigger.
- A program with no lifecycle trigger does no tracking; only traits named by a trigger are watched.

For ranged `let` fields (§3.6):

- Each ranged field is checked whenever a value of its trait is made: when declared entities load, when a `spawn` command applies at commit, when an `add T:` command applies, when a keep run gives `T` to a recipient (§3.8.6), when a `project T:` block runs, and when a document is restored (§7.6). The bounds are evaluated against the world state at the command's position.
- The check fails when a container handle is stale, when it names an entity without the container trait, or when the value is out of range.
- A failed check makes the whole operation do nothing: a spawn creates no entity and no children, so its handle stays stale and no trigger fires; an `add` leaves the entity as it was; a keep run leaves that recipient as it was and treats the others as usual; a `project` leaves the trait unprojected; a declared entity is not created and its named handle is stale. The runtime reports a fault naming the trait, the field, the value and the evaluated range. Game code observes only that the command had no effect.
- Native code that creates entities directly, bypassing commands, is outside the check.

For required links (§3.6):

- A link value is checked where its holder's value is made or the link is written: when a `spawn` or `children:` entity is created at commit, when an `add H:` applies, and when a `var` link field is assigned. It passes when the target is live and carries the target trait at that point. A failed check makes the operation do nothing, like a range fault, and reports a fault naming the holder trait and the field. Declared entities load together, so their links to named entities are taken as given.
- A link is *lost* at the commit position of the command that destroys its target, destroys an owner its target is destroyed with, removes the target trait, or swaps a variant target away. A holder destroyed at or before that position loses nothing.
- `on lost H.f` is delivered to the holder after the round that lost its link, with the timing, net-change and cycle-delay rules of `on added`. A new value of `H` on the holder before the round ends resolves the link and fires nothing. `on lost H.f as old` binds a read-only copy of `H`, which still names the lost target. The trigger is a compile error in a `pairs:` rule.
- When the program can lose a link (a reachable `destroy`, `remove` of the target trait, or swap away from a target variant), every reachable archetype carrying `H` must match some `on lost H.f` handler, and each handler must, on every path, swap `H`'s variant, give a new target with `add H:`, remove `H` or its state, or destroy the holder. An `if` counts only with an `else`, and a loop never does.
- From the losing position until a resolving command applies, a rule that reads through the link does not see the holder; other rules still do. A handler's resolving commands that all have no effect leave the holder hidden and report a fault at the end of their round.

```cactus
rule Retarget:
    each: Unit
    on lost Order.Attack.target:
        add Order.Auto
```

**Relation commands.** `add R(x, y)`, optionally with a field block, and `remove R(x, y)` change a stored relation (§3.6.2). Both are structural commands: the ends and field values are evaluated in the handler, and the change applies at the activation commit in command order, like `add T` and `remove T`. At its position, `add` creates the row, or replaces the field values of the existing one (fields the block leaves out take their defaults); it does nothing when either end is stale or lacks its end trait. `remove` deletes every matching row; `_` on either side matches any entity, and no match is no change. `_` is not allowed in `add`. Relation commands are commands in the handler contract, with the same ordering and race rules as trait commands. Destroying an entity or removing an end trait removes every row on that end at the same position, so a later command in the same commit already sees them gone.

### 4.5 Purity and Recursion

- user `func` declarations are pure
- user `func` declarations cannot recurse
- `extern func` declarations are runtime/backend-provided and are exempt from purity enforcement

### 4.6 Strings

String literals are only allowed in:

- `const:` blocks
- asset declaration paths

### 4.7 Ordering and Filtering

- `each:` selects entities
- `without:` removes entities from consideration
- a leading handler `after:` names canonical handler identities and constrains order for that trigger
- rule-level `after:` is shorthand for ordering the rule's handlers after the named rule's handlers with the same canonical trigger; it never creates cross-trigger edges
- rule-level `before:` is the mirror of `after:`: the rule's handlers run before the named rule's handlers with the same canonical trigger
- a `group` declaration names an ordering point inside exactly one phase and has no runtime behavior. A rule joins it with `group:`; the rule's handler for the group's phase becomes a member, and its other handlers are unaffected. Rules in the group's own module may join any of its groups; rules in other modules may join only a `pub` group. A rule joins at most one group. A group's `after:` lists groups in the same phase, and every member runs after every member of each listed group, across the linked program
- a group name in `after:` or `before:` orders the rule's handler for the group's phase after or before every member handler of the group. The rule must have a handler for that phase, and a member cannot list its own group. A group with no members gives no edges. Group names resolve like other declarations, by local name or through a module qualifier, and obey `pub`
- `order by:` constrains iteration order for a rule pass
- without `order by:`, a unary pass visits its entities in creation order wherever its result can observe the order: it has a `limit:`, emits an event, queues a structural command, calls an observable effect, writes a named entity's field, or reads by name a field the pass writes. Elsewhere the order is unobservable and left to the backend. Destroying entities does not change the relative creation order of the rest
- `each:` and `without:` select entities but do not imply component reads
- regular handler contracts are inferred from their bodies; extern handler contracts are declared explicitly

Every handler has a canonical identity composed from its module, owning rule, and resolved phase/event trigger. Co-eligible handlers are serialized when they conflict on data, a channel or an effect domain. Read/read and filter overlap do not conflict.

Each field write has a **write kind**, derived from the statement; authors write nothing. `x += e` and `x -= e` on an `int`, `float`, `vec2` or `vec3` field (or a member of one) are **Accum**. `x = max(x, e)` and `x = min(x, e)` with `std.math`'s functions, `x = x or e`, `x = x and e`, their commuted forms, and `x = true` / `x = false` are **Join** (with operator `max`, `min`, `or`, `and`). Any other `x = e` is **Assign**, and every other write (`*=`, `/=`, a whole-trait write, an extern `writes:` entry) is **General**. A handler that reads `x` anywhere else, including in `e`, `where:`, `order by:`, `limit:` or `when:`, or mixes kinds, writes it General. Two writes commute when both are Accum, or both are Join with one operator: a field both handlers only write that way adds no conflict.

Channels conflict too. Per trait, marker `add`s commute, `remove`s commute, `destroy` and `spawn` conflict only through parent links and range containers (below), and `add` against `remove`, `set` against `add` or `remove`, two valued `add`s and two `set`s that patch a shared field conflict. Occurrences conflict by position (§5.3): two handlers conflict when, at some position counted from theirs, a run reached from one and a run reached from the other don't commute. A run is reached through emitted events, through `on added` / `on removed` triggers of the commands a handler issues, and through what those runs reach in turn; two runs of one handler count as two runs. Runs reached through a delayed edge all share one position. Runs reached from one handler never conflict with each other, since that handler's production order decides them. Each effect use either observes or acts: a stdlib function that changes its domain's state (`input.consume`, `input.set_cursor_captured`, the editor camera and spawn functions) acts, an unknown extern function acts on `external`, every `extern rule` `effects:` entry acts, and every other call observes. Two handlers conflict on a domain unless both only observe it.

**Commands on parent links.** `destroy` reads the parent links, because it also destroys every descendant. `add Parent` reads them too, because it does nothing when it would close a cycle. `add Parent`, `remove Parent` and a `spawn` that attaches the new entity each change one link. A `spawn` attaches when the template body or the `spawn` block names `Parent`; the links a `children:` block makes stay inside the new tree and don't count. Two commands conflict when one reads the links and the other changes one, with two exceptions. `destroy` doesn't conflict with `add Parent` or `remove Parent` when both can only target the same named entity. A `spawn` conflicts only with `destroy`, because no other handler can name the new entity. So `destroy` is free against a `spawn` of a root, and `add Parent` conflicts with every `add Parent` and `remove Parent`.

**Commands that check a fact.** Some commands check the world when they apply, so they need an order against a command that changes what they check:

- Two handlers that add rows to one relation conflict, with or without fields, because rows keep the order of their adds.
- `add R(a, b)` conflicts with an `add` of an end trait of `R`: the row appears only if the end already carries the trait. There is no conflict when the ends surely carry it and no handler in the program can take the trait away. An end is sure when it is a binding that requires the trait, or an end of a bound row whose relation requires it. A named entity or an `entity_id` value is not sure. `remove` of the end trait and `destroy` of the end need no order, because the row is gone either way.
- `add` or `spawn` of a trait with a ranged field conflicts with a `remove` of the container trait its range reads, and with a `destroy` that can delete an entity carrying that trait, directly or through its parent.

Disjoint domains don't remove these conflicts.

**Projections.** Two handlers that `project` one trait conflict only when their blocks name a common field and one entity can be the target of both. This holds for `each:` and `pairs:` rules alike. Different fields need no order, because a projection patches its entry (§3.16), and neither do two projections of a marker trait. The target domains are compared as below, for a `self` target and for a pair binding; two different named entities never meet, and any other target can be any entity. A projection conflicts with a reader or observer of the trait on every field, which runs the projector first.

```cactus
rule Shake:
    each: Shaken
    on render:
        project Pose:
            shift = vec2(1.0, 0.0)

rule Grow:            # another field: no order needed
    each: Growing
    on render:
        project Pose:
            scale = 2.0

rule Nudge:           # `shift` again: an error without this `after:`
    each: Nudged
    after: Shake
    on render:
        project Pose:
            shift = vec2(0.0, 1.0)
```

**Disjoint domains.** Two handlers of unary rules whose domains no entity can match together don't conflict on what each touches only through its own row. The domains are disjoint when one requires a trait the other excludes (unless one of the two handlers projects that trait), when they require different variants of one state, or when no reachable archetype (§5.0) carries every `each:` trait of both and none of their `without:` traits. `where:` takes no part: split with a trait or a state instead. An own-row access is a field read or write through `self` or an `each:` alias, or `add`, `remove`, `set` or `destroy` on `self`. A named entity access, a read through a link or a relation end, a world query, a pair binding and a command on any other entity are not. Such accesses on disjoint domains add no data or command conflict, except for commands on parent links: a cascade or a cycle check can reach an entity in the other selection. The usual orientation rules apply. To save a child, detach it before the destruction or attach it after. To delete it with its parent, use the opposite order. Occurrences still conflict as above: lifecycle triggers are delivered in command order, so a consumer can observe the order of two own-row `add`s. When the domains are not proven disjoint, nothing changes; when one archetype alone joins them, the unorientable-conflict error names its traits and where it comes from.

Edge direction uses only meaningful rules: derivation after writers first, then explicit ordering (`after:`, `before:`, and group edges). Next, a conflict between a handler and a member of a `pub group` from a module it imports (directly or transitively) is judged against the whole group, so all of that handler's edges to the group point the same way: if they conflict in both directions, or only through shared effects or channels, the importing handler runs first; if only one writes what the other reads, the writer runs first. Then one-way writer-before-reader dependencies. Declaration order, link order and source position never orient a conflict: a conflict none of these rules orients is a compile error that names both handlers, the fields with both write kinds (or the channel or effect domain), and suggests an `after:` in either direction. Every such conflict is reported; one that crosses modules is reported when the program is linked. The combined handler schedule must be acyclic.

Float Accum writes to one field merge exactly: within one activation, the deltas several handlers, rows or event occurrences add between two other accesses of the field, or between such an access and the start of the activation or of a commit round, are summed exactly and rounded once onto the old value, so the result doesn't depend on their order.

## 5. Execution Model

### 5.0 Correctness

A definition is correct when it is determinate (exactly one meaning on every backend and platform), total (defined for every input), terminating (every activation finishes) and non-vacuous (every declaration can affect the result). The goal is that a definition the compiler cannot show to be correct does not compile; the classes it still accepts are listed in `openspec/specs/language-philosophy/spec.md`.

`spec/activation_semantics.md` models one activation mathematically for a stated fragment, with the assumptions and status of each claim; it explains this section and defines nothing new.

The meaning of one activation is independent of handler order: every order of its handlers that respects the schedule edges gives the same world, events, commands and effect calls. The dependency levels of §4.7's schedule are the canonical form of that order, so running one level's handlers concurrently is correct. Every schedule edge records why it exists: explicit order, writer before reader, derivation after writers, or importer before public group. Each is a reason the definition gives.

**Reachable archetypes.** After linking, the compiler computes the trait sets entities can carry: the least set that holds every declared entity (with its descendants, which also carry `Parent`), every template a reachable `spawn` names, and every entity a stdlib function creates natively (the editor's `spawn_template` can spawn any `pub template`), closed under the `add`, `remove`, state swaps and `project`s of reachable handlers. A handler is reachable when its domain matches a reachable archetype (a global `reduce:` always runs) and its trigger has a producer: a phase, render stage, `load`/`unload` and `extern` event always have one; another event has one when a reachable handler emits it; `on added T` / `on removed T` have one when a declared or spawned entity carries `T`, or a reachable command adds or removes it. `destroy` fires no trigger. A command whose target is an `entity_id` value the program text does not pin down, and every command of an `extern rule`, is assumed to reach any entity; such a trait may then be present or absent anywhere. The result depends only on canonical identities, never on declaration or link order.

**Dead declarations are errors.** In a module outside the stdlib, these are compile errors that name the declaration and the reason: a rule whose `each:` traits, or one of whose pair bindings, match no reachable archetype (with `reduce per a:` only `a` counts, since the rule also runs for a group without rows); a `without:` trait no archetype matching the rule's `each:` carries; a handler whose trigger has no producer; and a named access `Name[Trait]` where `Name` never carries `Trait`. A domain that contradicts itself (requires and excludes one trait, or two variants of one state; `on removed T` implies `without: T`) is an error in every module. A stdlib declaration the program never reaches is not an error: importing a library is not a meaningless declaration. It is recorded as unreachable, and a backend may drop it.

**A template spawned repeatedly and never destroyed is warned.** A `spawn` site recurs when its handler is reachable from a phase, a render stage or an external event, not only from `load`, `unload` or the `on added` deliveries of the startup arrival. A template is destroyable when a reachable handler other than an `unload` one has a `destroy` whose target can be one of its entities: `self` or a pair binding whose domain matches an archetype it can reach, a local bound to its spawn, or an `entity_id` the program text does not pin down. A handler that emits `std.persistence.RestoreRequested` can destroy any entity, since a successful restore replaces the whole world. A template is also destroyable when it can carry `Parent` and such a handler destroys some other entity, which can be its ancestor. For each template spawned at a recurring site that is not destroyable and carries no `single` trait, the compiler warns at each such site: `'<Template>' is spawned repeatedly and never destroyed; give it a std.time.Span with std.time.Ending.Expires, add a rule that destroys it, or give it a `single` trait if only one should exist`. Guards are ignored, so the warning says the count never goes down, not that it grows: a spawn guarded to run once is warned too.

**A blend weight that can leave `[0, 1]` is warned.** A *blend* is a handler statement that moves a `float`, `vec2` or `vec3` field `x` toward a goal by a `float` weight `w`: `x += (goal - x) * w`, `x -= (x - goal) * w`, `x = x + (goal - x) * w`, `x = x - (x - goal) * w` or `x = lerp(x, goal, w)` with a `std.math` lerp, also as an arm of an `if` expression. The other factors of the product, in any order, are the weight; a division by `e` is the factor `1 / e`. Both reads of `x` must be the same access, and for a cell written `e[T][k].f` the same cell. Only `0 <= w <= 1` keeps `x` between its old value and the goal. The compiler derives a range for `w` from stated facts only: constants, the `dt`, `delta` and `alpha` of a periodic phase, the root frame's step (at least zero, no upper bound), ranged `int` `let` fields, `clamped` fields, `seconds(...)`, duration ratios, `math.min`, `math.max`, `math.clamp`, `math.abs`, `if` expressions, `let` bindings, the bodies of called `func`s, and conditions that compare a `let`, a parameter or an unwritten field with a constant, also after an arm that returns. A weight proven inside `[0, 1]` is silent. A weight proven above `1` warns that the field always passes its goal; one proven below `0` warns that it always moves away from it. Any other weight warns which side is not proven, names a value with no bound on that side, and names the fixes: a periodic phase, `math.min(1.0, ...)`, `math.max(0.0, ...)` or `math.clamp(..., 0.0, 1.0)`, and `clamped` on a `var` field. A blend gets at most one warning; the check never changes the program.

**A plain field that encodes a sum or a link is warned.** These warnings check the fields of traits with no dimensions; variant data, relation, event, phase and struct fields get none. Each names the field, warns once per field and never changes the program.

- *Flag-guarded fields.* A `bool` field `T.h` warns when some other fields of `T` are read only where `h` of the same value is known true: inside the true branch of an `if` whose condition is `x.h` or has it as a top-level `and` conjunct, after an `if not x.h: return` at the start of a body, or in a rule whose `where:` or `when:` has `x.h` as a top-level conjunct. A `func` trait parameter reads where it is called. The warning lists those fields and suggests a trait whose presence means `h`, naming each form that fits. A `state` variant fits when every handler that writes `h` runs on an event or a lifecycle trigger and no reader can follow such a writer in its activation. A projected trait fits when every write of `h` and the listed fields is in handlers of one phase without `every:`, one of them assigns `h` on every path, and every reader is a later handler of that phase or a handler of a later phase of the frame. When neither fits, or `h` is a `var` field no handler writes (a field the program leaves to someone else, such as a game setting a library field), there is no warning.
- *Filter-only flags.* A `let bool` field read only as a top-level `where:` or `when:` conjunct `x.f` or `not x.f` warns and suggests a marker trait selected with `each:` or `without:`.
- *Joined handles.* An `entity_id` field read only as a top-level `where:` equality with a pair binding that requires a trait `U`, the same `U` for every read, warns when every value it is given, in handlers, `add`, `set`, `project`, entity and template bodies and spawn overrides, names an entity that carries `U`, and every place that makes its trait gives it one. The warning suggests a required link `f: U` (§3.6) with an `on lost` handler.

**Spawn order must be defined where it is observable.** Entities are created in command order (§5.3), so the creation order of two handlers' spawns follows their schedule order. When two handlers that can run in the same activation both spawn, and neither is ordered before the other by schedule or event-flow edges, the compiler checks whether a rule whose result depends on row order (§4.7: it has a `limit:`, emits, queues commands, and so on) can see entities from both. A native query that returns a list in creation order, such as `query.children` or `query.hierarchy_preorder`, sees the order too, whether its rule has rows or not. A rule over `pairs:` sees the order of each binding by itself. `limit: n per a` without `order by:` sees the other binding, not `a`. A pass that emits, writes a named entity or queues commands for each row sees both, `reduce per a` leaves only `a`, and a global `reduce:` hides both. A `float` or `color` `product` sees the rows it folds. A `where:` that fixes `b` by `a`, such as `b == a[Link].target`, hides `b` from a limit, and from the whole pass when `b` is the second binding. A call of `older(a, b)` sees the order when one binding can match an entity of one handler and the other binding an entity of the other handler, whatever the rule does with the result. Rows of a kept relation carry the order of the bindings of its keep rule. If a rule can see the order, compilation fails naming both spawners and that rule, and suggests an `after:` in either direction. Otherwise their spawns may be created in any order.

### 5.1 Frame Phases

The standard library declares a canonical graph rooted at the external `frame` event:

```text
frame -> input -> fixed_tick -> tick -> late_tick -> render
```

The host injects exactly one typed `frame { dt = ... }` occurrence per host frame. Runtime dispatch follows phase metadata, never lifecycle spelling or renderer names. The frame's step is finite and not negative: where it enters the runtime, a negative, infinite or NaN `dt` becomes `0.0` and a negative `delta` becomes `0s`, so `tick.dt` is never negative and a periodic phase never runs backward or on a step that never happened.

`early_input` is for tools. A rule there reads a control and hides it with `input.consume`, and every later phase of the frame sees that control at rest. So a game rule on `input` needs no `after:` against the tool. A phase that has no handler, and whose fields nothing reads, does not run.

The canonical declarations are equivalent to:

```cactus
pub extern event frame:
    dt: float
    delta: duration

pub phase early_input:
    from:
        frame

pub phase input:
    after:
        early_input

pub phase fixed_tick:
    after:
        input
    every: 1s / 60
    max: 8
    rate: Clock[Pace].scale

pub phase tick:
    after:
        fixed_tick
    dt: float = frame.dt
    delta: duration = frame.delta

pub phase late_tick:
    after:
        tick
    dt: float = frame.dt
    delta: duration = frame.delta

pub phase render:
    after:
        late_tick
    alpha: float = fixed_tick.alpha
```

pub single trait Pace:
    persist var scale: float clamped(min = 0.0, max = 1024.0) = 1.0

pub entity Clock:
    Pace
    KeepOnLoad
```

There are two times. `Clock[Pace].scale` is the pace of game time: 0 pauses `fixed_tick`, 0.5 is slow motion, 4 is fast-forward. `tick`, `late_tick` and `render` keep real frame time. A hit-stop is a `fixed_tick` rule that writes `core.Clock[core.Pace].scale = 0.0`, and a `tick` rule that writes it back. `Clock` carries `KeepOnLoad`, so scene cleanup keeps the pace.

For a periodic phase with interval `every`, catch-up cap `max` and optional `rate:`, each root occurrence performs:

```text
rate = 1, or the effective value of the rate field
accumulator += root.dt * rate
due = floor(accumulator / every)
run = min(due, max)
repeat run times:
    activate with dt = every
    deliver the occurrences this phase delayed in its previous activation
    drain the activation event cascade
    commit structural commands
accumulator -= due * every
alpha = accumulator / every
```

Subtracting `due` deliberately drops capped whole steps while preserving the fractional remainder, so `0 <= alpha < 1` and backlog cannot grow permanently. Each repetition is a separate activation and commit boundary.

The rate field is read once per root occurrence, when the phase's batch starts, from committed state. Writes committed by upstream phases in the same frame are visible, so an `input` rule that pauses the game stops `fixed_tick` that frame. Writes from the phase's own activations, or from later phases, apply from the next root occurrence; all steps of one batch share one rate. The effective rate is 0 for NaN or a value below 0, 1024 for a value above 1024, and the value otherwise. Steps stay equal: `dt`, `delta` and `alpha` keep their meaning, and with rate 0 `alpha` stops changing. A rate of 1 performs the same activations as no `rate:`. When the named entity is gone or lacks the trait, the rate is 0 and the runtime reports one fault naming the entity, trait and field; it reports again only after the source was back for a later root occurrence and went missing again.

**A periodic phase's `dt` and `delta` are constants.** Every activation of a phase with `every:` has the same `dt` and `delta`, so `<phase>.dt` and `<phase>.delta` are constant expressions wherever a constant is accepted: `const` blocks, `where:`, `reduce:`, `order by:`. Inside that phase's handlers the name still means the trigger binding, with the same value. A phase without `every:` has no fixed step: reading its `dt` or `delta` outside its own handlers is a compile error.

```cactus
const:
    STEP_DISTANCE = BULLET_SPEED * fixed_tick.dt
```

### 5.2 Scene Loading and Lifecycle Events

`load module.name` transitions to another module-as-scene. Conceptually:

1. `unload` fires, and `std.core`'s `SceneCleanup` rule destroys every entity without `KeepOnLoad`
2. the new scene's entities are instantiated
3. `load` fires

`std.core.KeepOnLoad` is a marker trait: an entity that carries it survives the cleanup in step 1. It is unrelated to `persist` fields, which decide what a save records (§7.6). An explicit `destroy` still removes a `KeepOnLoad` entity.

`std.core` declares two lifecycle events. Rules handle them like any other event (`on load:`, `on unload:`):

| Event | Fires |
|---|---|
| `load` | at program start, after the entry module's entities exist, and after each scene load |
| `unload` | before a scene transition, and once at program teardown |

There are no `spawn` or `destroy` events; `on spawn:` and `on destroy:` are rejected with a diagnostic naming the replacement. React to an entity's arrival with `on added <Trait>` (§4.4). Entities declared with `entity` fire `on added` too: once they exist at program start, one arrival activation delivers `on added T` for every such entity and every watched trait it carries, in entity creation order then trait canonical order, before any `on load` handler runs.

The cpp-entt backend does not lower the `load` statement yet, so today `load` fires only at program start and `unload` only at teardown.

### 5.3 Structural Changes

`spawn`, `destroy`, `add`, `remove`, and `set` are buffered in an activation-local deterministic command list, applied in handler execution-graph order, then entity iteration order (creation order for a pass without `order by:`, §4.7), then statement order. Each command acts on the entity state at its position in the list: `add` then `set` patches the added trait, `remove` then `set` does nothing, and when several `set`s name the same field of the same entity the last one wins. A `spawn` or `add` whose ranged field fails its check (§4.4) does nothing at its position; a container spawned earlier in the list is visible to that check. An activation runs its phase handlers, dispatches emitted events, and drains the event cascade before applying structural commands. Ordinary trait writes remain visible to later scheduled handlers; structural changes do not alter entity selection within one commit round. A spawn committed after periodic repetition N is selectable in repetition N+1.

Events emitted during an activation are delivered in *generations*. The handlers dispatched at an activation's start are generation 0; the occurrences runs of generation d emit form generation d + 1. Every occurrence of one generation is delivered before any of the next, and within a generation occurrences are delivered in the order they were produced. Delayed occurrences delivered at the start of a cascade belong to generation 1, ahead of what generation 0 emits. Each commit round starts a new cascade whose lifecycle deliveries are its generation 0. A run's *position* is (commit round, generation), the activation's own cascade being round 0; positions are ordered lexicographically, and a run at an earlier position completes before one at a later position starts.

Because two unordered handlers run at one position, the order in which their occurrences reach later positions follows their order. So the compiler rejects them when runs they reach at one shared position don't commute (§4.7), and suggests an `after:` between the two producers:

```cactus
rule Strike:
    on tick:
        emit Hit

rule Mend:
    on tick:
        emit Heal

rule TakeHit:
    each:
        Health as h
    on Hit:
        h.hp = 0

rule TakeHeal:
    each:
        Health as h
    on Heal:
        h.hp = 10
```

`TakeHit` and `TakeHeal` both run in generation 1, in the order `Strike` and `Mend` ran, and both assign `Health.hp`, so the program fails to compile until `Mend` has `after: Strike` or the other way round. If `TakeHit` instead emitted another event whose handler assigned `hp`, that run would be in generation 2, after `TakeHeal` whatever the order, and the program would compile. One handler emitting `Hit` and then `Heal` is always fine: its own emission order decides. Event handlers follow their own stable graph schedule and may emit further events. Feedback cycles are allowed, and every cycle passes through a delay. The compiler builds a delivery graph over handlers: an edge from each handler that may emit an event to each of its consumers, and from each handler that may add or remove trait `T` (by `add`, `remove`, `spawn`, `keep`, or a state transition) to each `on added T` or `on removed T` handler. An edge whose producer and consumer are on one cycle of this graph is *delayed*; every other edge is *immediate*. Along an immediate edge an occurrence is delivered in the current activation. Along a delayed edge it waits for the next activation of the producing clock. One occurrence can have both kinds of consumers: an observer off the cycle still sees it in the producing activation. No configured bound decides when an occurrence is delivered, and an acyclic chain of any length finishes in one activation. The compiler reports each connected group of delayed edges in the linked program as one `info` diagnostic listing its handlers in canonical order, located at the first one declared outside the standard library; a group with no such handler is not reported. `info` never fails a build, and `--warnings-as-errors` does not count it.

Two runs of one handler that creates entities never commute, because the entities keep the order of the runs. So two unordered handlers that both reach it at one position need an order. One sender alone doesn't: its emissions keep the order it made them in.

When several handlers cause one lifecycle change, the change is delivered once, and one immediate cause makes the delivery immediate, even if another cause is delayed by a cycle. The check therefore treats a delayed lifecycle delivery as possibly immediate when another handler can cause the same change at once. The error marks such a step as `(merged)`.

**Clocks.** Every activation has a clock. A phase activation's clock is its phase, so a delay inside `fixed_tick` advances once per repetition, and a frame with no repetition holds it. Every other activation — the load and unload boundaries, the startup arrival activation, and an activation of an event no phase claims — belongs to the host clock. A phase delivers its delayed occurrences at the start of its next activation's event cascade: after the phase's own handlers and before any occurrence that activation emits. A host-clock delay runs as an activation of its own at the next host external-event drain, after the events already queued for that drain. Delayed occurrences of one clock are delivered in the order they were produced. Occurrences still delayed at teardown, including those the unload activation produces, are discarded.

With lifecycle triggers (§4.4), commit runs in rounds: apply every queued command, deliver that round's `on added` / `on removed` triggers, and drain their cascade; commands those handlers queue form the next round of the same activation. Within a round, triggers are delivered in the order the round's commands first changed each (entity, trait) pair, and for one spawn in trait canonical order. A state swap from `S.W` to `S.V` delivers `on removed S.W` before `on added S.V`. Several transitions of one entity in one round net out: only its variants before and after the round are compared, so a round trip fires nothing. A trigger delivered along a delayed edge waits for the next activation of the clock, while the command that caused it still commits in the activation that issued it. When several handlers' commands cause one net change, the trigger reaches a consumer along an immediate edge if any handler whose commands moved the trait in that direction has one to it, so the order of the round's commands never changes when it runs. When it runs, the handler runs only if the entity still matches the rule and, for `on added T`, still carries `T` (for `on removed T`, still lacks it); `on removed T as old` keeps the value taken at removal. Because immediate edges form no cycle, commit always ends. Effect calls happen when their handler executes and are not rolled back; an action on an effect domain is serialized by graph order against every other use of that domain, while observations nothing acts on may run in any order.

### 5.4 Targeted Event Delivery

`emit Event to target:` (§3.16) evaluates `target` exactly once at the emit site and stores the resulting `entity_id` with the queued occurrence. `emit Event:` without `to` queues an occurrence with no recipient (a broadcast). Recipient identity survives queueing and delay unchanged — a targeted occurrence along a delayed edge is delivered only to its original recipient in the later activation, and dropped if that recipient is gone.

Targeted delivery obeys the same total `entity_id` semantics as the rest of the language: if the recipient is no longer live when delivery begins, the occurrence is silently dropped before any consumer executes. No handler, command, or effect runs for a dropped occurrence.

For a live targeted occurrence, delivery is routed per consumer domain rather than broadcast to every matching entity:

- a **selectionless** consumer runs once, exactly as it would for a broadcast occurrence — targeting is routing, not privacy, and does not grant it an implicit current entity;
- a **unary** consumer runs at most once, for the recipient only, and only if the recipient currently satisfies that consumer's `each:`/`without:` selection — a live recipient that fails the filter causes the consumer not to run at all;
- a **pair** consumer runs only the snapshotted tuples where at least one binding equals the recipient (a tuple where both bindings equal the recipient still runs once, since the tuple itself occurs once).

An untargeted occurrence always uses each consumer's full ordinary domain: every unary match, every pair tuple, one selectionless run. Targeted occurrences use the same stable consumer graph order, immediate and delayed edges, and activation command buffer as broadcast occurrences — a targeted delivery is routing over the ordinary schedule, never an immediate out-of-band call at the emit site.

## 6. Gameplay-Core Examples

### 6.1 Platformer Loop

```cactus
input MoveX: axis
input Jump: button

trait MoveIntent:
    var axis_x: float = 0.0
    var jump_pressed: bool = false

rule ReadInput:
    each:
        MoveIntent as move

    on input:
        move.axis_x = input.axis(MoveX)
        move.jump_pressed = input.pressed(Jump)

rule Jump:
    each:
        Position as p
        PlayerPhysics as phys
        MoveIntent as move

    on fixed_tick:
        if move.jump_pressed and phys.jumps_remaining > 0:
            p.velocity = vec2(p.velocity.x, phys.jump_force * -1.0)
            phys.jumps_remaining = phys.jumps_remaining - 1
            emit PlayerJumped:
                position = p.pos
```

### 6.2 Shooter Loop

```cactus
input Fire: button

template Bullet:
    Position:
        velocity = vec2(24.0, 0.0)
    Bullet:
        damage = 1
        lifetime = 1.0

rule Fire:
    each:
        Position as p
        Shooter as shooter
        PlayerInput as input_state

    on tick:
        if input_state.fire_pressed and shooter.cooldown <= 0.0:
            let bullet = spawn Bullet:
                Position:
                    pos = p.pos
                    velocity = vec2(24.0, 0.0)
            shooter.cooldown = 0.15
            emit ShotFired:
                origin = p.pos

rule ExpireBullets:
    each:
        Bullet as bullet

    on tick:
        if bullet.lifetime <= 0.0:
            destroy
```

The shooter loop uses the same core constructs as the platformer loop: inputs, rules, templates, spawning, events, and cleanup.

### 6.3 Contact Detection (Pair Relations)

```cactus
trait DynamicBody:
    var vx: float

trait Solid:
    var active: bool = true

trait Collider:
    var mask: int
    var layer: int

event Contact:
    other: entity_id

rule DetectContacts:
    pairs:
        body:
            DynamicBody
            Collider
        wall:
            Solid
            Collider

    on fixed_tick:
        if body != wall and body[Collider].mask == wall[Collider].layer:
            emit Contact to body:
                other = wall

rule ResolveContact:
    each:
        Health as hp

    on Contact:
        hp.health = hp.health - 1
```

`DetectContacts` iterates the directed product of every `body` (`DynamicBody` + `Collider`) against every `wall` (`Solid` + `Collider`); `if body != wall:` rejects self-pairs before the mask/layer check. Each qualifying tuple emits a targeted `Contact` to its `body` binding. `ResolveContact` is an ordinary unary consumer: because the occurrence is targeted, it runs at most once — for `body` — and only if `body` currently satisfies `each: Health`, rather than broadcasting to every entity with `Health`.

## 7. Stdlib and Backend Surface

The gameplay core is extended by stdlib modules and backend-provided declarations.

### 7.1 Common Stdlib Responsibilities

- `std.input` for logical input actions
- rendering stdlib for sprites, meshes, billboards, lights, HUD helpers
- physics stdlib for collision and movement helpers
- camera stdlib for 2D/3D camera behavior
- audio stdlib for sound/music playback surfaces
- `std.time` for time spans: lifetimes, delays, loops and back-and-forth motion (§7.5)

**Screen and world (`std.camera.volume`).** Every entity with `Camera`, `std.camera.viewport.Viewport` and a volume `WorldTransform` keeps a `CameraView`: the pose, projection and pixel rectangle of what that viewport showed in the last rendered frame (group `views`, `core.late_tick`). The window size is data too: `std.camera.viewport.Screen[ScreenSize].size`, written at the start of each `core.input`. Rules map between world and screen by binding a camera's view, `CameraView as cv`, and calling the pure functions `to_screen(cv, point)`, `ray(cv, pixel)` and `ray_plane(ray, origin, normal)`; a screen query over other entities is a pair rule between cameras and those entities. No stdlib function reads an implicit active camera.

**Orthographic cameras.** `Camera.projection` is `Projection.Perspective` (the default, using `fov_y`) or `Projection.Orthographic`, which shows a world box `ortho_height` units high along the camera's `up`, as wide as the viewport's aspect makes it, with no shrink by distance; a height at or below zero acts as `0.001`. `CameraView` copies `projection` and `ortho_height`, and `to_screen` and `ray` follow it: an orthographic ray starts on the near plane under the pixel and points along `forward`. A top-down orthographic camera in a small viewport is a minimap; `ray_plane(ray(cv, mouse), ground, up)` finds the ground point under a click on it.

**Per-view visibility (`std.render.visibility`).** `pub relation HiddenIn` links an entity with a volume `WorldTransform` to a `std.camera.viewport.Viewport`. While `HiddenIn(e, v)` holds, the 3D renderers (meshes, models, 3D text and volumes) don't draw `e` in `v`; every other viewport draws it, and with no rows every viewport draws everything. A game keeps the rows with a pair rule, for example markers hidden in the main view and models hidden in the minimap, or adds and removes them. A volume is hidden through its volume entity, which then needs a `WorldTransform`. A row goes away with its viewport.

**Viewport surfaces (`std.camera.viewport`).** Active viewports draw in ascending `depth`, ties in creation order. A viewport that carries `Surface` (`var scale: float = 1.0`) clears and draws what it would draw on screen into an off-screen picture instead, and puts nothing on the screen. The picture is the viewport's rectangle on screen times `scale` in pixels, rounded, at least 1 by 1, and follows the screen size and these fields from the next frame; screen pixels of the rectangle, such as a drawing rule's `screen_position`, map onto the whole picture. A fragment stage reads a surface with `textures.sample_surface` (§3.11.1). A surface whose viewport has already drawn this frame reads as this frame's picture; any other read, including a viewport reading its own surface, reads its last completed picture, which is the viewport's clear color before its first frame. So a feedback trail is a rule that reads its own surface. A surface viewport with `clear = false` starts each frame from its last picture. Post-processing draws the game view into a surface and a full-screen rule in a later screen viewport that reads it.

```cactus
pub entity Mask:
    cam.Camera
    vp.Viewport:
        depth = -1
    vp.Surface:
        scale = 0.5
    vp.Exclusive

rule Darken:
    each:
        Darkness
    on render.vertex as v:
        v.screen_position = (v.corner + vec2(1.0, 1.0)) * 0.5 * vp.Screen[vp.ScreenSize].size
    on render.fragment as f:
        let lit = textures.sample_surface(Mask[vp.Surface], f.uv).r
        f.frag_color = color.with_alpha(NIGHT, 1.0 - math.clamp(AMBIENT + lit, 0.0, 1.0))
```

**Choosing what a viewport draws (`std.camera.viewport`).** An entity that carries `OnlyIn` (a required link `let viewport: Viewport`) is drawn only in the viewport it names. A viewport that carries the marker `Exclusive` draws only entities whose `OnlyIn` names it. Both hold for sprites, shapes, 2D and 3D text, meshes, models, volumes and every drawing rule's rows, world space and screen space; lights, screen labels and standard UI are not drawn per viewport and ignore them. When the named viewport is destroyed, the stdlib rule `ForgetLostView` removes `OnlyIn`, so the entity is drawn in every viewport that is not `Exclusive`. `HiddenIn` keeps its meaning for the 3D renderers. A program with neither trait tests nothing per entity.

#### 7.1.1 Reading Input

In a handler the name `input` means `std.input`. `input.pressed(Jump)` and, after `use std.input as inp`, `inp.pressed(Jump)` are the same call, with the same result type and the same effect. Reading a control observes input and `consume` acts on it, so two rules that read and consume in one phase need an order. A function that reads input is not pure.

An input action is private to its module unless it is declared `pub input`. Another module then names it through its alias: `input.pressed(controls.Jump)`. Two modules may declare actions with one name.

#### 7.1.2 The Scene Editor (`std.editor`)

`use std.editor.flat` in a 2D game, or `use std.editor.volume` in a 3D game, adds a scene editor. The game needs nothing else. The editor is ordinary Cactus code on `early_input`.

- **Edit mode.** `Editor[EditorState].active` switches it. It is on at the start, F1 flips it, and a game may write it. In edit mode the editor's camera starts with the game's view, the game's viewports are off, and the game does not see the editor's controls. The game itself keeps running.
- **Objects.** A click selects the object under the pointer and gives it `EditorSelected`. `EditorLocked` objects are skipped. In Translate mode (W) a drag moves the selected object. Rotate (E) and Scale (R) only draw their handles. An object with an enabled `PointerTarget` takes the click itself and is not selected.
- **Palette.** It has a button for each `pub template` of the game. A click on a button enters Place mode (T), and a click on the scene then creates the template there.
- **Camera.** Drag with the right or middle button to pan in 2D and orbit in 3D (with Shift: pan). The wheel, `-` and `=` zoom, and F centers the selected object.

Two native functions support the palette. `template_names()` lists the `pub template`s of the program's own modules in declaration order. `spawn_template(name, position_2d, position_3d)` creates one of them like `spawn`: at the commit, with the handle returned at once. Flat transforms get `position_2d` and volume transforms `position_3d`, and a save keeps the position. A name that is not listed gives a dead handle. For conflicts and for `single` traits the call counts as a spawn of every listed template.

A template with parameters cannot be created by name, so a program that calls `spawn_template` and lists such a template is rejected.

### 7.2 Extern Functions

`extern func` provides engine/runtime functionality such as math helpers, rendering calls, camera setters, collision helpers, and input helpers.

### 7.3 Extern Rules

`extern rule` is used when a compiler-owned adapter or user library supplies handler implementations. The generated ABI is per handler and includes its canonical trigger identity. Selected callbacks receive only the declared const read references, mutable write references, entity context, and restricted event/command/effect adapters. Selectionless callbacks receive trigger data and declared capabilities but no entity. An unrestricted registry is not part of the user callback surface.

An extern handler's `reads:` may name a relation, which gives it read access to that relation's rows; `writes:`, `projects:` and `commands:` can't name one. Renderers are ordinary `on render` handlers with `effects: graphics`; input producers are typically selectionless `on input` handlers. Runtime scheduling never infers behavior from a rule name, filter shape, or lifecycle-like trigger spelling. The standard renderers join the `pub group`s of `std.render.layers`, which draw in this order: `meshes`, `models`, `shapes`, `sprites`, `text`, `ui`, `editor`. A game render rule that shares `graphics` with them runs before them unless it names a layer in `after:`.

These surfaces are active, but they are **not the minimal gameplay-core language story**.

### 7.4 Standard UI (`std.ui`, `std.pointer`)

Standard UI is an ordinary ECS capability, not core-language syntax: every widget is a regular entity carrying `std.ui.Node` plus whichever presentation/container traits it needs, composed with the same `entity`/`template`/`children:` archetype syntax as any other gameplay object (§3.7). There is no `view`/`panel`/`button` keyword.

**Traits (`std.ui`):**

- `Node` — `visible`, `enabled`, `z_index`, `clip_children`. Every widget has one.
- `Visual` — `scale`, `opacity`. Presentation only: scale never affects logical/hit bounds.
- `PreferredSize` — `min_size`, a component-wise floor applied on top of measured intrinsic/content size (never a maximum/cap).
- `Anchors` — `min`, `max`, `pivot`, `offset`, `margin_min`, `margin_max`. Equal `min`/`max` on an axis is a **fixed** axis (sized from the item's own `DesiredSize`); unequal is a **stretched** axis (sized purely from the parent slot and margins, ignoring `DesiredSize`).
- `Panel`, `Text`, `Image`, `Button` — presentation traits with their own color/value/font/fit/label fields; see `stdlib/std/ui.cactus` for the exhaustive field list.
- `Container` — a state (§3.6.1) whose variants are the containers: `Container.Stack` (`axis`, `gap`, `align`, `padding`), `Container.Grid` (`columns`, `cell_size`, `gap`, `padding`) and `Container.Overlay` (`padding`). A node has at most one container; naming two is a compile error. A Node without `Container` behaves as an Overlay with no padding. `GridItem` (`column`, `row`, `column_span`, `row_span`) is a trait of a Grid's child.
- `FrameAnimation` (`frame_count`, `fps`, `frame`, `elapsed`, `playing`) and `BumpAnimation` (`from_scale`, `to_scale`, `duration`, `elapsed`, `playing`) plus the zero-field targeted `pub event StartBump` that (re)starts a `BumpAnimation` on its recipient only.
- `DesiredSize` (`size`) and `ComputedLayout` (`position`, `size`, `effective_visible`, `effective_enabled`, `effective_opacity`, `clip_min`, `clip_max`, `draw_order`) are **projected** traits (§3.16): the rules of the group `ui.layout` produce them in `late_tick` (§7.4.2).

**Layout.** The layout is ordinary rules that walk the tree along `Parent` (§3.16), all in the group `ui.layout`. `MeasureUi` and `MeasureGrid` walk from the children to the parents: leaf intrinsic size (text/image/button metrics) combines with descendant `DesiredSize` per the active container's policy, then `PreferredSize.min_size` raises the result as a floor. `OffsetSiblings` sums the sizes of the older siblings of each node, so the cost of a container grows with the number of its children. `ArrangeRoots` and `ArrangeUi` walk from the parents to the children: a Node whose parent is absent/stale or a live non-Node entity is a root and receives the full window rect; otherwise its parent's `Container` variant allocates it a slot (Stack: sequential with gap/align; Grid: cell-indexed, explicit `GridItem` overriding automatic placement; Overlay/none: the full parent content rect), and `Anchors`, if present, resolves inside that slot. `effective_visible`/`effective_enabled`/`effective_opacity` inherit down the tree (ANDed/multiplied with the node's own `Node`/`Visual` fields) and `clip_children` intersects `clip_min`/`clip_max` into descendants.

**Stacking and painter order.** `draw_order` is a single recursive, sibling-local stacking-context traversal: each parent's direct children are sorted by `(z_index, creation_ordinal)`, and each child's whole subtree is emitted atomically before the next sibling — a high-`z_index` descendant cannot escape its parent's subtree and overlap an unrelated later sibling. `RenderUi` (one unified painter, not one renderer per trait) submits primitives in ascending `draw_order`; pointer window-candidate collection (below) consumes the same order descending.

**Pointer interaction (`std.pointer`).** Generic, not UI-specific: `PointerTarget` (`enabled`, `blocks_lower`, `priority`) opts any entity — a widget, a flat/volume-world entity, an editor handle — into pointer interaction, and `PointerState` (`hovered`, `pressed`) is its presentation-facing hover/press state. `top_target()` merges window (`ComputedLayout`-bounds), flat-world (2D camera + collider), and volume-world (3D camera ray + collider) candidates window-before-world, front-to-back, honoring `blocks_lower`/`priority`. `RoutePointer` in `std.ui` uses the most recent `ComputedLayout` for window bounds and tracks singleton hover with deterministic Leave-before-Enter transitions, drives primary capture across press/hold/release, validates `Click` only on release over the still-current captured target, and consumes the primary logical pointer action on any accepted hit. `PointerEnter`, `PointerLeave`, `PointerPress`, `PointerRelease`, and `Click` are ordinary targeted events (`position: vec2`) delivered to the target — a ClickButton reacting to `on pointer.Click:` is regular gameplay code (§5.4), including reading the recipient through `self`.

#### 7.4.1 Standard UI Phase Order

Within the canonical phase graph (§5.1), Standard UI's rules run in this fixed order:

```text
early_input: RoutePointer
tick:        AnimateUiFrames, AnimateUiBump
late_tick:   ui.layout (sizes, then bounds)
render:      RenderUi
```

The layout runs once in `late_tick`, so tick animation affects that frame's picture. A `late_tick` rule that must see or change nodes after the layout lists `ui.layout` in `after:`, and one that must run first lists it in `before:`. `Visual.scale` leaves logical hit bounds unchanged.

#### 7.4.2 Reading the Last Layout

A frame's render and the following frame's input read the same `ComputedLayout` for a surviving node. No `late_tick` runs between them. Moving the node's anchors during input leaves its hit bounds where they were drawn. Before the first arrangement, including after a successful restore, there are no layout entries to hit. World collider queries still use current positions.

#### 7.4.3 Deferred UI Features

Not part of the current Standard UI surface: keyboard/gamepad focus, text entry/editing, scrolling and virtualized lists, themes, data binding, accessibility, and general style inheritance. Layout containers use symmetric `vec2` padding only (no per-edge padding) in the initial surface. These remain candidates for a later change, not core-language syntax (§8.1 still applies to `view`/`panel`/`button`-style retained-tree keywords).

### 7.5 Time Spans (`std.time`)

`std.time` is an ordinary ECS capability, not core-language syntax: a stretch of time is a trait, what happens at its end is a state, and rules advance it, with no delayed-event keyword, coroutine, callback storage, or hidden scheduler. It is written in Cactus with no extern rule or function. See `examples/stdlib-fixtures/time_spans.cactus` for every ending and `examples/stdlib-fixtures/gameplay_timers.cactus` for the recipes below.

**Span and progress.** `Span` has `let length: duration` and `var elapsed: duration = 0s`. `progress(span)` is `elapsed / length` clamped to `0.0..1.0`, and `1.0` when `length <= 0s`. A span's length is part of what it is: to change it, add the trait again (`add time.Span: length = d`), which also starts it from `0s`. One `Span` is one countdown; give an entity that needs several independent delays one span entity per delay.

**Endings.** The state `Ending` (§3.6.1) says what a span does at its end:

- no `Ending`: the span stops at `length` and emits one targeted `SpanEnded` to its own entity on the step that reaches it, then stays there;
- `Ending.Expires`: the entity is destroyed on that step, with no event;
- `Ending.Repeats`: `length` is taken off `elapsed`, keeping the overshoot, and `SpanEnded` is emitted on each wrap, at most once per step. A step longer than the whole span wraps once and starts again from `0s`;
- `Ending.Bounces` (`var back: bool`): the span runs from `0s` to `length` and back, with no event.

An entity carries at most one ending, and `add time.Ending.Repeats` swaps it at run time. An empty span (`length <= 0s`) ends on its first step: a plain one emits once, an expiring one is destroyed, a repeating one stays at `0s` and emits once per step, and a bouncing one does not move.

**Clocks.** A span advances by `fixed_tick.delta` once per eligible fixed step (§5.1): game time, which `core.Clock[core.Pace].scale` slows or stops. A span that carries the marker `RealTime` advances by `tick.delta` once per frame instead, so it keeps running while game time is stopped, and its end lands on a frame. Durations are exact (§3.15), so a game-time span ends on the step its literal names: `100ms` at 60 Hz ends after exactly 6 steps. A frame that performs no fixed step advances no game-time span, and catch-up repetitions the `max:` cap drops are never simulated. A run-time `float` number of seconds becomes a duration through `duration(x)`, which maps NaN to `0s`.

**Pausing.** A span that carries the marker `Paused` neither advances nor ends. Stopping the whole game is `Pace.scale = 0.0`, not a flag on each span.

**Events.** `SpanEnded` announces an end; `RestartSpan` sets `elapsed` to `0s` and `Ending.Bounces.back` to false, so an ended span runs again with the same length. Both are ordinary targeted events (§5.4), so a stale target or one without a `Span` is simply a no-match: `RestartSpan` never adds a span.

**Ordering.** The rules over the endings and clocks have disjoint domains (§4.7), so their writes to `elapsed` need no order. The game-time rules form the group `time.game_spans` (phase `fixed_tick`) and the real-time rules `time.real_spans` (phase `tick`); the rules that emit `SpanEnded` are ordered inside each group, so the handlers it reaches run in one order. A rule that must see this step's spans already advanced lists the group in `after:`. Everything an end sets off drains after the rule that emitted it, within the same step, so a handler that restarts its own span runs it again no earlier than the next step. A newly spawned span, or one added with `add`, becomes selectable at the ordinary activation commit (§5.3) and first advances on the next eligible step. Destroying a span's entity cancels it with no event.

**Projectile recipe.** Put the span on the projectile itself and let `std.time` destroy it:

```cactus
template BulletTemplate:
    Bullet
    time.Span:
        length = BULLET_LIFETIME
    time.Ending.Expires
```

**Reload recipe.** Give each independent countdown its own timer entity, start it by adding a span, and relay its end to the gameplay event the owner cares about — this is how one entity gets several simultaneous, independent delays without a channel field:

```cactus
rule RelayReload:
    each:
        TimerOwner as link
        ReloadChannel

    on time.SpanEnded:
        emit ReloadReady to link.owner

rule StartReload:
    each:
        Weapon as weapon

    on ShotFired:
        emit StartTimer to weapon.reload_timer

rule ApplyStart:
    each:
        ReloadChannel

    on StartTimer:
        add time.Span:
            length = RELOAD_TIME
```

`TimerOwner.owner` and `Weapon.reload_timer` are ordinary authored `entity_id` fields — the module supplies no implicit link between a span and whatever it serves. A cooldown that is ready at the start declares its span already at the end (`elapsed = length`) and restarts it with `RestartSpan`.

### 7.6 World Persistence (`std.persistence`)

World persistence is a small gameplay request surface plus a generated, format-independent snapshot — not a keyword, a template modifier, or a serializer authored in Cactus. Saving is independent of scene control and of `std.core.KeepOnLoad` (§5.2).

**Eligibility.** An entity is captured in a world snapshot when a trait in its originating archetype's declared trait set contains a `persist` field, or a trait currently attached to it does. The first condition survives removal of that trait; the second means attaching a persistent trait at runtime can make an ephemeral entity eligible, and removing it again makes that entity ephemeral once more if its original archetype was never eligible on its own. No other entity is recorded — a particle template with many `spawn` overrides is not eligible just because its fields were overridden.

**Construction baseline vs. current value.** For an eligible entity, fields without `persist` are recorded at the value they held immediately after construction — the archetype default, or the evaluated `spawn`/template argument — never a later mutation. `persist` fields are recorded at their current value at capture time. A field only changes what a save reports at all if it carries `persist`; everything else is baseline provenance for reconstructing the same starting point.

**Runtime structure.** The compiler generates one canonical schema descriptor and typed snapshot per program: entity records in creation order, document-local entity identities (so cycles and forward references need no live handle), canonical archetype/trait identity, final trait membership with reconstruction data, and parent links. This is generated data, not something authored in Cactus, and it excludes anything not reachable from a `persist` field or construction argument — event queues, physics solver internals, and random state are not implicitly captured.

**The schema follows meaning.** The descriptor records each field's meaning: its language type, with the widths and lanes the language defines, and every meaning fact declared on it, such as a range or the bounds of a clamped field (each bound by its constant or the `let` field it reads). A `duration` field is recorded as `duration` and saved as its count of time units; the unit is fixed by the language, so changing a phase's `every:` leaves the descriptor and saved values unchanged. It never records how a backend stores a field, a codegen option, or how the program uses the field (§4.1). So a backend that stores a field in fewer bits, or a build with `--parallel-handlers`, gives the same descriptor and fingerprint, and older saves still load.

**Relation rows.** A snapshot records every row of every stored relation whose two ends it records, after the entity records and in row creation order, with document-local end identities and all field values. A row with an unrecorded end is left out. Kept relations are not recorded: after a restore their rows are empty until their keep rule runs. Restore rebuilds each row between the fresh handles of its ends and fires no trigger. Validation rejects, before the world changes, a row whose end has no record, an end record without the end trait, two rows with the same pair, an unknown relation or field, and rows that break a `one` end.

**Requesting a save.** `std.persistence` exposes an ordinary event, so a save is requested like any other gameplay event:

```cactus
use std.persistence as storage

const:
    SAVE_SLOT = "slot1"

rule SaveGame:
    on SavePressed:
        emit storage.SaveRequested:
            slot = SAVE_SLOT
            request_id = 1

rule ReportSaveResult:
    on storage.SaveCompleted:
        # storage.SaveCompleted.slot, storage.SaveCompleted.request_id
        ...
    on storage.SaveFailed:
        # storage.SaveFailed.code, storage.SaveFailed.message
        ...
```

`SaveCompleted`/`SaveFailed` are public extern events, delivered the same way `std.core.frame` is: as external activations, not synchronous return values. `request_id` is a caller-supplied correlation value, never deduplicated — two requests with the same ID still produce two outcomes. Accepted requests at one activation boundary are captured and written as a single frozen batch, in emission order (the runtime acts on the `persistence` effect for each, so two unordered handlers that both request a save or restore are rejected like any other occurrence race), after that activation's handlers, event cascade, and structural commit have all finished; a `SaveCompleted`/`SaveFailed` handler that emits another `SaveRequested` always belongs to a later boundary, never the batch it ran inside of. `std.persistence` requires the graph-driven scheduler (a program with at least one `pub phase`); using it on the legacy frame path is a compile-time error, not a silently dropped request.

**Requesting a restore.** `RestoreRequested`/`RestoreCompleted`/`RestoreFailed` mirror `SaveRequested`/`SaveCompleted`/`SaveFailed` exactly — same ordinary-event request, same externally-delivered outcomes, same per-boundary frozen-batch ordering, same graph-driven-scheduler requirement. A save and a restore accepted at the same activation boundary share one ordered batch; each is processed in the emission order it was requested in, and a save processed after a restore in that batch captures the just-restored world, not the one that boundary started with.

```cactus
rule RestoreGame:
    on LoadPressed:
        emit storage.RestoreRequested:
            slot = SAVE_SLOT
            request_id = 1

rule RebuildCameraAfterRestore:
    on storage.RestoreCompleted:
        spawn Camera()

rule ReportRestoreResult:
    on storage.RestoreFailed:
        # storage.RestoreFailed.code, storage.RestoreFailed.message
        ...
```

A successful restore fully replaces the active world: every entity reconstructs to what capture eligibility (above) says the document ought to contain, and nothing else survives. Reconstruction follows the same baseline capture already records — an entity comes back as its archetype default, then its evaluated construction/spawn arguments, then any `persist` field's captured value overlaid on top — so restore reproduces exactly the state a fresh spawn plus every `persist`-marked mutation would have produced, never a later unmarked mutation that capture never saw. Entity identity itself is not guaranteed stable across a restore (a restored entity may reuse a numeric id/version a since-destroyed entity held); code that needs to keep referring to "the same" entity across a restore should do so through a `persist`ed reference field, not a cached `entity_id`.

Ineligible content — a camera, HUD, or any other entity with no `persist` field anywhere in reach — does not survive a restore, the same way it was never written to the document in the first place. This is gameplay's responsibility to rebuild, not the restore's: `RebuildCameraAfterRestore` above is the whole pattern, and it is the reason `RestoreCompleted` exists as a distinct event rather than restore silently leaving old ineligible entities in place. A program that requests restores but never rebuilds its camera in response gets a black screen on the next frame — a real failure mode this example is built to demonstrate, not just document.

A rejected restore leaves the world untouched — no partial replacement, and nothing is published until every record has been validated and reconstructed in a staging area — and reports one of six standard codes on `RestoreFailed.code`:

- `adapter_unavailable` — no adapter is registered to read from
- `io_failure` — the adapter's `read` reported failure (missing slot, corrupt storage, and similar)
- `invalid_data` — the document is structurally unsound (unknown archetype/trait/field, a dangling or duplicate identity, a hierarchy cycle, a child recorded before its parent in a program that never reparents (§3.7), a configured size/depth limit exceeded, or a record whose trait set is not a reachable archetype of its node (§5.0), a ranged `let` value outside its range whose container is in the document (§3.6), a clamped value outside its bounds evaluated against the restored record (§3.6); states, `Parent` and traits that may be present anywhere are not compared)
- `incompatible_schema` — the document's schema descriptor does not match the running program's
- `unsupported_value` — every field is structurally valid but some value cannot be represented (wrong kind, out of range, or an unknown enum variant)
- `resource_preparation_failure` — the document is otherwise valid but names an asset or input declaration this build cannot resolve to a handle

**Host writes.** Host C++ changes the world only through the registry's `patch`, `replace`, `emplace` and `remove` and the generated relation commands such as `add_relation_row`. The incremental readers a backend keeps (keep rules and phase handlers that run only for what changed, pair-binding indexes, derived relations) see every change made that way. After a bulk edit that writes a trait's storage directly, for example `registry.get<T>(e).field = value`, the host calls `cactus::runtime::entt_backend::announce_world_changed(registry)`; every reader then computes its next result in full, as after a restore. A direct write that is not announced is not supported: the check build (`CACTUS_INCREMENTAL_CHECK`) fails at the next frame and names the trait, the field and the entity.

**Storage adapters.** A registered adapter receives the generated schema descriptor and an owned typed snapshot to `write`, and returns an owned typed snapshot or an explicit error from `read` — never raw registry access, spawn capabilities, or entity reconstruction. This is what makes two adapters able to encode the same snapshot completely differently (JSON, a custom binary layout, cloud storage) and still round-trip to equal documents. The generated entry point registers a documented example file adapter by default, so a program built with no host C++ can request a save and get a file; a host supplying its own entry point registers whatever adapter it needs instead. A read whose stored schema descriptor does not match the running program's is rejected as incompatible, rather than partially applied — there is no cross-version migration in this baseline, only adapter-side rewriting of a document before it is submitted.

**Writing a custom adapter.** A registered adapter is host C++, not Cactus — a struct of two functions matching the generated `PersistenceAdapter` contract, built with `CACTUS_GENERATED_NO_MAIN` so the host supplies its own `main()`:

```cpp
#define CACTUS_GENERATED_NO_MAIN
#include "generated_program.cpp"

// A toy adapter: one save slot, held in memory for the process lifetime.
// A real adapter would write to cloud storage, a save-file format of its
// own, or anywhere else — the contract never depends on where bytes end up.
cactus::persistence::Snapshot g_slot;
bool g_has_slot = false;

int main() {
    cactus::runtime::entt_backend::register_persistence_adapter(
        cactus::runtime::entt_backend::PersistenceAdapter{
            .write = [](const std::string&, const cactus::persistence::SchemaDescriptor&,
                        const cactus::persistence::Snapshot& snapshot) {
                g_slot = snapshot;
                g_has_slot = true;
                return cactus::runtime::entt_backend::PersistenceWriteResult{.ok = true};
            },
            .read = [](const std::string&, const cactus::persistence::SchemaDescriptor&) {
                if (!g_has_slot) {
                    return cactus::runtime::entt_backend::PersistenceReadResult{
                        .ok = false, .code = "io_failure", .message = "no save yet"};
                }
                return cactus::runtime::entt_backend::PersistenceReadResult{.ok = true, .snapshot = g_slot};
            }});
    // ... rest of the host's main(), as documented for CACTUS_GENERATED_NO_MAIN.
}
```

Both functions return their result explicitly; neither may let an exception escape, since the runtime never wraps an adapter call in its own handler. The registered adapter takes effect immediately and stays registered until the process replaces or clears it — there is no per-save adapter selection from Cactus.

### 7.7 Volume Colliders (`std.physics.volume`)

**Shapes.** An entity with `Collider` (`layer`, `mask`) has exactly one shape trait: `BoxCollider` (`size`), `SphereCollider` (`radius`) or `CapsuleCollider` (`radius`, `height`). Every shape is centered on `WorldTransform.position`. A box is oriented by `WorldTransform.rotation` and `size` is its full size; a capsule is vertical along world Y and `height` includes the caps. `WorldTransform.scale` changes no shape. A `template` or `entity` that applies `Collider` with no shape trait, or with more than one, counting traits gained through `use` and `from`, is a compile error. A runtime `add`/`remove` is not checked: an entity with no shape is never hit, and one with two uses the box, then the capsule, then the sphere.

**Queries.** Three pure functions test the authored shapes of two rule bindings, for any mix of shape kinds:

- `sweep(subject, delta: vec3, target) SweepHit` — where `subject` first touches `target` when it moves by `delta`.
- `touching(a, b) bool` — whether the two colliders overlap now.
- `push_out(a, b) vec3` — the shortest move that takes `a` out of `b`, zero when they don't overlap. When both are `CharacterBody` entities and each one's `mask` selects the other's `layer`, it is half that move, so the pair splits it.

`SweepHit` has `hit`, `other` (the target), `t` (the fraction of `delta` travelled, in `[0, 1]`), `point` (on the target's surface), `normal` (unit, from the target toward the subject) and `surface` (the target's surface normal at the contact; on a box edge or corner, the adjacent face that `delta` meets most directly; for a round target, equal to `normal`). A miss has `hit = false`, `t = 1.0`, a stale `other`, and zero `point`, `normal` and `surface`, so `position += delta * hit.t` moves the full `delta` either way. A sweep that starts in contact is a hit at `t = 0` only when `delta` moves the subject further in; moving out of or along the contact is not blocked by it. A zero `delta` is a hit at `t = 0` exactly when the colliders touch.

Both arguments that name colliders must be bindings of the calling pair rule; a named entity, an `entity_id` field or a local is a compile error, and so is a call outside a rule. Each binding argument adds that binding's `WorldTransform` (`position`, `rotation`), `Collider` (`layer`, `mask`) and every shape trait to the handler's reads, and `push_out` also adds `CharacterBody`; these traits are read when present and don't narrow the selection. A pair never collides when the subject's `mask` shares no bit with the target's `layer` (for `touching` and `push_out`, `a` is the subject), when both are the same entity, or when either lacks a transform, `Collider` or shape.

```cactus
rule MoveBullets:
    pairs:
        bullet:
            Bullet
            tv.WorldTransform
        target:
            physics.Collider
            physics.Solid
    reduce per bullet:
        first = first_hit(physics.sweep(bullet, bullet[Bullet].velocity * fixed_tick.dt, target))

    on fixed_tick:
        if first.hit:
            emit EnemyHit to first.other
            destroy bullet
            return
        bullet[tv.WorldTransform].position += bullet[Bullet].velocity * fixed_tick.dt
```

**Solids and triggers.** `Solid` is a fieldless trait. A `Collider` with `Solid` is solid; one without it is a trigger. The character controller treats only solids as obstacles; `sweep`, `touching` and `push_out` see every collider, so a rule picks solids or triggers in its pair binding's filter. `std.physics.flat` has the same `Solid` trait, but nothing moves a 2D body. Neither module has a collision event: a contact is a rule over `touching`, usually with a `keep` clause (§3.8.6).

**Contacts.** `std.physics.volume` declares `pub group contacts` in `fixed_tick`, after `solve`. A rule that joins it with `group: physics.contacts` sees this tick's body poses and their children's.

**Character controller.** `std.physics.volume` declares `pub group solve` in `fixed_tick`. Its rules move every entity with `CharacterBody`, `Collider`, a shape and `WorldTransform` against solid colliders: gravity, a step-up lift, up to three slides along the surfaces the body hits (each slide keeps the motion out of every plane that still holds it; `spec/solver_limits.md` §4), a snap back down onto walkable ground, and a final push out of any overlap. A game writes `CharacterBody.velocity` (a positive `velocity.y` jumps) and reads `grounded`, `ground_normal` and `time_since_grounded`. A surface is walkable when its `surface` normal is within `max_slope` degrees of world up. A rule that writes `velocity` runs before `solve` with no annotation (§4.7); `after: physics.solve` reads this tick's results. The last stage of `solve` re-derives each `LocalTransform` descendant of a body, so such a rule also sees a body's children (a hurtbox, a model) at this tick's pose. `motion`, `lift`, `drop`, `ground_offset`, `heading`, `contacts`, `plane_a` and `plane_b` belong to the controller. A 2D `CharacterBody` is plain data that nothing moves; `std.character.flat` can decide when it jumps (§7.10).

### 7.8 Cost Reports and Rule Explanations

Two CLI options print what the compiler knows about a linked program's cost and order. Both print deterministic text to standard output, and their output depends only on the program, never on rule or file order.

**`--report-cost`** prints, for every phase and host-event root (an event no handler emits, such as `load`), the handlers the root can activate in schedule order, each with a cost term in entity populations. The code generated with the option is the same as without it. A term is a shape, not a bound:

- `N(T)` is the number of entities that carry `T`, the pass's first required trait. Only named entities carrying `T` give their count; a `single` trait gives `1`. A rule that requires no trait, such as one with only `without:`, is `N(*)`, all entities. `N(T, never destroyed)` marks a trait that a template warned as spawned repeatedly and never destroyed (§5.0) can carry.
- A pair pass is `N(A)·k` when a join finds the partners, with `k` the matches per row (not measured), and `N(A)·N(B)` when it checks every tuple.
- A world scan run per row multiplies the rows: `N(Unit)·N(Unit)` for `query.hierarchy_preorder[Unit]()` in a handler over `each: Unit`. Scans in sequence add; a scan inside a loop over another multiplies.
- A rule over cells is `cells(T)` per carrier, or `live(T: f)` when the rest law holds (§3.8.8); `repeat: N` adds `×N`; an event handler is `per event:` and a lifecycle handler `per delivery:`.
- A keep rule shows `keep delta` with its term in changed entities, `Δ(T)`, or `keep full: <reason>` with the construct that forces full evaluation. Any keep rule is skipped when none of its inputs changed.
- A phase handler that assigns a field shows `delta` with its term in changed entities, `full: <reason>`, or `every activation: <reason>`, naming the construct that prevents delta evaluation. A delta or full handler is skipped when none of its inputs changed.

Each root also prints its static cascade depth and every delayed cycle it reaches.

```
phase std.core.tick  depth 2
  game.Move/on std.core.tick  N(Unit)
  game.Crowd/on std.core.tick  N(Unit)·N(Unit)
  game.LowFact/on std.core.tick  Δ(Health)  keep delta
```

**`--explain-rule <module.Rule>`** prints each handler of one rule and generates nothing: its source location, domain, activation, each `where:` and `when:` condition with the point at which it is decided (always at run time, so no match count), the reads and writes of its contract, each schedule edge to or from it with the other handler and the reason,, its cost term as `--report-cost` prints it, and for a rule of a tree walk (§3.16) the direction with the reads that decide it. An unknown rule name is an error and exit code 1.

```
game.Rally/on std.core.tick
  at game.cactus:91:5
  domain: each Unit
  activation: phase std.core.tick
  where: u.hp < 3  (run-time, per row)
  reads: game.Unit.hp, game.Unit.x
  writes: game.Unit.x (Accum)
  after game.Crowd/on std.core.tick: game.Unit.hp (Crowd: Assign, Rally: read); writer before reader
  cost: N(Unit)
```

### 7.9 Run-Time Rule Traces

`--trace-rules` builds a program that records what its rules did while it runs: which activations ran, which handlers each one called and for how many rows, which events reached which recipient, which structural commands were queued, and when they were committed. Static facts (domains, contracts, schedule edges, cost terms) are not repeated; join a trace record to `--explain-rule` output by its handler name. A program built without the option has no trace code at all. `--trace-rules` can't be combined with `--parallel-handlers`, because worker threads would make the order of records differ between runs.

**Output.** A trace is JSON Lines. The first line names the format and its version, `{"format":"cactus-rule-trace","version":1}`. Each later line is one record with `frame` (the number of frames begun so far; `0` before the first frame), `activation` (an id counted from 1 over the whole run) and `record`, its kind:

- `activation`: an activation began. `root` is its phase or event (`std.core.fixed_tick`, `std.core.load`, `added game.Burning`), or `arrival` for the startup `on added` activation. `repetition` tells the fixed steps of one frame apart.
- `invoke`: one handler call, named by the canonical identity `--report-cost` prints. `candidates` is the rows the handler's body examined and `runs` the rows that passed its `where:`; a shape that does not count its rows, such as a pair or keep pass, says `"unavailable"`. A targeted delivery adds `recipient`. A rule in a tree walk of several rules has one record for each level of the tree where it has targets.
- `deliver`: an occurrence was delivered, with `event` and, when targeted, `recipient`.
- `no-match`: a targeted occurrence found no recipient: its handle was stale when emitted or when delivered. `recipient` is the handle's raw value.
- `queue`: a structural command (`spawn`, `destroy`, `add`, `remove`, `set`) was queued, with the `handler` that queued it, or `null`.
- `commit`: the activation's commit barrier, `round` 1 even when it applies nothing, and each later round that lifecycle triggers cause, with the number of `commands` it applies.
- `overflow`: the last record of a frame whose records passed the capacity, with the number `dropped`.

Records never hold trait values. A recipient is an entity handle, which is the same in two runs with the same inputs, so such runs write the same trace.

```
{"frame":1,"activation":4,"record":"activation","root":"std.core.tick","repetition":0}
{"frame":1,"activation":4,"record":"invoke","handler":"game.Fire/on std.core.tick","candidates":1,"runs":1}
{"frame":1,"activation":4,"record":"queue","handler":"game.Fire/on std.core.tick","command":"spawn"}
{"frame":1,"activation":4,"record":"invoke","handler":"game.MoveBullet/on std.core.tick","candidates":0,"runs":0}
{"frame":1,"activation":4,"record":"commit","round":1,"commands":1}
```

Here `Fire` queued a bullet's spawn, and `MoveBullet` ran in the same tick before the commit, so it saw no bullet. The bullet exists after the commit; `MoveBullet` first moves it in the next frame's tick.

**Capacity and failures.** Records are kept in a buffer of a fixed capacity (4096 records by default) and written at each frame boundary. Records past the capacity are dropped and counted, the frame ends with its `overflow` record, and the game goes on. When the output can't be written, tracing turns off with one diagnostic on standard error and the game goes on. Tracing never changes a result: a traced build's world is the same as an untraced build's after every frame.

**Running a traced program.** The generated standalone program accepts `--trace-rules-output <path>` and `--trace-rules-capacity <positive-int>`; any other argument, a missing value or a capacity that is not a positive integer stops it with exit code 2. Without `--trace-rules-output` nothing is written, and each frame's records are dropped at its end. A host that builds its own `main()` calls the same runtime interface in `backends/cpp-entt/rule_trace.hpp`: `configure_rule_trace(sink, capacity)` with a sink that takes one line and returns `false` when it can't write it, or `configure_rule_trace(RuleTraceOptions)` for a file; and `flush_rule_trace()` after its last activation, such as `unload`.

### 7.10 2D Jumping (`std.character.flat`)

An optional controller decides when a `std.physics.flat.CharacterBody` jumps. It adds an input buffer and coyote time, and leaves movement, gravity and collision to the game.

```cactus
use std.character.flat as character

entity Hero:
    phys.CharacterBody
    character.JumpSettings:
        coyote_time = 100ms
        input_buffer = 120ms

rule PressJump:
    each:
        character.JumpSettings
    on input:
        if input.pressed(Jump):
            emit character.RequestJump to self

rule Move:
    each:
        phys.CharacterBody as body
    after:
        character.jump
    on fixed_tick as step:
        ...
```

**Data.** `JumpSettings` has `speed: float = 420.0`, `coyote_time: duration = 100ms` and `input_buffer: duration = 120ms`. Only an entity with `JumpSettings` and `CharacterBody` is controlled. Two traits exist only while their fact holds, so neither is given at start: `JumpRequest` (`age`) while a request waits, and `CoyoteWindow` (`airborne`) while the body may jump in the air. A negative window acts as zero.

**Requests.** `RequestJump` sent to a body adds `JumpRequest`; a second request adds it again, which starts its age from `0s`. The controller never makes a request itself. At each fixed step a waiting request is tried first, and only when it fails does its age grow by the step; it is dropped when the age passes `input_buffer`. So a request is tried on its first step even with a zero buffer, and `100ms` at 60 Hz is 7 tries.

**Jumps.** A request is taken when the body is grounded or carries `CoyoteWindow`. A jump sets `velocity.y` to `-speed` (Y points down), keeps `velocity.x`, sets `grounded` to false, removes `JumpRequest` and `CoyoteWindow`, and emits `Jumped` to the body. A grounded step that does not jump opens the window; `airborne` then grows by each step in the air, and the window closes when it passes `coyote_time`. So a body jumps once from the ground or within the window, and again only after it lands; a body that was never grounded has no window.

**Order.** The controller's rules form the group `character.jump` on `fixed_tick`. The game's movement rule declares `after: character.jump`: it moves the body with this step's jump, and the `grounded` it writes is read at the next step. A movement rule that writes `velocity` or `grounded` with no order against the group is rejected as two unordered writers.

**Game time.** Both windows count the `delta` of `fixed_tick`, so they follow `Clock[Pace].scale`: at `0.5` a window lasts twice as long in real time, and while the scale is `0` a waiting request and an open window both wait. A game that pauses for a menu stops sending `RequestJump`.

`examples/stdlib-fixtures/character_jumping.cactus` shows the controller with a small movement rule. `examples/platformer` keeps its hand-written multi-jump.

### 7.11 Color Helpers (`std.color`)

Plain Cactus helpers for colors. They work in rule handlers and in stage handlers of drawing rules alike, and like every color operation they never clamp (§3.15).

```cactus
use std.color as color

rule Fade:
    each:
        Glow as glow
    on tick:
        glow.tint = color.mix(glow.from, glow.to, glow.t)
```

- `mix(a, b, t)` is `a + (b - a) * t`: `a` at `t = 0`, `b` at `t = 1`. `t` is not clamped, so values outside 0..1 extrapolate, as with `math.lerp`.
- `with_alpha(base, alpha)` keeps the RGB channels and multiplies alpha by `alpha`.
- `WHITE` is `#FFFFFFFF` and `CLEAR` is `#00000000`: the neutral values of a color `product` and a color `sum`.

### 7.12 Easing Curves (`std.math.ease`)

Plain Cactus functions that turn progress 0..1 into a shaped value. Feed the result to `math.lerp`, a vector `lerp` or `color.mix`. The enum `Curve` names each curve, so a trait field, an event field or a template argument can hold one, and `apply(curve, t)` calls the curve it names.

```cactus
use std.color as color
use std.math.ease as ease
use std.time as time

trait Fade:
    var curve: ease.Curve = ease.Curve.OutQuad
    var shade: color = #000000FF

rule Shade:
    each:
        Fade as f
        time.Span as s
    on late_tick:
        f.shade = color.mix(#000000FF, #FFFFFFFF, ease.apply(f.curve, time.progress(s)))
```

| `Curve` | Function | Value for `u` in 0..1 |
|---|---|---|
| `Linear` | `linear` | `u` |
| `InQuad` | `in_quad` | `u²` |
| `OutQuad` | `out_quad` | `1 - (1 - u)²` |
| `InOutQuad` | `in_out_quad` | `2u²` below 0.5, else `1 - (2 - 2u)² / 2` |
| `InCubic` | `in_cubic` | `u³` |
| `OutCubic` | `out_cubic` | `1 - (1 - u)³` |
| `InOutCubic` | `in_out_cubic` | `4u³` below 0.5, else `1 - (2 - 2u)³ / 2` |
| `InBack` | `in_back` | `c3·u³ - c1·u²`, `c1 = 1.70158`, `c3 = c1 + 1` |
| `OutBack` | `out_back` | `1 + c3·(u - 1)³ + c1·(u - 1)²` |
| `OutBounce` | `out_bounce` | four falling arcs, `n = 7.5625`, `d = 2.75` |

- The input is clamped: below 0 and NaN count as 0, above 1 counts as 1, so a clock that runs past its end gives the end value.
- Every curve returns exactly `0.0` at 0 and exactly `1.0` at 1.
- The output is not clamped: `in_back` dips below 0 and `out_back` rises above 1. With `color.mix` the color overshoots too, and drawing clamps it once.
- The curves use only arithmetic and comparisons. A stage handler can't call them yet, because they use locals and branches (§3.12).

### 7.13 The Drawn Picture (`DrawnPose`, `DrawnColor`)

The simulation keeps `WorldTransform` and each renderer's own color. A rule `project`s the pose or color to draw (§3.16). On a producing phase activation with no override for the entity, the renderer uses the simulation value.

```cactus
use std.core as core
use std.render.layers as layers
use std.render.picture as picture

trait Hit:
    var shake: vec2 = vec2(0.0, 0.0)

rule ShowHit:
    each: Hit as hit
    group: layers.picture
    on core.render:
        project picture.PoseChange:
            shift = hit.shake
        project picture.ColorChange:
            glow = #FFFFFF00 * 0.5
```

- `std.transform.flat.DrawnPose` and `std.transform.volume.DrawnPose` have the fields of their `WorldTransform`. A renderer that draws at the entity's `WorldTransform` draws at its `DrawnPose` when the entity has one this frame.
- Every flat entity has a `DrawnPose` and a `DrawnColor` during render. `std.render.picture` projects them from `PoseChange` (`shift`, `turn`, `scale`; the pose is the `WorldTransform` moved, turned and scaled by it) and `ColorChange` (`tint`, `glow`), or from the `WorldTransform` and the defaults when the entity has no change. A flat picture rule projects a change, never `DrawnPose` or `DrawnColor` itself. A volume entity has a `DrawnColor` only from a `ColorChange`, and its picture rule projects the volume `DrawnPose` directly.
- Every renderer that draws a size multiplies it by the pose's scale. A rectangle's `origin` scales with it, so it keeps turning around the same point; a circle with unequal axes is drawn as an ellipse; 2D text stretches per axis around its center.
- `std.render.picture.DrawnColor` has `tint` (default `#FFFFFFFF`) and `glow` (default `#00000000`). Every renderer with a color of its own, lights included, draws `own × tint + glow`, per channel and unclamped; drawing clamps once.
- Picture rules join `layers.picture`: it runs in `core.render` after the last `WorldTransform` write and before every drawing layer.
- A viewport draws through its volume camera's `DrawnPose`; `CameraView` and the functions that read it keep the true pose, so picking ignores a camera shake.
- Children don't follow a parent's drawn pose. `ScreenLabel`, `Canvas2D`, `std.ui`, voxel volumes and the flat camera have no picture.

### 7.14 Effect Channels (`std.render.effects`)

An effect is an entity linked to what it changes. The target is drawn with all its live effects folded in; an effect ends when its entity is destroyed, and its share goes with it. Effects never need an order between them.

```cactus
use std.time as time
use std.math.ease as ease
use std.transform.flat as tf
use std.render.effects as effects
use std.render.effects.flat as fx

template Jolt(push: vec2):
    effects.Effect
    fx.Shift:
        start = push
        curve = ease.Curve.OutQuad
    time.Span:
        length = 200ms
    time.Ending.Expires

rule ShakeOnHit:
    each: tf.WorldTransform
    on Hit as hit:
        let jolt = spawn Jolt(push = hit.push)
        add fx.Affects(jolt, self)
```

- `std.render.effects` declares the marker `Effect` and the color channels `Tint` (effects on one target multiply) and `Glow` (they add). `std.render.effects.flat` and `std.render.effects.volume` each declare `relation Affects` from `Effect` to their `WorldTransform`, and the pose channels `Shift` (add) and `Scale` (multiply per axis); flat also has `Turn` (add, radians). Volume has no turn channel: rotations don't commute.
- A channel has `start`, `end`, `curve: ease.Curve = Linear` and `at: float = 1.0`; its value is `start + (end - start) * ease.apply(curve, at)`. While the effect carries a `time.Span`, `at` follows the span's progress; without one it keeps the value last written, so a permanent effect sets only `end`, and a game rule may write any field.
- The folds run in `layers.picture` and project `PoseChange` and `ColorChange` (flat) or the volume `DrawnPose` and `ColorChange` (volume) only for targets with at least one `Affects` row. They never write `WorldTransform` or a renderer's color.
- A game adds its own channel the same way: a trait with the four fields, a rule that sets `at` from the span, and a `pairs:` rule over `Affects` that folds it with `reduce per` and projects a trait for its phase. Groups of `reduce per` are outer, so the fold returns early when `count()` is `0`.
- Two rules of one activation that each `spawn` need an order between them, since the order of spawns is observable; without one it is a compile error. Start several effects of one event from one handler, or give the rules an `after:`.

### 7.15 Flat Renderers (`std.render.sprites`, `std.render.shapes`)

Sprites, shapes and lines are drawn by drawing rules written in Cactus (§3.11.1). Each draws an entity at its `DrawnPose` with its own color times `DrawnColor.tint` plus `glow`, through the active flat camera, lower `layer` first and creation order within a layer, and skips it while `visible` is false.

- `sprites.Renderer` (`texture`, `size`, `color`, `visible`, `layer`, `flip_x`, `flip_y`, `frame`, `frame_count`): the top-left corner sits at the position; the quad is `size` times the scale, turned by the rotation about that corner. The texture holds `frame_count` frames of equal width side by side; frame `frame` is shown, wrapped by the count, and a count below 1 counts as 1. `flip_x` and `flip_y` mirror the image. `sprites.Animation` (`fps`, `playing`) advances `Renderer.frame` by `fps` frames per second of `tick` time and keeps the part of a frame between ticks.
- `shapes.Shape` (`type`, `size`, `color`, `visible`, `origin`, `layer`): a `Rectangle`'s point `origin`, from its top-left corner, sits at the position, and it turns about that point; a `Circle` has diameter `size.x`, its center at the position minus `origin`, does not turn, and becomes an ellipse when the scale's axes differ.
- `shapes.Line` (`end`, `width`, `color`, `visible`, `layer`): a segment `width` wide from the drawn position to the world point `end`. Lines draw after shapes, in the same layer.
- The rules are `DrawSprites`, `DrawShapes` and `DrawLines`. A game that wants another look copies one into its own module and changes the fragment handler; `sprites.frame_uv`, `picture.box_corner` and `picture.drawn` keep the copy short.

## 8. Deferred and Migration Notes

### 8.1 Deferred Features

The following are deferred from the current profile:

- `view`
- `interface`
- core-language `view`/`panel`/`button`/recursive-layout/reduction/`Top(1)` retained-tree syntax — Standard UI (§7.4) covers this need as an ordinary stdlib capability (entities, traits, `std.query` hierarchy queries) instead, so this now specifically excludes new *core-language keywords* for UI, not UI as a capability
- keyboard/gamepad focus, text entry, scrolling/virtualized lists, themes, data binding, accessibility, and general style inheritance for Standard UI (§7.4.3)

### 8.2 Legacy Syntax to Migrate Away From

The following older forms are not normative in the current profile:

- `apply:` / `config:` archetype syntax
- `enable` / `disable` as the documented runtime trait mutation model
- parenthesized `emit Event(...)` as the main documented event form
- flat `spawn Foo(...)` override syntax as the main documented spawn form
- positional struct construction such as `Squad(other, 3)` (now a compile error; name each field)
- parameterized handler forms such as `on tick(dt: float):`
- handlerless extern rules or extern filters treated as implicit reads
- relying on lifecycle names or renderer names to select a runtime hook

Prefer:

- nested trait blocks in `entity`, `template`, and `spawn`
- `emit EventName:` with payload block syntax
- explicit `extern event` roots and `phase` declarations
- `on tick:` / `tick.dt` where `tick` resolves to a declared phase
- explicit extern handler contracts
- rule-level `after:` / `before:` for same-trigger ordering between rules, and handler-level `after:` for exact handler dependencies
- a `pub group` and `after:` / `before:` on the group name, rather than another module's rule names, for ordering against a module's internals
- `add` / `remove`

### 8.3 Example Hygiene

Maintained examples should avoid placeholder-only syntax and stale migration comments. If an example relies on a backend helper, it should present that helper as a backend/runtime concern rather than as an unfinished core-language feature.
