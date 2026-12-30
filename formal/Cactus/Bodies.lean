import Cactus.FieldConflicts

namespace Cactus.Schedule.Bodies

open Fields (Mode)

variable {N F E V : Type}

-- A field of the row being handled, or of an entity the source names.
inductive Place (N F : Type) where
  | own (field : F)
  | named (entity : N) (field : F)
  deriving DecidableEq, Repr

def Place.field : Place N F → F
  | .own f | .named _ f => f

-- An input is any value the handler cannot change. Several arguments form nested pairs.
inductive Expr (N F : Type) where
  | input (name : String)
  | slot (index : Nat)
  | read (place : Place N F)
  | pair (left right : Expr N F)
  | call (name : String) (argument : Expr N F)
  | choose (condition yes no : Expr N F)
  deriving DecidableEq, Repr

inductive Kind where
  | spawn | destroy | add | remove | set | emit
  deriving DecidableEq, Repr

-- A command or an event. It takes effect after the pass, so the body sees no change.
structure Issue (N F : Type) where
  kind : Kind
  target : String
  -- What it changes of its target.
  fields : List String
  entities : List (Expr N F)
  -- The trait that each end of a relation row must carry.
  ends : List String
  data : Expr N F
  deriving DecidableEq, Repr

inductive Body (N F : Type) where
  | done
  | stop
  | set (index : Nat) (value : Expr N F) (next : Body N F)
  | write (place : Place N F) (value : Expr N F) (next : Body N F)
  | branch (condition : Expr N F) (yes no next : Body N F)
  | issue (item : Issue N F) (next : Body N F)
  deriving DecidableEq, Repr

structure Meaning (V : Type) where
  input : String → V
  call : String → V → V
  pair : V → V → V
  truth : V → Bool

structure State (E F V : Type) where
  slots : Nat → V
  cells : Store (E × F) V
  stopped : Bool

section Run

variable (I : Meaning V) (row : E) (entity : N → E)

def cell : Place N F → E × F
  | .own f => (row, f)
  | .named n f => (entity n, f)

def eval : Expr N F → State E F V → V
  | .input name, _ => I.input name
  | .slot i, s => s.slots i
  | .read p, s => s.cells (cell row entity p)
  | .pair x y, s => I.pair (eval x s) (eval y s)
  | .call name x, s => I.call name (eval x s)
  | .choose c x y, s => if I.truth (eval c s) then eval x s else eval y s

def assign (s : State E F V) (i : Nat) (v : V) : State E F V :=
  { s with slots := fun j => if j = i then v else s.slots j }

variable [DecidableEq E] [DecidableEq F]

def store (s : State E F V) (k : E × F) (v : V) : State E F V :=
  { s with cells := fun j => if j = k then v else s.cells j }

def run : Body N F → State E F V → State E F V
  | .done, s => s
  | .stop, s => { s with stopped := true }
  | .set i x next, s => run next (assign s i (eval I row entity x s))
  | .write p x next, s => run next (store s (cell row entity p) (eval I row entity x s))
  | .branch c yes no next, s =>
    let t := if I.truth (eval I row entity c s) then run yes s else run no s
    if t.stopped then t else run next t
  | .issue _ next, s => run next s

end Run

def Expr.reads : Expr N F → List (Place N F)
  | .input _ | .slot _ => []
  | .read p => [p]
  | .pair x y => x.reads ++ y.reads
  | .call _ x => x.reads
  | .choose c x y => c.reads ++ x.reads ++ y.reads

def Issue.reads (o : Issue N F) : List (Place N F) := o.entities.flatMap Expr.reads ++ o.data.reads

def Body.reads : Body N F → List (Place N F)
  | .done | .stop => []
  | .set _ x next | .write _ x next => x.reads ++ next.reads
  | .branch c yes no next => c.reads ++ yes.reads ++ no.reads ++ next.reads
  | .issue o next => o.reads ++ next.reads

def Body.writes : Body N F → List (Place N F)
  | .done | .stop => []
  | .set _ _ next => next.writes
  | .write p _ next => p :: next.writes
  | .branch _ yes no next => yes.writes ++ no.writes ++ next.writes
  | .issue _ next => next.writes

-- A named access also appears in the field lists. A write also counts as a read.
structure Contract (N F : Type) where
  reads : List F
  writes : List (F × Mode)
  namedReads : List (N × F)
  namedWrites : List (N × F)

section Check

variable [DecidableEq N] [DecidableEq F]

def Expr.observes (f : F) (x : Expr N F) : Bool := x.reads.any (·.field == f)

def operator : Mode → String
  | .accum => "+"
  | .max => "max"
  | .min => "min"
  | .joinOr => "or"
  | .joinAnd => "and"
  | _ => ""

-- The operand of `x` when writing `x` to `p` is one step of the reduction `m`.
def operand (m : Mode) (p : Place N F) : Expr N F → Option (Expr N F)
  | .input name =>
    if m = .joinOr ∧ name = "true" ∨ m = .joinAnd ∧ name = "false" then some (.input name) else none
  | .call name (.pair x y) =>
    if name ≠ operator m then none
    else if x = .read p then some y
    else if y = .read p then some x
    else none
  | _ => none

def Body.reduces (m : Mode) (f : F) : Body N F → Bool
  | .done | .stop => true
  | .set _ x next => !x.observes f && next.reduces m f
  | .write p x next =>
    (if p.field = f then
      match operand m p x with
      | some y => !y.observes f
      | none => false
    else !x.observes f) && next.reduces m f
  | .branch c yes no next =>
    !c.observes f && yes.reduces m f && no.reduces m f && next.reduces m f
  | .issue o next => !o.reads.any (·.field == f) && next.reduces m f

def Contract.allowsRead (c : Contract N F) : Place N F → Bool
  | .own f => c.reads.contains f
  | .named n f => c.reads.contains f && c.namedReads.contains (n, f)

def Contract.allowsWrite (c : Contract N F) : Place N F → Bool
  | .own f => (c.writes.map (·.1)).contains f
  | .named n f => (c.writes.map (·.1)).contains f && c.namedWrites.contains (n, f)

def missingReads (c : Contract N F) (b : Body N F) : List (Place N F) :=
  (b.reads ++ b.writes).filter (!c.allowsRead ·)

def missingWrites (c : Contract N F) (b : Body N F) : List (Place N F) :=
  b.writes.filter (!c.allowsWrite ·)

def wrongKinds (c : Contract N F) (b : Body N F) : List (F × Mode) :=
  c.writes.filter fun (f, m) => m.reduces && !b.reduces m f

def Contract.readsWrites (c : Contract N F) : Bool :=
  c.writes.all (fun (f, _) => c.reads.contains f) && c.namedWrites.all c.namedReads.contains

def covers (c : Contract N F) (b : Body N F) : Bool :=
  (missingReads c b).isEmpty && (missingWrites c b).isEmpty && (wrongKinds c b).isEmpty && c.readsWrites

def Contract.access (c : Contract N F) (row : E) (entity : N → E) : Access (E × F) where
  reads k := ∃ p, c.allowsRead p ∧ cell row entity p = k
  writes k := ∃ p, c.allowsWrite p ∧ cell row entity p = k

end Check

def Body.access (b : Body N F) (row : E) (entity : N → E) : Access (E × F) where
  reads k := ∃ p ∈ b.reads ++ b.writes, cell row entity p = k
  writes k := ∃ p ∈ b.writes, cell row entity p = k

section Proofs

variable (I : Meaning V) (row : E) (entity : N → E)

structure Agree (P : E × F → Prop) (s t : State E F V) : Prop where
  slots : s.slots = t.slots
  stopped : s.stopped = t.stopped
  cells : ∀ k, P k → s.cells k = t.cells k

variable {P : E × F → Prop} {s t : State E F V}

theorem sameValue (x : Expr N F) (agree : Agree P s t)
    (seen : ∀ p ∈ x.reads, P (cell row entity p)) : eval I row entity x s = eval I row entity x t := by
  induction x with
  | input => rfl
  | slot i => exact congrFun agree.slots i
  | read p => exact agree.cells _ (seen p (by simp [Expr.reads]))
  | pair x y hx hy =>
    simp only [Expr.reads, List.mem_append] at seen
    simp only [eval, hx fun p h => seen p (.inl h), hy fun p h => seen p (.inr h)]
  | call _ x hx => simp only [eval, hx seen]
  | choose c x y hc hx hy =>
    simp only [Expr.reads, List.mem_append] at seen
    simp only [eval, hc fun p h => seen p (.inl (.inl h)), hx fun p h => seen p (.inl (.inr h)),
      hy fun p h => seen p (.inr h)]

private theorem Agree.assign (agree : Agree P s t) (i : Nat) (v : V) :
    Agree P (assign s i v) (assign t i v) :=
  ⟨by simp only [Bodies.assign, agree.slots], agree.stopped, agree.cells⟩

variable [DecidableEq E] [DecidableEq F]

private theorem Agree.store (agree : Agree P s t) (k : E × F) (v : V) :
    Agree P (store s k v) (store t k v) :=
  ⟨agree.slots, agree.stopped, fun j h => by simp only [Bodies.store, agree.cells j h]⟩

theorem lockstep (b : Body N F) (seen : ∀ p ∈ b.reads, P (cell row entity p))
    (agree : Agree P s t) : Agree P (run I row entity b s) (run I row entity b t) := by
  induction b generalizing s t with
  | done => exact agree
  | stop => exact ⟨agree.slots, rfl, agree.cells⟩
  | set i x next ih =>
    simp only [Body.reads, List.mem_append] at seen
    simp only [run, sameValue I row entity x agree fun p h => seen p (.inl h)]
    exact ih (fun p h => seen p (.inr h)) (agree.assign _ _)
  | write p x next ih =>
    simp only [Body.reads, List.mem_append] at seen
    simp only [run, sameValue I row entity x agree fun p h => seen p (.inl h)]
    exact ih (fun p h => seen p (.inr h)) (agree.store _ _)
  | branch c yes no next hy hn ih =>
    simp only [Body.reads, List.mem_append] at seen
    have same := sameValue I row entity c agree fun p h => seen p (.inl (.inl (.inl h)))
    have after : Agree P
        (if I.truth (eval I row entity c s) then run I row entity yes s else run I row entity no s)
        (if I.truth (eval I row entity c t) then run I row entity yes t else run I row entity no t) := by
      rw [same]
      split
      · exact hy (fun p h => seen p (.inl (.inl (.inr h)))) agree
      · exact hn (fun p h => seen p (.inl (.inr h))) agree
    simp only [run]
    generalize (if I.truth (eval I row entity c s) then _ else _) = s' at after ⊢
    generalize (if I.truth (eval I row entity c t) then _ else _) = t' at after ⊢
    rw [after.stopped]
    split
    · exact after
    · exact ih (fun p h => seen p (.inr h)) after
  | issue o next ih =>
    simp only [Body.reads, List.mem_append] at seen
    exact ih (fun p h => seen p (.inr h)) agree

private theorem frame (b : Body N F) (k : E × F) (idle : ∀ p ∈ b.writes, cell row entity p ≠ k)
    (s : State E F V) : (run I row entity b s).cells k = s.cells k := by
  induction b generalizing s with
  | done | stop => rfl
  | set i x next ih => exact ih idle _
  | write p x next ih =>
    simp only [Body.writes, List.mem_cons] at idle
    simp only [run]
    rw [ih fun q h => idle q (.inr h)]
    simp [store, (idle p (.inl rfl)).symm]
  | branch c yes no next hy hn ih =>
    simp only [Body.writes, List.mem_append] at idle
    have after : (if I.truth (eval I row entity c s) then run I row entity yes s
        else run I row entity no s).cells k = s.cells k := by
      split
      · exact hy (fun p h => idle p (.inl (.inl h))) s
      · exact hn (fun p h => idle p (.inl (.inr h))) s
    simp only [run]
    generalize (if I.truth (eval I row entity c s) then _ else _) = s' at after ⊢
    split
    · exact after
    · rw [ih fun p h => idle p (.inr h), after]
  | issue o next ih => exact ih idle _

-- Two runs that read the same values write the same cells with the same values.
private theorem sameWrites (b : Body N F) (seen : ∀ p ∈ b.reads, P (cell row entity p)) (agree : Agree P s t)
    (k : E × F) {x y : V} (h : s.cells k = t.cells k ∨ s.cells k = x ∧ t.cells k = y) :
    let s' := (run I row entity b s).cells k
    let t' := (run I row entity b t).cells k
    s' = t' ∨ s' = x ∧ t' = y := by
  induction b generalizing s t with
  | done | stop => exact h
  | set i v next ih =>
    simp only [Body.reads, List.mem_append] at seen
    simp only [run, sameValue I row entity v agree fun p h => seen p (.inl h)]
    exact ih (fun p h => seen p (.inr h)) (agree.assign _ _) h
  | write p v next ih =>
    simp only [Body.reads, List.mem_append] at seen
    simp only [run, sameValue I row entity v agree fun p h => seen p (.inl h)]
    refine ih (fun p h => seen p (.inr h)) (agree.store _ _) ?_
    simp only [store]
    split
    · exact .inl rfl
    · exact h
  | branch c yes no next hy hn ih =>
    simp only [Body.reads, List.mem_append] at seen
    have same := sameValue I row entity c agree fun p h => seen p (.inl (.inl (.inl h)))
    have seenYes := fun p h => seen p (.inl (.inl (.inr h)))
    have seenNo := fun p h => seen p (.inl (.inr h))
    simp only [run, same]
    split
    · have after := lockstep I row entity yes seenYes agree
      have cells := hy seenYes agree h
      rw [after.stopped]
      split
      · exact cells
      · exact ih (fun p h => seen p (.inr h)) after cells
    · have after := lockstep I row entity no seenNo agree
      have cells := hn seenNo agree h
      rw [after.stopped]
      split
      · exact cells
      · exact ih (fun p h => seen p (.inr h)) after cells
  | issue o next ih =>
    simp only [Body.reads, List.mem_append] at seen
    exact ih (fun p h => seen p (.inr h)) agree h

-- A body that reads no cell it writes changes nothing when it runs again.
theorem rerun (b : Body N F)
    (apart : ∀ p ∈ b.reads, ∀ q ∈ b.writes, cell row entity q ≠ cell row entity p) (slots : Nat → V)
    (cells : Store (E × F) V) :
    let after := (run I row entity b ⟨slots, cells, false⟩).cells
    (run I row entity b ⟨slots, after, false⟩).cells = after := by
  intro after
  funext k
  have agree : Agree (fun k => ∃ p ∈ b.reads, cell row entity p = k) ⟨slots, cells, false⟩ ⟨slots, after, false⟩ := by
    refine ⟨rfl, rfl, ?_⟩
    rintro _ ⟨p, read, rfl⟩
    exact (frame I row entity b _ (apart p read) _).symm
  rcases sameWrites I row entity b (fun p h => ⟨p, h, rfl⟩) agree k (.inr ⟨rfl, rfl⟩) with same | ⟨_, same⟩
  · exact same.symm
  · exact same

-- Two worlds that agree on what the body reads get the same value in a cell, or both keep their own.
theorem sameEffect (b : Body N F) (slots : Nat → V) {s t : Store (E × F) V}
    (agree : ∀ p ∈ b.reads, s (cell row entity p) = t (cell row entity p)) (k : E × F) {x y : V}
    (h : s k = t k ∨ s k = x ∧ t k = y) :
    let s' := (run I row entity b ⟨slots, s, false⟩).cells k
    let t' := (run I row entity b ⟨slots, t, false⟩).cells k
    s' = t' ∨ s' = x ∧ t' = y :=
  sameWrites I row entity (P := fun k => ∃ p ∈ b.reads, cell row entity p = k) (s := ⟨slots, s, false⟩)
    (t := ⟨slots, t, false⟩) b (fun p h => ⟨p, h, rfl⟩)
    ⟨rfl, rfl, fun _ ⟨p, read, eq⟩ => eq ▸ agree p read⟩ k h

private theorem respects (b : Body N F) (a : Access (E × F))
    (reads : ∀ p ∈ b.reads, a.reads (cell row entity p))
    (writes : ∀ p ∈ b.writes, a.writes (cell row entity p))
    (listed : ∀ k, a.writes k → a.reads k) (slots : Nat → V) :
    Respects a (fun s => (run I row entity b ⟨slots, s, false⟩).cells) where
  unchanged _ k outside := frame I row entity b k (fun p h eq => outside (eq ▸ writes p h)) _
  depends s t agree k out :=
    (lockstep I row entity (P := a.reads) (s := ⟨slots, s, false⟩) (t := ⟨slots, t, false⟩) b reads
      ⟨rfl, rfl, agree⟩).cells k (listed k out)

-- T1. A body touches only the places in its tree, whatever its operations compute.
theorem footprint (b : Body N F) (slots : Nat → V) :
    Respects (b.access row entity) (fun s => (run I row entity b ⟨slots, s, false⟩).cells) :=
  respects I row entity b (b.access row entity) (fun p h => ⟨p, List.mem_append_left _ h, rfl⟩) (fun p h => ⟨p, h, rfl⟩)
    (fun _ ⟨p, h, eq⟩ => ⟨p, List.mem_append_right _ h, eq⟩) slots

variable [DecidableEq N] {c : Contract N F} {b : Body N F}

theorem coverParts (ok : covers c b) :
    (∀ p ∈ b.reads ++ b.writes, c.allowsRead p) ∧ (∀ p ∈ b.writes, c.allowsWrite p) ∧
    (∀ f m, (f, m) ∈ c.writes → m.reduces → b.reduces m f) ∧ c.readsWrites := by
  simp only [covers, Bool.and_eq_true, List.isEmpty_iff] at ok
  obtain ⟨⟨⟨reads, writes⟩, kinds⟩, listed⟩ := ok
  refine ⟨?_, ?_, ?_, listed⟩
  · intro p mem
    simpa using List.filter_eq_nil_iff.mp reads p mem
  · simpa [missingWrites, List.filter_eq_nil_iff] using writes
  · intro f m mem red
    have := List.filter_eq_nil_iff.mp kinds (f, m) mem
    simpa [red] using this

private theorem writeListed (ok : c.readsWrites) (p : Place N F) (w : c.allowsWrite p) : c.allowsRead p := by
  simp only [Contract.readsWrites, Bool.and_eq_true, List.all_eq_true] at ok
  cases p <;> simp only [Contract.allowsWrite, Contract.allowsRead, Bool.and_eq_true,
    List.contains_iff_mem, List.mem_map] at w ⊢
  · obtain ⟨x, mem, rfl⟩ := w
    simpa using ok.1 x mem
  · obtain ⟨⟨x, mem, rfl⟩, named⟩ := w
    exact ⟨by simpa using ok.1 x mem, by simpa using ok.2 _ named⟩

omit [DecidableEq E] in
theorem writtenRead (ok : covers c b) (row : E) (entity : N → E) (k : E × F)
    (w : (c.access row entity).writes k) : (c.access row entity).reads k :=
  let ⟨p, h, eq⟩ := w
  ⟨p, writeListed (coverParts ok).2.2.2 p h, eq⟩

-- T2. A covering contract bounds the body in the same way.
theorem coverage (ok : covers c b) (slots : Nat → V) :
    Respects (c.access row entity) (fun s => (run I row entity b ⟨slots, s, false⟩).cells) := by
  obtain ⟨reads, writes, -, listed⟩ := coverParts ok
  exact respects I row entity b (c.access row entity) (fun p h => ⟨p, reads p (List.mem_append_left _ h), rfl⟩)
    (fun p h => ⟨p, writes p h, rfl⟩) (fun _ ⟨p, h, eq⟩ => ⟨p, writeListed listed p h, eq⟩) slots

def step (m : Mode) (x y : V) : V := I.call (operator m) (I.pair x y)

-- What T3 needs from the operations. Accum has no literal.
structure Laws (m : Mode) : Prop where
  comm : ∀ x y, step I m x y = step I m y x
  true_ : m = .joinOr → ∀ x, step I m x (I.input "true") = I.input "true"
  false_ : m = .joinAnd → ∀ x, step I m x (I.input "false") = I.input "false"

-- The operands of the steps that a run applies to one cell, in order.
def operands (m : Mode) (k : E × F) : Body N F → State E F V → List V
  | .done, _ | .stop, _ => []
  | .set i x next, s => operands m k next (assign s i (eval I row entity x s))
  | .write p x next, s =>
    (if cell row entity p = k then ((operand m p x).map fun y => eval I row entity y s).toList else []) ++
      operands m k next (store s (cell row entity p) (eval I row entity x s))
  | .branch c yes no next, s =>
    let t := if I.truth (eval I row entity c s) then run I row entity yes s else run I row entity no s
    (if I.truth (eval I row entity c s) then operands m k yes s else operands m k no s) ++
      if t.stopped then [] else operands m k next t
  | .issue _ next, s => operands m k next s

omit [DecidableEq E] in
private theorem stepValue {m : Mode} (laws : Laws I m) {p : Place N F} {x y : Expr N F}
    (found : operand m p x = some y) (s : State E F V) :
    eval I row entity x s = step I m (s.cells (cell row entity p)) (eval I row entity y s) := by
  unfold operand at found
  split at found
  · split at found
    · rename_i literal
      cases found
      rcases literal with ⟨rfl, rfl⟩ | ⟨rfl, rfl⟩
      · exact (laws.true_ rfl _).symm
      · exact (laws.false_ rfl _).symm
    · cases found
  · split at found
    · cases found
    rename_i name
    simp only [ne_eq, Decidable.not_not] at name
    subst name
    split at found
    · rename_i left
      cases found
      subst left
      rfl
    split at found
    · rename_i right
      cases found
      subst right
      exact laws.comm _ _
    · cases found
  · cases found

omit [DecidableEq E] [DecidableEq F] [DecidableEq N] in
private theorem cellField (p : Place N F) : (cell row entity p).2 = p.field := by cases p <;> rfl

private theorem foldsBody {m : Mode} (laws : Laws I m) (k : E × F) (b : Body N F)
    (ok : b.reduces m k.2) (s : State E F V) :
    (run I row entity b s).cells k = (operands I row entity m k b s).foldl (step I m) (s.cells k) := by
  induction b generalizing s with
  | done | stop => rfl
  | set i x next ih =>
    simp only [Body.reduces, Bool.and_eq_true] at ok
    exact ih ok.2 _
  | write p x next ih =>
    simp only [Body.reduces, Bool.and_eq_true] at ok
    simp only [run, operands, List.foldl_append]
    rw [ih ok.2]
    congr 1
    by_cases here : cell row entity p = k
    · have field : p.field = k.2 := by rw [← here, cellField]
      have shape := ok.1
      simp only [field, ite_true] at shape
      split at shape
      · rename_i y found
        simp [here, found, store, stepValue I row entity laws found]
      · cases shape
    · simp [here, store, Ne.symm here]
  | branch c yes no next hy hn ih =>
    simp only [Body.reduces, Bool.and_eq_true] at ok
    simp only [run, operands, List.foldl_append]
    by_cases truth : I.truth (eval I row entity c s) <;> simp only [truth, ite_true, Bool.false_eq_true, ite_false]
    · split
      · simpa using hy ok.1.1.2 s
      · rw [ih ok.2, hy ok.1.1.2]
    · split
      · simpa using hn ok.1.2 s
      · rw [ih ok.2, hn ok.1.2]
  | issue o next ih =>
    simp only [Body.reduces, Bool.and_eq_true] at ok
    exact ih ok.2 _

private def Off (f : F) (k : E × F) : Prop := k.2 ≠ f

omit [DecidableEq E] [DecidableEq N] in
private theorem unseen {f : F} {x : Expr N F} (h : x.observes f = false) :
    ∀ p ∈ x.reads, Off f (cell row entity p) := by
  intro p mem eq
  rw [cellField] at eq
  simp only [Expr.observes, List.any_eq_false] at h
  exact h p mem (by simp [eq])

private theorem offStep {f : F} {m : Mode} (b : Body N F) (ok : b.reduces m f)
    (agree : Agree (Off f) s t) : Agree (Off f) (run I row entity b s) (run I row entity b t) := by
  induction b generalizing s t with
  | done => exact agree
  | stop => exact ⟨agree.slots, rfl, agree.cells⟩
  | set i x next ih =>
    simp only [Body.reduces, Bool.and_eq_true, Bool.not_eq_true'] at ok
    simp only [run, sameValue I row entity x agree (unseen row entity ok.1)]
    exact ih ok.2 (agree.assign _ _)
  | write p x next ih =>
    simp only [Body.reduces, Bool.and_eq_true] at ok
    refine ih ok.2 ⟨agree.slots, agree.stopped, fun j off => ?_⟩
    by_cases field : p.field = f
    · have ne : j ≠ cell row entity p := by
        rintro rfl
        exact off (by rw [cellField, field])
      simp [store, ne, agree.cells j off]
    · have hidden := ok.1
      simp only [field, ite_false, Bool.not_eq_true'] at hidden
      simp [store, sameValue I row entity x agree (unseen row entity hidden), agree.cells j off]
  | branch c yes no next hy hn ih =>
    simp only [Body.reduces, Bool.and_eq_true, Bool.not_eq_true'] at ok
    have same := sameValue I row entity c agree (unseen row entity ok.1.1.1)
    have after : Agree (Off f)
        (if I.truth (eval I row entity c s) then run I row entity yes s else run I row entity no s)
        (if I.truth (eval I row entity c t) then run I row entity yes t else run I row entity no t) := by
      rw [same]
      split
      · exact hy ok.1.1.2 agree
      · exact hn ok.1.2 agree
    simp only [run]
    generalize (if I.truth (eval I row entity c s) then _ else _) = s' at after ⊢
    generalize (if I.truth (eval I row entity c t) then _ else _) = t' at after ⊢
    rw [after.stopped]
    split
    · exact after
    · exact ih ok.2 after
  | issue o next ih =>
    simp only [Body.reduces, Bool.and_eq_true] at ok
    exact ih ok.2 agree

private theorem sameOperands {m : Mode} (k : E × F) (b : Body N F) (ok : b.reduces m k.2)
    (agree : Agree (Off k.2) s t) :
    operands I row entity m k b s = operands I row entity m k b t := by
  induction b generalizing s t with
  | done | stop => rfl
  | set i x next ih =>
    simp only [Body.reduces, Bool.and_eq_true, Bool.not_eq_true'] at ok
    simp only [operands, sameValue I row entity x agree (unseen row entity ok.1)]
    exact ih ok.2 (agree.assign _ _)
  | write p x next ih =>
    have after := offStep I row entity (.write p x .done) (by
      simp only [Body.reduces, Bool.and_eq_true] at ok ⊢
      exact ⟨ok.1, trivial⟩) agree
    simp only [run] at after
    simp only [Body.reduces, Bool.and_eq_true] at ok
    simp only [operands]
    rw [ih ok.2 after]
    congr 1
    split
    · rename_i here
      have field : p.field = k.2 := by rw [← here, cellField]
      have shape := ok.1
      simp only [field, ite_true] at shape
      split at shape
      · rename_i y found
        simp only [Bool.not_eq_true'] at shape
        simp [found, sameValue I row entity y agree (unseen row entity shape)]
      · cases shape
    · rfl
  | branch c yes no next hy hn ih =>
    simp only [Body.reduces, Bool.and_eq_true, Bool.not_eq_true'] at ok
    have same := sameValue I row entity c agree (unseen row entity ok.1.1.1)
    have yesEnd := offStep I row entity yes ok.1.1.2 agree
    have noEnd := offStep I row entity no ok.1.2 agree
    simp only [operands, same]
    split
    · rw [hy ok.1.1.2 agree, yesEnd.stopped, ih ok.2 yesEnd]
    · rw [hn ok.1.2 agree, noEnd.stopped, ih ok.2 noEnd]
  | issue o next ih =>
    simp only [Body.reduces, Bool.and_eq_true] at ok
    exact ih ok.2 agree

-- T3. A write with a reduction kind is a chain of steps whose operands never see the field.
theorem reduction (ok : covers c b) {f : F} {m : Mode} (kind : (f, m) ∈ c.writes) (red : m.reduces)
    (laws : Laws I m) (slots : Nat → V) (e : E) :
    (∀ s, (run I row entity b ⟨slots, s, false⟩).cells (e, f) =
      (operands I row entity m (e, f) b ⟨slots, s, false⟩).foldl (step I m) (s (e, f))) ∧
    ∀ s t, (∀ k, k.2 ≠ f → s k = t k) →
      operands I row entity m (e, f) b ⟨slots, s, false⟩ =
      operands I row entity m (e, f) b ⟨slots, t, false⟩ := by
  have reduces := (coverParts ok).2.2.1 f m kind red
  exact ⟨fun s => foldsBody I row entity laws (e, f) b reduces _,
    fun s t agree => sameOperands I row entity (e, f) b reduces ⟨rfl, rfl, agree⟩⟩

end Proofs

end Cactus.Schedule.Bodies
