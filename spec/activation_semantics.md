# Activation Semantics

A small mathematical model of one Cactus activation. It explains how handlers run,
how values and membership are read, how events are delivered, and how structural
commands commit. It also states what can be argued about this model, and under which
assumptions.

## 0. Status and authority

This document is an explanatory companion. It does not define the language. The
normative sources are:

| Topic | Normative source |
|---|---|
| Correctness properties, timing guarantees, clocks | `openspec/specs/language-philosophy/spec.md` |
| Grammar and execution model | `spec/cactus_dsl_spec.md` §4.4, §4.7, §5 |
| Handler contracts, write kinds, effect use | `openspec/specs/handler-contracts/spec.md` |
| Schedule edges, conflicts, delivery graph, generations | `openspec/specs/handler-execution-graph/spec.md` |
| Phases, cadence, commit boundary | `openspec/specs/phase-activation-model/spec.md` |
| Targeted delivery | `openspec/specs/targeted-event-delivery/spec.md` |
| Lifecycle triggers and commit rounds | `openspec/specs/dsl-trait-lifecycle-triggers/spec.md` |
| `set` patches | `openspec/specs/dsl-deferred-set/spec.md` |
| Numbers, exact accumulation | `openspec/specs/dsl-numeric-semantics/spec.md` |
| Entity handles | `openspec/specs/dsl-entity-id-total-semantics/spec.md` |
| Reachable archetypes, spawn order | `openspec/specs/archetype-reachability/spec.md` |
| Pair domains, binding access | `openspec/specs/dsl-pair-relations/spec.md` |
| `where:`, `when:`, clause stages | `openspec/specs/dsl-where-clause/spec.md`, `dsl-when-clause`, `expression-staging` |
| `order by:`, `limit:`, `reduce:`, `repeat:` | `openspec/specs/dsl-rule-order-by/spec.md`, `dsl-rule-limit`, `dsl-rule-reduce`, `dsl-rule-repeat` |
| Relations, row bindings, derived relations | `openspec/specs/dsl-relations/spec.md` |
| Kept traits and relations, keep depths | `openspec/specs/dsl-rule-keep/spec.md`, `dsl-relations` |
| Projected traits | `openspec/specs/dsl-projected-traits/spec.md`, `spec/cactus_dsl_spec.md` §3.16, §4.1.1 |
| States and their variants | `openspec/specs/dsl-exclusive-states/spec.md` |
| `match` | `openspec/specs/dsl-trait-pattern-match/spec.md`, `dsl-exclusive-states` |
| Ranged `let` fields | `openspec/specs/dsl-ranged-let-fields/spec.md` |

Each rule below names its source. When this text and a normative source disagree,
the normative source wins, and the disagreement is listed in §10. When the
implementation disagrees with a normative source, both are cited in §10; this
document does not pick the implementation's meaning.

**Impact.** Syntax impact: none. Semantic impact: none. Direct authoring concision
benefit: none. The model prepares compiler-derived guarantees and optimizations; it
adds no author obligation.

**Evidence labels.** Each claim carries one of these labels.

- **Model**: argued in this document inside the abstract model. Nothing here is
  machine-checked.
- **Open**: a condition the model needs, which the compiler, the runtime or a native
  function is assumed, not shown, to provide.
- **Tested**: behavior of the cpp-entt backend checked by a named test in the tree.
- **Code**: read from the current source; no test checks it directly.
- **Probe**: a scratch program compiled and run on the current tree while writing
  this document. Probes are not committed tests; each is reproducible from the
  program text in §8 or §10.

## 1. Fragment

The propositions in §7 hold only for programs whose activations use this fragment.
Excluding a construct restricts the propositions, not the language.

**Included.**

- Rules with a selectionless domain, a unary domain (`each:`, `without:`) or a pair
  domain (`pairs:` with two entity bindings, each with required traits and an optional
  `without:`), and their `when:` and `where:` guards (`dsl-pair-relations`,
  `dsl-where-clause`, `dsl-when-clause`).
- On unary and pair rules: `order by:` (`dsl-rule-order-by`); `limit:`, global or per
  one or two entity bindings (`dsl-rule-limit`); `reduce:`, global or `per` an entity
  binding, with `count`, `sum`, `product`, `min`, `max`, `any` and `best`
  (`dsl-rule-reduce`). `repeat: N` on a rule (`dsl-rule-repeat`).
- Triggers: phases, ordinary events (broadcast and targeted), host `extern` events,
  `load` and `unload`, `on added T` and `on removed T` on durable traits.
- Statements: `let`, field assignment (`=`, `+=`, `-=`, other compound forms), `if`,
  bounded `for x in list` and `for i in range(begin, end, step)`
  (`dsl-bounded-foreach`), `return`, `emit` with or without `to`, `spawn` of a
  template with or without template arguments, children and child overrides
  (`dsl-hierarchical-entity-templates`), `destroy`, which takes the target's
  descendants with it (`stdlib-hierarchical-transforms`: "stdlib extern rules delete
  descendants recursively"), `add`, including `add Parent` (`hierarchy-forest`:
  "Reparenting is a commit command that never forms a cycle"), `remove`, `set`. A
  field assignment through a pair binding is in the fragment where the program makes
  that binding writable (S4).
- Expressions: literals, locals, field reads through aliases, through entity names and
  through pair bindings (`b[T].f`), arithmetic, comparison, logic, `exists`, calls to
  user `func`s, calls to `extern func`s (as effect calls, §3.4), and `std.text.format`
  over `int`, `float`, `bool` and `string` values (`stdlib-text`); the conversions
  `float` and `duration`; `world_position` of `std.transform.flat` and
  `std.transform.volume`, a field read that gives zero for an entity without the trait
  (`stdlib-hierarchical-transforms`); `older` of `std.core`, `ord(a) < ord(b)` over the
  two bindings of a pair rule (`entity-creation-order`); `std.input.axis` and `std.input.mouse_position`,
  which read host state (DSL spec §8).
- `single` traits (`dsl-singleton-traits`: "A second carrier is a fault"), and `+=` and
  `-=` into clamped fields (`dsl-clamped-fields`: "Accumulation is projected once per
  activation").
- Archetypes: entity and template bodies with template uses (`dsl-templates`), template
  parameters and `children:` nodes; the compiler composes them into one archetype per
  node before the rules here apply. The `Parent` trait of `std.core`, whose `parent`
  field is `let`, so it changes only when `Parent` is added (`hierarchy-forest`: "The
  hierarchy is a forest").
- Relations (`dsl-relations`): stored relations with `add R(x, y)` and
  `remove R(x, y)`, `_` included; `R(x, y)` tests in `where:` and `when:`; unary row
  domains (`each: R as r`) and one or two row bindings in `pairs:`, read through
  `r.from`, `r.to`, `r.f` and `r.from[F].g`; direct endpoint limit keys
  (`dsl-rule-limit`); and the derived relations `closure`, `shortest` and `components`.
- `keep` in every form, on traits and on relations (`dsl-rule-keep`, `dsl-relations`),
  with its depths (`dsl-rule-keep`: "Dependent keep rules read the current
  activation"). A keep run is a derived form: R2k translates it into commands.
- Host edits (§5): a word of `set` of a `var` field, `add T`, `remove T`, `add R` and
  `remove R` on a stored relation, within `Legal(P)` (§7.6)
  (`dsl-trait-lifecycle-triggers`: "A host edit fires triggers like a rule's commands").

- Projected traits: `project T` with or without `to` and a block, reads and membership
  tests of `T` (`dsl-projected-traits`: "Projected trait values are coalesced, not
  accumulated"; DSL spec §3.16, §4.1.1).
- World-neutral steps: drawing rules, whose stage bodies compile to GLSL (DSL spec
  §3.11.1), and `extern rule` handlers whose contract has no `writes`, `projects`,
  `emits` or commands (`handler-contracts`).
- The `extern rule` handlers with a definition in §6.9: `TransformPropagation` of
  `std.transform.flat` and `std.transform.volume` (`stdlib-hierarchical-transforms`) and
  `std.camera.viewport.MeasureScreen`, which reads the screen size from host state (DSL
  spec §8).
- States (`state S:` with variants `S.V`, `final` ones included): slot and variant filters,
  `add S.V`, `remove S`, `set S.V on e`, lifecycle triggers and declared arrows
  (`dsl-exclusive-states`: "Add swaps the variant", "Removing a state", "Final variants
  are never left").
- `match`: on an `entity_id` with trait arms (`dsl-trait-pattern-match`: "`match
  entity_id:` statement with trait pattern arms"), on a value ("Statement-level value
  match"), as a statement and as an expression, and on a state (`dsl-exclusive-states`:
  "State match").
- Ranged `let` fields and their container traits (`dsl-ranged-let-fields`: "A ranged value
  is checked when its trait value is made"; for kept traits, `dsl-rule-keep`: "A kept value
  out of range leaves its recipient unchanged").
- The alias of a lifecycle trigger, `on added T as t` and `on removed T as t`
  (`dsl-trait-lifecycle-triggers`).
- Asset handles as values: an asset constant, copy, store, `==` and `!=`
  (`reference-interpreter`: "Asset values are references to declarations").

**Excluded from the propositions.** The `first_hit` reducer; `on lost`; dimensioned
traits; `std.ui.stacking_order` and the collider queries of `std.physics.flat`; the scene `load`
statement; persistence save and restore; every other `extern rule` handler, such as
`std.physics.volume.FollowBodies` and `std.render.models.ModelAnimation`; `extern func`s
with no reference implementation; cell bindings and required links; `std.text.format` of an `entity_id` or an asset handle, whose text is a raw
backend handle that `π` (§3.6) never relates.

An excluded `extern rule` handler could be added as a step whose effect is any
terminating function that respects its declared contract. That needs the assumption that
native code respects its contract. The model makes this assumption only for the
world-neutral handlers (N1, §7.7).

**Phases.** Phase cadence (accumulator, `rate:`, catch-up, `alpha`) is outside the model.
The model receives activation requests, each with a clock (§3.3). A periodic phase's
`rate:` field is read between activations, from committed state, so it is no handler
access. No proposition here covers the whole frame scheduler.

## 2. Notation

- `⟨a, b, …⟩` is a sequence, `·` concatenates, `ε` is empty.
- `⦃…⦄` is a finite multiset, `⊎` is multiset union.
- `f[x ↦ v]` is `f` with `x` mapped to `v`.
- `rnd(x)` rounds an exact value to binary32 once, with the edge rules of a float
  `sum` reduction (`dsl-numeric-semantics`: "Float accumulation into one field is
  exact").

**Static program data.** The compiler computes these; the model takes them as given.

- `𝓗` is the finite set of reachable handlers. Each `h ∈ 𝓗` has a trigger `trig(h)`,
  a domain `dom(h)` (selectionless; unary, with required traits `P` and excluded traits
  `N`; or pair, with bindings `A = (P_A, N_A)` and `B = (P_B, N_B)`), guards, the
  clauses of its rule (`order by:`, `limit:`, `reduce:`, `repeat:`), a body and a
  contract `C(h)` (reads, writes with write kinds, emits, commands, effect uses).
- For a binding `X = (P_X, N_X)`, `mem(X) = { e ∈ L : P_X ⊆ M(e), N_X ∩ M(e) = ∅ }`.
- A *dispatch set* is a set of handlers started together: the phase handlers of an
  activation, the consumers of one occurrence, or the lifecycle consumers of one
  delivery. For a dispatch set `D`, `≺_D` is the transitive closure of the schedule
  edges between members of `D`.
- The *delivery graph* `G_D` has an edge `p → c` when `p` may emit an event `c`
  consumes (event edge), or when `p` may add or remove a trait `c` watches with
  `on added` / `on removed` (lifecycle edge). An edge is *delayed* when `p` and `c` lie
  in one strongly connected component that contains a cycle; otherwise it is
  *immediate*.
- `ht(h)` is the height of `h` in the immediate edges: `ht(h) = 1 + max ht(c)` over
  immediate edges `h → c`, and `1` when there is none.

Schedule edges and delivery edges are different relations. Schedule edges order
handlers inside one dispatch set; they must be acyclic. Delivery edges say which
handlers an occurrence reaches and whether it reaches them now or later; they may be
cyclic. (`handler-execution-graph`: "Producer records do not alter scheduling",
"Every event cycle passes through a delay".)

## 3. State

### 3.1 World

A world is `w = ⟨Iss, L, ord, M, V, Rows, P⟩`.

- `Iss` is the finite set of entity identities ever issued. Identities come from an
  infinite set `Id`. An identity is never issued twice (`dsl-entity-id-total-semantics`:
  "A stale handle stays stale for the life of its world").
- `L ⊆ Iss` is the set of live entities. A handle `e` is *stale* when `e ∉ L`.
- `ord` maps each identity that ever became live to its creation ordinal. It is
  injective, and a later creation gets a larger ordinal.
- `M(e)` is the set of durable traits that live entity `e` carries.
- `V(e, T, f)` is the value of field `f` of trait `T` on `e`, defined when `T ∈ M(e)`.
  A vector field is treated as one cell per component where accumulation needs it.

A *cell* is a triple `(e, T, f)`.

`Rows(R)`, for each stored or kept relation `R`, is a finite sequence of rows
`(a, b, vals)` with no two rows on one pair `(a, b)`. A row's *position* is its index in
the sequence. Every row's ends are live and carry `R`'s end traits (`dsl-relations`: "A
row is identified by its pair of ends", "A row lives only while both ends are valid").
`Rows` is part of `w`, and `π` (§3.6) maps it like every other identity. A derived
relation `N` is not stored: `der(N, w)` is the function of `Rows` and `M` that R2d
gives.

**Projected traits.** The traits split into durable traits `𝒯_d` and projected traits
`𝒯_p`: those some reachable handler projects. No trait is in both (DSL spec §4.1.1,
"One definition per projected trait"). `M` and `V` hold durable traits only. For
`T ∈ 𝒯_p`, let `Rec(T)` be the total records of `T`, with a value for every field,
`d_T ∈ Rec(T)` the record of field defaults, and `Part(T)` the partial records. Then

`P : 𝒯_p → (Id ⇀ Rec(T))`

is one finite table per projected trait. A membership test or field read of `T ∈ 𝒯_p`
looks in `P_T`, one of `T ∈ 𝒯_d` in `M` and `V`; below, `T ∈ M(e)` and `V(e, T, f)` stand
for both. `phase(T)` is the one phase that produces `T`.

For records or partial records, the *override* `x ⊲ s` takes the fields of `s` where `s`
has them, and those of `x` elsewhere. `(Part(T), ⊲, ∅)` is a monoid, with
`s ⊲ t ⊲ s = t ⊲ s`. The operations on one key `e` of `P_T`, with `⊥` for "no entry":

| Operation | Effect at `e` | When (DSL spec §4.1.1) |
|---|---|---|
| `clear` | `⊥` | the initial world, a restore, the start of an activation of `phase(T)` (§5) |
| `p_s`, `s ∈ Part(T)` | `x ↦ (x = ⊥ ? d_T : x) ⊲ s` | `project T to e: s` with `e ∈ L` (R3) |
| `drop` | `⊥` | the destruction of `e` takes effect (R8) |

Every other step is the identity on `P`, a frame boundary and a skipped repetition of a
periodic phase included. `project T` to `e ∉ L` is the identity too. `project` differs
from `add` here: `add T` replaces a carried `T` whole, and `p_s` keeps the fields `s`
does not name (`dsl-projected-traits`: "Projected trait values are coalesced, not
accumulated").

**States.** For a state `S` with variants `Var(S)` and final variants
`Fin(S) ⊆ Var(S)`, the slot of one live entity is an element of

`Σ_S = {⊥} ⊎ ⨄_{V ∈ Var(S)} ({V} × Rec(V))`.

`⊥` means that the entity does not carry `S`; `(V, ν)` with `V ∈ Fin(S)` is *final*. `M`
and `V` read the slot: `S ∈ M(e)` when it is not `⊥`, and `S.V ∈ M(e)`, with values `ν`,
when it is `(V, ν)`. So a state is no second store beside `M`; §7.8 states its laws.

The *parent* of a live `e` is `par(e) = V(e, Parent, parent)` when `Parent ∈ M(e)` and
that value is live; otherwise `e` is a *root*. A stale `parent` value makes `e` a root
that still carries `Parent` (`hierarchy-forest`). The *descendants* `desc(e)` are the
live entities from which following `par` reaches `e` in one or more steps. §7.1 shows
that `par` never forms a cycle, so `desc(e)` is finite and never contains `e`.

### 3.2 Pending accumulation

`A` maps each cell to a finite multiset of exact deltas. Outside an activation `A` is
empty everywhere. Only Accum writes to `float`, `vec2` and `vec3` fields, and to
clamped fields of any type, add to `A` (§6.4).

### 3.3 Clocks and delayed occurrences

The clocks are the phases and one host clock. Every activation has one clock
(`language-philosophy`: "Delayed occurrences belong to the producing clock").

An *occurrence* is `o = ⟨ev, rcp, src⟩`: its payload `ev` (an event value, or a
lifecycle trigger `added T` / `removed T` with its snapshot), its recipient `rcp`
(an identity, or `⊥` for a broadcast), and its source `src` (the producing handler,
or a host, boundary or arrival source).

A *queue entry* is a pair `(o, C)` of an occurrence and the set `C ⊆ 𝓗` of consumers
it may still reach.

`Δ(κ)` is the sequence of delayed entries for clock `κ`. `R` is the sequence of host
events and host edits waiting for the next host drain, in the order the host submitted
them. Both survive between activations.

### 3.4 Effects

`η` is abstract effect-domain state, and `τ` is the trace of effect calls. Each record
is `⟨h, d, op, args, resp⟩`: handler, domain, operation, arguments, response.

**Host contract (Open).** A call that only observes domain `d` does not change `η`,
and its response depends only on `η` and its arguments. A call that acts on `d` changes
`η` and returns a response, both determined by `η` and its arguments. Every native
call terminates. Inputs from outside the program, such as device state, enter only
through `η` between activations and through host events and host edits in `R`.

**Host state read by the fragment.** The host sets the input state and the screen size
`screen ∈ vec2` between activations. Neither changes during one, so every read in one
activation returns the same value.

### 3.5 Activation state

During an activation the configuration also holds `Γ = ⟨κ, r, Q, K, X⟩`.

- `κ` is the clock and `r` the commit round, starting at `0`.
- `Q` is the cascade queue: a sequence of queue entries, first in first out.
- `K` is the command list: a sequence of `(command, producer)` pairs.
- `X` is the execution state: the occurrence being delivered (none for phase
  handlers), the dispatch set in progress and the handlers of it still to run; for the
  running pass, its row sequence, cursor, local bindings and the statement
  continuation.

There is no separate membership snapshot. No rule changes `L`, `M` or `Rows` inside a
round (§6.6), so durable membership and rows read from `w` during a round are the round's
snapshot. `project` changes `P` at once, so a pass fixes its candidate rows when it
starts (R2). Field values are not frozen: reads see the latest write (§6.3).

The full configuration is `⟨w, A, Δ, R, η, τ, Γ⟩`.

### 3.6 Observation and equivalence

Two configurations are *equivalent*, written `c₁ ≈ c₂`, when there is a bijection `π`
on identities that fixes every identity issued before the activation and maps the
identities issued during it onto each other, such that:

- `π(w₁) = w₂` and `π(Δ₁) = Δ₂`, with every `A` empty (both are at an activation
  boundary);
- `η₁ = η₂`;
- for each domain `d`, the records of `τ₁` and `π(τ₂)` on `d` are equal up to swapping
  adjacent records that both only observe `d`.

`≈_ord` is `≈` with the extra demand that `π` preserves `ord`. Creation order is part
of the world that later activations observe through creation-ordered passes, so
`≈_ord` is the default observation. The coarser `≈` is enough only for spawns whose
relative order no pass can observe; the compiler's spawn-order check
(`archetype-reachability`: "Observable spawn order must be defined") is the
obligation that licenses it (Open).

**Assets.** Let `𝒜` be the program's `asset` declarations. An asset value is in
`𝒜 + {none}`: a reference to its declaration, or the empty handle. The backend writes `a`
as the number `ν(a)`, with `ν(none) = 0` and `𝒜` numbered from 1 in declaration order.
`π` applies `ν⁻¹` to every asset field of a backend run, so numbers are never compared
(A1, §7.7).

Raw backend handle values are never compared: only `π` relates identities across two
runs. A delayed entry is part of the observation, because it changes a later
activation.

## 4. Static assumptions used by the rules

These describe the compiler data the rules consume. Each is labeled.

- **S1 (Model).** The immediate edges of `G_D` form a DAG. Removing every edge inside a
  strongly connected component leaves only edges between components, and the
  component graph of any directed graph is acyclic. Tested: `test_delivery_cycles`
  ("an acyclic program has no delayed edge", "a two-handler event cycle delays both
  edges").
- **S2 (Tested, partly Open).** Contracts are sound: every field a handler's execution
  reads or writes, every event it emits, every command it issues and every effect it
  uses is in its contract with the right kind. For stdlib natives that observe `world`,
  each call adds the fields of its read summary to the caller's contract (§10 F2,
  resolved). Generated code: Tested by the contract audit (`handler-contracts`:
  "Contracts are audited against real accesses"), which checks each field read and
  write with its kind, emit, command and effect use against the contract, and every
  component access at trait level. Natives: Tested at trait level, since the audit
  checks each trait a native touches against its summary, and
  `ContractAuditNativeCoverageTests` fails when a summarized native never ran under the
  audit. Open: that a native reads only the summarized fields of a listed trait, which
  is checked by review; and accesses in programs outside the audited set.
- **S3 (Code).** A spawn is recorded as adding the traits of every node of its
  template's tree, `Parent` included for each child node (`delivery_cycles.cpp`:
  `template_trait_lookup`). A spawn whose template the compiler cannot resolve is
  recorded as adding every watched trait, so the lifecycle edges cover it
  (`build_lifecycle_flows`).
- **S4 (Tested).** A handler writes through a pair binding only when the binding is
  writable: named by a `limit:` part whose count is the constant `1`, or retained by
  `reduce per`. Then each value of that binding owns at most one row of the pass that
  runs. Every other binding is read-only (`dsl-pair-relations`: "Pair-bound durable
  trait access is read-only"; `dsl-rule-limit`: "A per-binding limit of
  statically-provable one is recognized"; `dsl-rule-reduce`: "Reduction scope and
  deterministic pipeline"). Tested: `test_semantic` "assignment through a pair trait
  path is rejected as read-only", "literal one is provably one",
  `test_pairs_limit_headless_behavior`.
- **S5 (Tested).** Clause expressions (`where:`, `when:`, sort keys, limit counts,
  reducer inputs) are pure and read no effect domain (`dsl-where-clause`: "`where:`
  predicates SHALL be pure"). A `min` or `max` reducer has a default, or is read
  only by a keep clause whose recipients are groups with at least one row, so no read
  sees an empty group (`dsl-rule-reduce`: "Typed reduction clauses"). Tested:
  `test_semantic` "impure order by sort key is rejected", "impure limit count is
  rejected"; `test_semantic_reduce` "a global min or max always needs a default".
- **S6 (Tested).** In a rule with `limit:`, a `where:` predicate or limit count that
  reads a field the handler writes reads it, and every handler write of it goes,
  through the row's own entity: the unary row, or one writable pair binding
  (`dsl-rule-limit`: "A limited pass's filters can't see its own writes"; §10 F8).
  Tested: `test_semantic` "[limit-own-writes]".

## 5. Activation requests

An activation starts from one request. The request fixes the clock and the first
dispatch set `D₀`.

| Request | Clock | `D₀` and initial queue |
|---|---|---|
| Phase `φ` activation | `φ` | handlers with trigger `φ`; then the delayed entries of `φ` (§6.8) |
| Host event `e` from `R` that no phase claims | host | consumers of `e`, broadcast |
| `load` / `unload` boundary | host | consumers of `load` / `unload` |
| Startup arrival | host | `D₀ = ∅`; `Q` holds `added T` for every placed entity and watched trait it carries, in creation order, then canonical trait order |
| Host-delayed entry `(o, C)` | host | after the check of §6.5, the passes of `C` for `o` |
| Host edit `H` from `R` | host | `D₀ = ∅`, `Q = ε`; `K` is `H`'s commands in the given order, with the host as producer |

Sources: `phase-activation-model` ("Activation commit boundary"),
`dsl-trait-lifecycle-triggers` ("Load-time entities fire added before load"),
`language-philosophy` ("Delayed occurrences belong to the producing clock"), DSL spec
§5.2; for host edits, `dsl-trait-lifecycle-triggers` ("A host edit fires triggers like a
rule's commands"). When a phase `φ` activation starts, a repetition of a periodic phase included, it first
clears `P_T` for each `T` with `phase(T) = φ`, before `D₀` runs (DSL spec §4.1.1).
A host edit names its targets by identity, like a handler's commands.
The host is a source with only immediate edges (R6), so every change a host edit makes is
delivered in its own activation. §7.6 states what a host edit may contain.

## 6. Transition rules

Each rule is a step of the configuration. Where the normative text leaves a choice
open, the rule says so and names the finding.

### 6.1 Dispatch

**R1. Run a dispatch set.** Given a dispatch set `D` and an occurrence `o` (or none,
for phase handlers), repeatedly pick a handler `h ∈ D` not yet run whose
`≺_D`-predecessors in `D` have all run, and run its pass (R2). The set ends when every
member has run.

The pick is a free choice. Every sequence it can produce is a *linearization* of
`(D, ≺_D)`. Source: `handler-execution-graph` ("An activation denotes a trace"). The
cpp-entt backend picks the stable topological order (Code), and a test harness can
pick seeded random linearizations (Tested: `test_linearization_sample_headless_behavior`,
`test_linearization_commuting_headless_behavior`).

### 6.2 Passes

**R2. Run a pass.** A pass of `h` for occurrence `o` (or none, for a phase) runs the
steps below. The candidate rows are fixed when it starts: `L` and `M` do not change
during it (§3.5), and an entry the pass itself projects adds and removes no row of it
(DSL spec §3.16); field values change as rows run (R3). The rules of a tree walk are the
exception: R2w runs them.

1. **Gate.** Evaluate `when:` once. When it is false, the pass runs no row
   (`dsl-when-clause`: "`when:` evaluates once per pass"; §10 F7).
2. **Candidates.** The candidate rows, in domain order:
   - selectionless `h`: one row with no current entity;
   - unary `h`, `o` absent or broadcast: every `e ∈ L` with `P ⊆ M(e)` and
     `N ∩ M(e) = ∅`, in increasing `ord`;
   - unary `h`, `o` targeted at `e`: the one row `e` when `e ∈ L` and it matches, and no
     row otherwise;
   - lifecycle `h` for `added T` (`removed T`) on `e`: the one row `e` when it matches and
     `T ∈ M(e)` (`T ∉ M(e)`), and no row otherwise;
   - pair `h`, `o` absent or broadcast: every tuple `(a, b)` with `a ∈ mem(A)` and
     `b ∈ mem(B)`, self-tuples included, ordered by `ord(a)`, then `ord(b)`
     (left-binding-major);
   - pair `h`, `o` targeted at `e`: those tuples with `a = e` or `b = e`, in the same
     order. A pair rule has no lifecycle trigger.
   - a row binding of a stored or kept `R` ranges over `Rows(R)` in position order; of a
     derived `N`, over `der(N, w)` ordered by `ord` of `from`, then of `to`
     (`dsl-relations`: "Relation rows as rule bindings"). A unary row `h` has one row per
     relation row. A pair `h` with a row binding takes the directed product of its two
     bindings' sequences, left-binding-major, as above. A row binding has no recipient,
     so a targeted occurrence selects no tuple of a pair with two row bindings
     ("Joined row passes preserve order and activation timing").

   A global reduction ignores a target and takes the whole domain; `reduce per X:`
   targeted at `e` keeps only the candidates whose `X` is `e` (`dsl-rule-reduce`:
   "Reduced rule placement and triggers").
3. **Shape.** A pass is *eager* when its rule has `limit:` or `reduce:`, and *plain*
   otherwise.
4. **Plain pass.** With `order by:`, evaluate the sort keys of every candidate before
   the first row runs and sort the candidates stably by them (R2c). Then, for each row
   in turn, evaluate `where:`; when it holds, run the row (R3). `where:` reads live
   values, so it sees what earlier rows of the pass wrote (`dsl-where-clause`:
   "Predicate whose input the pass writes sees live values").
5. **Eager pass.** Before any row runs:
   1. evaluate `where:` for every candidate and keep those for which it holds. With
      `reduce per X:`, a predicate whose binding reads all root at `X` removes a group,
      not a row (`dsl-rule-reduce`: "`where:` splits into group and row filters");
   2. with `reduce:`, fold the kept rows into aggregate rows (R2a): one row without
      `per`; with `reduce per X:`, one row per `g ∈ mem(X)` that passes the group
      filters, in increasing `ord(g)`, even when no row was kept for `g`;
   3. with `order by:`, evaluate the sort keys of every remaining row and sort stably
      (R2c);
   4. with `limit:`, select rows (R2b).

   Then run each remaining row in order (R3), without evaluating `where:` again. An
   aggregate row binds `g` to `X` and each aggregate to its name; the other binding is
   not in scope. Sources: `dsl-rule-reduce` ("Reduction scope and deterministic
   pipeline"), `dsl-rule-limit` ("Limit selection is deterministic"),
   `expression-staging` ("An expression is lifted only when the pass can't change its
   inputs").
6. **Repeat.** With `repeat: N`, steps 1 to 5 run `N` times in this pass. Each time
   starts from the field values the previous time left; membership is the same, since
   a repeating rule issues no command (`dsl-rule-repeat`: "A repeating rule has one
   meaning per pass").

By S6, in a pass with `limit:`, evaluating `where:` at the start of each row instead
gives the same rows (§7.3). A reduced pass is eager by its meaning: all aggregates come
from one snapshot before any handler runs, so a handler's write never changes an
aggregate of its own pass.

**R2a. Fold.** The kept rows of a group fold in candidate order. Every input is read
before the first row runs.

| Reducer | Result over the group's rows | Empty group |
|---|---|---|
| `count()`, `count(X)` | number of rows, as `int` | `0` |
| `sum(e)` | `int`: wrapping sum; `float`: `rnd` of the exact sum, with the edge rules of `dsl-rule-reduce`; `vec2`, `vec3`, `color`: per component | `0`, zero vector, `#00000000` |
| `product(e)` | `int`: wrapping product; `float` and `color`: binary32 products folded left to right in row order, per channel for `color` | `1`, `1.0`, `#FFFFFFFF`, or the default |
| `min(e)`, `max(e)` | least or greatest value; NaN when any input is NaN | the default (S5) |
| `any(e)` | `true` when `e` holds on some row | `false` |
| `best(Y, by = k)` | `Y` of the row with the greatest `k`; the first such row in fold order on ties; rows whose `k` is NaN are skipped | a stale `entity_id` |

**R2b. Limit.** A global `limit: n` keeps the first `n` rows. A `limit:` with parts
`n₁ per X₁` (and `n₂ per X₂`) walks the rows in order and keeps a row when, for every
part, fewer than `nᵢ` kept rows share its `Xᵢ` value; a skipped row uses no capacity.
A count `nᵢ` is a constant, or is read from the fields of each distinct `Xᵢ` value
before the first row runs. A count at or below `0` keeps nothing (`dsl-rule-limit`:
"Two-sided limit selects a greedy matching", "Limit count expressions are pure and
scoped to available bindings"). A part keyed by a direct row endpoint, `n per r.from`
or `n per r.to`, takes that endpoint's entity as its `Xᵢ` value.

**R2d. Relation reads.** `R(x, y)` is true when `Rows(R)`, or `der(R, w)` for a derived
`R`, holds the pair `(x, y)`; `_` matches any entity. It reads `w`, which no rule changes
inside a round, so it sees the rows as of the start of the pass ("Relation tests in
`where:`"). For `N` derived from `R` whose ends name trait `E`, with `E`-carriers
`C = { e ∈ L : E ∈ M(e) }` and the links `(a, b)` of `R`'s rows:

- `closure(R)`: `(a, b)` for `a, b ∈ C` when a chain of links leads from `a` to `b`, the
  empty chain included ("Closure rows are reachability");
- `shortest(R, by = f)`: `(a, b)` for `b ≠ a` when some chain from `a` to `b` has exact
  cost at most `2147483647`, where a link costs `max(f, 0)`, with `distance` the least
  such cost and `next` the second entity of a least-cost chain, the one of lowest `ord`
  on ties ("Shortest rows carry the first step and the cost");
- `components(R)`: `(m, root)` for every `m ∈ C`, `root` the member of lowest `ord` in
  `m`'s connected group of the links read both ways ("Components map every member to its
  oldest member").

Each is a finite computation over finite sets, so R2d is total (§7.1).

**R2c. Sort.** Rows sort by their keys, the first key first, each `asc` or `desc`, in the
total order of `dsl-rule-order-by`: `false` before `true`, `-0.0` equal to `0.0`, every
NaN equal to every NaN and after every number in both directions. Rows equal on every
key keep their order ("Sort-key order is total and ties break by creation order").

Creation order is the model's order. The backend may use any order where the pass
cannot observe it (DSL spec §4.7; `dsl-rule-order-by`: "Iteration without `order by:`
is creation order where observable"). Sources: `handler-contracts` ("Selectionless
handler cardinality"), `targeted-event-delivery` ("Target routing constrains
relation consumers"), `dsl-trait-lifecycle-triggers` ("Targeted delivery after
commit"), `dsl-pair-relations` ("Pair passes use deterministic membership snapshots",
"Pair relation semantics are directed and finite").

**R2w. Tree walk.** A tree walk is a group of pair rules of one phase that read what the
group projects, each read one `Parent` step away from the rule's target and all in one
direction (DSL spec §3.16). R1 places the group as one step. Let `depth(e)` be the number of
ancestors of `e`. For each depth, increasing when the rules read the parent and decreasing
when they read the children, and for each rule in schedule order, run a pass (R2) whose
target binding ranges over the targets of that depth. The other binding uses the table `P`
at that moment. So a candidate can appear during the walk, but only from an entry of an
earlier depth. `w` and the stored traits do not change during the walk, since a rule of it
only projects.

### 6.3 Row execution and live reads

**R3. Evaluate.** Expressions evaluate by structural induction to one value (§7.1).
Reading cell `x` first applies `flush(x)` (R4) and then returns `V(x)`; a clamped cell
is read without a flush (§6.4). A read through a pair binding, `b[T].f` or an alias of
`b`, reads the cell `(b, T, f)`; a write through a writable binding (S4) writes it. A row binding `r` gives `r.from`,
`r.to` and its row's field values, fixed when the pass started; `r.from[F].g` reads the
cell `(r.from, F, g)`. A read sees the
latest value written to that cell by any earlier step, in this pass or in an earlier
one. Sources: `phase-activation-model` ("Activation commit boundary"), DSL spec §5.3.

Statements run in order:

- **Write.** For `x = e` and for every write of kind Assign, Join or General, apply
  `flush(x)`, evaluate `e`, then set `V(x)`.
- **Accumulate.** For a statement whose write kind is Accum on a `float`, `vec2` or
  `vec3` cell `x`, evaluate `e` to a binary32 value `v` and set
  `A(x) := A(x) ⊎ ⦃v⦄` for `+=`, or `⦃−v⦄` for `-=`. On `int`, set
  `V(x) := V(x) ± v` with wrapping. On a clamped cell of any type, add `±v` to `A(x)`
  with no wrap. The write kind comes from the contract
  (`handler-contracts`: "Field writes carry a write kind"); a `+=` in a handler that
  also reads `x` is General and takes the Write case.
- **Emit.** Evaluate the payload and the target once, form `o = ⟨ev, rcp, h⟩`, and
  apply R6.
- **Spawn.** Pick a fresh identity `i ∉ Iss`, set `Iss := Iss ∪ {i}`, evaluate the
  template arguments `args` and the override values `vals`, append
  `(spawn i Tmpl args vals, h)` to `K`, and bind `i` if the statement names it. `i` is not
  live until commit: `exists(i)` is false in this round (Code: `reserve_entity`).
- **Destroy, add, remove, set.** Evaluate the target and all values once, now, and
  append the command to `K`. Later writes do not change them (`dsl-deferred-set`:
  "`set` values are evaluated when the statement runs").
- **Project.** For `project T to e: s`, evaluate the target and the values of `s` once,
  now, in source order. When `e ∈ L`, apply `p_s` at `e` in `P_T` at once; otherwise do
  nothing (DSL spec §4.1.1; §3.1).
- **Effect call.** Append `⟨h, d, op, args, resp⟩` to `τ` and update `η` by the host
  contract.
- **Match.** Read the subject once, then test the arms in source order and run the first
  that holds, or none. A value arm holds when its pattern equals the subject. On an
  `entity_id` `e`, no arm holds when `e ∉ L`, `_` included; otherwise the arm `T` holds
  when `T ∈ M(e)`, projected traits included. On a state, the arm `V` holds when
  `S.V ∈ M(self)`. `_` holds always. An arm's alias names the live cells of its trait on
  the matched entity, for reads and writes. A `match` expression yields its arm's value
  (`dsl-trait-pattern-match`, `dsl-exclusive-states`: "State match").
- **`if`, `for`, `return`, `let`.** As usual. `for` iterates a finite list value.
  `return` ends the row.

In the pass of a lifecycle occurrence, the alias of `on added T as t` names the live cells
of `T` on the recipient, and that of `on removed T as t` the snapshot of the change (R8).

A user `func` call evaluates its body as an expression with no access to `w`, `A`,
`K`, `Q` or `τ`.

### 6.4 Accumulation flush

**R4. Flush.** `flush(x)`: when `A(x)` is not empty, set
`V(x) := rnd(V(x) + Σ A(x))`, summing exactly, and set `A(x) := ⦃⦄`.

**Clamped cells.** For a cell `x` of a clamped field with bounds `[lo, hi]` (DSL spec
§3.6), let `p(v)` move `v` into `[lo, hi]`, with NaN going to `lo`, or to `hi` when the
field declares no `min`. Every value stored in `V(x)` is `p` of the written value. A read
of `x` does not flush: it returns `p(rnd(V(x) + Σ A(x)))` and leaves `A(x)` unchanged. An
Assign, Join or General write sets `V(x)` to `p` of its value and empties `A(x)`. R7
flushes `x` as `V(x) := p(rnd(V(x) + Σ A(x)))`. So the deltas of one cascade are
projected once, and no read changes the result. The backend stores `p(rnd(V(x) + Σ A(x)))`
at each delta and keeps the exact sum beside it until R7, so a read needs no settle
(Code: `ClampedSums` in `cactus_runtime.hpp`).

R3 flushes a cell before each non-Accum access of that cell. R7 flushes every cell
when a cascade ends, before commands apply. So the deltas between two non-Accum
accesses of one cell, or between such an access and the start of the activation or of
a commit round, are summed exactly and rounded once. This is the normative meaning
(`dsl-numeric-semantics`: "Float accumulation into one field is exact"). The backend
settles a cell just before each non-Accum access of it in a handler body or clause, so
an access that does not run settles nothing. Some accesses have no site of their own:
an extern handler, a projection, a spatial join or reduction, a whole-trait read and a
trait-match arm. For these the backend flushes the whole field when the handler starts
(Code: `AccumulationPlan`), which can round other entities' deltas early.

### 6.5 Delivery

**R5. Deliver one entry.** When the current dispatch set has finished and `Q` is not
empty, remove the first entry `(o, C)` of `Q`.

1. If `o.rcp ≠ ⊥` and `o.rcp ∉ L`, drop the entry. No handler, command or effect runs
   for it (`targeted-event-delivery`: "Targeted delivery obeys total entity
   semantics").
2. If the entry came from a delayed queue and `o` is a lifecycle trigger, drop it
   unless the change still holds: for `added T`, `T ∈ M(o.rcp)`; for `removed T`,
   `T ∉ M(o.rcp)` (`dsl-trait-lifecycle-triggers`: "Lifecycle cycles are delayed").
   The rule's own selection is checked again by R2.
3. Otherwise run the dispatch set `C` for `o` (R1).

**R6. Split an emission.** An occurrence `o` produced while clock `κ` runs splits by
the delivery edges of its source:

```text
Imm(o) = { c consumes o.ev : o.src → c is immediate }
Del(o) = { c consumes o.ev : o.src → c is delayed }
if Imm(o) ≠ ∅:  Q    := Q    · ⟨(o, Imm(o))⟩
if Del(o) ≠ ∅:  Δ(κ) := Δ(κ) · ⟨(o, Del(o))⟩
```

Host, boundary and arrival sources have only immediate edges. One occurrence can reach
an observer off a cycle now and a consumer on the cycle later. Sources:
`handler-execution-graph` ("Every event cycle passes through a delay"), DSL spec §5.3.

**Generations (Model).** `Q` is first in, first out, and a dispatch only appends.
So if every entry of generation `d` is in `Q` before any entry of generation `d + 1`,
that stays true: entries of `d + 1` are appended behind every entry of `d`. The phase
handlers form generation 0; their emissions and the delayed entries form generation 1,
with the delayed entries first (§6.8). This is the order `handler-execution-graph`
requires ("Occurrences are delivered in generations"). Tested:
`test_generations_headless_behavior`, `test_runtime_activation_scheduler` ("delayed
occurrences enter the cascade ahead of the activation's own emissions").

### 6.6 Commit rounds

**R7. End a cascade.** When the dispatch set has finished and `Q = ε`, flush every
cell. If `K = ε` and no keep rule of the activation's phase has depth above `r`, the
activation completes (R9). Otherwise run a commit round (R8).

A keep rule's *depth* is 0 when it depends on no keep rule of its phase, and otherwise
one more than the greatest depth among the keep rules of its phase it depends on (DSL
spec §3.8.6, "Chains settle in one activation"; `dsl-rule-keep`: "Dependent keep rules
read the current activation"). Keep rules of depth 0 are ordinary members of `D₀`.
Keep rules of depth `d ≥ 1` are not in `D₀`; they run in the keep step of commit round
`d` (the round that starts with `r = d − 1`). Host activations have no keep rules.

**R8. Commit round.** Let `w⁻` be the world before the round. Apply the entries of `K`
in order; each acts on the world left by the previous one:

| Command | Effect when its target is live | Stale target |
|---|---|---|
| `spawn i Tmpl args vals` | `L += {i}`, `ord(i)` := next ordinal, `M(i)` := template traits, values from the trait defaults, then the template's values with its parameters bound to `args` or their defaults, then `vals`. Then each `children:` node of the template, in source order, as its own subtree: a fresh identity, the next ordinal, its node's traits and values, `Parent` with `parent` the entity of its parent node, then the spawn's override for that node | n/a |
| `destroy t` | `L −= {t} ∪ desc(t)`, with `desc` taken in the world this command acts on; their traits and values go, and so do their entries in every `P_T` (`drop`) and every row with one of them at an end | no-op |
| `add T to t: vals` | `M(t) += {T}`; `V(t, T, ·) := vals` (replaces a carried `T`). For `T = Parent` with `vals.parent = p`: no-op when `p = t` or `p ∈ desc(t)` | no-op |
| `remove T from t` | when `T ∈ M(t)`: keep the old value as the snapshot, `M(t) −= {T}`; every row with `t` at an end whose end trait is `T` goes | no-op |
| `set T on t: vals` | when `T ∈ M(t)`: overwrite only the named fields | no-op |
| `add S.V to t: vals` | when the slot of `S` on `t` is not final: the slot becomes `(V, vals)`; the values of another variant it held are that variant's snapshot | no-op |
| `remove S from t` | when the slot is `(V, ν)` and not final: it becomes `⊥`, with `ν` as the snapshot of `S.V` | no-op |
| `add R(a, b): vals` | when both ends carry their end traits: replace the fields of the row on `(a, b)` in place, or append a new row at the end of `Rows(R)`; fields `vals` leaves out take their defaults | no-op |
| `remove R(a, b)` | delete every row of `R` that matches, `_` matching any entity | n/a: a stale end matches no row |

**Ranged values.** For a trait `T` with ranged or clamped fields, `ok_T(ν, w)` holds when
each container handle that a range of `T` reads through `ν` is live in `w` and carries its
container trait, each ranged field of `ν` lies in its half-open range, evaluated in
`w`, and the bounds of each clamped field, read from `ν`, do not cross (`b(ν)`). For any
other trait it is always true. `spawn` and `add` act as in the table when
`ok_T(ν, w)` holds for every value `ν` they make, with `w` the world the command acts on
and the children's values included, and are the identity otherwise. `project` (R3) has the
same guard at its statement, on the whole record it would store. At load, each declared
entity is guarded the same way in creation order; one that fails, with its children, never
becomes live, and its handle is stale (`dsl-ranged-let-fields`: "A ranged value is checked
when its trait value is made"). The runtime also reports the fault, which `≈` does not
compare.

**Single traits.** For a `single` trait `T` let `c` be its carrier in `w⁻`, or `⊥`. `stays`
holds when `c ≠ ⊥` and the round neither destroys `c` nor removes `T` from it. Let `g` be
the entity an earlier command of the round gave `T`, or `⊥`. A `spawn` or `add` that gives
`T` to `r`, after its `ok` guard:

- when `stays` and `r = c`, acts as in the table;
- else, when `stays`, or `g ≠ ⊥` and `g ≠ r`, is the identity;
- else acts as in the table, and `g := r`.

A `spawn` gives `T` to the node of its tree that carries `T`; when one of its `single`
traits is refused, the whole tree is. `stays` looks at the whole round, but a `destroy t`
takes `c` only when `c ∈ {t} ∪ desc(t)` in the world that command acts on, so the
`Parent` changes of the round count in order. A `spawn` that a range or a `single` check
may refuse counts as refused here, which can only keep `c`. Without a `single` trait this
rule says nothing. The runtime also reports a refused command as a fault, which `≈` does
not compare.

**Clamped values.** Every value `ν` of a trait with clamped fields that load, `spawn`,
`add`, `project` or a keep run makes is stored as `p(ν)`: `ν` with each clamped field moved
into its bounds by the `p` of §6.4. The bounds are constants or `let` fields of `ν` itself,
so `p` applies once every field of `ν` is set, defaults and overrides included, and
`ok_T(p(ν), w) = ok_T(ν, w)` (`dsl-clamped-fields`).

`set S.V on t` is an ordinary `set`, on a final variant too. `destroy` drops a slot, final
or not. A row whose end trait is `S` survives a swap, and one whose end trait is a variant
goes with that variant.

Sources: DSL spec §4.4 and §5.3, `dsl-deferred-set`, `dsl-entity-id-total-semantics`;
for children, `dsl-hierarchical-entity-templates` ("Hierarchical archetype creation
SHALL create and initialize the parent before its children, then create descendants
in source order recursively"); for the cascade, `stdlib-hierarchical-transforms`
("stdlib extern rules delete descendants recursively"); for `add Parent`,
`hierarchy-forest` ("Reparenting is a commit command that never forms a cycle"); for rows,
`dsl-relations` ("Stored relation commands", "A row lives only while both ends are
valid", "A row is identified by its pair of ends").

A spawned tree is one command: the order of its nodes is preorder, which is also the
order of their first touch for the lifecycle changes below. The root's identity is
reserved when the command is queued, like any spawn; the children get theirs when the
command applies, since no handler can name them before. A no-op `add Parent` touches nothing, so it causes no lifecycle change.
`destroy` removes a set, and destroyed entities fire nothing, so the order in which a
backend releases them is not observable here (Code: `destroy_entity_recursive`,
children before their parent and siblings oldest first; `reparent_would_cycle`).
Declared entities with children are created the same way at load, after the
declared-parent order of `hierarchy-forest` ("Declared entities form a forest and load
parent-first").

Then set `K := ε`, and run the *keep step*: when the activation is of a phase, run
the passes (R2, R3) of its keep rules of depth `r + 1`, one after another in canonical
handler order. They read the world the round just produced, so they see what the keep
rules they depend on kept in this activation. Their commands form the new `K`; a keep
rule queues no event. A keep rule whose `when:` is false runs no row, and its kept
rows stay.

Then compute the round's net lifecycle changes. For each watched trait `T` and each
`e` live after the round:

- `added T` on `e` when `T` was absent before the round (or `e` was spawned in it) and
  `T ∈ M(e)` now;
- `removed T` on `e`, with its snapshot, when `e` was live before, `T ∈ M⁻(e)` and
  `T ∉ M(e)` now.

A destroyed entity fires nothing, and neither does an entity spawned and destroyed in
the round (`dsl-trait-lifecycle-triggers`: "Net-change firing per commit round",
"Destroyed entities fire no lifecycle trigger").

Order the changes by the first command that touched each `(e, T)`, then by the first
touch of `e` inside that command, then removals before additions, then canonical
trait order ("Deterministic delivery order"). For each change form
`o = ⟨added T or removed T, e, S⟩`, where `S` is the set of its causes: the handlers
that issued a command in the round adding `T` to `e` (for an addition) or removing it
(for a removal). Split it by R6, where `S → c` is immediate when some `p ∈ S` has
`p → c` immediate, and delayed when every `p ∈ S` has `p → c` delayed
(`dsl-trait-lifecycle-triggers`: "Lifecycle cycles are delayed"). The split depends on
`S` only, not on the order of `K`. An edge `p → c` is delayed exactly when `p` and `c`
share a delivery cycle, so the backend folds the cycles of `S` into one common cycle, or
none once two differ, and gives that to the route table (Code: `CommonCycle`,
`LifecycleTracker`).

Finally set `r := r + 1`. The deliveries just queued are generation 0 of round `r`;
R5 continues the cascade. Commands that round's handlers issue join the keep step's
commands in `K` and form the next round (`dsl-trait-lifecycle-triggers`: "Lifecycle
cycles are delayed"). A round with no command to apply and no keep step is not run.

Inside one round no rule changes `L` or `M`. This is the precise form of "structural
changes do not alter entity selection within one commit round" (DSL spec §5.3);
see §10 F4. A keep rule of depth `d` therefore can't run in generation 0: the facts it
needs are committed only by round `d`.

Code: `commit_activation` runs the keep step through `ActivationRuntime::keep_rounds`,
which a phase activation sets before its commit; the compiler records the rounds in
`ExecutionGraph::keep_rounds` (`record_keep_rounds`). Tested:
`test_keep_chains_headless_behavior`, `test_runtime_activation_scheduler` ("a keep round
runs after its round applies and before its deliveries").

**R2k. A keep run is a derived form.** A keep rule has no handler. Wherever it runs, in
`D₀` at depth 0 or in a keep step, its pass runs R2 up to its rows (gate, candidates,
`where:`, and `reduce:` with its condition), and then, instead of R3, appends commands
to `K` with the rule as producer. They form one block at the rule's position. With
`v(·)` the clause's field values for a row, and `k` the set of recipients that hold:

| Form | Recipients that hold | Commands, in this order |
|---|---|---|
| `keep T` (unary) | the kept rows | for each `e ∈ mem(dom) ∪ { e ∈ L : T ∈ M(e) }` by increasing `ord`: `add T to e: v(e)` when `e ∈ k`; else `remove T from e` when `T ∈ M(e)` |
| `keep T on b` | members of `b` with at least one kept tuple | the same over `mem(b) ∪` carriers of `T` |
| `keep T on b`, `reduce per b:` | groups with a kept row, or, with `if c`, every group whose `c` holds | the same over the groups `∪` carriers of `T` |
| `keep R(a, b)` | the kept tuples | `add R(a, b): v` for each kept tuple in candidate order; then `remove R(x, y)` for each row of `Rows(R)`, in position order, on a pair no kept tuple gave |
| `keep R(k₁, k₂)` over rows | the distinct output pairs of the kept tuples | `add R` for each pair at its first witness in candidate order; then `remove R` as above |
| `keep R(b, t)`, `reduce per b:` | groups whose `best` winner `t` is live | `add R(b, t): v` per such group by increasing `ord(b)`; then `remove R` as above |

`dsl-rule-keep` ("A keep run is one creation-ordered sequence of commands") and
`dsl-relations` ("A relation keep run is a sequence of row commands") state this
translation. Every fact §7.5 proves about keep runs follows from it and R8; keep adds no
command of its own.

### 6.7 Completion

**R9. Complete.** When `Q = ε` and `K = ε` after the flush of R7, the activation ends.
`A` is empty. `Δ` and `R` carry over. This is an observation point for §3.6.

### 6.8 Delayed delivery

**R10. Phase clock.** In an activation of phase `φ`, after `D₀` has run and before the
first entry of `Q` is delivered, set `Q := Δ(φ) · Q` and `Δ(φ) := ε`. `D₀` itself adds
nothing to `Δ(φ)`: nothing emits a phase, so a phase handler is on no delivery cycle.
Delays produced from then on, including in commit rounds, go to the new `Δ(φ)` and
wait for the next activation of `φ`. A batch with no repetition of a periodic phase leaves `Δ(φ)`
untouched.

**R11. Host clock.** At a host drain, set `Δ' := Δ(host)` and `Δ(host) := ε`. First
process each request of `R`, in order: a host event that roots phases starts their
batches (outside the model, §1), any other host event runs as its own activation, and a
host edit runs as its own activation (§5). Then
run each entry of `Δ'` as its own activation, in order (§5). Delays produced during
the drain go to the new `Δ(host)`, so one drain always ends.

**R12. Teardown.** After the `unload` activation, every `Δ(κ)` is discarded without
running a handler.

Sources: `language-philosophy` ("Delayed occurrences belong to the producing clock"),
DSL spec §5.1 and §5.3. Code: `deliver_delayed_events` (`runtime.hpp`) and
`emit_phase_batch`, `emit_host_clock_entry_points` (`cpp_entt_codegen.cpp`). Tested:
`test_delivery_clocks_headless_behavior`, `test_commit_notify_loop_headless_behavior`.

### 6.9 Steps without a body

A handler of one of these kinds takes its place in R1 like any other, but runs the step
below instead of R2 and R3.

**N. World-neutral step.** A drawing rule, or an `extern rule` handler whose contract has
no `writes`, `projects`, `emits` or commands, is the identity on the configuration except
for `η` and `τ`. A stage body has no world access (DSL spec §3.11.1). For an extern
handler the condition is its contract (`handler-contracts`).

**T. Transform propagation.** For a transform kind with traits `Loc` and `Wor`, let
`D = { e ∈ L : Loc, Wor ∈ M(e) }`. `TransformPropagation` sets `V(e, Wor) := W'(e)` for
each `e ∈ D`, where

- `W'(e) = V(e, Loc)` when `e` is a root (§3.1) or `Wor ∉ M(par(e))`;
- `W'(e) = W*(par(e)) ⊕ V(e, Loc)` otherwise, with `W*(q) = W'(q)` for `q ∈ D` and
  `W*(q) = V(q, Wor)` for `q ∉ D`. So a `Wor` carrier without `Loc` is a fixed root.

`(p, r, k) ⊕ (p', r', k') = (p + p', r ∘ r', k * k')`, per axis, where `∘` is `+` for the
flat kind and `compose` for the volume kind. `par` is acyclic (§7.1), so `W'` is defined by
recursion on depth. Source: `stdlib-hierarchical-transforms`; the extern rule's comments in
`stdlib/std/transform`.

**S. Screen measure.** `MeasureScreen` sets `V(e, ScreenSize, size) := screen` (§3.4) for
each live carrier `e` of `ScreenSize`.

## 7. Propositions

### 7.1 Total primitive evaluation

**Domain.** Expressions and statements of the fragment, and the steps of a pass (R2).

**Assumptions.**

- (A1) Primitive numeric operations are the total functions of
  `dsl-numeric-semantics`: wrapping `int`, floor division with its zero rule, IEEE-754
  binary32 with one rounding per operation, and total float-to-int conversion.
- (A2) User `func`s are pure, and their call graph has no cycle. Code: the analyzer
  rejects any call path from a `func` back to itself inside a module
  (`check_no_recursion`). No call cycle crosses modules (Model): a call from a `func`
  in module A to one in module B needs A to import B, directly or through an alias,
  because a call names its callee and the type syntax has no function type, so a
  function is never a value. `module-resolver` rejects import cycles ("Circular
  dependency detection"), so a call cycle across modules would need an import cycle.
- (A3) Native calls terminate and return a value of their declared type (host
  contract, §3.4).
- (A4) Operations on `entity_id` are total: on a stale handle they are no-ops or
  no-match (`dsl-entity-id-total-semantics`).

- (A5) S5: clause expressions are pure, and every `min` and `max` has a default.

**Claim (Model).** Every expression of the fragment evaluates to exactly one value in
every configuration, every row runs a finite number of statements, and every step of
R2 has exactly one result.

**Argument.** Induction on the expression. Literals, locals and field reads have one
value; a read of a flushed cell is a value of the cell's type. Each primitive is total
by A1, and `exists` and other handle operations by A4. A user call terminates by
induction on the depth of the acyclic call graph (A2); a native call by A3. A row has
no general loop or recursion (`language-philosophy`:
"The declarative/restricted-imperative boundary"); each `for` iterates a finite list
value, or a range whose bounds and step are evaluated once: a zero step or one that
points away from `end` runs nothing, and otherwise the index moves strictly toward
`end` and stops before passing it or the `int` limits, so it runs at most
`|end − begin|` times (`dsl-bounded-foreach`). The statement count is finite by
induction on nesting. `std.text.format` over `int`, `float`, `bool` and `string` is a
total library function, like a native call under A3.

The steps of R2 are total too. A clause expression is an expression of the fragment
with no effect call (A5), so it has one value. Each reducer of R2a maps every finite
sequence of inputs to one value: wrapping sums and products by A1; the exact float sum
with its NaN and infinity rules, rounded once; `min` and `max` with their NaN rule; `any`;
`best`, which yields a stale handle when no row qualifies. An empty group gets an
identity or a default (A5). The key order of R2c is total, so the stable sort has one
result; R2b counts over a finite sequence.

**Limits.** Storage is unbounded in the model. Running out of memory, or out of entity
handles (`dsl-entity-id-total-semantics`, scenario "Handle space exhaustion is an error"), is
outside this claim.

**Lemma (forest, Model).** In every world an activation of the fragment reaches, `par`
has no cycle: following it from any live entity ends, after finitely many steps, at a
root. So `desc(e)` is finite and `e ∉ desc(e)`, and the R8 rows for `destroy` and
`add Parent` each have one result.

*Proof.* By induction over the commands of R8 and the load-time creations. Base case:
declared entities whose `Parent` entries name each other in a cycle are a compile error
(`hierarchy-forest`: "Declared entities form a forest and load parent-first"), and
`children:` nodes give each child the entity of its parent node, which already exists.
Step, assuming `par` has no cycle before the command:

- `spawn` adds fresh identities. Each new child's parent is the root or an earlier node
  of the same tree, and nothing old gets a parent among them, so no cycle passes
  through a new entity.
- `destroy t` removes `{t} ∪ desc(t)`. A survivor whose parent was removed becomes a
  root, since its `parent` value is now stale. Removing entities can't create a path.
- `remove Parent` makes its target a root.
- `add T` with `T ≠ Parent`, `set` and field writes don't change `par`: `Parent.parent`
  is `let`, so a field write or `set` naming it is a compile error (`hierarchy-forest`).
- `add Parent to t: parent = p` applies only when `p ≠ t` and `p ∉ desc(t)`. Then the
  path up from `p` doesn't reach `t`, so the new edge `t → p` closes no cycle. Every
  other entity's path is unchanged or now goes through `t → p`, which ends at a root.

A stale `p` makes `t` a root. ∎

### 7.2 Activation termination

**Domain.** Activations of the fragment.

**Assumptions.** The claim of §7.1 and its assumptions; S1, S2, S3; the initial `L`,
`Δ(κ)` and `R` are finite.

**Claim (Model).** Every activation reaches R9 after finitely many steps.

**Argument.** Give each piece of pending work a rank in `ℕ`:

- a pass of `h` still to run in the current dispatch set: `2·ht(h)`;
- an entry `(o, C)` of `Q`: one element `2·ht(c)` for each `c ∈ C`;
- a command in `K` issued by `p`: `2·ht(p) − 1`.

Let `μ` be the multiset of all ranks. Multisets of naturals ordered by the
Dershowitz–Manna multiset order are well-founded. Group the steps into macro-steps:

1. *A pass of `h`.* It has finitely many candidate rows: at most `|L|²` for an entity
   pair, and, since a relation holds at most `|L|²` rows, at most `|L|⁴` for two row
   bindings. Its derived reads are finite (R2d), its gate,
   filter, fold, sort and selection each take finitely many steps, and each row is
   finite (§7.1), so it ends. It removes `2·ht(h)` and adds finitely many entries and
   commands. An entry it adds to `Q` holds only consumers `c` with `h → c` immediate
   (R6), so `ht(c) < ht(h)` and `2·ht(c) < 2·ht(h)`. A command gets
   `2·ht(h) − 1 < 2·ht(h)`. Entries added to `Δ` leave the activation and get no rank.
   A rule with `repeat: N` (spec §3.8.7) runs `N` passes one after another in one run
   of `h`; this is one macro-step of this kind. `N` is a compile-time constant and each
   pass is finite, so the step is finite, and the passes add no entries or commands
   (a repeating rule may only write fields).
2. *Delivering an entry.* Dropping it removes ranks. Running it replaces each
   `2·ht(c)` by the pass of `c` with the same rank; together with step 1 for those
   passes, every added rank is below a removed one.
3. *A keep step* runs finitely many passes, each finite, and adds finitely many
   commands, whose ranks may be large. It lowers the number of keep steps left, at most
   `D` per activation (`D`, the deepest keep depth of the phase, is a compile-time
   number), and no step raises that number. So compare pending work by the pair
   (keep steps left, `μ`), lexicographically; the order is well-founded, every other
   macro-step keeps the first part and lowers `μ`.
4. *A commit round.* It removes every command, and each command applies in finitely
   many steps: a spawned tree has the finitely many nodes of its template, and
   `destroy` and `add Parent` read `desc`, which is finite by the forest lemma (§7.1).
   A delivery it queues for consumer `c`
   has `src = p`, the producer of the first command that touched `(e, T)`, and
   `p → c` immediate (R6). That first touch changed `T` in the direction of the net
   change: `T` was absent before a net addition and present before a net removal. So
   `p`'s contract records a command that may add or remove `T` (S2, S3), the edge
   `p → c` exists, and `2·ht(c) ≤ 2·ht(p) − 2 < 2·ht(p) − 1`.
5. *A flush* changes no rank and is finite.

Each macro-step other than a keep step removes at least one element and adds only
finitely many elements, each smaller than a removed one. So the pair decreases
strictly, and the activation ends. Its
first `μ` is finite: `D₀` is finite, and the delayed entries that join it are finite
by assumption.

**Corollaries (Model).** Let `H` be the largest `ht` among the handlers an activation
root reaches.

- Every cascade of one round has at most `H + 1` generations. From generation 2 on,
  each generation's consumers have a smaller height than the producers of the
  previous one; generation 1 can hold delayed entries of any height up to `H`.
- An activation has at most `H + D` commit rounds: a delivery in round `r + 1` goes to
  a smaller height than some handler that ran in round `r`, and each of the `D` keep
  steps can start the chain again.

`H + D` is the depth the compiler records per root (`handler-execution-graph`:
"Activation cascade depth is static"; Code: `record_activation_depths`; Tested:
`test_delivery_cycles` "an acyclic chain records its length", `test_semantic_keep`
"each link of a chain runs one round later").

**Limits.** Finite work per activation is not bounded work. Rows multiply work by the
number of entities, and spawns add entities. Across activations work can grow without
bound: a handler on a cycle that emits two occurrences per run doubles `Δ` every
activation, and a lifecycle cycle that spawns two entities per round doubles the
population every activation. No frame-time bound follows from this claim. There is no
configured cascade limit in the model or in the normative text.

The compiler warns about the first kind of growth (`handler-execution-graph`: "Cycles
that can multiply are warned"; Code: `report_delayed_cycles`; Tested:
`test_delivery_cycles` "Multiplying cycles"). The *gain* of a handler on a cycle is the
largest number of deliveries into that cycle one run can cause, read from its body with
guards ignored: a sequence adds, branches take the largest, a loop counts as many, a
branch that always returns is an alternative to the rest of its block, and a broadcast
counts once per row the consumer can select. Read the cycle as a graph whose edge
weights are gains (Model). If every handler has gain at most 1, each occurrence in
flight yields at most one successor, so the occurrences one root starts never increase.
If some handler has gain above 1, a walk can pass through it again and again, and the
count can grow exponentially. So gain above 1 at one handler is the exact condition on
this abstraction. A guard may still prevent the growth at runtime; the warning is about
the shape. An `extern rule` has no body to count and is taken to have gain at most 1.

A `tick` handler that feeds a cycle that never ends adds work at a constant rate per
activation and is not warned. A spawn that grows a population at a constant rate is
warned in one structural case (`query-cost-diagnostics`: "A template spawned repeatedly
and never destroyed is warned"; Code: `report_never_destroyed`; Tested:
`test_archetype_reachability` "Never destroyed"). The spawn site can run in more than one
activation: its handler is reachable from a phase, a render stage or an external event,
not only from `load`, `unload` or the startup arrival. And no reachable handler other
than an `unload` one can destroy an entity of the template, directly, through an
entity it hangs under, or by requesting a world restore. Then the template's count never goes down. Guards are ignored,
so the warning claims no growth: a spawn guarded to run once is warned too. A template
with a `single` trait is never warned.

### 7.3 Schedule independence

**Domain.** One dispatch set `D` with its relation `≺_D`, and the rest of the
activation after it.

**Local commutation.** Two handlers `h, k ∈ D` that `≺_D` does not order *commute*
when, from every reachable configuration, running the pass of `h` then the pass of `k`,
and running them in the other order, each followed by the same remaining steps of the
activation, end in `≈_ord`-equivalent results (`≈` for their spawns, see C2).

The following argument is conditional on complete coverage of the passes,
their continuations and their observations. No rule looks at raw identities
or at the order inside `A(x)`. For every other permutation in C2 to C4,
check that it preserves the required equivalence through the remaining steps.

- **C1, data.** Shared reads are safe. No cell written by either is accessed
  by both, except when both write it only with Accum
  writes, or both only with Join writes of one operator. Float Accum writes add to
  the multiset `A(x)`, and `⊎` commutes; `int` Accum writes add with wrapping, which
  commutes. A Join of operator `op` sets
  `V(x) := op(V(x), e)` where `e` does not read `x` (`handler-contracts`); `op` is
  commutative and associative (`dsl-numeric-semantics`: "Float min and max are
  commutative"; `or` and `and` on `bool`), so two Joins give `op(op(v, a), b) =
  op(op(v, b), a)`. Also when `h` and `k` are unary and their domains are disjoint
  (`handler-execution-graph`: "Own-row accesses on disjoint domains do not conflict"),
  and each touches the cell's trait only through its own row: each visits only the
  entities its domain matches. Check disjointness across both runs, including
  membership changes due to projections.
- **C2, commands.** Each cross-handler pair must commute at its position in
  the commit, including guard inputs, indirect changes and observable order.
  Disjoint own rows suffice only when the actual writes stay on those rows
  and neither side changes a fact the other reads. F15, F20 and F21 show why
  comparing command targets is insufficient. The compiler orders every two adds of
  rows to one relation (F19), so no reader can see an open row order. For §3.6 itself, preserve the full sequence `Rows`
  up to `π`. Matching fresh handles by `π` alone does not preserve
  ordinals or every native that sees creation order (F18), so the compiler counts such calls as readers.
  Two runs of one spawning handler never commute (F22). A proof for selected readers is
  weaker than `≈_ord`.
- **C3, occurrences.** At every position (round, generation), each run reached from
  `h` and each run reached from `k` at that position commute, and so do all runs
  reached from them through delayed edges (`handler-execution-graph`: "Channel
  conflicts", occurrences). This covers the order in which their emissions and their
  commands' lifecycle deliveries enter `Q` and `Δ`. Include positions made
  possible by all causes of a merged change. A first touch orders a delivery
  even when a different cause makes it immediate (F16).
- **C4, effects.** They share no effect domain on which either acts. Two observations
  of `d` give the same responses in either order by the host contract and are
  equivalent in `τ`.
- **C5, contracts.** S2 holds for `h` and `k`: every access they make, including inside
  native calls, is in their contracts. This includes native writes to traits, which F17 lacked.

*Why C3 is needed (Model, sketch).* Swapping `h` and `k` permutes the entries they add
to `Q`. Entries from one handler keep their relative order. Consider the positions in
lexicographic order; there are finitely many (§7.2). At the first position, the entries
reached from `h` and from `k` sit in one block of `Q`, and any order of the block can
be reached by adjacent swaps of an `h`-entry with a `k`-entry. By C3 each swap exchanges
commuting runs, so the configuration after the block is equivalent, except that the
entries those runs produce for the next position are permuted in the same way. The
induction continues at the next position. Delayed entries move to `Δ` in a permuted
order and are covered because C3 also demands that the delayed runs commute.

This argument needs a decomposition into covered blocks at every position.
When several commands cause one net change, R8 makes one delivery. The
set of causes fixes its route (§10 F1, resolved). Its position in the
queue depends on first touch. An additional cause can make the delivery
immediate even when the first cause alone would delay it. The search
therefore follows both routes when another handler has an immediate one (§10 F16). Its
positions are bounded by the longest path of immediate edges to each handler, and
`Occurrences.missesNothing` shows that the bound loses no run.

**Global step (Model).** If every two handlers of `D` that `≺_D` does not order
commute, then all linearizations of `(D, ≺_D)` from one configuration end in
equivalent results. The equivalence is `≈_ord`, weakened to `≈` only for the spawns
of unordered handlers (C2).

*Argument.* Any two linear extensions of a finite partial order are connected by a
finite sequence of swaps of adjacent elements that the order leaves unordered. (Sort the
first into the second; each swap exchanges an adjacent pair that appears in the other
order in the second sequence, and such a pair cannot be ordered, because both sequences
respect the order.) Each swap exchanges two commuting handlers after the same prefix
and before the same remaining steps, so by the definition of commuting the results stay
equivalent.

**Activation as a function (Model, conditional).** If every dispatch set of an
activation meets the global step's hypothesis, its completed result is unique up to
that equivalence. R5, R6 and R8 fix the next dispatch given the current
queues and commit results. C3 must cover changes to those inputs.
Under that hypothesis, and under §7.2, a completed activation is a function from
configurations to configurations and effect traces, both taken up to that
equivalence.

**Open obligation O1.** The compiler must place a schedule edge between every two
co-eligible handlers that do not commute (`handler-execution-graph`: "An activation
denotes a trace"). F1, F2 and F15–F22 are resolved. A proof for a modeled plan requires a legal
schedule, safe swaps in context and complete coverage of downstream work.
It does not establish that the compiler supplies that coverage.

**Inside one pass (Model).** R2 makes no free choice: the candidates are ordered by
`ord` and by the sort keys with stable ties, and the fold, the selection and the rows
follow that order. So a pass is a function of the configuration it starts in, and R1
is the only place where the model chooses. A pair handler is one member of its dispatch
set like any other (`dsl-pair-relations`: "One pair handler is one execution-graph
node"); C1 to C5 apply to it through its contract, which records its binding accesses
at trait level. The disjoint-domain case of C1 stays unary.

**Lemma (`where:` timing in a limited pass, Model).** In a pass with `limit:` and no
`reduce:`, evaluating `where:` for every candidate before the first row, as R2 does,
keeps the same rows as evaluating each row's `where:` just before that row's turn,
after the earlier kept rows ran.

*Argument.* Sort keys and counts are read before the first row in both readings. A
count of `n per X` reads fields of `X`. When `X` is writable its count is the constant
`1`; otherwise S4 lets the handler write no field through `X`, and S6 forbids reading a
field the handler writes through any other path. So counts agree. Walk the rows in
order, assuming both readings kept the same rows before row `ρ`. If the two values of
`ρ`'s `where:` differ, some earlier kept row `ρ'` wrote a cell `(u, T, f)` that `ρ`'s
`where:` reads. By S6, `u` is `ρ`'s own entity and `ρ'` wrote the cell through its own
entity, by the same path. In a unary pass, rows have distinct entities, so `ρ' = ρ`, a
contradiction. In a pair pass, the path is one writable binding `X`, so `ρ'` and `ρ`
share the `X` value `u`. The `X` part of the limit has the constant count `1` (S4), and
`ρ'` was kept, so R2b skips `ρ` in both readings. In every case the two readings keep
`ρ` alike. A pass with `reduce:` filters before its fold by its meaning, so it has only
the first reading; the lemma concerns limited passes without `reduce:`.

**Note: order does not matter is not data is separate.** Local commutation says that
two unordered handlers give equivalent results in either *order*. It does not say that
they touch separate cells: by C1, two Accum writers or two Join writers of one operator
share a cell and still commute. So a dependency level, a set of handlers that `≺_D`
leaves unordered, may be run in any sequence, but not at the same moment. A build that
runs handlers of one level at the same moment (`parallel-handler-execution`) needs the
stronger condition that no handler reads or writes a cell another writes, and checks it
separately per level.

### 7.4 Non-vacuity boundary

**What the structural analysis establishes (Code, Tested).** The reachable-archetype
fixpoint over-approximates the trait sets entities can carry
(`archetype-reachability`). From it the compiler rejects a rule whose domain matches no
reachable archetype, a `without:` trait that never appears, and a trigger with no
producer. Each rejected declaration can never run, so these checks are sound for
"never runs". Tested: `test_archetype_reachability`.

**What it does not establish.**

- A value guard (`when:`, `where:`, `if`) can be false in every reachable world. The
  analysis ignores values.
- A reachable archetype need not be reached. Commands to unknown targets are assumed
  to reach every archetype, so the set can be larger than what runs.
- A handler that runs can still be unobservable: its writes may be overwritten before
  any read, or read by nothing that reaches an observation.

No general semantic non-vacuity theorem is claimed here. A declaration that passes
these checks is *structurally live*: it is not proven to affect the result.

### 7.5 Keep runs

**Domain.** One keep run in the sense of R2k: the block `B = ⟨c₁, …, cₙ⟩` of commands it
appends to `K`, applied by R8 in a commit round.

**Assumptions.** R8; S2 and S3 for the producers of the other commands of the round;
"Only the keep rule changes a kept trait" and "a program has at most one keep clause
per relation" (`dsl-rule-keep`, `dsl-relations`), so no other command of the round adds
or removes the kept trait `T`, or adds or removes rows of the kept relation `R`.

The *cell* of a command of `B` is `(e, T)` for `add T to e` and `remove T from e`, and
`(R, a, b)` for `add R(a, b)` and `remove R(a, b)`.

**L1 (what the order inside a block does not change).** *Claim (Model).*

- (a) A trait keep block: for every permutation `σ` of `B`, applying
  `c_σ(1), …, c_σ(n)` to a world `w` gives the same world as applying `B`.
- (b) A relation keep block: every permutation that keeps the relative order of the
  block's `add`s gives the same world. Any permutation gives the same world up to the
  positions of the rows the block appends.

*Proof.* A block holds only trait commands on one `T` (a trait keep) or only row
commands on one `R` (a relation keep). Its cells are pairwise distinct: R2k issues at
most one command per recipient or carrier, its `add` pairs are distinct, and a `remove`
names a pair that no `add` of the block names.

(a) `add T to e` reads the liveness of `e`, and writes `(e, T)`. When `T` has a ranged
field, `ok_T` (R8) also reads the liveness of the containers and their container traits.
`T` is no container trait, since `keep` of one is a compile error, so no command of the
block writes what `ok_T` reads, and every check of the block has the same result in every
order. `remove T from e` reads and writes `(e, T)`, and drops the rows that have `e` at an
end whose trait is `T`. No command writes what another reads or writes, so the commands
commute.

(b) A row command reads the liveness and end traits of its two ends, which no row
command changes, and writes only the row on its own pair. Deleting a row keeps the
relative order of the others, so a `remove` commutes with every other command. Two
`add`s of pairs that already have rows replace fields in place and commute. An `add`
of a new pair appends, so two such `add`s commute up to the order of their positions. ∎

So a keep run sets its extension in one step: after `B`, `T` is carried exactly by the
recipients that hold and are live and not destroyed earlier in the round, with this
run's values (a recipient whose value fails `ok_T` stays as it was, T7 of §7.8), and `Rows(R)` holds exactly the kept pairs whose ends are valid. Only the
positions of new rows and the order of lifecycle changes are left to define.

**L2 (the order of a block's changes is observable).** *Claim (Model).* There are
programs and worlds where two orders of `B` give configurations that are not `≈_ord`.

*Proof.* R8 orders the round's lifecycle changes by the first command that touched
each `(e, T)`, and R5 delivers the queue `Q` first in first out, one entry at a time,
each running its dispatch set to the end. Take `keep LowHealth` with an `on added`
handler that emits `Note(kind = 1)`, an `on removed` handler that emits
`Note(kind = 2)`, and an `on Note` handler that sets `seq = seq * 10 + kind`, and a run
in which an older entity `e₁` leaves the fact and a newer `e₂` enters it (§8.11). With
`B = ⟨remove from e₁, add to e₂⟩` the two `Note`s reach `Q` as 2, then 1, and `seq` goes
from `1` to `121`. With `B` reversed it ends at `112`. The worlds differ in a field. ∎

The compiler accepts this program. A form whose two lifecycle handlers each spawn one
template is rejected by the spawn-order check (`archetype-reachability`: "Observable
spawn order must be defined"), and no `after:` can satisfy it, since the two handlers
never share a dispatch set; the event form has no such check.

Row positions are observable too: a row binding runs in position order (R2). By L2
and that, the order inside a block belongs to the semantics and needs a definition.
R2k gives it: creation order of the recipients for trait keeps, candidate order of the
tuples for relation keeps. That is the order of R2's own rows, so a keep run orders its
changes the way its rule orders its rows. By L1, an implementation may apply a block in
any order that gives the same order of lifecycle changes and of appended rows. Rows fire
no trigger, so the order of a relation block's `remove`s never matters.

**Corollaries (Model).** From R2k and the `add R` row of R8:

1. *Entity-only kept rows are created in tuple order.* A kept tuple whose pair has no row
   appends a row; appends follow candidate order.
2. *A reduced keep row whose winner is unchanged keeps its position.* Its `add R(b, t)`
   names a pair that already has a row, so R8 replaces the fields in place. Only a
   changed winner removes a row and appends one.
3. *Projected rows are created in first-witness order, and a pair that stays keeps its
   position.* R2k issues one `add` per pair, at its first witness.

`dsl-rule-keep` ("Changes SHALL be applied in creation order of the recipients") and
`dsl-relations` ("New pairs SHALL be created in the order of their first witness") were
stated as separate rules. Here they are consequences of R2k. §10 F9 records that the
backend applied a trait keep block as two commands, all additions before all removals,
against L2.

### 7.6 Host edits

**Domain.** The host edit request of §5 and the worlds it acts on.

**Model.** Let `W` be the set of worlds of §3.1 and `C` the command table of R8. A
command `c ∈ C` is one of `set(e, T.f, v)`, `add(e, T, ν)`, `remove(e, T)`,
`addrow(R, x, y, ν)` or `removerow(R, x, y)`. A host edit is a finite word `H ∈ C*`.
Let `commit : W × C* → W × Δ` apply a word in order (R8) and return the world and the
round's net lifecycle changes (R8). Let `cascade : W × Δ → W` deliver them and run the
activation to its end (R5–R9). Then

```text
edit(w, H) = cascade(commit(w, H))
```

with `D₀ = ∅`, `K = H` and the host clock. `C*` is the free monoid on `C`, with
concatenation and the empty word `ε`. On the world part, `commit` is a monoid action:
`commit(w, H·H')` and `commit(commit(w, H), H')` give the same world. On the change
part they do not: the net change of `H·H'` is taken from `w` to the end, not summed.

A rule's handler can issue only the commands its contract allows. `Legal(P)` is that
subset of `C` for program `P`: no `set` of a `let` field; no command on a kept,
projected or derived trait or relation; and only commands that keep the static facts
`F(P)` true. `F(P)` says that each entity's trait set is covered by a reachable set of
its origin (`traits ⊆ S ⊆ traits ∪ free`, `archetype-reachability`), that a `single`
trait has at most one carrier, and that a `one` end has at most one row. States and ranged
fields add three conditions, which T6 (§7.8) justifies: an `add S.V` on an entity in
another variant that is not final follows a declared arrow, when `S` has arrows; no
command adds a container trait of a range; and an `add` of a ranged trait that may fail is
the last command of `H`.

**T1 (no new semantics).** *Claim (Model).* For `H ∈ Legal(P)*`, let `P_H` be `P` plus
one fresh host event `e_H` and one handler `h` on `e_H` whose body issues exactly `H`'s
commands, in order. Then `edit(w, H)` and the host-event activation of `e_H` in `P_H`
reach the same world, and their observations agree.

*Proof.* The `e_H` activation starts with `D₀ = {h}`. `h` reads nothing that changes its
commands, so `K = H` when `D₀` has run, and `h` emits nothing, so `Q = ε`. From there
both activations run R7 and R8 on the same world with the same `K`, and every other
handler is the same in `P` and `P_H`. The producer differs: `h` against the host. `h` is
on no delivery cycle, since nothing emits `e_H`, so every edge from `h` is immediate,
like every edge from the host (R6). `e_H` is consumed and not observed (§3.6). ∎

*Consequence.* Every proposition proved for handler commands holds for host edits:
termination (§7.2), L1 and L2 (§7.5), the net-change rule of R8 and schedule
independence (§7.3). A host edit's `add T` fires `on added T` because a handler's does. A direct write to
the native registry is no request of §5: it stays outside the model and fires nothing.

*Condition.* T1 needs `F(P_H) = F(P)`. Otherwise `P_H` compiles to other plans, or not
at all: a rule that adds `T` to an origin that cannot carry it widens that origin's
reachable sets, and a second writer of a kept trait is a compile error. That is what
`Legal(P)` excludes, so the restrictions on a host edit are T1's hypothesis, not a list
of heuristics.

**T2 (the empty edit).** *Claim (Model).* `edit(w, ε) = w`, and it fires nothing.

*Proof.* With `K = ε` and `Q = ε`, R7 finds no command and, in a host activation, no
keep rule, so R9 ends the activation. No commit round runs, so no lifecycle change is
computed and nothing reaches `Q` or `Δ`. ∎

**T3 (one edit, two runs).** *Claim (Model).* Let two configurations be `≈_ord` (§3.6),
and let `H` be computed from the first alone, with every entity named by its creation
rank. Then `H` names the same commands in both.

*Proof.* `π` preserves `ord`, so it maps each identity that ever became live, stale
ones included, to the identity of the same creation rank. Field values and row
positions are equal under `π`. ∎ So a comparison of two runs may apply one edit to
both while they agree, and stops at the first step where they differ.

**T4 (order inside an edit).** *Claim (Model).* `set(e, T.f, 1)·add(e, T, ν)` and
`add(e, T, ν)·set(e, T.f, 1)` give different values of `T.f` when `ν.f ≠ 1`.

*Proof.* R8 applies `K` in order, and `add` replaces `T` whole. ∎ So a host edit is a
word, not a set: both runs apply it in the order given.

### 7.7 Projections, neutral steps, propagation, tree walks and assets

**Domain.** The tables `P` of §3.1, the steps of §6.9 and the asset values of §3.6.

**Composition.** `p_s ; p_t = p_{s ⊲ t}`, reading `;` as "then". `x ; clear = clear` and
`x ; drop = drop` for every operation `x`, so both are right zeros. Each operation acts on
one key, except `clear`, which runs when no handler does.

**P1 (the value of a projection).** *Claim (Model).* At any point `P_T(e) = ⊥` when no
`p_s` reached `e` since the last `clear` or `drop` at `e`. Otherwise
`P_T(e) = d_T ⊲ s₁ ⊲ … ⊲ sₙ`, with `s₁ … sₙ` those patches in execution order.

*Proof.* `clear` and `drop` are right zeros, so only the operations after the last one
matter, and they start from `⊥`. The first patch gives `d_T ⊲ s₁`; composition gives the
rest. ∎

**P2 (when patches commute).** *Claim (Model).* `p_s ; p_t = p_t ; p_s` exactly when `s`
and `t` give equal values to every field both name. So patches of disjoint fields commute.

*Proof.* By composition the claim is `s ⊲ t = t ⊲ s`. On a field only one of them names,
both sides take that value. On a common field the left side has `t`'s value and the right
side `s`'s. ∎

A contract records the fields each projection names and the entities it can target. Two
projectors of one trait need an order only when they share a field and an entity, in any
kind of rule: P2 covers patches of disjoint fields, and patches of different entities touch
different cells. Membership is no exception: both projectors put `e` in `dom P_T`, and
every observer runs after both (§10 F6). An observer conflicts with a projector on every
field, because the projector can also create the entry with the defaults of the others.

Two targets are different entities when no reachable entity matches both domains. A
`without: T` proves nothing about a trait `T` that one of the two handlers projects: the
projection moves an entity from one domain to the other between the two runs.

*What fails without it.* Let `project` replace the entry: `r_s : x ↦ d_T ⊲ s`. Then
`r_s ; r_t = r_t`, and `r_s`, `r_t` commute only when `d_T ⊲ s = d_T ⊲ t`. `FoldShift` and
`FoldScale` of `std.render.effects.flat` project `shift` and `scale` of one `PoseChange`
with no order between them, so the drawn pose would depend on the schedule. Replacing is
the degenerate case where every block names every field: for total `s`, `p_s = r_s`.

**P3 (computing a projection at its reader).** *Claim (Model).* Let a projector compute
`P_T(e) = f(c_h)` in the configuration `c_h` it runs in, and let a reader compute `f(c_r)`
in its own configuration instead of reading the table. If `c_h` and `c_r` agree on every
cell `f` reads, the two values are equal. If they may differ there, some `f` tells them
apart.

*Proof.* `f` is a function of the cells it reads, so equal cells give equal values. For
the converse take `f` to be the identity on a cell that differs. ∎ So a backend may
compute a projection at a reader only when no step between the two writes what `f`
reads. Steps of later phases and host edits before the next frame are such steps. The
backend holds no entry of such a projection, so the differential comparison takes its
value from the inputs after each frame, and leaves the trait out at `load` and `unload`,
where no reader can run.

**N1 (neutral steps).** *Claim (Model).* A world-neutral step changes neither `w`, `A`,
`Q`, `K`, `Δ` nor `R`, so removing it changes no later world.

*Proof.* By its definition (§6.9) it changes only `η` and `τ`. In the fragment the
handlers that read `η` are effect calls, whose domain's order the schedule fixes, and no
fragment native reads `graphics`. ∎ *Condition.* For an extern handler the definition is
its contract; the contract audit checks this for the audited builds (S2).

**T1 (propagation does not depend on the visit order).** *Claim (Model).* Every traversal
of `D` that visits `par(e)` before `e` whenever both are in `D` computes the same `W'`,
bit for bit.

*Proof.* By induction on depth in `D`. An entity that copies its `Loc` reads no `W'`. Any
other `e` reads `W*(par(e))`, which is either never written by the step or final when `e`
is visited, and equal in both traversals by hypothesis. It then applies the same binary32
operations to the same operands. ∎ *Condition.* The traversal must be parent-first in the
current forest. Creation order is parent-first only while no entity has a younger parent.
A reparent can break that; then a sweep in creation order would read the parent's value
of the previous activation.

**W1 (a walk has one meaning).** *Claim (Model).* The entries that R2w gives are the only
ones where each target has the entry that its rules compute from the entries they read. Any
order that runs each target after the entities it reads gives the same ones.

*Proof.* `Parent` is a finite forest, so depth increases along each child step and no chain
of reads is endless. Then `TreeWalk.unique` and `TreeWalk.walkSolves` apply, and
`TreeWalk.levelByRule` lets a level run rule by rule. Creation order is such an order when
every parent is older than its children (`TreeWalk.creationDown`, `creationUp`), which fails
after a reparent (`creationAfterReparent`). ∎

**A1 (naming assets commutes with evaluation).** *Claim (Model).* For every expression
`x` of the fragment that yields an asset value, the backend computes `ν(x)`; and a
comparison of two asset values gives the same `bool` on both sides.

*Proof.* `ν` is injective, so `a = b` exactly when `ν(a) = ν(b)`. Copy and store commute
with any map, and an asset constant evaluates to its declaration, numbered by `ν`. No
other operation of the fragment takes an asset value. ∎ *What fails without the
restriction.* Formatting a handle, or passing it to a native with no definition here,
would make `ν` observable. `ν` depends on declaration order, which is no part of the
meaning.

**Degenerate case.** With no projected trait, extern rule, drawing rule or asset field,
`P` is empty and §6.9 has no steps. Every rule then reads as it did without this section.

### 7.8 States, ranged values and match

**Domain.** The slots `Σ_S` of §3.1 and the guard `ok_T` of R8.

**Model.** Write `a(V, ν)` for `add S.V: ν`, `r` for `remove S`, and `;` for "then". On a
slot `x` both are the identity when `x` is final; otherwise `a(V, ν)` gives `(V, ν)` and
`r` gives `⊥`.

**T1 (transitions form a band).** *Claim (Model).* Let `G_S = {id, r} ∪ {a(V, ν)}`. For
`x, y ∈ G_S` other than `id`, `x ; y = x` when `x = a(V, ν)` with `V ∈ Fin(S)`, and
`x ; y = y` otherwise. So `G_S` is closed under `;`, and every element is idempotent.

*Proof.* On a final slot both sides are the identity. On any other slot, `x` gives a final
value only when it is `a(V, ν)` with `V` final, and then `y` keeps it. Otherwise `x` gives
a value that is not final, and there `y` ignores its argument. Idempotence is the case
`x = y`. ∎

So the `add` and `remove` commands of one round on one slot reduce to one: the first that
enters a final variant, or else the last. *What fails without the final rule.*
`add Dying ; add Attacking` would end in `Attacking`.

**T2 (one variant).** *Claim (Model).* An entity carries at most one variant of `S`, and
exactly one when it carries `S`.

*Proof.* The slot holds one element of a disjoint union, and both memberships read it. ∎

**T3 (net changes of a transition).** *Claim (Model).* Let a round take the slot of an
entity that lives through it from variant `W` to variant `V`. When `W ≠ V`, exactly
`removed S.W` and `added S.V` fire among the traits of `S`. When `W = V`, none does. A
variant that was only passed through fires nothing.

*Proof.* R8 compares membership before and after the round. By T2 it differs only for `W`
and `V`, and `S` itself is carried on both sides. ∎ When one command makes the swap, both
changes have the same first command and entity, so the removal is delivered first.

**T4 (a spawn checks its whole tree at once).** *Claim (Model).* Checking every node of a
spawned tree in the world before the spawn gives the same result as checking each node
just before it is made.

*Proof.* A bound reads constants, `let` fields of the same value, and `let` fields of a
container through a handle in that value (`dsl-ranged-let-fields`: "Range bounds read only
values fixed for the field's lifetime"). The values are fixed before the command applies.
No such handle names a node of this tree: children get their identities while the command
applies, and the root's identity is the result of the `spawn` whose values are already
computed. So every container read is of an older entity, which making nodes does not
change. ∎ *What fails without the whole-tree check.* A child that fails after its parent
is made leaves half a tree.

**T5 (ranges are only a guard).** *Claim (Model).* When `ok_T` holds for every value a run
makes, the run equals the run of the program with its ranges removed.

*Proof.* By induction on the steps: each guarded action equals the plain one. ∎

**T6 (legal edits).** *Claim (Model).* T1 of §7.6 holds for edits on states and ranged
traits when `Legal(P)` has the three conditions on them.

*Proof.* That theorem needs `F(P_H) = F(P)`. The compiler rejects a handler that breaks
the arrow or the container condition, so `P_H` would not compile. For the third, let
`c = add T` fail and `d` follow it. `d` was chosen legal in the world where `c` succeeded;
without `T` the entity's trait set may not be reachable. When `c` is last there is no such
`d`, and the identity keeps every fact true. ∎

**T7 (ranged keeps).** Let `T` be a kept trait with a ranged field, and take one keep run
of `T` whose commands apply in the world `w`. By R2k and R8 each entity's slot of `T`
gets one action: `g(ν)`, which gives `ν` when `ok_T(ν, w)` holds and keeps the slot
otherwise, for a recipient with value `ν`; `⊥` for a carrier that is no recipient; and the
identity for any other entity. *Claims (Model).* The proofs are in
[Keep.lean](../formal/Cactus/Keep.lean); the last column is what they assume about the
language.

| Claim | Statement | Theorems | Holds because |
|---|---|---|---|
| K1 | Every carrier of `T` holds a value that was in range when it was made | `validRun`, `failed` | only the keep rule writes `T` |
| K2 | Once the containers a value names are spawned or failed, its check can only turn from pass to fail | `Ref.stable`, `laterSuccess` | a dead handle stays dead; a container trait is given only when its entity is made; the bounds it gives are `let` fields |
| K3 | At a keep's command, the `spawn` of every handle the run read has applied | `Ref.settledAtKeep` | a handle exists only after its `spawn` was issued, and R8 applies commands in order |
| K4 | A second run that gives a recipient the same value does not change it | `skipIff`, `skipSettled` | K2, K3, and no other write of `T` between the runs |
| K5 | When every check passes, or `T` has no range, the run is a plain one | `accepted`, `unrestricted` | — |
| K6 | A run that evaluates only some recipients gives the world of a full run, when every other entity has the action of the last run | `narrowedRun` | K4 for each entity, and L1(a) of §7.5 |

So an implementation may skip a keep run whose inputs did not change, and the liveness of
a container is no input. *What fails without K2.* If `keep C` of a container trait
compiled, a container could appear after a failed check; a full run would then give `T`,
and a skipped one would not. K6 is about the world only: a skipped recipient reports no
fault, so how often a lasting fault is reported depends on the implementation, and `≈` does
not compare reports.

**Clamped keeps.** For a `T` with clamped fields the action of a recipient is `g(p(ν))`, and
K1 to K6 hold for it. `p` reads only `ν`, so equal values have equal candidates (K4, K6).
Crossed bounds are one more checked field, whose key is the value's own upper bound and whose
world never changes, so K2 and K3 hold for it at once (`crossing`, `crossingChecks`). After a
run every carrier holds clamped fields inside their bounds (`keptInside`), and projecting
again changes nothing (`projectTwice`), so storage may do it too. *What fails without `p`.*
With bounds 0 and 4 the guard passes for 7, and 7 is stored (`rawEscapes`). *What fails when a
bound reads another entity.* A skipped run would miss a change of the bound;
`dsl-clamped-fields` forbids such bounds.

**Single traits.** *Claim (Model).* When at most one live entity carries `T` before a round,
at most one does after it. *Proof.* After the round the carriers are among `c` and the
entities the round gave `T`. When `stays`, only `c` can be given `T`. Otherwise `c` lost
`T` or its life, so it carries `T` only when the round gave it back. Every accepted
receiver equals `g`: the first one sets it, and a later one is accepted only when it is
`g`. ∎ The order of the departure and the gift does not matter, since `stays` reads the
whole round. *What fails when `stays` is too small.* If `c` counts as gone but keeps `T`,
both `c` and `g` carry it (F23).

**Sums into clamped cells.** *Claim (Model).* After a cascade a clamped cell depends on its
last write and on the multiset of the later deltas, not on their order nor on any read.
*Proof.* A read leaves `(V(x), A(x))` as it is, a write sets it, and multiset union is
commutative. ∎ *What fails when a read flushes.* From 9 with maximum 10, `+5` and `−5` give
9, and 5 when a read in between projects early.

**Degenerate cases.** With `Fin(S) = ∅`, `G_S` without `id` is the right-zero band: the
last command wins. A plain trait `T` is a state with one variant that is not final, so
`add T` and `remove T` are `a(T, ν)` and `r`. With no ranged field `ok_T` is always true.
So a program with no state, no `match` and no ranged field gets the rules without this
section. With no clamped field `p` is the identity.

## 8. Worked traces

Each trace lists the initial state, the relevant edges, the steps and the result. Names
are short; `std.core` is imported. Values are binary32 where they are floats.

### 8.1 A writer before a reader: membership against values

```cactus
trait Speed:
    var v: float = 1.0
trait Pos:
    var x: float = 0.0
trait Fast

entity Car:
    Speed
    Pos

rule Boost:
    each:
        Speed as s
    on tick:
        s.v = s.v * 2.0
        add Fast

rule Move:
    each:
        Speed as s
        Pos as p
    without:
        Fast
    on tick:
        p.x = p.x + s.v
```

Edges: `Boost ≺ Move`, writer before reader on `Speed.v`. `without: Fast` reads
nothing, so the `add` adds no edge.

| Step | Rule | State after |
|---|---|---|
| 0 | start, tick 1 | `M(Car) = {Speed, Pos}`, `v = 1.0`, `x = 0.0`, `K = ε` |
| 1 | R2 for Boost | rows `⟨Car⟩` |
| 2 | R3 | `v = 2.0`; `K = ⟨add Fast to Car⟩` |
| 3 | R2 for Move | `Fast ∉ M(Car)`: rows `⟨Car⟩`. Membership is the round's. |
| 4 | R3 | reads `v = 2.0`, the live value: `x = 2.0` |
| 5 | R7, R8 | `M(Car) = {Speed, Pos, Fast}`; no watched trait, no delivery |
| 6 | tick 2 | Boost: `v = 4.0`, `add Fast` replaces a carried marker; Move: no row |

Result: `x = 2.0`, `v = 4.0` after two ticks. Move saw the new value of `v` in tick 1
but the old membership. Probe: this program gives `v = 2, x = 2` after one frame and
`v = 4, x = 2` after two. No committed test checks this pair (§9).

### 8.2 Independent handlers, and a rejected conflict

```cactus
trait Health:
    var hp: float = 10.0
trait Tint:
    var r: float = 0.0

rule Burn:
    each:
        Health as h
    on tick:
        h.hp -= 0.5

rule Poison:
    each:
        Health as h
    on tick:
        h.hp -= 0.25

rule Flash:
    each:
        Tint as t
    on tick:
        t.r = 1.0
```

Burn and Poison both write `Health.hp` with kind Accum, so they add no edge; Flash
touches another trait. `≺` is empty. For one entity with both traits, two of the six
linearizations:

| Order | After passes | After the end-of-cascade flush |
|---|---|---|
| Burn, Poison, Flash | `A(hp) = ⦃−0.5, −0.25⦄`, `r = 1.0` | `hp = rnd(10.0 − 0.75) = 9.25` |
| Flash, Poison, Burn | `A(hp) = ⦃−0.25, −0.5⦄`, `r = 1.0` | `hp = 9.25` |

The multisets are equal, so the flushes agree (C1). Tested:
`test_linearization_commuting_headless_behavior`, `test_exact_accumulation_headless_behavior`.

Now replace Poison's body with `h.hp = 0.0`. Burn is Accum and Poison is Assign on one
field, and no meaningful rule orients them. The compiler rejects the program with an
unorientable-conflict error naming both handlers, `Health.hp`, and the kinds Accum and
Assign (`handler-execution-graph`: "Unorientable conflicts are compile errors").
Tested: `test_semantic` "Commuting writes: Accum against Assign conflicts" and
"Unorientable conflicts: the diagnostic names both sides and both fixes".

### 8.3 A spawn is invisible until commit

```cactus
trait Coin
trait Counter:
    var seen: int = 0
template CoinT:
    Coin

entity Bank:
    Counter

rule Mint:
    on tick:
        spawn CoinT()

rule Count:
    each:
        Coin
    on tick:
        Bank[Counter].seen += 1
```

Mint and Count share no cell and no channel, so `≺` is empty.

| Step | State |
|---|---|
| tick 1, Mint | fresh `c₁ ∈ Iss`, `c₁ ∉ L`; `K = ⟨spawn c₁ CoinT⟩` |
| tick 1, Count | rows `⟨⟩`: `c₁` is not live. Either order gives this. |
| tick 1, R8 | `L += {c₁}`, `ord(c₁) = n`; `seen = 0` |
| tick 2, Mint | `K = ⟨spawn c₂⟩` |
| tick 2, Count | rows `⟨c₁⟩`: `seen = 1` |
| tick 2, R8 | `c₂` live |

Result after two ticks: `seen = 1`, two coins live. In `fixed_tick` the same holds per
repetition: a spawn of repetition N is selectable in repetition N + 1
(`phase-activation-model`: "Activation commit boundary", scenario "Repetition commits
before next repetition"). Tested:
codegen test "graph structural commands commit after cascades and between fixed
repetitions"; `test_runtime_entity_allocator` for fresh identities.

### 8.4 An immediate chain, and a cycle delayed to its clock

Immediate chain: a `tick` handler emits `A`, the `A` handler emits `B`, the `B` handler
writes. All edges are immediate. Heights are 3, 2, 1, so the recorded depth of `tick` is
3, and the chain finishes in generations 0, 1, 2 of one activation. Tested:
`test_delivery_cycles` "an acyclic chain records its length";
`test_delivery_clocks_headless_behavior` runs a 100-handler chain inside one `tick`.

Delayed cycle, from `tests/fixtures/delivery_clocks_runtime.cactus`: `StartKnock`
(on `fixed_tick`) emits `Knock to self` once; `Answer` (on `Knock`) increments `knocks`
and emits `Knock to self`; `Observe` (on `Knock`) increments `seen`. Edges:
`StartKnock → Answer` and `StartKnock → Observe` immediate; `Answer → Answer` delayed;
`Answer → Observe` immediate. One entity `Front`. One frame runs three repetitions.

| Repetition | Generation 0 | Delayed in | Cascade | After |
|---|---|---|---|---|
| 1 | StartKnock emits `o₁` | none | `(o₁, {Answer, Observe})`: knocks 1, emits `o₂`; R6: `(o₂, {Observe})` to `Q`, `(o₂, {Answer})` to `Δ(fixed_tick)`; Observe runs for `o₁`, then for `o₂` | knocks 1, seen 2, one delay pending |
| 2 | StartKnock returns | `(o₂, {Answer})` | Answer: knocks 2, emits `o₃` split again; Observe once | knocks 2, seen 3, one delay pending |
| 3 | StartKnock returns | `(o₃, {Answer})` | as in 2 | knocks 3, seen 4, one delay pending |

A frame with no repetition leaves `Δ(fixed_tick)` as it is. Tested:
`test_delivery_clocks_headless_behavior` checks knocks 3, seen 4, one pending delay,
and no change on a frame without repetition.

### 8.5 Lifecycle rounds and delayed revalidation

Immediate rounds: `BeginDeath` (on `tick`) runs `add Dying`; `StartDying` (on
`added Dying`) runs `add Fading`; `StartFade` (on `added Fading`) writes a field. No
cycle.

| Round | Applies | Deliveries |
|---|---|---|
| 0 | tick handlers run; `K = ⟨add Dying to e⟩` | none |
| 1 | `Dying` added | `added Dying` → StartDying; `K = ⟨add Fading to e⟩` |
| 2 | `Fading` added | `added Fading` → StartFade |
| 3 | nothing queued | activation completes |

Delayed, with revalidation: `OnAdded` (on `added Pulse`) removes `Pulse`, and
`OnRemoved` (on `removed Pulse`) adds it back. The two lifecycle edges form a cycle, so
both are delayed. A `tick` handler `Start` adds `Pulse` once; `Start → OnAdded` is
immediate.

| Activation | Round | Event |
|---|---|---|
| tick 1 | 1 | `added Pulse`, `src = Start`: immediate, OnAdded runs, queues `remove Pulse` |
| tick 1 | 2 | `removed Pulse`, `src = OnAdded`: delayed to `Δ(tick)`; activation ends with `Pulse` absent |
| tick 2 | gen 1 | the delayed entry: `Pulse ∉ M(e)` still holds, OnRemoved runs, queues `add Pulse` |
| tick 2 | 1 | `added Pulse`, `src = OnRemoved`: delayed |
| tick 3 | gen 1 | if `Pulse ∈ M(e)`, OnAdded runs; if another handler removed `Pulse` in tick 2 or 3, the entry is dropped by R5 step 2 |

Each activation commits one change and ends. Tested: `test_runtime_activation_scheduler`
("Lifecycle: commands from a delivery commit in the next round", "a self-feeding
add/remove commits one round per activation and queues the trigger", "a delayed added
delivery is skipped when the trait is gone", "a delayed removed delivery keeps its
snapshot"); `test_trait_lifecycle_headless_behavior`.

### 8.6 Unordered output: why disjoint fields are not enough

Each case has two handlers `A` and `B` that write no common field.

1. **Spawns seen by an order-sensitive rule.** `A` spawns `Coin`, `B` spawns `Gem`,
   both carry `Pickup`, and a rule `each: Pickup` has `limit: 1`. Their creation order
   decides which entity the limited rule takes. Rejected:
   `archetype-reachability` "Observable spawn order must be defined". Tested:
   `test_archetype_reachability` "[spawn-order]", `test_spawn_order_headless_behavior`.
2. **Emitters with conflicting consumers.** `A` emits `Hit`, `B` emits `Heal`, the
   `Hit` consumer runs `h.hp = 0` and the `Heal` consumer runs `h.hp = 10`. If the
   program were accepted, its two linearizations would give:

   | Order | `Q` after generation 0 | Generation 1 | `hp` |
   |---|---|---|---|
   | `A`, `B` | `⟨(Hit, {OnHit}), (Heal, {OnHeal})⟩` | `0`, then `10` | `10` |
   | `B`, `A` | `⟨(Heal, {OnHeal}), (Hit, {OnHit})⟩` | `10`, then `0` | `0` |

   Rejected by the occurrence channel. Tested: `test_semantic` "Channel conflicts:
   occurrences race per generation".
3. **Consumers at different generations.** If the `Hit` consumer only emits `E3` and
   the `E3` consumer assigns `hp`, that run is at generation 2, after the `Heal`
   consumer in every order. Accepted, correctly.
4. **One net change from both.** §10 F1: accepted, and its route is fixed by the set of
   causes, so the result does not depend on the order of `A` and `B`. Tested:
   `test_lifecycle_route_ping_first_headless_behavior`,
   `test_lifecycle_route_pong_first_headless_behavior`.

### 8.7 A stale recipient, and an accumulation read in between

Stale recipient inside one activation:

```cactus
trait Victim
trait Marked
trait Keeper
trait Count:
    var n: int = 0

entity Doomed:
    Victim

entity Holder:
    Keeper
    Count

event Ping

rule Kill:
    each:
        Keeper
    on tick:
        destroy Doomed
        add Marked

rule Notify:
    each:
        Keeper
    on added Marked:
        emit Ping to Doomed

rule Hear:
    each:
        Victim
    on Ping:
        Holder[Count].n += 1
```

| Step | State |
|---|---|
| round 0 | `K = ⟨destroy Doomed, add Marked to Holder⟩` |
| round 1 | `Doomed ∉ L`; `added Marked` on `Holder` → Notify queues `(Ping, Doomed)` |
| R5 | `rcp ∉ L`: dropped; Hear does not run, `n = 0` |

Probe: `n = 0` after one frame; without the `destroy` line, `n = 1`. Tested for the
same rule outside commit rounds: `test_runtime_activation_scheduler`
"drain_event_cascade dispatches valid events and drops events targeting a
no-longer-valid entity", "a delayed occurrence whose recipient is gone is dropped at
delivery"; codegen test "drain_event_cascade drops a stale-recipient occurrence before
any dispatch".

Accumulation with a read in between: two entities `First` and `Second` carry
`Pool.level = 1.0e8`. `AddOne` (each Pool) runs `p.level += 1.0`; `Look` reads
`First[Pool].level`, ordered after `AddOne` (writer before reader); `TakeLarge` (each
Pool, `after: Look`) runs `p.level -= 1.0e8`.

| Cell | Normative steps | Result |
|---|---|---|
| `First.level` | `A = ⦃1.0⦄`; Look's read flushes: `rnd(1.0e8 + 1) = 1.0e8`; then `A = ⦃−1.0e8⦄`; final flush | `0.0`; Look saw `1.0e8` |
| `Second.level` | no non-Accum access between the writes: `A = ⦃1.0, −1.0e8⦄`; one flush: `rnd(1.0e8 + 1 − 1.0e8)` | `1.0` |

The backend gives the same values (Tested: `test_accumulation_per_cell_headless_behavior`;
§10 F3).

### 8.8 A pair pass with a sort and a two-sided limit

```cactus
trait Worker:
    var x: float = 0.0
    var job: int = 0
trait Site:
    var x: float = 0.0
    var code: int = 0

entity W1:
    Worker:
        x = 0.0
entity W2:
    Worker:
        x = 2.0
entity S1:
    Site:
        x = 1.0
        code = 1
entity S2:
    Site:
        x = 6.0
        code = 2

rule Assign:
    pairs:
        w: Worker
        s: Site
    order by:
        (w[Worker].x - s[Site].x) * (w[Worker].x - s[Site].x) asc
    limit: 1 per w, 1 per s
    on tick:
        w[Worker].job = s[Site].code
```

`1 per w` makes `w` writable (S4). The pass is eager (R2, step 3).

| Step | Rule | State after |
|---|---|---|
| 1 | R2 candidates | `(W1,S1)`, `(W1,S2)`, `(W2,S1)`, `(W2,S2)`, left-binding-major |
| 2 | R2c keys | `1`, `36`, `1`, `16`; sorted: `(W1,S1)`, `(W2,S1)`, `(W2,S2)`, `(W1,S2)`. `(W1,S1)` and `(W2,S1)` tie and keep domain order |
| 3 | R2b | keep `(W1,S1)`; skip `(W2,S1)`, since `S1` is used; keep `(W2,S2)`; skip `(W1,S2)`, since `W1` is used |
| 4 | R3 | `W1.job = 1`, `W2.job = 2` |

Result: each worker holds one site and each site one worker. The skipped `(W2,S1)` used
no capacity of `W2`, so `W2` still took `S2`. Without the tie rule `W2` could have
taken `S1` first and left `W1` with `S2`.

### 8.9 A reduction folds before its handlers write

```cactus
trait Team:
    var total: int = 0

entity Red:
    Team:
        total = 1
entity Blue:
    Team:
        total = 2

rule Pool:
    pairs:
        team: Team
        other: Team
    reduce per team:
        all = sum(other[Team].total)
    on tick:
        team[Team].total = all
```

| Step | Rule | State after |
|---|---|---|
| 1 | R2 candidates | `(Red,Red)`, `(Red,Blue)`, `(Blue,Red)`, `(Blue,Blue)` |
| 2 | R2a | group `Red`: `1 + 2 = 3`; group `Blue`: `1 + 2 = 3`, both read before any row runs |
| 3 | R3, group `Red` | `Red.total = 3` |
| 4 | R3, group `Blue` | `Blue.total = 3` |

Result: both totals are `3`. A fold run lazily, per group at its turn, would read
`Red.total = 3` for `Blue` and give `5`. `dsl-rule-reduce` excludes that: all aggregates
come from one snapshot ("Reduction scope and deterministic pipeline").

### 8.10 A reparent that would close a cycle, then a cascade

```cactus
trait Mark

entity R:
    Mark
entity C:
    Parent:
        parent = R
entity X:
    Mark

event Shuffle

rule Move:
    on Shuffle:
        add Parent to C: parent = X
        add Parent to X: parent = C
        destroy R
```

Before: `par(C) = R`; `R` and `X` are roots; `desc(R) = {C}`.

| Step | Rule | State after |
|---|---|---|
| 1 | R3 | `K = ⟨add Parent to C: X, add Parent to X: C, destroy R⟩`; the world is unchanged |
| 2 | R8, first command | `X ∉ {C} ∪ desc(C) = {C}`, so it applies: `par(C) = X` |
| 3 | R8, second command | `C ∈ desc(X) = {C}`, so it is a no-op and touches nothing |
| 4 | R8, third command | `desc(R) = ∅` now, so `L −= {R}` |
| 5 | R8, lifecycle | `C` carried `Parent` before and after; `X` gained nothing; `R` is destroyed and fires nothing: no change |

Result: `C` survives under `X`, `X` stays a root, and only `R` is gone. Both checks
read the world each command acts on. With the two `add Parent` commands in the other
order, `par(X) = C` would apply first and `C`'s move would be the no-op; then
`desc(R) = {C, X}`, and `destroy R` would take all three. Had `destroy R` come first, `C` would have been destroyed with it, and the later
`add Parent to C` would act on a stale target and do nothing.

### 8.11 A keep run that ends one fact and starts another

```cactus
trait Health:
    var current: float = 100.0
trait LowHealth
trait Log:
    var seq: int = 0

entity Journal:
    Log
entity Old:
    Health:
        current = 10.0
entity New:
    Health

event Note:
    kind: int

group facts:
    phase: fixed_tick

rule LowHealthFact:
    each:
        Health as hp
    group: facts
    where:
        hp.current < 30.0
    keep LowHealth

rule Entered:
    on added LowHealth:
        emit Note:
            kind = 1

rule Left:
    on removed LowHealth:
        emit Note:
            kind = 2

rule Record:
    on Note:
        Journal[Log].seq = Journal[Log].seq * 10 + Note.kind
```

Before the second `fixed_tick` activation: `Old` was created before `New`; the first
activation gave `Old` its `LowHealth` and set `seq = 1`; then the host set `Old` to
`100.0` and `New` to `10.0`.

| Step | Rule | State after |
|---|---|---|
| 1 | R2k candidates | `mem(dom) ∪` carriers `= {Old, New}`, by `ord`; `New` holds, `Old` does not |
| 2 | R2k commands | `K = ⟨remove LowHealth from Old, add LowHealth to New⟩` |
| 3 | R8, commands | `Old` loses `LowHealth`, `New` gains it |
| 4 | R8, lifecycle | changes ordered by first touch: `removed LowHealth` on `Old`, then `added LowHealth` on `New`; `Q = ⟨(removed, Left), (added, Entered)⟩` |
| 5 | R5, R6 | `Left` emits `Note(2)`, delivered to `Record`: `seq = 12`; then `Entered` emits `Note(1)`: `seq = 121` |

Result: `seq = 121`. Applying the two changes as two commands, all additions first,
gives `Q = ⟨(added, Entered), (removed, Left)⟩` and `seq = 112`: that is F9 (§10), and the
witness of L2 (§7.5). The fixture is `tests/fixtures/keep_order_runtime.cactus`.

### 8.12 A host edit behind a waiting host event

```cactus
pub extern event Ping
pub extern event Spark

event Smoke

trait Burning
trait Node
trait Log:
    var seq: int = 0
trait Counter:
    var n: int = 0

entity Journal:
    Log
    Counter
entity Torch:
    Node

rule Lit:
    on added Burning:
        emit Smoke

rule Record:
    on Smoke:
        Journal[Log].seq = Journal[Log].seq * 10 + 1

rule Pinged:
    on Ping:
        Journal[Log].seq = Journal[Log].seq * 10 + 2
        Journal[Counter].n += 1

rule Ignite:
    on Spark:
        add Burning to Torch
```

`Ignite` only makes `Burning` reachable on `Torch` (§7.6, T1's condition); `Spark` is never
posted. At the start `seq = 0` and `Torch` lacks `Burning`. The host posts `Ping`, then
submits `H = ⟨add Burning to Torch⟩`, then drains: `R = ⟨Ping, H⟩`.

| Step | Rule | State after |
|---|---|---|
| 1 | R11 | `Δ' := Δ(host) = ε`; the first request of `R` is `Ping` |
| 2 | §5, R1 | host activation of `Ping`: `D₀ = {Pinged}`; `seq = 2`, `n = 1` |
| 3 | R7, R9 | `Q = ε`, `K = ε`: the activation ends |
| 4 | R11, §5 | the next request is `H`: host activation with `D₀ = ∅`, `Q = ε`, `K = ⟨add Burning to Torch⟩`, producer the host |
| 5 | R7 | nothing to deliver; `K ≠ ε`, so a commit round runs |
| 6 | R8, commands | `Torch` gains `Burning` |
| 7 | R8, lifecycle | `added Burning` on `Torch`, causes `{host}`; R6: the host's edges are immediate, so `Q = ⟨(added Burning → Torch, {Lit})⟩`; `r = 1` |
| 8 | R5, R6 | `Lit` emits `Smoke`: `Q = ⟨(Smoke, {Record})⟩`; `Record` sets `seq = 21` |
| 9 | R7, R9 | `Q = ε`, `K = ε`: the activation ends; `Δ' = ε`, so the drain ends |

Result: `seq = 21`, `n = 1`. Submitting `H` before posting `Ping` gives `seq = 12`: `R` keeps
the host's order, and each request is its own activation. The fixture is
`tests/fixtures/interp/host_edits.cactus`.

### 8.13 A projection read in the next frame, and two patches of one entry

```cactus
trait Node:
    var heat: int = 1
trait Seen:
    var last: int = 0
trait Mark:
    var glow: int = 5
    var size: int = 7

entity N:
    Node
    Seen

rule Watch:
    each:
        Seen as s
        Mark as m
    on tick:
        s.last = m.glow * 10 + m.size

rule Heat:
    each: Node as n
    after: Watch
    on tick:
        n.heat += 1

rule Paint:
    each: Node as n
    on render:
        project Mark:
            glow = n.heat

rule Grow:
    each: Node as n
    after: Paint
    where: n.heat > 2
    on render:
        project Mark:
            size = n.heat
```

`phase(Mark) = render`, `d_Mark = (glow 5, size 7)`. The contracts of `Paint` and `Grow`
overlap on `Mark`, so they need the `after:`, though the trace shows that both orders
give the same entry.

| Step | Rule | State after |
|---|---|---|
| Frame 1, `tick` | §5 | `phase(Mark) ≠ tick`: nothing cleared; `P_Mark = ∅` |
| `Watch` | R2 | no candidate: `N ∉ dom P_Mark`; `last = 0` |
| `Heat` | R3 | `heat = 2` |
| Frame 1, `render` | §5, R3 | `clear`; `Paint`: `P_Mark(N) = d ⊲ (glow 2) = (2, 7)`; `Grow`: `2 > 2` is false |
| Frame 2, `tick`, `Watch` | R2, R3 | the table was carried over the frame boundary: `last = 2 · 10 + 7 = 27` |
| `Heat` | R3 | `heat = 3`; `P_Mark(N)` is still `(2, 7)`, though `Paint`'s input changed (P3) |
| Frame 2, `render` | §5, R3 | `clear`; `Paint` then `Grow`: `d ⊲ (glow 3) ⊲ (size 3) = (3, 3)`; the other order, `Grow` then `Paint`: `d ⊲ (size 3) ⊲ (glow 3) = (3, 3)` (P2) |
| Frame 3, `tick`, `Watch` | R3 | `last = 33` |

With replacement instead of a patch, the two orders of frame 2 would give `(3, 7)` and
`(5, 3)`. The fixture is `tests/fixtures/interp/projections.cactus`.

### 8.14 A round through a final variant, and a spawn whose child fails

```cactus
state EnemyMode:
    Idle
    Chasing:
        var speed: int = 1
    Attacking
    Dying final:
        var elapsed: int = 0
        var cause: int = 9

trait Board:
    let size: int = 4
trait Cell:
    let board: entity_id
    let x: int in range(0, board[Board].size)
trait Row

template Line(at: int):
    Row
    children:
        entity Slot:
            Cell:
                board = Field
                x = at
```

`Orc` starts in `Idle` and `Field` carries `Board`. One `tick` handler `Drive` issues five
commands. Rules on `removed Idle`, `added Chasing`, `added Attacking`, `added Dying as d`
and `added Row` append the digits 1, 2, 3, `4 + d.elapsed` and 5 to `Log.seq`.

| Command | Rule | Slot of `Orc`, and other effects |
|---|---|---|
| start | §3.1 | `(Idle, ∅)` |
| `add Chasing` | R8 | `(Chasing, (speed 1))`; touches `Idle` and `Chasing` |
| `add Dying: elapsed = 5` | R8 | `(Dying, (elapsed 5, cause 9))`; touches `Chasing` and `Dying` |
| `add Attacking` | R8, T1 | unchanged: the slot is final; touches nothing |
| `spawn Line(at = 3)` | R8 | `ok_Cell`: `Field` is live with `size = 4` and `0 ≤ 3 < 4`; `Line` and `Slot` are made |
| `spawn Line(at = 4)` | R8, T4 | `4 < 4` is false: neither `Line` nor `Slot` is made; its handle is stale |

Net changes: `Idle` was carried and is not now, `Dying` the other way round, `Chasing` is
absent on both sides (T3), and one `Row` arrived. By first command the order is
`removed Idle`, `added Dying`, `added Row`, so `seq = ((0·10 + 1)·10 + 9)·10 + 5 = 195`.

In later frames `add Dying` and `remove EnemyMode` do nothing, `set EnemyMode.Dying` with
`elapsed = 8` still applies and keeps `cause`, and `destroy Orc` drops the slot. The
fixture is `tests/fixtures/interp/states_and_ranges.cactus`.

## 9. Correspondence

| Model element | Normative requirement | Implementation | Reference interpreter | Evidence |
|---|---|---|---|---|
| R1 linearization | handler-execution-graph: "An activation denotes a trace", "Dependency levels are the canonical form of the trace" | `compute_handler_schedule` (`execution_graph_scheduler.cpp`); stable order in codegen; `linearization_harness.hpp` | `ProgramIndex::handlers_for` (stable order, unreachable handlers skipped), `Machine::run_set` | Tested: `test_linearization_sample_headless_behavior`, `test_linearization_commuting_headless_behavior` |
| R2 candidates, creation order | handler-contracts: "Selectionless handler cardinality"; DSL §4.7; philosophy: "Predictability is a first-class design goal", item 8; dsl-pair-relations: "Pair passes use deterministic membership snapshots", "Pair relation semantics are directed and finite" | `system_emitter.cpp` creation-ordered passes (`creation_ordered`, `CreationOrdinal`); pair plans (`pass_plan.cpp`) | `Machine::candidates` | Tested: `test_spawn_order_headless_behavior`; targeted routing: codegen tests "targeted unary handler runs at most once for the recipient, gated on its selection"; `test_staged_predicates_headless_behavior` "a targeted pass keeps only tuples incident to the recipient", "self-tuples survive binding filters" |
| R2 gate (`when:` once) | dsl-when-clause: "`when:` evaluates once per pass" | `emit_when_gate` | `Machine::run_pass` | Tested: `test_named_entity_access_headless_behavior` "a write during the pass does not close the gate for that pass"; `test_reference_interpreter` "§10 F7: …" |
| R2 plain and eager passes | dsl-where-clause: "`where:` evaluates once per pass, against the already-selected domain"; expression-staging: "An expression is lifted only when the pass can't change its inputs" | `stage_rule_clauses` (`semantic_analyzer.cpp`); staged guards in `system_emitter.cpp` | `Machine::run_pass` | Tested: `test_staged_predicates_headless_behavior` "a predicate on a field the pass writes sees live values"; `test_pairs_limit_headless_behavior` "a where:-rejected candidate cannot consume a limited slot"; `test_reference_interpreter` "A reduced pass filters every row before its first handler" |
| R2a fold | dsl-rule-reduce: "Global and outer-grouped empty-input behavior", "Reduction scope and deterministic pipeline", "Reduction numeric edge behavior", "Product fold order" | reduction plans (`reduction_plan`), generated folds | `Machine::fold` | Tested: `test_team_score_reduce_headless_behavior` "aggregates come from the input snapshot, not from earlier handlers", "int sums wrap and float sums are exact", "a team without members still gets one activation" |
| R2b limit | dsl-rule-limit: "Limit selection is deterministic", "Two-sided limit selects a greedy matching" | `emit_limit_admission`, `emit_pair_limit_replay` | `Machine::select` | Tested: `test_pairs_limit_headless_behavior` |
| R2c sort | dsl-rule-order-by: "Sort-key order is total and ties break by creation order" | `emit_keyed_sort`, `cactus::num::key_order` | `Machine::sort_rows` | Tested: `test_pairs_order_by_headless_behavior` "pair tuples with equal sort keys keep left-binding-major creation order" |
| R2 repeat | dsl-rule-repeat: "The pass runs exactly N times" | the pass loop in `EnttSystemEmitter::emit_system` | `Machine::run_pass` | Tested: `test_rule_repeat_headless_behavior` |
| S6, §7.3 Lemma | dsl-rule-limit: "A limited pass's filters can't see its own writes" | the limit check beside `stage_rule_clauses` | not needed: the interpreter runs the eager reading | Tested: `test_semantic` "[limit-own-writes]" |
| R3 live reads, writes | phase-activation-model: "Activation commit boundary"; handler-contracts: "Field writes carry a write kind" | generated handler bodies | `Machine::read_place`, `write_place`, `assign` | Tested: `test_semantic` "[write-kinds]"; values in 8.1: Code |
| R3 deferred command values | dsl-deferred-set: "`set` values are evaluated when the statement runs" | `queue_structural_command` (`runtime.hpp`) | `Machine::run_statement` evaluates `set` values into a `Command` | Tested: `test_deferred_set_headless_behavior` |
| R3 fresh spawn identity | dsl-entity-id-total-semantics: "A stale handle stays stale for the life of its world" | `reserve_entity`, `create_reserved` (`runtime.hpp`) | `Machine::spawn`, `World::issue` | Tested: `test_entity_handle_reuse_headless_behavior`, `test_runtime_entity_allocator` |
| R4 flush | dsl-numeric-semantics: "Float accumulation into one field is exact" | `AccumulationPlan` (`accumulation_plan.cpp`), `AccumulatedDeltas` (`cactus_runtime.hpp`), `generated_flush_accumulations` | `Machine::accumulate`, `flush`, `flush_all` (exact `Sum<float>` per lane) | Tested: `test_exact_accumulation_headless_behavior`, `test_accumulation_per_cell_headless_behavior`, `test_accumulation_storage_move_headless_behavior`, `test_runtime_stdlib` "accumulated deltas: …", codegen "[write-kinds]"; accesses with no site: Code (§6.4) |
| R5 stale drop | targeted-event-delivery: "Targeted delivery obeys total entity semantics" | `deliverable`, `drain_event_cascade` (`runtime.hpp`) | `Machine::deliverable` | Tested: `test_runtime_activation_scheduler`, codegen stale-recipient test |
| R5 revalidation | dsl-trait-lifecycle-triggers: "Lifecycle cycles are delayed" | `lifecycle_change_holds` (`runtime.hpp`) | `Machine::deliverable` | Tested: `test_runtime_activation_scheduler` "Lifecycle: a delayed added delivery is skipped when the trait is gone" |
| R6 split, delayed edges | handler-execution-graph: "Every event cycle passes through a delay" | `classify_delivery_cycles`, `mark_delayed_edges` (`delivery_cycles.cpp`); `route_admits`, `DeliveryRoute` (`runtime.hpp`); `DeliveryPlan` (`cpp_entt_codegen.cpp`) | `Machine::split`, `immediate` | Tested: `test_delivery_cycles`, `test_runtime_activation_scheduler` "route_admits splits consumers by the producer's cycle", codegen "[delivery-cycles]" |
| Generations | handler-execution-graph: "Occurrences are delivered in generations" | FIFO `event_queue` in `drain_event_cascade` | FIFO `queue_` in `Machine::run_activation` | Tested: `test_generations_headless_behavior` |
| R7, R8 commit rounds | dsl-trait-lifecycle-triggers: "Net-change firing per commit round", "Deterministic delivery order", "Destroyed entities fire no lifecycle trigger"; DSL §5.3 | `commit_activation`, `LifecycleTrackers::deliver`, `LifecycleTracker::collect` (`runtime.hpp`) | `Machine::commit_round`, `Touches` | Tested: `test_runtime_activation_scheduler` "Lifecycle: …", `test_trait_lifecycle_headless_behavior`; causes of a net change: `test_runtime_activation_scheduler` "Lifecycle: a change with several causes …", "… whose causes all share …", "only commands in the net change's direction …", `test_lifecycle_route_*_first_headless_behavior` (F1) |
| R8 command table | DSL §4.4, §5.3; dsl-deferred-set: "`set` ordering against other commands" | `StructuralCommand`, generated command lambdas | `Machine::apply`, `remove`, `set` | Tested: `test_deferred_set_headless_behavior`, `test_runtime_activation_scheduler` "commit_activation with no lifecycle trackers applies queued commands exactly once" |
| R8 hierarchy rows | dsl-hierarchical-entity-templates: "Hierarchical archetype creation …"; stdlib-hierarchical-transforms: "stdlib extern rules delete descendants recursively"; hierarchy-forest: "Reparenting is a commit command that never forms a cycle" | `emit_spawn_child_expansion` (`system_emitter.cpp`); `destroy_entity_recursive`, `reparent_would_cycle` (`runtime.cpp`) | `Machine::spawn`, `Machine::apply` | Tested: `test_hierarchy_reparent_headless_behavior` "a reparent under its own descendant does nothing", "of two reparents forming a cycle in one commit, the second does nothing", "discarding a hand destroys the item it carries"; `test_runtime_hierarchy`; `test_reference_interpreter` "§8.10: …" |
| §7.1 forest lemma | hierarchy-forest: "The hierarchy is a forest", "Declared entities form a forest and load parent-first" | the declared-cycle check (`test_hierarchy_forest`); `reparent_would_cycle` | `Machine::apply` | Tested: `test_hierarchy_forest`; the step cases: as the R8 hierarchy rows |
| §7.1 range loops, `text.format` | dsl-bounded-foreach; stdlib-text | `emit_range_foreach_stmt`; `std::format` emission (`system_emitter.cpp`) | `Machine::run_statement`, the evaluator's `text.format` | Tested: `test_reference_interpreter` range and format cases; native: every headless fixture that uses them, through the differential harness |
| R10 phase clock | philosophy: "Delayed occurrences belong to the producing clock" | `deliver_delayed_events`, `emit_phase_batch` | `Machine::run_activation` puts `delayed_[φ]` ahead of `Q` | Tested: `test_delivery_clocks_headless_behavior`, `test_runtime_activation_scheduler` "delayed occurrences keep production order and recipient" |
| R11 host clock | same | `emit_host_clock_entry_points` (`generated_drain_external_events`) | `Machine::drain_host` | Tested: `test_delivery_clocks_headless_behavior` (load chain), `test_commit_notify_loop_headless_behavior`, codegen "a deferred internal event runs as its own activation with its target" |
| R12 teardown | same | no drain after `unload` | `Interpreter::stop`, `Machine::discard_delayed` | Tested: `test_delivery_clocks_headless_behavior` (unload step) |
| Startup arrival | dsl-trait-lifecycle-triggers: "Load-time entities fire added before load" | `LifecycleTrackers::deliver_arrivals` | `Machine::arrive` | Tested: `test_runtime_activation_scheduler` "Lifecycle: arrivals follow creation order, then trait order" |
| §7.2 depth `H` | handler-execution-graph: "Activation cascade depth is static" | `record_activation_depths` | not in slice 0 (static) | Tested: `test_delivery_cycles` depth cases |
| §7.3 C1 | handler-execution-graph: "Contract conflict edges are oriented only by meaningful rules", "Commuting writes add no edge", "Own-row accesses on disjoint domains do not conflict" | `pair_conflict`, `conflict_reasons`, `domains_disjoint`, `own_row_traits` | not in slice 0: the interpreter runs one linearization | Tested: `test_semantic` "Commuting writes: …"; `test_semantic_disjoint_domains`; `test_linearization_disjoint_headless_behavior` |
| S2 native reads | handler-contracts: "Native stdlib reads are part of the caller's contract" | `native_field_reads` (`native_field_reads.cpp`), `add_contract_call_effects` (`semantic_analyzer.cpp`) | not in slice 0: no interpreter native reads `w` | Tested: `test_semantic` "Native field reads: …", `test_native_result_ordering` "Native field reads: …", `test_native_field_reads_headless_behavior`, `test_native_field_reads_swapped_headless_behavior`, codegen "a native read of a buffered field flushes it on entry" (F2) |
| S2 contract audit | handler-contracts: "Contracts are audited against real accesses", "Every summarized native runs under audit" | `contract_audit_emitter.cpp`, `contract_audit.hpp` | not in slice 0 | Tested: `test_contract_audit_headless_behavior`, `ContractAuditNativeCoverageTests`, `ContractAuditUntakenFailureTests`, and every headless test built with `CONTRACT_AUDIT` |
| §7.3 C2–C4 | handler-execution-graph, channel conflicts and disjoint domains | `command_conflicts`, `contested_trait`, `find_commit_checks`, `own_row_command`, `OccurrenceReach`, `RunConflicts`, `ConflictNodes` | Static check | `test_semantic` and `test_program_linker` cover ordered conflicts. F15 and F21 are covered by the hierarchy order tests, `test_semantic_disjoint_domains` and `test_linearization_hierarchy_headless_behavior`. F16, F19, F20 and F22 are covered by `test_semantic_commit_order`, `test_commit_order_headless_behavior`, `test_merged_delivery_headless_behavior` and `test_linearization_commit_order_headless_behavior`. |
| §7.3 C5 | handler-contracts, coverage of native accesses | `add_contract_call_effects`, `contract_audit_emitter.cpp` | Static check and runtime audit | Tested: the effects probe under `--contract-audit`; `test_semantic` holds the reviewed list of native functions that act |
| §7.3 spawn order | archetype-reachability, observable spawn order | `spawn_order_conflicts`, `order_observer` | Static check | `test_archetype_reachability` covers row observers. `test_semantic_commit_order` and `test_spawn_query_order_headless_behavior` cover queries (F18). |
| §7.4 structural liveness | archetype-reachability; handler-execution-graph: "A trigger with no producer is a compile error" | `archetype_reachability.cpp` | not in slice 0 (static) | Tested: `test_archetype_reachability` |
| Trace 8.1 | as R2, R3, R8 | — | `test_reference_interpreter` "§8.1: …" | Tested by the reference interpreter only; no native test checks a live value read next to an unchanged membership in one activation |
| Trace 8.2 | as §7.3 C1 | — | `test_reference_interpreter` "§8.2: …" (the run; the rejection is static) | Tested (see trace) |
| Trace 8.3 | phase-activation-model: "Activation commit boundary" | — | `test_reference_interpreter` "§8.3: …" | Tested: codegen commit test. `exists` on a reserved handle before commit: Code (`reserve_entity`); Missing test |
| Trace 8.4 | as R6, R10 | — | `test_reference_interpreter` "§8.4: …", on `delivery_clocks_runtime.cactus` | Tested: `test_delivery_clocks_headless_behavior` |
| Trace 8.5 | as R8, R5 | — | `test_reference_interpreter` "§8.5: …" (both halves) | Tested (see trace) |
| Trace 8.6 | as §7.3 | — | not run: every case is a static rejection | Tested (see trace) |
| Trace 8.7 | as R5, R4 | — | `test_reference_interpreter` "§8.7: …" (both halves) | Stale drop Tested. Stale drop after a commit round: Probe, Missing test. Accumulation scope: Tested (`test_accumulation_per_cell_headless_behavior`) |
| Trace 8.8 | as R2b, R2c | — | `test_reference_interpreter` "§8.8: …" | Tested by the reference interpreter; the backend's two-sided limit: `test_pairs_limit_headless_behavior` |
| Trace 8.9 | as R2a | — | `test_reference_interpreter` "§8.9: …" | Tested: `test_team_score_reduce_headless_behavior` "aggregates come from the input snapshot, not from earlier handlers" |
| Trace 8.10 | as R8 hierarchy rows | — | `test_reference_interpreter` "§8.10: …" | Tested: `test_hierarchy_reparent_headless_behavior` (the cycle no-op); the saved child: by the reference interpreter |
| §3.1 `Rows`, R8 row commands | dsl-relations: "A row is identified by its pair of ends", "A row lives only while both ends are valid", "Stored relation commands" | `RelationStore` (`relation_store.hpp`): creation-ordered vector, `add` in place, `erase_from`/`erase_to` on end loss | `World` relation rows | Tested: `test_relations_headless_behavior` |
| R2 row domains, R2d tests | dsl-relations: "Relation rows as rule bindings", "Relation tests in `where:`", "Two relation rows join by their endpoints", "Joined row passes preserve order and activation timing" | row plans in `pass_plan.cpp`, `for_each_live` | `Machine::candidates` over rows | Tested: `test_relation_row_joins_headless_behavior`, `test_relation_endpoint_limits_headless_behavior`, `test_relation_end_reads_headless_behavior` |
| R2d derived relations | dsl-relations: "Closure rows are reachability", "Shortest rows carry the first step and the cost", "Components map every member to its oldest member", "Derived relations are current, unsaved and bounded" | `ClosureCache`, `RouteCache`, `ComponentCache` (`derived_relations.hpp`), repaired per read key | recomputed from the snapshot once per pass | Tested: `test_derived_relations_headless_behavior`; repair: `incremental-shortest-relations` check build |
| R2k keep runs, §7.5 | dsl-rule-keep: "Kept trait presence follows rows", "A keep run is one creation-ordered sequence of commands"; dsl-relations: "A relation keep run is a sequence of row commands" | one structural command per keep pass (`emit_keep_batch_command`, `apply_keep_block`); `RelationStore::keep`, `drop_unstamped` | the translation of R2k, run in full | Tested: `test_generalized_keep_headless_behavior`, `test_keep_order_headless_behavior` (F9), `test_relation_keeps_headless_behavior`, `test_reduced_relation_keep_headless_behavior`, `test_relation_row_projection_headless_behavior` |
| Trace 8.11 | as R2k, R8, R5 | — | `test_reference_interpreter` "§8.11: …" | Tested: `test_keep_order_headless_behavior` |
| §5 host edit, R11 | dsl-trait-lifecycle-triggers: "A host edit fires triggers like a rule's commands", "A host edit changes a let field only by replacing its trait"; reference-interpreter: "Host edits run as host-clock activations", "Illegal host edits are rejected" | differential builds only: generated `reference_diff_host_edit` (`emit_reference_diff_host_edit`), `HostCommand` (`host_edit.hpp`), `EntityRanks::entity` | `Machine::submit`, `Machine::drain_host`, `Machine::host_command` | Tested: `test_reference_interpreter` "[host-edit]"; native: `test_host_edits_headless_behavior` |
| §7.6 `Legal(P)` | reference-differential-testing: "Host edits stay within what the compiler relies on" | — | the generator in `tests/reference_diff_host.hpp` builds only legal words; `Machine::host_command` rejects the rest | Tested: `test_reference_diff_host` |
| Trace 8.12 | as §5, R11, R8, R5 | — | `test_reference_interpreter` "§8.12: …" | Tested: `test_host_edits_headless_behavior` (native) |
| §3.1 `P`, §5 clear, R3 Project | dsl-projected-traits: "Projected trait values are coalesced, not accumulated"; DSL §3.16, §4.1.1; backend-cpp-entt: "cpp-entt backend coalesces projected registry components" | `project_trait`, `reset_projected` (`runtime.hpp`); `DecoratedProgram::projection_phase` | `World::project`, `World::clear_projected`, `Machine::activate` | Tested: `test_projection_patches_headless_behavior`; `test_reference_interpreter` "[projection]" |
| §7.7 P3 | DSL §3.16: "a program cannot tell the difference"; projection-fusion | `fusion_plan_of`, `fused_entry` | the table is always stored | Tested: the differential comparison, whose native dump computes a fused entry |
| R2w, §7.7 W1 | rule-tree-walks; backend-cpp-entt: "Tree walks are linear" | `tree_walks.cpp`; `TreeWalkOrder`, `run_tree_walk` (`runtime.hpp`): creation order for one rule when no rule can reparent, else by depth | `Machine::run_walk`, always by depth | Tested: `test_tree_walks_headless_behavior`, `test_tree_walk_strategies_headless_behavior`; `test_reference_interpreter` "[tree-walks]"; proved for a model by `TreeWalk.walkSolves` |
| §6.9 N, §7.7 N1 | handler-contracts; DSL §3.11.1 | drawing rules and graphics-only extern rules | `is_world_neutral` (`reference_externs.cpp`); such handlers are not indexed | Tested: `test_reference_interpreter` "[neutral]" |
| §6.9 T, §7.7 T1 | stdlib-hierarchical-transforms | `propagate_hierarchy` (`runtime.cpp`), `DepthOrder` when a rule can reparent | `Machine::propagate_transforms` | Tested: `test_reference_interpreter` "[propagation]"; `test_runtime_hierarchy`; `test_propagation_reparent_headless_behavior` (a younger parent) |
| §6.9 S | reference-interpreter: "The screen size is host state read between activations" | `screen_size` | `Interpreter::set_screen_size`, `Machine::measure_screen` | Tested: `test_reference_interpreter` "[screen]" |
| §3.6 assets, §7.7 A1 | reference-interpreter: "Asset values are references to declarations"; backend-cpp-entt: "The differential dump writes asset handles by name" | the handle constants; the asset name table in differential builds | `AssetValue` | Tested: `test_reference_interpreter` "[asset]"; `test_reference_dump_assets_headless_behavior` |
| Trace 8.13 | as R3 Project | — | `test_reference_interpreter` "§8.13: …" | Tested by the reference interpreter; the patches: `test_projection_patches_headless_behavior` |
| §3.1 `Σ_S`, R8 state commands, §7.8 T1–T3 | dsl-exclusive-states: "Exactly one variant per carrier", "Add swaps the variant", "Removing a state", "Final variants are never left" | the slot and the variant as two components: `enter_state`, `leave_state` (`runtime.hpp`) | `World::variant` computes the slot from the variant's record; `Machine::add`, `Machine::remove` | Tested: `test_exclusive_states_headless_behavior`; `test_reference_interpreter` "[state]" |
| R3 Match | dsl-trait-pattern-match; dsl-exclusive-states: "State match"; dsl-entity-id-total-semantics | generated membership tests and slot switches (`system_emitter.cpp`) | `Machine::run_match`, `Machine::match_value` | Tested: `test_reference_interpreter` "[match]" |
| R8 `ok_T`, §7.8 T4, T5 | dsl-ranged-let-fields: "A ranged value is checked when its trait value is made" | generated `check_ranges_*` functions (`range_checks.cpp`) | `Machine::in_range` | Tested: `test_ranged_fields_headless_behavior`; `test_reference_interpreter` "[range]" |
| §7.8 T7 | dsl-rule-keep: "A kept value out of range leaves its recipient unchanged", "A failed kept value is reported when it is evaluated" | the check argument of `apply_keep_block` (`emit_keep_range_check`); in check mode, of `check_kept_unchanged` and `check_kept_delta` | `Machine::keep_trait` issues `add` commands, which `Machine::add` guards | Proved for the model in `formal/Cactus/Keep.lean`. Tested: `test_range_keeps_headless_behavior`; `test_reference_interpreter` "[range]" |
| R8 `p(ν)`, §7.8 T7 clamped keeps | dsl-clamped-fields: "A clamped field holds only values inside its bounds"; dsl-rule-keep: "A kept value is projected onto its clamped bounds"; reference-interpreter: "Clamped fields are projected when a value is complete" | storage listeners (`emit_clamp_listeners`); `emit_clamp_projections` in `emit_keep_add` for a kept value | `Machine::project_clamped`; crossed bounds in `Machine::in_range` | Proved for the model, over integers, in `formal/Cactus/Keep.lean`. Tested: `test_clamped_keeps_headless_behavior`; `test_reference_interpreter` "[clamped]" |
| R3 lifecycle alias | dsl-trait-lifecycle-triggers | the trigger's alias in generated handlers | the alias as a trait argument, with the occurrence's snapshot | Tested: `test_reference_interpreter` "[lifecycle-binding]" |
| Trace 8.14 | as R8 | — | `test_reference_interpreter` "§8.14: …" | Tested by the reference interpreter |

Every test named above was run on the current tree while writing this document and
passed: `test_delivery_cycles`, `test_runtime_activation_scheduler`,
`test_delivery_clocks_headless_behavior`, `test_generations_headless_behavior`,
`test_exact_accumulation_headless_behavior`, `test_linearization_commuting_headless_behavior`,
`test_linearization_sample_headless_behavior`, `test_spawn_order_headless_behavior`,
`test_trait_lifecycle_headless_behavior`, `test_deferred_set_headless_behavior`,
`test_commit_notify_loop_headless_behavior`, `test_semantic` tags
`[handler-execution-graph]`, `[write-kinds]`, `[channels]`, `[unorientable]`,
`test_codegen_entt` tags `[delivery-cycles]`, `[trait-lifecycle]`, `[write-kinds]` and
the named codegen cases, and `test_archetype_reachability` `[spawn-order]`.
`flush-accumulation-per-cell` added `test_accumulation_per_cell_headless_behavior`,
`test_accumulation_storage_move_headless_behavior` and the `test_runtime_stdlib`
"accumulated deltas: …" cases. `route-merged-lifecycle-changes` added
`test_lifecycle_route_ping_first_headless_behavior`,
`test_lifecycle_route_pong_first_headless_behavior` and three
`test_runtime_activation_scheduler` "Lifecycle: …" cases. `declare-native-field-reads`
added `test_native_field_reads_headless_behavior`,
`test_native_field_reads_swapped_headless_behavior`, the `test_semantic` and
`test_native_result_ordering` "Native field reads: …" cases and the codegen case "a
native read of a buffered field flushes it on entry".

**Differential comparison.** Every headless-behavior fixture also runs in the
reference interpreter with one scenario: load, 120 frames at `dt = 1/60`, then unload.
Before each frame from the second on, with probability 1/4, the harness submits one
seeded host edit of 1–3 commands within `Legal(P)` (§7.6) to both sides. The seed is
derived from the test target's name, or taken from `CACTUS_REFERENCE_DIFF_SEED`, and a
failure prints it with every edit submitted. The two world dumps (entities by creation
rank, fields as exact values, delayed occurrences with clock and recipient) must be
equal after every step. This is whole-world evidence for R1–R12, for the startup
arrivals and for host edits (§7.6) on each fixture compared: the test checks every
field, not only the fields a test names. 196 headless fixtures and 47 perf benchmarks
are attached. 121 headless fixtures and 37 benchmarks are compared and equal at every
step, all but five of the headless ones with 20 to 41 host edits, among them `delivery_clocks`,
`commit_notify_loop`, `exact_accumulation`, the two `lifecycle_route_*` orders,
`lifecycle_without_delay`, `accumulation_per_cell`, `game_pace`, `phase_rate` and
`frame_step`; for pair passes, `reduce:`, `limit:`, `order by:` and `repeat:`
`pairs_limit`, `pairs_order_by`, `spatial_join_tuples`, `pair_handler_return`,
`team_score_reduce`, `order_by_total`, `deterministic_target_selection` and
`rule_repeat`; for range loops, template uses and child trees `function_loops`,
`parameterized_templates`, `persistence_hierarchy`, `cross_domain_spatial_join` and
`parallel_handlers`; and for relations and keep `relation_row_joins`,
`relation_endpoint_limits`, `relation_end_reads`, `relation_keeps`,
`reduced_relation_keep`, `relation_row_projection`, `generalized_keep`, `keep_chains`,
`incremental_keep`, `keep_order` and the three churn fixtures `keep_churn`,
`relation_churn` and `route_churn`, whose seeded drivers make kept facts, rows and
repaired routes change every few frames, and `host_edits` (Trace 8.12); and for
projections and the render stack `projection_patches`, `propagation_reparent`,
`reference_dump_assets`, `fused_projection_changes`, `drawn_picture`,
`drawn_picture_volume`, `transform_hierarchy`, `camera_view` and `flat_renderers`; and
for states, `match` and ranged fields `exclusive_states`, `state_transitions`,
`ranged_fields`, `trait_lifecycle`, `host_edit_states` and the four churn fixtures
`state_churn`, `range_churn`, `range_keeps` and `clamped_keeps`. 172 of 235 attached programs are compared. 63 are skipped as outside the
interpreter's fragment. A skip names every reason; the most common are extern rules with
no definition (30 programs), world queries (25), `on lost` (17), the size functions of
`std.ui` (14) and `first_hit` (8).
Fixtures built with the linearization harness, and
the 4 headless tests that do not use the shared fixture function, are not attached. No difference is listed in
`tests/reference_diff_known.txt`. The first run found five kinds of difference. All
five were interpreter or harness gaps, not backend bugs:
- a root frame did not end with a host drain;
- traits with asset handles were accepted;
- `as` was accepted on a lifecycle trigger;
- a program with no `use` was linked with std.core, which the compiler does not do;
- `std.persistence` events were accepted, though only the native host answers them.
  They are now outside the fragment.

Child trees brought three more, again none a backend bug:
- the interpreter's dump named an identity by its issue number, the native one by its
  creation rank; the two orders differ once a tree's children are issued at apply. Both
  now write the creation rank;
- a `spawn` or `add` that could make a second carrier of a `single` trait was accepted,
  though the interpreter does not enforce `single`. It is now outside the fragment;
- a fixture read an event payload as `ping.k`. The DSL binds only the event's name and
  its alias, and the backend compiled the lowercase name only because it is the name of
  its C++ parameter. The fixture now writes `Ping.k`; the frontend still accepts an
  unknown name before a member access.

Host edits brought one more, in `named_entity_access` and `persistence_named_entity`,
again not a backend bug: the interpreter ran a handler that names `Game[Match]` after
`Game` was destroyed, and failed on the read. A handler runs a pass only while each
entity it names is alive and carries the named trait (dsl-named-entity-access), and the
interpreter now checks this before each pass. Only an edit reached it: the fixtures' own
scenario never sets the flags that destroy `Game`.

The render stack brought the first backend bug that only the comparison found (F11), in
a perf fixture whose host edits change the source of a fused projection. The state churn
fixture brought the second (F12): `add` on a carrier kept the fields it did not name.

## 10. Findings

Each finding states the gap, a minimal witness, the evidence, the claim it limits,
options to resolve it, and their impact. A finding that needs a behavior change needs
its own proposal. `list-activation-semantics-gaps` listed F1 and F2 as known gaps and
resolved F4 and F5. `flush-accumulation-per-cell` resolved F3.
`route-merged-lifecycle-changes` resolved F1. `declare-native-field-reads` resolved F2.
`order-projected-membership-observers` resolved F6. `add-reference-interpreter` found F7. `add-pair-passes-to-reference-model` resolved F7, and found and resolved F8.
`add-relations-and-keep-to-reference-model` found and resolved F9.
`add-render-stack-to-reference-model` found F10, and found and resolved F11.
`make-projection-conflicts-field-precise` resolved F10. `check-ranged-keep-values` resolved F13.
`clamp-kept-values` resolved F14. `add-singles-to-reference-model` found and resolved F23 and F24.
`observe-spawn-order-in-pairs` resolved F25. `order-entities-by-creation` found and resolved F26.
`walk-parent-tree-in-rules` found and resolved F27.

### F1. One net lifecycle change from two producers takes the first producer's route

**Gap.** `dsl-trait-lifecycle-triggers` fires one delivery per net change of
`(e, T)` per round, and delays a delivery that travels along a delayed lifecycle edge.
When commands of two handlers cause one net change, the text does not say whose edge
the delivery travels along. The backend takes the producer of the first command
(Code: `LifecycleTrackers::deliver` uses the first change's `component`). The
occurrence-channel rule treats the two producers' reaches separately: one reaches the
consumer through a delayed edge, the other at round 1, so it finds no race and adds no
edge. The command order then follows the stable topological order, which is
declaration order for unordered handlers.

**Witness (Probe).**

```cactus
module lifecycle_route

use std.core

trait Mark
trait Body:
    var runs: int = 0

entity Target:
    Body
    KeepOnLoad

event Ping
event Pong

rule SendPing:
    on tick:
        emit Ping to Target

rule SendPong:
    on tick:
        emit Pong to Target

rule Loop:
    each:
        Body
    on Ping:
        add Mark

rule Other:
    each:
        Body
    on Pong:
        add Mark

rule React:
    each:
        Body as b
    on added Mark:
        b.runs += 1
        emit Ping to Target
```

`Loop` and `React` form a cycle, so `Loop → React` is delayed; `Other → React` is
immediate. Both orders compile. After one frame `runs` is `0` when `SendPing` is
declared first and `1` when `SendPong` is declared first; after the next frame both
are `1`.

**Affected claims.** Determinacy (`language-philosophy`, scenario "Source layout does
not change behavior"); §7.3 C3; "An activation denotes a trace".

**Options.**

1. Define the route by the set of producers: a delivery is immediate to a consumer
   when any causing producer has an immediate edge to it. The net change then does
   not depend on command order. Syntax: none. Behavior: changes the timing of such
   deliveries in programs like the witness. Authoring: none.
2. Treat a delayed reach and an immediate reach of one lifecycle consumer from two
   unordered producers as a race in the occurrence channel, and report an
   unorientable conflict. Syntax: none. Behavior: rejects programs like the witness;
   authors add one `after:`. Authoring: one ordering line where needed.

**Resolved.** `route-merged-lifecycle-changes` took option 1. A net change's route comes
from every handler whose command in the round moved `T` in the change's direction (R8),
so the witness gives `runs = 1` after the first frame in both orders. Tested:
`test_lifecycle_route_ping_first_headless_behavior`,
`test_lifecycle_route_pong_first_headless_behavior`, `test_runtime_activation_scheduler`
"Lifecycle: a change with several causes is immediate when any cause is off the
consumers' cycle".

### F2. Native world reads are not ordered against field writers

**Gap.** `std.transform` and `std.ui` functions read trait data in native code. The
analyzer recorded their use as an observation of the `world` effect domain
(`known_stdlib_effect_summary`), not as field reads. A handler that writes the field is
not acting on `world`, so no data or effect conflict arises. S2 fails for these calls.

**Witness (Probe).**

```cactus
module native_read

use std.core
use std.transform.flat as transform

trait Seen:
    var x: float = 0.0

entity Mover:
    transform.WorldTransform
    KeepOnLoad

entity Watcher:
    Seen
    KeepOnLoad

rule Move:
    each:
        transform.WorldTransform as t
    on tick:
        t.position.x = t.position.x + 1.0

rule Look:
    each:
        Seen as seen
    on tick:
        seen.x = transform.world_position(Mover).x
```

Both orders compile. After one frame `Watcher`'s `seen.x` is `1.0` when `Move` is
declared first and `0.0` when `Look` is.

**Affected claims.** Determinacy; §7.3 C5 and O1. It also affects §6.4: a native read of
a buffered float field does not flush it, because only contract accesses trigger a
flush (Code: `AccumulationPlan`).

**Options.**

1. Give each such native function a field-level read summary (here
   `WorldTransform.position`) and fold it into the caller's contract, as for body reads.
   Syntax: none. Behavior: adds writer-before-reader edges, or unorientable-conflict
   errors where none orients. Authoring: none for one-way flows.
2. Make the `world` domain conflict with every write of a trait the native may read.
   Syntax: none. Behavior: coarser; more edges. Authoring: none.

**Resolved.** `declare-native-field-reads` took option 1. Each stdlib native that
observes `world` has a field-read summary; `world_position` reads
`WorldTransform.position` of its module, and `std.ui.stacking_order` reads `Node.z_index`
(`Parent.parent` is `let`, so the walk of the tree lists no read). A call adds the summary
to the caller's contract as reads with no AST site, so the reader runs after the writer
and flushes buffered deltas on entry. The witness gives `seen.x = 1.0` after the first
frame in both orders. Tested: `test_native_field_reads_headless_behavior`,
`test_native_field_reads_swapped_headless_behavior`, `test_semantic` "Native field
reads: …", codegen "a native read of a buffered field flushes it on entry"; guard:
`test_native_result_ordering` "Native field reads: every world native declares its
reads".

### F3. The backend flushes a whole field's deltas when one entity's cell is read

**Gap.** `dsl-numeric-semantics` sums the Accum writes "to one float field of one
entity" between two non-Accum accesses of that field, and rounds once. The backend
flushes the whole table of a field on entry to any handler that accesses the field
directly (Code: `AccumulationPlan::entry_flushes`). Deltas of entities that handler does
not touch are then rounded twice.

**Witness (Probe).** The program of §8.7. The backend ends with `Second.level = 0.0`;
the normative value is `1.0`. The result does not depend on order: this is a
conformance gap, not a determinacy gap.

**Affected claims.** Exact accumulation as specified; §6.4 as a description of the
backend. Determinacy and §7.3 are not affected, because the flush point is fixed by
the schedule.

**Options.**

1. Flush only the cells the entering handler can access: per row for a unary pass,
   per named cell for a named access. Syntax: none. Behavior: matches the spec; the
   witness gives `1.0`. Authoring: none.
2. Change the specification so that any non-Accum access of the field by a handler
   ends the accumulation interval for every entity. Syntax: none. Behavior: the
   current one becomes normative. Authoring: none, but the meaning is less local.

**Follow-up.** A separate change. Not a known-gaps row: no correctness property is
broken.

**Resolved.** `flush-accumulation-per-cell` took option 1, at the access site instead of
on handler entry: generated code settles one cell just before each non-Accum access of
it. Pending deltas are keyed by entity, so a handler that may move component storage
re-resolves them instead of flushing. The witness gives `1.0`
(Tested: `test_accumulation_per_cell_headless_behavior`). Accesses with no site of
their own still flush the whole field on handler entry (§6.4).

### F4. "Midway through an activation" and commit rounds

**Gap.** DSL spec §5.3 said structural changes "do not alter entity selection midway
through an activation". Lifecycle commit rounds do change selection inside one
activation: a round-1 handler sees round-0 commands. The intended meaning is "within a
commit round" (R8).

**Witness.** §8.5: `StartDying` in round 1 sees `Dying`, added inside the same
activation.

**Evidence.** Tested: `test_runtime_activation_scheduler` "Lifecycle: a delivery
observes every structural change of its round".

**Affected claims.** None, once read as R8 states it.

**Options.** Reword §5.3 to "within one commit round". Syntax: none. Behavior: none.
Authoring: none.

**Resolved.** DSL spec §5.3 now says selection does not change "within one commit
round".

### F5. "Commit" in exact accumulation and commit rounds

**Gap.** `dsl-numeric-semantics` ended an accumulation interval at "the activation's
start or commit". With commit rounds there are several commits per activation. The
backend flushes at the end of every cascade, before each round's commands apply
(Code: `generated_drain_event_cascade`), which R7 follows.

**Witness.** A `tick` handler and an `on added T` handler both `+=` one float field:
are their deltas summed into one rounding or two?

**Evidence.** Tested: codegen test "the commit flushes every buffered field first";
headless test "a commit round ends the accumulation interval".

**Affected claims.** §6.4 wording only.

**Options.** Reword to "the start of the activation or of a commit round". Syntax:
none. Behavior: none (matches the backend). Authoring: none.

**Resolved.** `dsl-numeric-semantics` and DSL spec §4.7 now end an interval at "the
start of the activation or of a commit round".

### F6. Observers of a projected trait are not ordered after its projector

**Gap.** `add` and `remove` apply at commit, so membership is fixed during a round. Only
`project` changes membership inside a round. A rule that projects a trait was ordered
before a rule that names the trait in `each:`, but not before one that excludes it with
`without:`, binds it in a pair, or visits it in a native call. Those rules get no
schedule edge, so declaration order decides the result. S2 fails for these rules.

**Witness (Probe).**

```cactus
module projection_observers

use std.core

trait Mark
trait Body:
    var unmarked: int = 0
    var found: int = 0

entity Target:
    Body
    KeepOnLoad

rule Project:
    each:
        Body
    on tick:
        project Mark

rule Unmarked:
    each:
        Body as b
    without: Mark
    on tick:
        b.unmarked += 1

rule Found:
    each: Mark
    reduce:
        marks = count()
    on tick:
        if marks > 0:
            Target[Body].found += 1
```

**Evidence.** After one frame with `Project` declared first, `unmarked = 0` and
`found = 1`. With `Project` declared last, `unmarked = 1` and `found = 0`, with no
schedule edge in either program. The mutual form ("project A unless B", "project B
unless A") also compiled, and the rule declared first won.

**Claim limited.** S2, and "Source layout does not change behavior".

**Options.**

1. Treat every membership observer as a consumer of the projection. Syntax: none.
   Behavior: more edges, and mutual observation becomes a compile error. Authoring: a
   rejected pair must change its rules; an `after:` can't settle it.
2. Record observed traits as reads. Syntax: none. Behavior: as option 1, but it also
   changes accumulation flushes, and it contradicts "Selection does not imply trait
   access".

**Resolved.** `order-projected-membership-observers` took option 1. A contract also
records the traits its native calls visit, and a projector runs
before every other handler that observes the trait through `each:`, `without:`, a pair
binding or a native call. Two handlers that each observe what the other projects are
an unorientable conflict, unless the rule for an imported `pub group` orders them. An
observer that also writes what its projector reads is an unorientable conflict too, until
an `after:` runs it second. Any other order that puts an observer ahead of its projector,
from an `after:` or from the `pub group` rule, is a handler cycle. A unary pass that projects a trait it observes fixes its rows at pass start and runs them
in creation order, or in its `order by:` order. The witness gives `unmarked = 0` and
`found = 1` in both orders. Tested: `test_projection_observers_projector_first_headless_behavior`,
`test_projection_observers_observer_first_headless_behavior`,
`test_projection_rows_headless_behavior`, `test_semantic` "Projection orders membership
observers", `test_program_linker` for the imported group.

### F7. `when:` was evaluated per row in the model and once per pass in the backend

**Gap.** §6.2 evaluates `when:` at the start of each row. The `when:` grammar describes
it as evaluated once per handler pass, and the backend checks it once before the rows
(Code: `emit_when_gate` in `system_emitter.cpp`). The reference interpreter follows
§6.2 (Code: `Machine::row_selected`).

**Witness.** A unary rule whose `when:` reads `Game[Flag].open` and whose body sets
`Game[Flag].open = false`. With two matching entities, the model runs one row and the
backend runs two (Tested: `test_reference_interpreter` "§10 F7: …" on
`tests/fixtures/interp/when_per_row.cactus`; the backend's single check: Code).

**Claim it limits.** That the interpreter and the backend agree on every program of
the fragment.

**Options.** (a) Evaluate `when:` once per pass in §6.2, as the grammar says; the
interpreter moves its check out of the row loop. (b) Reject a `when:` that reads a
field the handler writes, so both readings agree. (c) Keep §6.2 and change the backend.

**Impact.** (a) changes only the model and the interpreter. (b) is a new compile
error. (c) costs one check per row in generated code.

**Resolved.** `add-pair-passes-to-reference-model` took option (a). §6.2 evaluates
`when:` once, before the first row (R2, step 1), and the interpreter checks it once per
pass. The witness runs both rows in the model, the interpreter and the backend (Tested:
`test_reference_interpreter` "§10 F7: …"). The rules that close a gate in their own
body rely on this: `CloseGateMidPass` in `named_entity_access.cactus` checks it on
purpose.

### F8. One `where:` read gives two results once `limit:` is added

**Gap.** `dsl-where-clause` said `where:` runs "at the start of that entity's or tuple's
handler invocation", and a scenario reads a named field that earlier invocations wrote.
`expression-staging` says a pass with `limit:` or `reduce:` evaluates `where:` before its
first invocation. For a `reduce:` pass the snapshot is the reducer's meaning. For a
`limit:` pass, the same predicate reads live values without the limit and a snapshot
with it, and nothing tells the author.

**Witness (Tested, before the fix).** `examples/relation_row_joins.cactus` had `LiveWhere`
and `LiveLimited`, one rule except that `LiveLimited` added `limit: 2`. Both read
`Settings[Control].seen < 1` and both ran `Settings[Control].seen += 1`. `LiveWhere` ran
one tuple; `LiveLimited` ran two (`test_relation_row_joins_headless_behavior`
"Unlimited joined predicates read live named fields in logical order"). `LiveLimited` is
now a compile error and left the example; `LiveWhere` stays. A pair form
reads through one binding what the handler writes through the other:

```cactus
rule Hit:
    pairs:
        a: Unit
        b: Unit
    where:
        b[Unit].hp > 0
    limit: 1 per a
    on tick:
        a[Unit].hp = 0
```

With two units `A`, `B` at `hp = 1`, a snapshot runs `(A,A)` and `(B,A)`; a live read
runs `(A,A)` and `(B,B)`. The backend stages the predicate once per member of `b`
(Probe: `--explain-rule`).

**Claim it limits.** That a predicate means one thing wherever it is written; and the
interpreter's agreement with the backend, which needs one reading.

**Options.** (a) Forbid, in a rule with `limit:`, a `where:` or count read of a field the
handler writes, except a read and writes through the row's own entity. (b) Make the
snapshot normative and document it as a second timing rule. (c) Make the live read
normative and stop staging such predicates.

**Impact.** (a) is a new compile error; in the tree it rejects only `LiveLimited`. The
own-entity exception keeps every limited rule of the dungeon and the examples (178 rules
with a writable binding were checked; 12 read and write one field, all through their
own binding). (b) changes no program but adds a rule to learn. (c) changes `LiveLimited`
and costs a check per tuple.

**Resolved.** `add-pair-passes-to-reference-model` took option (a): `dsl-rule-limit`
"A limited pass's filters can't see its own writes" (S6). With it, both readings keep the
same rows (§7.3, Lemma), so R2 uses the snapshot and the backend may stage. `LiveLimited`
became a compile-error test (Tested: `test_semantic` "[limit-own-writes]").
`dsl-where-clause` now states both timings.

### F9. A trait keep run delivered all additions before all removals

**Gap.** `dsl-rule-keep` said a keep run's changes apply "in creation order of the
recipients". `backend-cpp-entt` ("A keep pass queues its result as one batched command")
asked for two commands, additions then removals, "in that order", and also for delivery
"the same as when each entity is applied by its own command". The backend queued the two
commands (`emit_keep_batch_command` with `apply_kept_batch`, then `apply_unkept_batch`).
`LifecycleTracker::deliver` orders the round's changes by command first, so every
`on added T` of a run reached `Q` before every `on removed T`.

**Witness (Tested, before the fix).** §8.11: an older entity leaves `LowHealth` and a
newer one enters it in one run, and the two lifecycle handlers each emit a `Note` that
one consumer folds into `seq`. Creation order gives `seq = 121`; the backend gave `112`
(`test_keep_order_headless_behavior`).

**Claim it limits.** Determinacy of keep (L2, §7.5): the two texts gave two orders, and
the order is observable.

**Options.** (a) Define the order as the backend's two batches. (b) Define a keep run by
translation into commands (R2k) and make the backend apply its block in creation order.
(c) Keep the creation-order text and claim the batches are unobservable.

**Impact.** (a) has no principle behind it: it is not the order of the rule's rows, and
it reverses R8's removal-before-addition tie-break across entities. (c) is false by L2.
(b) changes only programs whose `on added` and `on removed` handlers of one kept trait
both act within one run, and costs a linear merge of two already sorted lists.

**Resolved.** `add-relations-and-keep-to-reference-model` took option (b):
`dsl-rule-keep` "A keep run is one creation-ordered sequence of commands", and one
structural command per trait keep pass that applies the block in creation order (Tested:
`test_keep_order_headless_behavior`).

### F10. Two unordered pair rules may project one field of one entity

**Gap.** `dsl-projected-traits` ("Observations of projected entries are determinate")
says that two unordered handlers that can project different values of one field to one
target are a compile error. The analyzer recorded a projection in a `each:` rule as a
write of all the trait's fields, so C1 found that conflict. In a `pairs:` rule it recorded
only that the trait is projected (`on_project_trait` in `semantic_analyzer.cpp`), so two
such rules had no conflict, whatever fields they named.

**Witness (Probe).**

```cactus
rule Paint:
    pairs:
        a: Node
        b: Node
    reduce per b:
        n = count()
    on render:
        project Mark to b:
            glow = n

rule Grow:
    pairs:
        a: Node
        b: Node
    reduce per b:
        n = count()
    on render:
        project Mark to b:
            glow = n + 1
```

Both orders of the declarations compiled, and the generated dispatch followed the
declaration order. With one `Node`, P1 gives `glow = 2` when `Paint` is declared first
and `glow = 1` when `Grow` is.

**Affected claims.** Determinacy; §7.3 C1.

**Options.**

1. Record the fields each `project` block names, and let two projectors conflict only on
   a common field. Syntax: none. Behavior: rejects the witness and accepts unary
   projectors of disjoint fields, which P2 allows. `FoldShift`, `FoldTurn` and
   `FoldScale` of `std.render.effects.flat` keep needing no order.
2. Record all fields in pair rules too. Behavior: rejects the witness, but also the
   effect folds, which would each need an `after:`.

**Resolved.** `make-projection-conflicts-field-precise` took option 1, and compares the
targets too, since the flat and the volume folds of `Tint` project one field to different
entities. An `each:` and a `pairs:` projector of one field, which the pair rule used to lose
silently, are rejected as well. The same change closed a gap in the disjoint-domain check: a
rule with `without: T` that projects `T` and a rule with `each: T` counted as disjoint, so
the declaration order decided whether the reader saw the projection. Tested:
`test_semantic_disjoint_domains` "Projection conflicts: …",
`test_projection_field_orders_headless_behavior`,
`test_linearization_projections_headless_behavior`.

### F11. An incremental reader of a fused projection missed changes of its source

**Gap.** A phase handler that only assigns fields runs again only for entities whose
inputs changed (`incremental-phase-handlers`). For a reader of a fused projection the
backend took the inputs from the reader's own contract: the projected trait. A fused
projection is never stored, so it reports no change, and the reader kept its old result.
P3 was not at fault: the value was computed correctly whenever the reader ran.

**Witness (Tested, before the fix).** `Mirror` projects `Copy: value = s.value` in `tick`,
and `Total` sets `o.total = c.value + 1` in `late_tick`. When a rule in `input` raises
`s.value` from 1 to 11, the model gives `total = 12`; the backend kept `total = 2`
(`test_fused_projection_changes_headless_behavior`). `perf_projected_read` showed the same
after a host edit.

**Claim it limited.** `incremental-phase-handlers` "Skipping a phase handler is not
observable" and `projection-fusion` "Readers see the same values".

**Resolved.** `add-render-stack-to-reference-model`: the reader follows the traits and
fields that the projector reads (`add_fused_sources` in `keep_slots.cpp`). If a user
extern rule writes a source, which it does not report, the reader runs on every
activation, as for a direct read (`handler_lookups` in `keep_inputs.cpp`).

### F12. `add` of a carried trait kept the fields it did not name

**Gap.** `add T: vals` replaces a carried `T` whole (DSL spec §3.16; R8), so a field the
block leaves out takes its default. The backend started from the carried value and wrote
only the named fields, except for a dimensioned trait. So `add T` acted as `set T` on a
carrier.

**Witness (Tested, before the fix).** `Badge` with `a = 1` and `b = 2` gets `b += 1` each
tick, and a rule runs `add Badge: a = roll`. The model gives `b` its default again; the
backend kept the old `b` (`test_state_churn_headless_behavior`).

**Claim it limits.** The command table of R8, and T1 of §7.8, by which the last `add`
decides the whole value.

**Resolved.** `add-states-and-ranges-to-reference-model`: every `add` builds its value from
the defaults and the named fields. The carried value is no longer read.

### F13. A kept value with a range is not checked

**Gap.** By R2k a keep run is a word of `add T` and `remove T`, and `add T` of a ranged
trait is guarded by `ok_T`. The compiler accepted `keep T` for such a trait, but the backend
wrote the kept values with no check (`apply_keep_block`). `dsl-ranged-let-fields` listed
the places that check a value and did not name keep.

**Witness (Tested, before the fix).** `keep Level: value = u.n`, where `value` has the range
`range(0, 4)` and `u.n` becomes 4: the backend stored 4
(`test_range_keeps_headless_behavior`).

**Claim it limits.** T5 of §7.8, and every use of a range as a fact about stored values.

**Options.** (a) Check each kept value, and leave a recipient unchanged when it fails, as
`add T` does. (b) Reject `keep` of a trait with a ranged field, as for a `single` trait.
(c) Leave it undefined.

**Impact.** (a) needs a check for each kept value of a ranged trait, and none elsewhere.
(b) costs nothing, but such a rule must then use `add` and `remove`. (c) breaks the
guarantee that a range gives.

**Resolved.** `check-ranged-keep-values`, option (a): the keep's commit checks each value of
a ranged trait, and the interpreter runs such keeps. T7 of §7.8 states why a skipped or
narrowed run stays unobservable.

### F14. A kept value of a clamped field is not clamped

**Gap.** `dsl-clamped-fields` promises that every value read from a clamped field is inside
its bounds, and `add T` projects the value it makes. A keep run is a word of `add T` and
`remove T`, but for a present carrier the backend stored the kept value as given. It also
never tested crossed `let` bounds, and check mode compared the value before the projection
with the stored one, so a new carrier could give a false error. The interpreter projected
only the fields that a statement names, and its defaults too early, and accepted crossed
bounds. The new fixture's comparison then found one more early projection, in the backend: a
`spawn` override that changed a `let` bound met a value already cut to the template's bound.

**Witness (Tested, before the fix).** `keep Level: value = u.n`, where `value` has
`clamped(min = 0, max = 4)` and `u.n` becomes 7: the backend stored 7
(`test_clamped_keeps_headless_behavior`).

**Claim it limits.** The bounds as a fact about stored values, and R2k.

**Options.** (a) Project each kept value where the pass builds it. (b) Reject `keep` of a
trait with a clamped field. (c) Leave it undefined.

**Impact.** (a) costs two comparisons for each clamped field of an evaluated recipient, and
nothing for other traits. (b) and (c) are as in F13.

**Resolved.** `clamp-kept-values`, option (a). Both sides now project a complete value.

### F15. Destruction follows the parent links at commit

**Resolved, determinacy (C2).** In [hierarchy](../formal/checks/hierarchy.cactus), C
starts under R. Detach removes Parent from C and DeleteRoot destroys R. With
Detach first C survives. With DeleteRoot first C dies. The same happens with
two disjoint unary rules acting on their own rows (`hierarchy-own`).
The former exemption missed the cascade's reads of parent links and changes
to descendants. The scheduler now requires an order for destroy against
removal of the resolved hierarchy parent unless all recipients on both
sides are the same named entity. See `Hierarchy.detachDestroyAll` and
`Hierarchy.namedCommute`. The interpreter and generated C++ tests cover
both explicit orders in [hierarchy_order](../examples/stdlib-fixtures/hierarchy_order.cactus).

### F16. A merged route exposes two conflicting consumers

**Resolved, determinacy (C3).** In [occurrences](../formal/checks/occurrences.cactus),
Loop adds Mark, Paint adds Blue and Other also adds Mark. Other makes OnMark
immediate even though Loop's own route is delayed. Both notifications are
immediate in both orders, as required by the F1 fix. Their first touches
order the writes to Log.last. Loop first gives 2 and Paint first gives 1.
The isolated search missed the shared position. The search now also takes the
immediate route of a delayed lifecycle edge when another handler has one, and
keeps the isolated route, because the other cause may not fire. See
`Occurrences.immediateChain` and `Occurrences.missesNothing`. Tests cover both
explicit orders in [merged_delivery](../examples/stdlib-fixtures/merged_delivery.cactus).

### F17. A native camera action also writes viewport state

**Resolved, determinacy (C5).** The native call `editor.camera_enter` declared an
action on the editor and also wrote Viewport.active, so a rule that read the field
stayed unordered. Its value depended on which rule ran first. The editor is now written in
Cactus, and the native call is gone. Its rules write the viewport in the open. In
[effects](../formal/checks/effects.cactus) Enter writes the field and Sample reads it.
The compiler puts the writer first without an `after:`, and the storage audit
reports nothing. F2 covered a different native read.

### F18. A reader with no rows observes spawn order

**Resolved, determinacy (C2).** SpawnCoins and SpawnGems each create one Pickup. Two
handlers with no row bindings called a hierarchy query and kept the first and the last
kind: coin first gave (1, 2), gem first gave (2, 1). The integer results survive any
handle renaming. The spawn check looked at row domains only. A contract now records each
call of a native function whose declared result order depends on creation, and the check
treats the traits the native visits as a domain. The hierarchy queries are gone since;
`std.ui.stacking_order` and the collider queries are such natives, and
[spawn_query](../formal/checks/spawn_query.cactus) gives the same results with two rules
over rows. Counting alone cannot distinguish the orders and stays free. Tests cover both explicit
orders for two rules with rows in [spawn_query_order](../examples/stdlib-fixtures/spawn_query_order.cactus).

### F19. A reader observes the order of new relation rows

**Resolved, determinacy (C2).** In [row_order](../formal/checks/row_order.cactus),
Link has no fields and starts empty. First adds (A, A) and Second adds
(B, B). Both orders create both rows. A tick rule with `limit: 1` reads
the first end's label, 1 or 2 respectively. The scheduler treated these
adds like marker insertions. Two adds of rows to one relation now conflict with
or without fields, whichever readers the program has. Updating in place would
preserve the order, but the compiler cannot tell which rows are new. Tests cover
both explicit orders in [commit_order](../examples/stdlib-fixtures/commit_order.cactus).

### F20. Commands read other facts at commit

**Resolved, determinacy (C2).** In [end_trait](../formal/checks/end_trait.cactus)
only B initially carries Node. Giving A Node before adding Link(A, B)
produces one row. Adding the link first produces zero. The targets differ
but the row guard reads membership. In [range_loss](../formal/checks/range_loss.cactus)
adding Spot with x = 3 before destroying its board leaves Spot present.
Destroying first leaves Spot absent because the range check fails.
The token survives both orders.

An `add` of a row now conflicts with an `add` of its end trait, and a ranged
`add` or `spawn` conflicts with a command that can take the container away. An end
whose selection proves the trait is exempt while no handler of the program takes
the trait away. `SureEnds.anyPosition` proves this for every commit position, and
`SureEnds.Examples.thirdCommand` shows that the second condition is needed. Loss of
an end commutes with a row add (`loseTrait`, `loseLife`) and stays free. Tests cover both explicit
orders in [commit_order](../examples/stdlib-fixtures/commit_order.cactus), and
`test_linearization_commit_order_headless_behavior` swaps the free pairs.

### F21. Attachment races with destruction of the parent

**Resolved, determinacy (C2).** R is live and a rule destroys it. A second rule
on the same trigger attaches C to R with `add Parent`, or spawns a child whose
parent is R. With the attachment first the cascade deletes the child. With the
destruction first the child survives. Two attachments race as well: with roots
A and B, `add Parent` of A to B and of B to A each block the other through the
cycle check, so the first one wins. The scheduler accepted all three.

A command now conflicts when it reads the parent links and the other changes
one. `destroy` and `add Parent` read them. `add Parent`, `remove Parent` and an
attached `spawn` change one. Disjoint selections do not matter. `destroy` and a
link command on one named entity stay free (`Hierarchy.attachDestroy`), as does
every `spawn` pair except an attached one with `destroy`
(`Hierarchy.spawnCommutes`). See `Hierarchy.Examples.attachRace`, `spawnRace` and
`attachmentsRace`. The interpreter and generated C++ tests cover both explicit
orders in [hierarchy_links](../examples/stdlib-fixtures/hierarchy_links.cactus).
F20 covers the guards on relation ends and range containers.

### F22. Two senders reach one spawning handler

**Resolved, determinacy (C3).** In [repeated_spawn](../formal/checks/repeated_spawn.cactus),
First and Second each emit Make with kinds 1 and 2, and Create spawns a coin
of the given kind. A tick rule with `limit: 1` reads the oldest coin: 1 if First
runs first, else 2. The spawn check compared only two different spawners, and the
occurrence check let two runs of Create commute. Two runs of a handler that can create
entities now never commute, so First and Second need an order. One sender needs none.
See `Spawn.Examples.Repeated.counterexample` and `orderedSenders`. Tests cover both explicit
orders in [commit_order](../examples/stdlib-fixtures/commit_order.cactus).

### F23. A single trait's round ignored owner changes

**Resolved, meaning.** The backend took the carrier's owners once, when the round
started. In one round, `remove Parent from c`, `destroy o` and `add T to r`, with `c` below
`o`, left `c` alive with `T`, but the round counted it as gone and `r` got `T` too: two
carriers. The opposite round, which attaches `c` to `o` and destroys `o`, refused `r`
although `c` went. When a round changes `Parent`, the backend now follows its commands in
order, as R8 states; other rounds take the old path. A `spawn` whose root carries `T`,
followed by `add T` to that root, was refused as a second carrier and is now accepted.
Tested: `test_singleton_departure_headless_behavior`, also against the interpreter.

### F24. Extern rules could give a single trait twice

**Resolved, meaning.** The `add` and `spawn` of an extern rule's capabilities had no
check for a second carrier, and its `remove` did not count as a departure. All three now
meet the check of R8, and so do host edits. Tested:
`test_singleton_extern_headless_behavior`.

### F25. The spawn check missed pairs and kept rows

**Resolved, determinacy (C2).** Two unordered handlers spawn `Coin` and `Gem`, both with
`Pickup`. A rule over `log: Log` and `item: Pickup` with `limit: 1 per log` takes the oldest
pickup, so the order of the spawns decides which. The check looked at the rows of `each:`
rules and at queries only, so it accepted this rule. It accepted a pair rule that emits
for each row, and a `limit:` over the rows of a kept relation. It also rejected
an `each:` rule with a global `count()`, whose result has no order.

The compiler now infers which bindings show their order. `limit: n per a` hides `a`
(`Spawn.limitLeft`, `limitRight`). A right binding that the left one fixes is hidden from
the whole pass (`fixedRight`), and a left one fixed by the right only from the limit
(`fixedLeft`, with the counterexample `Spawn.Examples.Partners.leftUnits`). Rows of a
kept relation show the bindings of its keep rule. Tests cover both explicit orders in
[pair_spawn_order](../examples/stdlib-fixtures/pair_spawn_order.cactus). Ties in
`order by:`, `best` and `first_hit` are still not checked.

### F26. Entities were ordered by their storage handles

**Resolved, determinacy (C2).** `where: other < item` over two entity bindings compared
raw handles. A handle holds a slot number that a later entity can reuse, so a new entity
could count as the smaller one, and the result was not a function of the program. The
ordered operators are now errors for entities. `std.core.older(a, b)` compares creation
ordinals, `ord(a) < ord(b)`, and takes only the two bindings of a pair rule, which are
alive for the whole pass.

`older` shows the order of two unordered spawners when one binding meets a spawn of the
first and the other binding a spawn of the second, and only then (`Spawn.olderIff`). The
two bindings may need different traits (`Spawn.Examples.olderTwoTraits`), so the test of
one binding at a time in F25 does not cover it. Tested:
[entity_age](../examples/stdlib-fixtures/entity_age.cactus) and
[CheckSpawn](../formal/checks/CheckSpawn.lean).

### F27. A rule along `Parent` ran one level only

**Resolved, meaning.** A pair rule that projects to an item what it reads from the item's
parent, or from its children, was accepted. But R2 fixes the rows when the pass starts, so a
chain of three entities got two entries (`TreeWalk.oneLevel`). Two rules that read
each other's projections were an error, whatever they read. Such rules are now a tree walk
(R2w), which gives each target the one solution of its rules. A pair rule that reads its own
projection in any other way is an error. Tested: `test_tree_walks`,
`test_tree_walks_headless_behavior`, also against the interpreter, and
[CheckWalks](../formal/checks/CheckWalks.lean).

**Evidence for F15–F20 and F22.** Each of these cases above has a model witness and a compiled
headless reproduction. [CheckOrders](../formal/checks/CheckOrders.lean)
checks rejection and both explicit orders for each of them except F17. The pair of F17 has
a defined order, so the check requests the opposite linearization and expects no change. The
storage audit of F17 is an additional check. See the [proof table](../formal/README.md#conflict-table)
for the Lean declarations, limits and reproduction commands.

### Note on the known gaps list

`language-philosophy` ("Known correctness gaps are listed") says that an accepted class
that may break a correctness property, once found, is listed until a change closes it.
F1, F2 and F6 were such classes (determinacy). All are resolved, and that requirement
lists no row for any of them. F10 (determinacy) and
F13 (totality) were such classes too, as was F14, and their rows are gone.
F15–F27 are resolved.

## 11. One rule from source to execution

This section follows one unary rule from its source to the generated code. It says what
a reader can check in the source, which freedom the backend may take, and what evidence
connects the two. It adds no rule to the model. [The proof guide](../formal/README.md#semantic-core-for-one-pass)
maps the argument to Lean and lists the stages that would extend it.

### 11.1 What the reader checks

```cactus
use std.core

trait Request:
    var velocity: float = 0.0

trait Motion:
    var velocity: float = 0.0

trait Frozen

entity A:
    Request:
        velocity = 3.0
    Motion

entity B:
    Request:
        velocity = -2.0
    Motion

entity C:
    Request:
        velocity = 5.0
    Motion
    Frozen

rule ApplyRequest:
    each:
        Request as request
        Motion as motion
    without:
        Frozen
    where:
        request.velocity >= 0.0
    on tick:
        motion.velocity = request.velocity
```

| Question | Answer | Where in the source |
|---|---|---|
| Who is selected? | Every entity with `Request` and `Motion` and without `Frozen`. | `each:`, `without:` |
| When does it run? | Once in each `tick` activation. | `on tick` |
| Under which condition? | The row's own requested velocity is at least zero. | `where:` |
| What changes? | Only the row's own `Motion.velocity`. It becomes the requested velocity. | the handler body |
| Which values does it see? | Membership as of the start of the commit round, and the latest field values. A later handler of the same activation reads the new velocity. | the language rules: R2, R3 |

After one frame A has velocity 3, B has 0 because `where:` refuses it, and C has 0
because it is not selected. Probe: the program compiles and gives `3 0 0`.

### 11.2 The same behavior in a second form

Here the condition moves into a function. The declarations above stay the same.

```cactus
func accepted(requested: float, current: float) float:
    return if requested >= 0.0: requested else: current

rule ApplyRequest:
    each:
        Request as request
        Motion as motion
    without:
        Frozen
    on tick:
        motion.velocity = accepted(request.velocity, motion.velocity)
```

A refused row assigns its own velocity to itself, so both forms give the same final
world. Probe: this form also gives `3 0 0`.

| | `where:` form | Function form |
|---|---|---|
| Nonblank lines of the rule | 10 | 8 |
| Nonblank lines with the helper | 10 | 10 |
| Conditional nesting | none | one `if` expression, in the helper |
| Selection by traits | `each:`, `without:` | `each:`, `without:` |
| Condition | `where:` in the rule | in the helper; its name only hints at it |
| Change | the assignment | the assignment, then the helper, which shows that a refused row keeps its value |
| Timing | `on tick` | `on tick` |
| Places to read | the rule | the rule and the helper |

The rule alone is two lines shorter in the second form, but the helper takes them back
and the reader must visit it to learn that some rows do not change. The `where:` form is
clearer here. A helper earns its place when several rules share the condition or when
the calculation needs a name.

The forms also give the compiler different facts. The first writes `Motion.velocity`
with kind Assign. The second reads the field it writes, so its write is General and the
handler runs on every activation (`--explain-rule`). The forms agree on the final world
only: an `emit` added to the handler would run for refused rows in the second form.

Compare any proposed notation in this way: the same behavior, every helper included, and
for each question of §11.1 the place where the reader finds the answer. If a new
expression replaces several rules, name the machinery it removes as well.

### 11.3 The fragment

- **Rows.** A finite set `D` of distinct entities, fixed when the pass starts.
- **World.** One local state per entity, and an input `I` that the pass does not change.
  `I` holds membership, phase fields and every other cell the pass only reads.
- **Row update.** A total deterministic `f_e` computes the new state of `e` from the old
  state of `e` and `I`. `F_e` applies `f_e` at `e` and leaves every other row unchanged.
  The `where:` test is part of `f_e`: a refused row keeps its state.
- **Traversal.** A list that holds each member of `D` exactly once. The pass applies the
  `F_e` in list order.
- **Observation.** The final world.

Events, commands, shared accumulation, reductions, limits, named writes and effects are
outside the fragment. Each needs its own observation and its own argument.

For `ApplyRequest`, with `r` the requested and `m` the current velocity of the row,
`f_e(r, m) = (r, r)` when `r ≥ 0` and `(r, m)` otherwise.

### 11.4 Any row order gives the same world

**Claim (Model).** All traversals of `D` give the same final world.

*Argument.* Take distinct rows `e` and `d` and a world `w`. `F_e` changes only the state
of `e`, and `f_d` reads only the state of `d` and `I`. So `f_d` gets the same input
before and after `F_e`, and the other way round. Compare `F_d(F_e(w))` with
`F_e(F_d(w))` entity by entity: at `e` both hold `f_e(w_e)`, at `d` both hold
`f_d(w_d)`, and every other entity is unchanged. The two updates commute. Two traversals
of `D` are permutations of each other, and swaps of neighbors connect any two
permutations. Each swap keeps the final world. An empty `D` leaves the world unchanged.

**Check on two rows.** Let A have `r = 3, m = 0` and B have `r = 4, m = 1`.

| Order | `m` of A, B at the start | After the first row | After the second row |
|---|---|---|---|
| A, B | 0, 1 | 3, 1 | 3, 4 |
| B, A | 0, 1 | 0, 4 | 3, 4 |

**A read of another row.** Here B copies A's velocity while A changes from 0 to 1.

```cactus
trait Copy:
    let follow: int = 0
    let push: int = 0

trait Motion:
    var velocity: int = 0

entity A:
    Copy:
        push = 1
    Motion

entity B:
    Copy:
        follow = 1
    Motion

rule CopyFromA:
    each:
        Copy as copy
        Motion as motion
    on tick:
        motion.velocity = A[Motion].velocity * copy.follow + copy.push
```

| Order | First row | Second row | A, B at the end |
|---|---|---|---|
| A, B | A becomes 0 · 0 + 1 = 1 | B becomes 1 · 1 + 0 = 1 | 1, 1 |
| B, A | B becomes 0 · 1 + 0 = 0 | A becomes 0 · 0 + 1 = 1 | 1, 0 |

The failed premise: `f_B` reads a cell of A that `F_A` writes. The language still gives
one answer, because this pass runs in creation order (DSL spec §4.7). Probe: B is 1 when
A is declared first and 0 when B is declared first. A contract that omitted the named
read would lose this protection.

**A repeated row.** Let the body be `motion.velocity += 1` on `int` fields, both 0. The
order A, B gives 1, 1. The list A, A, B gives 2, 1. Each `F_e` is still correct and
distinct rows still commute. The failed premise is the traversal: A occurs twice. With
`ApplyRequest` the repetition would leave no trace, since assigning the same request twice
changes nothing. A test of that rule alone cannot show that a traversal visits each row
once.

**An omitted handler.** Suppose a second rule `Integrate` adds `Motion.velocity` to a
position after `ApplyRequest`. The program requires both. A plan that lists only
`ApplyRequest` has no duplicate and breaks no edge between its members, so a check of the
list alone accepts it. A's position stays 0 instead of 3. The failed premise is coverage:
the members are not the required handlers. The required set must come from the source,
not from the plan. [The plan check](../formal/README.md#check-the-plan-of-a-linked-program)
takes it from the merged AST and rejects this plan.

### 11.5 From source to backend

Source meaning, derived facts, a candidate plan and the check that accepts it are four
separate things. Search heuristics propose plans and are not trusted. A flag set by the
optimizer is not evidence.

Each step below has one status. **Assumed** is Open in the sense of §0. **Tested** is as
in §0. **Proved** means checked by Lean about the model. **Proposed** means that nothing
in the tree does it yet. A Code or Probe note says what else is known.

| Step | For `ApplyRequest` | Status and evidence |
|---|---|---|
| Lowering: the resolved rule means what the source says | the domain, guard and body of §11.1 | Assumed. The [reference interpreter](../src/backends/interp/interpreter.hpp) and the backend share one frontend, so their comparison (§9) cannot find a fault in it. |
| Access facts: the contract covers every access | reads `Request.velocity` and `Motion.velocity`, writes `Motion.velocity` | Tested in general by `test_contract_audit_headless_behavior`. Probe: this rule passes under `--contract-audit`. The audit checks fields and traits, not whose row was accessed. Its field checks use marks set by contract inference. Proved for a model of the body by `Bodies.coverage`, given the exported body. Checked for `ApplyRequest` and `CopyFromA` of `formal/checks/footprint.cactus` by [the contract check](../formal/README.md#check-contracts-against-handler-bodies), which `ctest` runs when Lean is installed. It also checks the commands and events of a handler, with the entities they act on, but not the recipient of an event. For a rule with pairs it checks which fields the contract names, but the contract doesn't say which binding owns them. `std.math`, `std.random` and `std.text.format` are assumed to only compute a value. Other natives and most other features are reported as unsupported. |
| Own rows: each access goes through the row's own entity | `named_reads` and `named_writes` are empty | The contract check rejects a contract that hides an access to a named entity, for the handlers it supports. Otherwise Assumed. Code: `finalize_own_row_traits` and `derive_iteration_order` in [the analyzer](../src/frontend/semantic_analyzer.cpp). |
| Freedom: own-row access lets the rows run in any order | §11.4 | Proved for a model of the body by `Bodies.anyOrder`, given a covering contract and rows that stay fixed during the pass. |
| Decision: this rule gets that freedom | `IterationOrder::Free` | Checked by [the row order check](../formal/README.md#check-the-order-of-rows), which derives the freedom from the covered contract and rejects a free order without a reason. It accepts `ApplyRequest` and refuses the freedom to `CopyFromA`. For handlers it does not support, Tested on samples by `test_codegen_entt` "a self-only pass keeps unordered view iteration" and "a unary pass that observes its order iterates in creation order". |
| Handler order: the plan runs each required handler once, in the required order | `ApplyRequest` before `Integrate` | Proved for the field model by `Plans.accept`, given the exported facts and contracts. Checked for the linked plan of `formal/checks/plan.cactus` by [the plan check](../formal/README.md#check-the-plan-of-a-linked-program), which `ctest` runs when Lean is installed. With commands and events, `Plans.oneState` proves one result also after the work that they start. Other features are reported as unsupported. That the backend runs this order is Assumed. |
| Candidate traversal: the view holds each row of `D` once | method `view` in `--explain-rule` | Checked for the recorded passes of `formal/checks/rows.cactus` in one world by [the row order check](../formal/README.md#check-the-order-of-rows). Tested on one fixture by `test_creation_order_iteration_headless_behavior` "a self-only pass still visits every row once". In general Assumed of EnTT and the emitted filter. |
| Incremental traversal: only changed rows run | level `delta` in `--explain-rule` | Proved for a model of the body by `Bodies.everyRun`, for a whole pass over pairs by `Bodies.allOrNothing`, for the pairs of changed rows by `Bodies.changedPairs`, and for a group of rules that write one field by `Bodies.changedEqualsAll` and `Bodies.comparedEqualsAll`, given a covering contract, a body that settles and a complete record. What a rule follows is checked by [the skipped row check](../formal/README.md#check-skipped-rows), which also compares one recorded run of `formal/checks/rows.cactus` with full runs. Other rules are reported as not covered. Tested by `test_incremental_phase_handlers_headless_behavior` in check mode. That every write reaches the record is Assumed. |
| Execution: the generated body computes `f_e` | the emitted lambda and the C++ compiler | Assumed. Probe: `3 0 0`. The fixtures in §9 are Tested against the interpreter. This rule is not one of them. |

**Skipped rows need another argument.** An incremental run is not a traversal of `D`,
because it leaves rows out. A skipped row is safe when `F_e` would change nothing. For
`ApplyRequest`, `f_e(f_e(s)) = f_e(s)`, so a row that ran before and whose `r` and `m`
did not change since is already at its result. This needs a complete record of changes,
including rows that enter `D` and writes by the host. Finding F11 was a gap in that
record. `Bodies.everyRun` proves this for any sequence of runs and outside changes, if the
body reads no field that it writes and no input that varies. If the body reads a field of a
named entity, a change of that field must record every row. A closed `when:` gate runs
nothing and must keep the record, and then an opening gate needs only the recorded rows.

A pass over pairs without a key is skipped whole. `Bodies.allOrNothing` proves that this is safe if the
choice of pairs and the body read only recorded places, no field that the pass writes and no
input that varies. A member that enters or leaves a binding is a recorded change too.

If `where:` demands that a key of the partner equals a key of the target, only some targets run:
the changed ones, and those under the old and the new key of a changed partner. `Bodies.changedPairs`
proves that this is safe if the rule reads only the two entities and has no limit or one row for each
target. The old key matters because a target may lose its first partner. A key that the partner
had only between two activations does not matter.

Rules that write one field in turn run as a group, for the entities that a change concerns.
`Bodies.changedEqualsAll` proves that this is safe if each run writes one entity, no rule of the
group reads a field that the group writes, and no input varies. A change that concerns one rule
runs the whole group for this entity. Between two rules of the group another rule must not touch
these fields on an entity of the group, and must not write what a later rule reads.

**Composition (Model, conditional).** Suppose lowering preserves the observations, a
check shows that the proposed and the reference traversal are equivalent for this lowered
program, and the backend runs the accepted traversal. Then the generated program gives the
observations of the source, by transitivity. For a sequence of activations the relation
must also keep every state that a later step can read. Each premise is a separate
obligation in the table. No theorem in the tree covers the whole chain.

**A claim about one program** must name the resolved rule, the required rows or handlers
and the plan it was checked against. If one of them changes, the check runs again. If a
proof rests on a supplied contract that omits an access, such as a native write, it
holds only for the contract and says nothing about the real handlers.

**The freedom is limited.** It allows any sequential order of the rows. It does not show
that rows may run at the same moment, that the backend visits the right rows, or that any
order is faster. Parallel rows need a proof that no memory location is shared, storage and
bookkeeping included. Speed needs a measurement. A program whose handlers conflict without
an order stays an error: a plan must not hide the conflict by picking an order (O1).

**New expressions.** If a new expression lowers to operations of §6, its obligation is
that the lowering keeps every observable choice of the source. The laws about those
operations then apply as they are. Add a primitive only when existing operations cannot
express an observable difference.
