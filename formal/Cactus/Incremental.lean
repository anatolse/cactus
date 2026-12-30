import Cactus.Rows

namespace Cactus.Schedule.Bodies

variable {N F E V : Type}

def Expr.inputs : Expr N F → List String
  | .input name => [name]
  | .slot _ | .read _ => []
  | .pair x y => x.inputs ++ y.inputs
  | .call _ x => x.inputs
  | .choose c x y => c.inputs ++ x.inputs ++ y.inputs

def Body.inputs : Body N F → List String
  | .done | .stop => []
  | .set _ x next | .write _ x next => x.inputs ++ next.inputs
  | .branch c yes no next => c.inputs ++ yes.inputs ++ no.inputs ++ next.inputs
  | .issue o next => o.entities.flatMap Expr.inputs ++ o.data.inputs ++ next.inputs

section Check

variable [DecidableEq F]

-- The contract lists a written field as a read, so only the body shows a true read of it.
def reread (c : Contract N F) (b : Body N F) : List (Place N F) :=
  b.reads.filter fun p => (c.writes.map (·.1)).contains p.field

-- Inputs outside `fixed` may differ between activations, as a phase payload does. `self` differs only between rows.
def varying (fixed : List String) (b : Body N F) : List String := b.inputs.filter (!fixed.contains ·)

def settles (fixed : List String) (c : Contract N F) (b : Body N F) : Bool :=
  c.free && (reread c b).isEmpty && (varying fixed b).isEmpty

-- The contract without the named places that the body does not touch.
def Contract.within [DecidableEq N] (c : Contract N F) (b : Body N F) : Contract N F :=
  { c with
    namedReads := c.namedReads.filter fun (n, f) => (b.reads ++ b.writes).contains (.named n f)
    namedWrites := c.namedWrites.filter fun (n, f) => b.writes.contains (.named n f) }

end Check

structure World (E F V : Type) where
  rows : List E
  cells : Store (E × F) V

-- Anything that is not this rule changes the world from outside, and reports rows.
-- The gate is `when:`, tested once. A closed one runs nothing and keeps the record.
inductive Step (E F V : Type) where
  | activate (gate : World E F V → Bool) (input : E → String → V)
  | outside (change : World E F V → World E F V) (record : World E F V → E → Bool)

-- The record holds each row that entered the selection or whose watched cell changed.
-- A change of a named cell that the body reads records every row.
def Step.complete (I : E → Meaning V) (entity : N → E) (fixed : List String) (c : Contract N F) : Step E F V → Prop
  | .activate _ input => ∀ row, ∀ name ∈ fixed, input row name = (I row).input name
  | .outside change record => ∀ w r, r ∈ (change w).rows → record w r = false →
      r ∈ w.rows ∧ (∀ f ∈ c.reads, (change w).cells (r, f) = w.cells (r, f)) ∧
        ∀ p ∈ c.namedReads, (change w).cells (entity p.1, p.2) = w.cells (entity p.1, p.2)

structure Tracked (E F V : Type) where
  world : World E F V
  recorded : E → Bool

variable (I : E → Meaning V) (entity : N → E) [DecidableEq E] [DecidableEq F]

def withInputs (input : E → String → V) : E → Meaning V := fun row => { I row with input := input row }

def incremental (b : Body N F) (slots : Nat → V) : List (Step E F V) → Tracked E F V → Tracked E F V
  | [], t => t
  | .activate gate input :: rest, t =>
    if gate t.world then
      let cells := pass (withInputs I input) entity b slots (t.world.rows.filter t.recorded) t.world.cells
      incremental b slots rest ⟨{ t.world with cells }, fun _ => false⟩
    else incremental b slots rest t
  | .outside change record :: rest, t =>
    incremental b slots rest ⟨change t.world, fun r => t.recorded r || record t.world r⟩

def full (b : Body N F) (slots : Nat → V) : List (Step E F V) → World E F V → World E F V
  | [], w => w
  | .activate gate input :: rest, w =>
    full b slots rest
      (if gate w then { w with cells := pass (withInputs I input) entity b slots w.rows w.cells } else w)
  | .outside change _ :: rest, w => full b slots rest (change w)

def Settled (b : Body N F) (slots : Nat → V) (r : E) (s : Store (E × F) V) : Prop :=
  pass I entity b slots [r] s = s

omit [DecidableEq E] [DecidableEq F] in
private theorem sameEval (I : Meaning V) (input : String → V) (row : E) (x : Expr N F) (s : State E F V)
    (same : ∀ name ∈ x.inputs, input name = I.input name) :
    eval { I with input } row entity x s = eval I row entity x s := by
  induction x with
  | input name => exact same name (by simp [Expr.inputs])
  | slot | read => rfl
  | pair x y hx hy =>
    simp only [Expr.inputs, List.mem_append] at same
    simp only [eval, hx fun n h => same n (.inl h), hy fun n h => same n (.inr h)]
  | call _ x hx => simp only [eval, hx same]
  | choose c x y hc hx hy =>
    simp only [Expr.inputs, List.mem_append] at same
    simp only [eval, hc fun n h => same n (.inl (.inl h)), hx fun n h => same n (.inl (.inr h)),
      hy fun n h => same n (.inr h)]

theorem sameRun (I : Meaning V) (input : String → V) (row : E) (b : Body N F) (s : State E F V)
    (same : ∀ name ∈ b.inputs, input name = I.input name) :
    run { I with input } row entity b s = run I row entity b s := by
  induction b generalizing s with
  | done | stop => rfl
  | set i x next ih | write p x next ih =>
    simp only [Body.inputs, List.mem_append] at same
    simp only [run, sameEval entity I input row x s fun n h => same n (.inl h), ih _ fun n h => same n (.inr h)]
  | branch c yes no next hy hn ih =>
    simp only [Body.inputs, List.mem_append] at same
    simp only [run, sameEval entity I input row c s fun n h => same n (.inl (.inl (.inl h))),
      hy _ fun n h => same n (.inl (.inl (.inr h))), hn _ fun n h => same n (.inl (.inr h)),
      ih _ fun n h => same n (.inr h)]
  | issue o next ih =>
    simp only [Body.inputs, List.mem_append] at same
    exact ih _ fun n h => same n (.inr h)

variable [DecidableEq N] {c : Contract N F} {b : Body N F} {fixed : List String}

omit [DecidableEq E] [DecidableEq N] in
private theorem split (ok : settles fixed c b) : c.free ∧ reread c b = [] ∧ varying fixed b = [] := by
  simpa [settles, and_assoc] using ok

-- I1. One run settles a row.
theorem settled (ok : covers c b) (still : settles fixed c b) (slots : Nat → V) (r : E) (s : Store (E × F) V) :
    Settled I entity b slots r (pass I entity b slots [r] s) := by
  refine rerun (I r) r entity b (fun p read q written same => ?_) slots s
  have allowed : c.allowsWrite q := by
    simp only [covers, Bool.and_eq_true, List.isEmpty_iff] at ok
    simpa using List.filter_eq_nil_iff.mp ok.1.1.2 q written
  have clean := List.filter_eq_nil_iff.mp (split still).2.1 p read
  have field : q.field = p.field := by
    cases p <;> cases q <;> exact congrArg Prod.snd same
  apply clean
  rw [← field]
  cases q <;> simp_all [Contract.allowsWrite, Place.field]

-- I2. A settled row stays settled while its own cells and the named ones keep their values.
theorem staysSettled (ok : covers c b) (slots : Nat → V) {r : E}
    {s t : Store (E × F) V} (before : Settled I entity b slots r s)
    (same : ∀ f ∈ c.reads, t (r, f) = s (r, f))
    (named : ∀ p ∈ c.namedReads, t (entity p.1, p.2) = s (entity p.1, p.2)) : Settled I entity b slots r t := by
  have bound := coverage (I r) r entity ok slots
  have agree : ∀ k, (c.access r entity).reads k → t k = s k := by
    rintro _ ⟨p, read, rfl⟩
    cases p with
    | own f => exact same f (by simpa [Contract.allowsRead] using read)
    | named n f => exact named (n, f) (by simp_all [Contract.allowsRead])
  funext k
  by_cases written : (c.access r entity).writes k
  · have reads := agree k (writtenRead ok r entity k written)
    exact ((bound.depends t s agree k written).trans (congrFun before k)).trans reads.symm
  · exact bound.unchanged t k written

omit [DecidableEq N] in
private theorem samePass (still : settles fixed c b) (slots : Nat → V) (input : E → String → V)
    (same : ∀ row, ∀ name ∈ fixed, input row name = (I row).input name) :
    pass (withInputs I input) entity b slots = pass I entity b slots := by
  funext rows s
  have each := fun (cells : Store (E × F) V) (row : E) =>
    sameRun entity (I row) (input row) row b ⟨slots, cells, false⟩ fun name mem => by
      have := List.filter_eq_nil_iff.mp (split still).2.2 name mem
      exact same row name (by simpa using this)
  simp only [pass, withInputs, each]

omit [DecidableEq N] in
private theorem passAppend (slots : Nat → V) (xs ys : List E) (s : Store (E × F) V) :
    pass I entity b slots (xs ++ ys) s = pass I entity b slots ys (pass I entity b slots xs s) :=
  List.foldl_append ..

omit [DecidableEq N] in
private theorem idle (slots : Nat → V) {s : Store (E × F) V} :
    ∀ rows : List E, (∀ r ∈ rows, Settled I entity b slots r s) → pass I entity b slots rows s = s
  | [], _ => rfl
  | r :: rest, all => by
    have first : pass I entity b slots [r] s = s := all r (by simp)
    rw [← List.singleton_append, passAppend, first]
    exact idle slots rest fun q mem => all q (by simp [mem])

-- I3. Rows that are settled may be left out, and an activation settles every row.
theorem narrowedPass (ok : covers c b) (still : settles fixed c b) (slots : Nat → V) (rows : List E)
    (recorded : E → Bool) (s : Store (E × F) V)
    (rest : ∀ r ∈ rows, recorded r = false → Settled I entity b slots r s) :
    pass I entity b slots (rows.filter recorded) s = pass I entity b slots rows s := by
  have parts : (rows.filter (fun r => !recorded r) ++ rows.filter recorded).Perm rows := by
    simpa using List.filter_append_perm (fun r => !recorded r) rows
  have left : pass I entity b slots (rows.filter fun r => !recorded r) s = s :=
    idle I entity slots _ fun r mem => by
      obtain ⟨mem, quiet⟩ := List.mem_filter.mp mem
      exact rest r mem (by simpa using quiet)
  rw [← anyOrder I entity ok (split still).1 slots parts, passAppend, left]

theorem allSettled (ok : covers c b) (still : settles fixed c b) (slots : Nat → V) (rows : List E)
    (s : Store (E × F) V) (r : E) (mem : r ∈ rows) :
    Settled I entity b slots r (pass I entity b slots rows s) := by
  have last : rows.Perm (rows.erase r ++ [r]) :=
    (List.perm_cons_erase mem).trans (List.perm_append_singleton r _).symm
  rw [anyOrder I entity ok (split still).1 slots last, passAppend]
  exact settled I entity ok still slots r _

private theorem tracked (ok : covers c b) (still : settles fixed c b) (slots : Nat → V)
    (steps : List (Step E F V)) (complete : ∀ s ∈ steps, s.complete I entity fixed c) (t : Tracked E F V)
    (rest : ∀ r ∈ t.world.rows, t.recorded r = false → Settled I entity b slots r t.world.cells) :
    (incremental I entity b slots steps t).world = full I entity b slots steps t.world := by
  induction steps generalizing t with
  | nil => rfl
  | cons step steps ih =>
    have later := fun s mem => complete s (List.mem_cons_of_mem _ mem)
    cases step with
    | activate gate input =>
      have same := samePass I entity still slots input (complete (.activate gate input) (by simp))
      cases opened : gate t.world with
      | false => simpa [incremental, full, opened] using ih later t rest
      | true =>
        simp only [incremental, full, opened, ite_true, same, narrowedPass I entity ok still slots _ _ _ rest]
        exact ih later _ fun r mem _ => allSettled I entity ok still slots _ _ r mem
    | outside change record =>
      refine ih later _ fun r mem quiet => ?_
      simp only [Bool.or_eq_false_iff] at quiet
      obtain ⟨old, same, named⟩ := complete (.outside change record) (by simp) t.world r mem quiet.2
      exact staysSettled I entity ok slots (rest r old quiet.1) same named

-- I4. With complete records, every sequence gives the world of the full runs.
theorem everyRun (ok : covers c b) (still : settles fixed c b) (slots : Nat → V) (steps : List (Step E F V))
    (complete : ∀ s ∈ steps, s.complete I entity fixed c) (w : World E F V) :
    (incremental I entity b slots steps ⟨w, fun _ => true⟩).world = full I entity b slots steps w :=
  tracked I entity ok still slots steps complete ⟨w, fun _ => true⟩ fun _ _ quiet => nomatch quiet

end Cactus.Schedule.Bodies
