namespace Cactus.Schedule

variable {H O : Type}

structure Dispatch (H : Type) where
  members : List H
  before : H → H → Prop

variable (d : Dispatch H)

def Ordered (xs : List H) :=
  xs.Pairwise fun a b => a ≠ b ∧ ¬ d.before b a

def Legal (xs : List H) := xs.Perm d.members ∧ Ordered d xs

def Unordered (a b : H) := a ≠ b ∧ ¬ d.before b a ∧ ¬ d.before a b

def FreePair (a b : H) := a ∈ d.members ∧ b ∈ d.members ∧ Unordered d a b

def Independent (same : O → O → Prop) (observe : List H → O) :=
  ∀ xs ys, Legal d xs → Legal d ys → same (observe xs) (observe ys)

inductive Reorder : List H → List H → Prop where
  | refl (xs) : Reorder xs xs
  | swap {a b} (free : Unordered d a b) (tail) : Reorder (a :: b :: tail) (b :: a :: tail)
  | cons (a) {xs ys} : Reorder xs ys → Reorder (a :: xs) (a :: ys)
  | trans {xs ys zs} : Reorder xs ys → Reorder ys zs → Reorder xs zs

private theorem moveToFront (a : H) (left right : List H)
    (free : ∀ b ∈ left, Unordered d b a) :
    Reorder d (left ++ a :: right) (a :: (left ++ right)) := by
  induction left with
  | nil => exact .refl _
  | cons b bs ih =>
    have rest := ih (fun c hc => free c (List.mem_cons_of_mem _ hc))
    exact .trans (.cons b rest) (.swap (free b (by simp)) _)

theorem connected {xs ys : List H} (perm : xs.Perm ys)
    (first : Ordered d xs) (second : Ordered d ys) : Reorder d xs ys := by
  induction ys generalizing xs with
  | nil => rw [perm.eq_nil]; exact .refl _
  | cons a ys ih =>
    obtain ⟨left, right, rfl⟩ := List.append_of_mem (perm.mem_iff.mpr (List.mem_cons_self (a := a)))
    have rest : (left ++ right).Perm ys := (List.perm_middle.symm.trans perm).cons_inv
    have shorter : Ordered d (left ++ right) :=
      first.sublist ((List.sublist_cons_self a right).append_left left)
    obtain ⟨head, tail⟩ := List.pairwise_cons.mp second
    refine .trans (moveToFront d a left right ?_) (.cons a (ih rest shorter tail))
    intro b hb
    have ba := (List.pairwise_append.mp first).2.2 b hb a (by simp)
    have ab := head b (rest.mem_iff.mp (List.mem_append.mpr (.inl hb)))
    exact ⟨ba.1, ba.2, ab.2⟩

theorem swapLegal {pre tail : List H} {a b : H}
    (ok : Legal d (pre ++ a :: b :: tail)) (free : Unordered d a b) :
    Legal d (pre ++ b :: a :: tail) := by
  have perm := List.Perm.swap b a tail
  obtain ⟨before, after, across⟩ := List.pairwise_append.mp ok.2
  refine ⟨(perm.append_left pre).symm.trans ok.1, List.pairwise_append.mpr ⟨before, ?_, ?_⟩⟩
  · simp only [List.pairwise_cons, List.forall_mem_cons] at after ⊢
    exact ⟨⟨⟨Ne.symm free.1, free.2.2⟩, after.2.1⟩, after.1.2, after.2.2⟩
  · exact fun x hx y hy => across x hx y (perm.mem_iff.mpr hy)

def Local (same : O → O → Prop) (observe : List H → O) :=
  ∀ pre a b tail, Legal d (pre ++ a :: b :: tail) → Unordered d a b →
    same (observe (pre ++ a :: b :: tail)) (observe (pre ++ b :: a :: tail))

variable {same : O → O → Prop} {observe : List H → O}

private theorem alongSwaps (eqv : Equivalence same) (commute : Local d same observe)
    {xs ys : List H} (path : Reorder d xs ys) (pre : List H) (ok : Legal d (pre ++ xs)) :
    Legal d (pre ++ ys) ∧ same (observe (pre ++ xs)) (observe (pre ++ ys)) := by
  induction path generalizing pre with
  | refl => exact ⟨ok, eqv.refl _⟩
  | swap free _ => exact ⟨swapLegal d ok free, commute _ _ _ _ ok free⟩
  | cons a _ ih =>
    simpa using ih (pre ++ [a]) (by simpa using ok)
  | trans _ _ left right =>
    obtain ⟨mid, h⟩ := left pre ok
    obtain ⟨last, k⟩ := right pre mid
    exact ⟨last, eqv.trans h k⟩

theorem localToGlobal (eqv : Equivalence same) (commute : Local d same observe) :
    Independent d same observe := by
  intro xs ys x y
  have path := connected d (x.1.trans y.1.symm) x.2 y.2
  exact (alongSwaps d eqv commute path [] x).2

theorem independentIff (eqv : Equivalence same) :
    Independent d same observe ↔ Local d same observe :=
  ⟨fun all _ _ _ _ ok free => all _ _ ok (swapLegal d ok free), localToGlobal d eqv⟩

theorem commutingFold {S : Type} (step : S → H → S) (start : S)
    (commute : ∀ a b, FreePair d a b → ∀ s, step (step s a) b = step (step s b) a) :
    Independent d Eq (fun xs => xs.foldl step start) := by
  apply localToGlobal d ⟨Eq.refl, Eq.symm, Eq.trans⟩
  intro pre a b tail ok free
  have pair : FreePair d a b := ⟨ok.1.mem_iff.mp (by simp), ok.1.mem_iff.mp (by simp), free⟩
  simp only [List.foldl_append, List.foldl_cons, commute a b pair]

inductive Execution (H O : Type) where
  | stop (out : O)
  | dispatch (group : Dispatch H) (order : List H) (legal : Legal group order)
      (next : List H → Execution H O)

namespace Execution

def reference : Execution H O → O
  | .stop out => out
  | .dispatch _ xs _ next => reference (next xs)

def Produces (tree : Execution H O) (out : O) : Prop :=
  match tree with
  | .stop final => out = final
  | .dispatch group _ _ next => ∃ xs, Legal group xs ∧ Produces (next xs) out

def Commutes (tree : Execution H O) (same : O → O → Prop) : Prop :=
  match tree with
  | .stop _ => True
  | .dispatch group _ _ next =>
      Local group same (fun xs => (next xs).reference) ∧
        ∀ xs, Legal group xs → Commutes (next xs) same

theorem referencePossible (tree : Execution H O) : tree.Produces tree.reference := by
  induction tree with
  | stop => rfl
  | dispatch _ xs ok _ ih => exact ⟨xs, ok, ih xs⟩

theorem agrees {tree : Execution H O} (eqv : Equivalence same)
    (localOK : tree.Commutes same) {out : O} (result : tree.Produces out) :
    same out tree.reference := by
  induction tree with
  | stop value =>
    change out = value at result
    subst out
    exact eqv.refl _
  | dispatch group xs ok next ih =>
    obtain ⟨ys, valid, child⟩ := result
    exact eqv.trans (ih ys (localOK.2 ys valid) child)
      (localToGlobal group eqv localOK.1 ys xs valid ok)

theorem determinate {tree : Execution H O} (eqv : Equivalence same)
    (localOK : tree.Commutes same) {x y : O} (hx : tree.Produces x) (hy : tree.Produces y) :
    same x y :=
  eqv.trans (agrees eqv localOK hx) (eqv.symm (agrees eqv localOK hy))

theorem determinateIff (tree : Execution H O) (eqv : Equivalence same) :
    (∀ x y, tree.Produces x → tree.Produces y → same x y) ↔ tree.Commutes same := by
  refine ⟨?_, fun ok _ _ => determinate eqv ok⟩
  induction tree with
  | stop => exact fun _ => True.intro
  | dispatch group _ _ next ih =>
    intro unique
    rw [Commutes]
    constructor
    · apply (independentIff group eqv).mp
      intro xs ys hx hy
      exact unique _ _ ⟨xs, hx, referencePossible (next xs)⟩
        ⟨ys, hy, referencePossible (next ys)⟩
    · intro xs ok
      exact ih xs fun x y hx hy => unique x y ⟨xs, ok, hx⟩ ⟨xs, ok, hy⟩

end Execution

end Cactus.Schedule
