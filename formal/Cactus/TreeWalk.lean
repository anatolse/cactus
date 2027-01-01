namespace Cactus.TreeWalk

variable {E V : Type}

/-- No target runs before an entity that it reads. -/
def Ordered (reads : E → E → Prop) (order : List E) : Prop :=
  order.Pairwise fun earlier later => ¬ reads earlier later

/-- A list sorted by a rank that every read lowers is a legal order. Depth is such a rank for a walk down. -/
theorem rankOrder {reads : E → E → Prop} {rank : E → Nat} (lower : ∀ e x, reads e x → rank x < rank e)
    {order : List E} (sorted : order.Pairwise fun a b => rank a ≤ rank b) : Ordered reads order :=
  sorted.imp fun le h => by have := lower _ _ h; omega

theorem rankEnds {reads : E → E → Prop} {rank : E → Nat} (lower : ∀ e x, reads e x → rank x < rank e) :
    WellFounded fun x e => reads e x :=
  Subrelation.wf (fun {x e} h => lower e x h) (measure rank).wf

/-- The same for a bounded rank that every read raises, such as the depth in a walk up. -/
theorem raisedEnds {reads : E → E → Prop} {rank : E → Nat} {bound : Nat} (below : ∀ e, rank e ≤ bound)
    (raise : ∀ e x, reads e x → rank e < rank x) : WellFounded fun x e => reads e x :=
  rankEnds (rank := fun e => bound - rank e) fun e x h => by
    have := raise e x h; have := below x; omega

theorem raisedOrder {reads : E → E → Prop} {rank : E → Nat} (raise : ∀ e x, reads e x → rank e < rank x)
    {order : List E} (sorted : order.Pairwise fun a b => rank a ≤ rank b) : Ordered reads order.reverse :=
  List.pairwise_reverse.mpr (sorted.imp fun le h => by have := raise _ _ h; omega)

/-- A walk down reads the parent, a walk up the children. -/
def down (parent : E → Option E) (e x : E) : Prop := parent e = some x
def up (parent : E → Option E) (e x : E) : Prop := parent x = some e

/-- Where a rule reads what it, or another rule of the group, projects. -/
inductive Step where
  | parent | child | elsewhere
  deriving DecidableEq, Repr

def Step.Reads (parent : E → Option E) : Step → E → E → Prop
  | .parent => down parent
  | .child => up parent
  | .elsewhere => fun _ _ => True

inductive Direction where
  | parentsFirst | childrenFirst
  deriving DecidableEq, Repr

def Direction.step : Direction → Step
  | .parentsFirst => .parent
  | .childrenFirst => .child

/-- The direction of a group with these reads; none when it is no walk. -/
def direction (steps : List Step) : Option Direction :=
  if steps.isEmpty then none
  else if steps.all (· == .parent) then some .parentsFirst
  else if steps.all (· == .child) then some .childrenFirst
  else none

/-- A group with a direction reads only along it, so a walk in that direction suits every rule. -/
theorem directed {steps : List Step} {d : Direction} (found : direction steps = some d) {s : Step}
    (member : s ∈ steps) : s = d.step := by
  unfold direction at found
  split at found
  · simp at found
  split at found
  · rename_i all
    cases found
    simpa [Direction.step] using List.all_eq_true.mp all s member
  split at found
  · rename_i all
    cases found
    simpa [Direction.step] using List.all_eq_true.mp all s member
  · simp at found

/-- When parents are older, creation order is legal for a walk down. -/
theorem creationDown {parent : E → Option E} {birth : E → Nat}
    (older : ∀ e p, parent e = some p → birth p < birth e) {order : List E}
    (sorted : order.Pairwise fun a b => birth a < birth b) : Ordered (down parent) order :=
  rankOrder (fun e x h => older e x h) (sorted.imp Nat.le_of_lt)

/-- And its reverse for a walk up. -/
theorem creationUp {parent : E → Option E} {birth : E → Nat}
    (older : ∀ e p, parent e = some p → birth p < birth e) {order : List E}
    (sorted : order.Pairwise fun a b => birth a < birth b) : Ordered (up parent) order.reverse :=
  raisedOrder (fun e x h => older x e h) (sorted.imp Nat.le_of_lt)

/-- A rule gives the target a new entry from the table and the entry so far. -/
abbrev Rule (E V : Type) := E → (E → V) → V → V

/-- What the rules give the target `e`, in their order, when they read the table `t`. -/
def entry (start : E → V) (rules : List (Rule E V)) (t : E → V) (e : E) : V :=
  rules.foldl (fun v r => r e t v) (start e)

def Solution (start : E → V) (rules : List (Rule E V)) (t : E → V) : Prop :=
  ∀ e, t e = entry start rules t e

/-- A rule sees the table only at the entities that its target reads, apart from the entry so far. -/
def Local (reads : E → E → Prop) (rules : List (Rule E V)) : Prop :=
  ∀ r ∈ rules, ∀ e t t' v, (∀ x, reads e x → t x = t' x) → r e t v = r e t' v

theorem Local.fold {reads : E → E → Prop} {rules : List (Rule E V)} (loc : Local reads rules)
    {e : E} {t t' : E → V} (same : ∀ x, reads e x → t x = t' x) (v : V) :
    rules.foldl (fun v r => r e t v) v = rules.foldl (fun v r => r e t' v) v := by
  induction rules generalizing v with
  | nil => rfl
  | cons r rest ih =>
    simp only [List.foldl_cons]
    rw [loc r (by simp) e t t' v same]
    exact ih (fun q hq => loc q (List.mem_cons_of_mem _ hq)) _

theorem Local.entry {reads : E → E → Prop} {rules : List (Rule E V)} (loc : Local reads rules)
    (start : E → V) {e : E} {t t' : E → V} (same : ∀ x, reads e x → t x = t' x) :
    entry start rules t e = entry start rules t' e :=
  loc.fold same _

/-- Two solutions agree when no chain of reads is endless. -/
theorem unique {reads : E → E → Prop} {rules : List (Rule E V)} {start t t' : E → V}
    (ends : WellFounded fun x e => reads e x) (loc : Local reads rules)
    (s : Solution start rules t) (s' : Solution start rules t') : t = t' := by
  funext e
  induction e using ends.induction with
  | _ e ih => rw [s e, s' e, loc.entry start ih]

open scoped Classical in
theorem solvable {reads : E → E → Prop} {rules : List (Rule E V)} (start : E → V)
    (ends : WellFounded fun x e => reads e x) (loc : Local reads rules) :
    ∃ t, Solution start rules t := by
  let body : (e : E) → ((x : E) → reads e x → V) → V :=
    fun e known => entry start rules (fun x => if h : reads e x then known x h else start x) e
  refine ⟨ends.fix body, fun e => ?_⟩
  rw [ends.fix_eq]
  exact loc.entry start fun x h => by simp [h]

variable [DecidableEq E]

def put (t : E → V) (e : E) (v : V) : E → V := fun x => if x = e then v else t x

/-- One run of a rule for one target. -/
def run (e : E) (t : E → V) (r : Rule E V) : E → V := put t e (r e t (t e))

def visit (rules : List (Rule E V)) (t : E → V) (e : E) : E → V := rules.foldl (run e) t

theorem visitCell {reads : E → E → Prop} {rules : List (Rule E V)} (loc : Local reads rules)
    {e : E} (apart : ¬ reads e e) (t : E → V) (x : E) :
    visit rules t e x = if x = e then rules.foldl (fun v r => r e t v) (t e) else t x := by
  induction rules generalizing t with
  | nil => by_cases h : x = e <;> simp [visit, h]
  | cons r rest ih =>
    have tail : Local reads rest := fun q hq => loc q (List.mem_cons_of_mem _ hq)
    have step : visit (r :: rest) t e x = visit rest (run e t r) e x := rfl
    rw [step, ih tail]
    by_cases h : x = e
    · simp only [h, ite_true, List.foldl_cons]
      have here : run e t r e = r e t (t e) := by simp [run, put]
      rw [here]
      refine tail.fold (fun y hy => ?_) _
      have ne : y ≠ e := fun same => apart (same ▸ hy)
      simp [run, put, ne]
    · simp [h, run, put]

theorem walkFrom {reads : E → E → Prop} {rules : List (Rule E V)} {start : E → V}
    (loc : Local reads rules) (apart : ∀ e, ¬ reads e e) (order : List E) (t : E → V)
    (once : order.Nodup) (ordered : Ordered reads order)
    (done : ∀ x, x ∉ order → t x = entry start rules t x ∧ ∀ y, reads x y → y ∉ order)
    (waiting : ∀ x ∈ order, t x = start x) :
    Solution start rules (order.foldl (visit rules) t) := by
  induction order generalizing t with
  | nil => exact fun x => (done x (by simp)).1
  | cons e rest ih =>
    obtain ⟨fresh, once⟩ := List.nodup_cons.mp once
    obtain ⟨first, ordered⟩ := List.pairwise_cons.mp ordered
    have cell := visitCell loc (apart e) t
    have other {x : E} (ne : x ≠ e) : visit rules t e x = t x := by simp [cell, ne]
    refine ih (visit rules t e) once ordered (fun x hx => ?_) (fun x hx => ?_)
    · by_cases same : x = e
      · subst same
        refine ⟨?_, fun y hy inRest => first y inRest hy⟩
        rw [cell, ite_eq_left rfl, waiting x (by simp)]
        exact loc.entry start fun y hy => (other fun h => by rw [h] at hy; exact apart x hy).symm
      · have out : x ∉ e :: rest := by simp [same, hx]
        obtain ⟨eq, reach⟩ := done x out
        refine ⟨?_, fun y hy inRest => reach y hy (List.mem_cons_of_mem _ inRest)⟩
        rw [other same, eq]
        exact loc.entry start fun y hy => (other fun h => reach y hy (by simp [h])).symm
    · have ne : x ≠ e := fun h => fresh (h ▸ hx)
      rw [other ne]
      exact waiting x (List.mem_cons_of_mem _ hx)

/-- Every walk that runs each target once, after the entities it reads, computes the solution. -/
theorem walkSolves {reads : E → E → Prop} {rules : List (Rule E V)} (start : E → V)
    (loc : Local reads rules) (apart : ∀ e, ¬ reads e e) {order : List E}
    (once : order.Nodup) (all : ∀ e, e ∈ order) (ordered : Ordered reads order) :
    Solution start rules (order.foldl (visit rules) start) :=
  walkFrom loc apart order start once ordered (fun x hx => absurd (all x) hx) fun _ _ => rfl

/-- So two such walks give the same table. -/
theorem walksAgree {reads : E → E → Prop} {rules : List (Rule E V)} (start : E → V)
    (ends : WellFounded fun x e => reads e x) (loc : Local reads rules) {a b : List E}
    (onceA : a.Nodup) (onceB : b.Nodup) (allA : ∀ e, e ∈ a) (allB : ∀ e, e ∈ b)
    (orderedA : Ordered reads a) (orderedB : Ordered reads b) :
    a.foldl (visit rules) start = b.foldl (visit rules) start := by
  have apart : ∀ e, ¬ reads e e := fun e =>
    ends.induction (C := fun e => ¬ reads e e) e fun x ih h => ih x h h
  exact unique ends loc (walkSolves start loc apart onceA allA orderedA)
    (walkSolves start loc apart onceB allB orderedB)

/-- One rule over a level, target by target. -/
def sweep (level : List E) (t : E → V) (r : Rule E V) : E → V := level.foldl (fun t e => run e t r) t

theorem sweepCell {reads : E → E → Prop} {r : Rule E V} (loc : Local reads [r]) {level : List E}
    (once : level.Nodup) (apart : ∀ a ∈ level, ∀ b ∈ level, ¬ reads a b) (t : E → V) (x : E) :
    sweep level t r x = if x ∈ level then r x t (t x) else t x := by
  induction level generalizing t with
  | nil => simp [sweep]
  | cons e rest ih =>
    obtain ⟨fresh, once⟩ := List.nodup_cons.mp once
    have step : sweep (e :: rest) t r x = sweep rest (run e t r) r x := rfl
    rw [step, ih once fun a ha b hb => apart a (by simp [ha]) b (by simp [hb])]
    by_cases same : x = e
    · subst same; simp [fresh, run, put]
    · by_cases inRest : x ∈ rest
      · have here : run e t r x = t x := by simp [run, put, same]
        simp only [inRest, List.mem_cons, or_true, ite_true, here]
        refine loc r (by simp) x _ _ _ fun y hy => ?_
        have ne : y ≠ e := fun h => apart x (by simp [inRest]) e (by simp) (h ▸ hy)
        simp [run, put, ne]
      · simp [same, inRest, run, put]

/-- At a level whose targets do not read each other, running rule by rule is running target by target. -/
theorem levelByRule {reads : E → E → Prop} {rules : List (Rule E V)} (loc : Local reads rules)
    {level : List E} (once : level.Nodup) (apart : ∀ a ∈ level, ∀ b ∈ level, ¬ reads a b) (t : E → V) :
    rules.foldl (sweep level) t = level.foldl (visit rules) t := by
  have byRule : ∀ (t : E → V) (x : E), rules.foldl (sweep level) t x =
      if x ∈ level then rules.foldl (fun v r => r x t v) (t x) else t x := by
    induction rules with
    | nil => intro t x; simp
    | cons r rest ih =>
      intro t x
      have tail : Local reads rest := fun q hq => loc q (List.mem_cons_of_mem _ hq)
      have cell := sweepCell (fun q hq => loc q (by simp_all)) once apart t (r := r)
      rw [List.foldl_cons, ih tail, cell]
      by_cases h : x ∈ level
      · simp only [h, ite_true, List.foldl_cons]
        refine tail.fold (fun y hy => ?_) _
        rw [cell, ite_eq_right fun hy' => apart x h y hy' hy]
      · simp [h]
  have byTarget : ∀ (t : E → V) (x : E), level.foldl (visit rules) t x =
      if x ∈ level then rules.foldl (fun v r => r x t v) (t x) else t x := by
    clear byRule
    induction level with
    | nil => intro t x; simp
    | cons e rest ih =>
      intro t x
      obtain ⟨fresh, once⟩ := List.nodup_cons.mp once
      have cell := visitCell loc (apart e (by simp) e (by simp)) t
      rw [List.foldl_cons, ih once fun a ha b hb => apart a (by simp [ha]) b (by simp [hb])]
      by_cases same : x = e
      · subst same; simp [fresh, cell]
      · by_cases inRest : x ∈ rest
        · simp only [inRest, List.mem_cons, or_true, ite_true]
          rw [cell x, ite_eq_right same]
          refine loc.fold (fun y hy => ?_) _
          rw [cell, ite_eq_right fun h => by rw [h] at hy; exact apart x (by simp [inRest]) e (by simp) hy]
        · simp [same, inRest, cell]
  funext x
  rw [byRule, byTarget]

end Cactus.TreeWalk
