import Cactus.Access
import Cactus.Order

namespace Cactus.Schedule.Effects

variable {D V X H : Type}

structure Use (D : Type) where
  domain : D
  acts : Bool

def conflict [DecidableEq D] (a b : Use D) : Bool :=
  a.domain == b.domain && (a.acts || b.acts)

def access (c : List (Use D)) : Access D :=
  ⟨fun d => ⟨d, false⟩ ∈ c ∨ ⟨d, true⟩ ∈ c, fun d => ⟨d, true⟩ ∈ c⟩

theorem separate [DecidableEq D] {a b : List (Use D)} {priority : Option Bool}
    (free : decideBlocks conflict a b priority = .free) : Separate (access a) (access b) := by
  have safe := freeBlocks free
  have ww : ∀ d, (access a).writes d → ¬ (access b).writes d := by
    intro d x y
    simpa [conflict] using safe ⟨d, true⟩ x ⟨d, true⟩ y
  refine ⟨ww, ?_, ?_⟩
  · rintro d (x | x) y
    · simpa [conflict] using safe ⟨d, false⟩ x ⟨d, true⟩ y
    exact ww d x y
  · rintro d (y | y) x
    · simpa [conflict] using safe ⟨d, true⟩ x ⟨d, false⟩ y
    exact ww d x y

structure Record (X : Type) where
  acts : Bool
  payload : X
  deriving DecidableEq

-- The swap relation uses only the ordering predicate, even for repeated calls.
def barriers (X : Type) : Dispatch (Record X) :=
  ⟨[], fun a b => a.acts = true ∨ b.acts = true⟩

abbrev Equivalent (xs ys : List (Record X)) := Reorder (barriers X) xs ys

variable {xs ys : List (Record X)}

theorem perm (p : Equivalent xs ys) : xs.Perm ys := by
  induction p with
  | refl => exact .refl _
  | swap => exact .swap _ _ _
  | cons a _ ih => exact .cons a ih
  | trans _ _ left right => exact left.trans right

theorem firstAction {r : Record X} (act : r.acts = true) (p : Equivalent xs ys)
    (first : xs.head? = some r) : ys.head? = some r := by
  induction p with
  | refl => exact first
  | swap free _ =>
    have eq := Option.some.inj first
    subst r
    exact False.elim (free.2.2 (.inl act))
  | cons => exact first
  | trans _ _ left right => exact right (left first)

private theorem reversePath (p : Equivalent xs ys) : Equivalent ys xs := by
  induction p with
  | refl => exact .refl _
  | swap free _ => exact .swap ⟨Ne.symm free.1, free.2.2, free.2.1⟩ _
  | cons a _ ih => exact .cons a ih
  | trans _ _ left right => exact right.trans left

private theorem append (p : Equivalent xs ys) (tail : List (Record X)) :
    Equivalent (xs ++ tail) (ys ++ tail) := by
  induction p with
  | refl => exact .refl _
  | swap free _ => exact .swap free _
  | cons a _ ih => exact .cons a ih
  | trans _ _ left right => exact left.trans right

private theorem prepend (pre : List (Record X)) (p : Equivalent xs ys) :
    Equivalent (pre ++ xs) (pre ++ ys) := by
  induction pre with
  | nil => exact p
  | cons a _ ih => exact .cons a ih

private theorem slide (x : Record X) (ys : List (Record X))
    (safe : ∀ y ∈ ys, x.acts = false ∧ y.acts = false) :
    Equivalent (x :: ys) (ys ++ [x]) := by
  induction ys with
  | nil => exact .refl _
  | cons y ys ih =>
    obtain ⟨hx, hy⟩ := safe y (by simp)
    have swap : Equivalent (x :: y :: ys) (y :: x :: ys) := by
      by_cases eq : x = y
      · subst y
        exact .refl _
      exact .swap ⟨eq, by simp [barriers, hx, hy], by simp [barriers, hx, hy]⟩ _
    exact swap.trans (.cons y (ih fun z hz => safe z (List.mem_cons_of_mem _ hz)))

theorem exchange (xs ys : List (Record X))
    (safe : ∀ x ∈ xs, ∀ y ∈ ys, x.acts = false ∧ y.acts = false) :
    Equivalent (xs ++ ys) (ys ++ xs) := by
  induction xs with
  | nil => simp only [List.nil_append, List.append_nil]; exact .refl _
  | cons x xs ih =>
    refine .trans (.cons x (ih fun z hz => safe z (List.mem_cons_of_mem _ hz))) ?_
    simpa [List.append_assoc] using append (slide x ys (safe x (by simp))) xs

structure Result (D V X : Type) where
  host : Store D V
  trace : D → List (Record X)

abbrev Handler (D V X : Type) := Store D V → Result D V X

structure Sound (c : List (Use D)) (f : Handler D V X) : Prop where
  state : Respects (access c) (fun s => (f s).host)
  depends : ∀ s t, (∀ d, (access c).reads d → s d = t d) → (f s).trace = (f t).trace
  reports : ∀ s d r, r ∈ (f s).trace d →
    (access c).reads d ∧ (r.acts = true → (access c).writes d)

def Same (s t : Result D V X) := s.host = t.host ∧ ∀ d, Equivalent (s.trace d) (t.trace d)

def pass (f : Handler D V X) (s : Result D V X) : Result D V X :=
  let out := f s.host
  ⟨out.host, fun d => s.trace d ++ out.trace d⟩

theorem commute {a b : List (Use D)} {f g : Handler D V X}
    (fa : Sound a f) (gb : Sound b g) (sep : Separate (access a) (access b))
    (s : Result D V X) : Same (pass g (pass f s)) (pass f (pass g s)) := by
  refine ⟨separateCommute fa.state gb.state sep s.host, ?_⟩
  intro d
  have fg := gb.depends (f s.host).host s.host fun k hk =>
    fa.state.unchanged s.host k (sep.2.2 k hk)
  have gf := fa.depends (g s.host).host s.host fun k hk =>
    gb.state.unchanged s.host k (sep.2.1 k hk)
  simp only [pass, fg, gf, List.append_assoc]
  apply prepend
  apply exchange
  intro x hx y hy
  obtain ⟨rx, wx⟩ := fa.reports s.host d x hx
  obtain ⟨ry, wy⟩ := gb.reports s.host d y hy
  exact ⟨Bool.eq_false_iff.mpr (fun h => sep.2.2 d ry (wx h)),
         Bool.eq_false_iff.mpr (fun h => sep.2.1 d rx (wy h))⟩

theorem sameEquivalence : Equivalence (Same (D := D) (V := V) (X := X)) :=
  ⟨fun _ => ⟨rfl, fun _ => .refl _⟩,
   fun p => ⟨p.1.symm, fun d => reversePath (p.2 d)⟩,
   fun p q => ⟨p.1.trans q.1, fun d => (p.2 d).trans (q.2 d)⟩⟩

theorem passSame (f : Handler D V X) {s t : Result D V X} (eq : Same s t) :
    Same (pass f s) (pass f t) := by
  simp only [Same, pass, eq.1]
  exact ⟨trivial, fun d => append (eq.2 d) _⟩

private theorem foldSame (run : H → Handler D V X) (tail : List H)
    {s t : Result D V X} (eq : Same s t) :
    Same (tail.foldl (fun w h => pass (run h) w) s) (tail.foldl (fun w h => pass (run h) w) t) := by
  induction tail generalizing s t with
  | nil => exact eq
  | cons h _ ih =>
    simp only [List.foldl_cons]
    exact ih (passSame _ eq)

theorem checkedSchedules [DecidableEq D] [DecidableEq H]
    (members : List H) (contract : H → List (Use D)) (priority : H → H → Option Bool)
    (edge : H → H → Bool) (run : H → Handler D V X) (start : Result D V X)
    (sound : ∀ h ∈ members, Sound (contract h) (run h))
    (checked : checkOrder members
      (fun a b => decideBlocks conflict (contract a) (contract b) (priority a b)) edge) :
    Independent ⟨members, fun a b => edge a b⟩ Same
      (fun xs => xs.foldl (fun w h => pass (run h) w) start) := by
  apply localToGlobal _ sameEquivalence
  intro pre a b tail ok free
  have ha := ok.1.mem_iff.mp (show a ∈ pre ++ a :: b :: tail by simp)
  have hb := ok.1.mem_iff.mp (show b ∈ pre ++ a :: b :: tail by simp)
  have sep := separate ((checkedOrder checked).2 a b ⟨ha, hb, free⟩)
  simp only [List.foldl_append, List.foldl_cons]
  exact foldSame run tail (commute (sound a ha) (sound b hb) sep _)

end Cactus.Schedule.Effects
