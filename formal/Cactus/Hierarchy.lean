import Cactus.Commands
import Cactus.Delivery

namespace Cactus.Schedule.Hierarchy

open scoped Classical

variable {E A : Type}

abbrev World (E A : Type) := E → Option (Option E × A)

def Parent (w : World E A) (child parent : E) : Prop :=
  (w child).bind Prod.fst = some parent ∧ (w parent).isSome

-- Reach includes the root itself. Clearing a stale root has no effect.
abbrev Below (w : World E A) (root x : E) := Delivery.Reach (Parent w) x root

noncomputable def destroy (w : World E A) (root : E) : World E A :=
  fun x => if Below w root x then none else w x

theorem stale {w : World E A} {r : E} (dead : w r = none) : destroy w r = w := by
  have only {x : E} (path : Below w r x) : x = r := by
    induction path with
    | refl => rfl
    | cons edge _ ih => simp [Parent, ih dead, dead] at edge
  funext x
  unfold destroy
  split
  · rename_i h
    rw [only h, dead]
  · rfl

theorem outside {w : World E A} {r x : E} (safe : ¬ Below w r x) (t : E) :
    Below (destroy w r) t x ↔ Below w t x := by
  constructor
  · intro path
    induction path with
    | refl => exact .refl _
    | @cons a b c edge rest ih =>
      have next : ¬ Below w r b := by
        intro hit
        simp [Parent, destroy, hit] at edge
      exact .cons (by simpa [Parent, destroy, safe, next] using edge) (ih next)
  · intro path
    induction path with
    | refl => exact .refl _
    | @cons a b c edge rest ih =>
      have next : ¬ Below w r b := fun hit => safe (.cons edge hit)
      exact .cons (by simpa [Parent, destroy, safe, next] using edge) (ih next)

theorem destroyUnion (w : World E A) (r t x : E) :
    destroy (destroy w r) t x = if Below w r x ∨ Below w t x then none else w x := by
  by_cases hit : Below w r x
  · simp [destroy, hit]
  · rw [destroy, outside hit t]
    simp [destroy, hit]

theorem destroysCommute (w : World E A) (r t : E) :
    destroy (destroy w r) t = destroy (destroy w t) r := by
  funext x
  simp only [destroyUnion, or_comm]

open Commands (modifyCommutes)

variable [DecidableEq E]

def link (w : World E A) (x : E) (p : Option E) : World E A :=
  Commands.modify x (Option.map fun n => (p, n.2)) w

noncomputable def attach (w : World E A) (x p : E) : World E A :=
  if Below w x p then w else link w x (some p)

def detach (w : World E A) (x : E) := link w x none

theorem detachEdge (w : World E A) (a x y : E) :
    Parent (detach w a) x y ↔ x ≠ a ∧ Parent w x y := by
  by_cases eq : x = a
  · cases h : w a <;> simp [Parent, detach, link, Commands.modify, eq, h]
  · simp [Parent, detach, link, Commands.modify, eq]
    split <;> simp

theorem detachPath {w : World E A} {a r : E}
    (safe : a = r ∨ ¬ Below w r a) (x : E) :
    Below (detach w a) r x ↔ Below w r x := by
  constructor
  · intro path
    induction path with
    | refl => exact .refl _
    | cons edge _ ih => exact .cons ((detachEdge ..).mp edge).2 (ih safe)
  · intro path
    induction path with
    | refl => exact .refl _
    | @cons i j t edge rest ih =>
      by_cases eq : i = a
      · subst i
        have same := safe.resolve_right (fun h => h (.cons edge rest))
        subst t
        exact .refl _
      exact .cons ((detachEdge ..).mpr ⟨eq, edge⟩) (ih safe)

theorem detachDestroyIff (w : World E A) (a r : E) :
    destroy (detach w a) r = detach (destroy w r) a ↔ a = r ∨ ¬ Below w r a := by
  constructor
  · intro same
    by_cases eq : a = r
    · exact .inl eq
    refine .inr fun hit => ?_
    have outsideTree : ¬ Below (detach w a) r a := by
      intro path
      cases path with
      | refl => contradiction
      | cons edge _ => exact ((detachEdge ..).mp edge).1 rfl
    have alive : w a ≠ none := by
      intro dead
      cases hit with
      | refl => contradiction
      | cons edge _ => simp [Parent, dead] at edge
    have h := congrFun same a
    rw [destroy, ite_eq_right outsideTree] at h
    simp [detach, link, Commands.modify, destroy, hit, alive] at h
  · intro safe
    funext x
    rw [destroy, detachPath safe x]
    by_cases hit : Below w r x <;> simp [detach, link, Commands.modify, destroy, hit]

theorem detachDestroyAll (v : A) (a r : E) :
    (∀ w : World E A, destroy (detach w a) r = detach (destroy w r) a) ↔ a = r := by
  constructor
  · intro all
    apply Classical.byContradiction
    intro different
    let w : World E A := fun x =>
      if x = r then some (none, v) else if x = a then some (some r, v) else none
    have path : Below w r a := .cons (c := r) (by simp [Parent, w, different]) (.refl _)
    exact ((detachDestroyIff w a r).mp (all w)).resolve_left different path
  · exact fun eq w => (detachDestroyIff w a r).mpr (.inl eq)

def edit (w : World E A) (a : E) (f : A → A) : World E A :=
  Commands.modify a (Option.map fun n => (n.1, f n.2)) w

-- A missing name covers every possible recipient, including a different self.
def sameRecipient (xs ys : List (Option Nat)) : Bool :=
  match xs, ys with
  | some e :: rest, y :: tail => (rest ++ y :: tail).all (· == some e)
  | _, _ => false

theorem namedCommute {xs ys : List (Option Nat)} (same : sameRecipient xs ys)
    {a r : Nat} (ha : some a ∈ xs) (hr : some r ∈ ys) (v : A) :
    ∀ w : World Nat A, destroy (detach w a) r = detach (destroy w r) a := by
  apply (detachDestroyAll v a r).mpr
  unfold sameRecipient at same
  split at same
  · simp at same ha hr
    grind
  · contradiction

theorem editPreservesParent (w : World E A) (a : E) (f : A → A) :
    Parent (edit w a f) = Parent w := by
  funext x y
  unfold Parent edit Commands.modify
  split <;> split <;> cases w x <;> simp

theorem editDestroy (w : World E A) (a r : E) (f : A → A) :
    destroy (edit w a f) r = edit (destroy w r) a f := by
  funext x
  simp only [destroy, Below, editPreservesParent]
  by_cases hit : Delivery.Reach (Parent w) x r <;> simp [edit, Commands.modify, destroy, Below, hit]

theorem editLink (w : World E A) (a x : E) (f : A → A) (p : Option E) :
    link (edit w a f) x p = edit (link w x p) a f := by
  apply modifyCommutes
  intro _ s
  cases s <;> rfl

theorem editAttach (w : World E A) (a x p : E) (f : A → A) :
    attach (edit w a f) x p = edit (attach w x p) a f := by
  simp only [attach, Below, editPreservesParent]
  split
  · rfl
  · exact editLink ..

theorem detachesCommute (w : World E A) (a b : E) :
    detach (detach w a) b = detach (detach w b) a := by
  apply modifyCommutes
  exact fun _ _ => rfl

def spawn (w : World E A) (x : E) (p : Option E) (v : A) : World E A :=
  Commands.modify x (fun _ => some (p, v)) w

theorem editSpawn (w : World E A) (a x : E) (f : A → A) (p : Option E) (v : A)
    (apart : a ≠ x) :
    spawn (edit w a f) x p v = edit (spawn w x p v) a f := by
  apply modifyCommutes
  exact fun eq => (apart eq).elim

variable {T F V H : Type}

inductive Command (E T F V : Type) where
  | destroy (root : E)
  | detach (target : E)
  | attach (target parent : E)
  | spawn (id : E) (parent : Option E) (data : Commands.Traits T F V)
  | ordinary (target : E) (trait : T) (change : Commands.Edit F V)

variable [DecidableEq T] (fields : List F)

def conflict : Command E T F V → Command E T F V → Bool
  | .ordinary _ t a, .ordinary _ u b => Commands.conflict fields (.edit t a) (.edit u b)
  | .ordinary a _ _, .spawn x _ _ | .spawn x _ _, .ordinary a _ _ => a == x
  | .ordinary .., _ | _, .ordinary .. => false
  | .destroy _, .destroy _ | .detach _, .detach _ => false
  | .destroy r, .detach a | .detach a, .destroy r => a != r
  | _, _ => true

variable [Inhabited V]

abbrev State (E T F V : Type) := World E (Commands.Traits T F V)

noncomputable def commit (w : State E T F V) : Command E T F V → State E T F V
  | .destroy r => destroy w r
  | .detach x => detach w x
  | .attach x p => attach w x p
  | .spawn x p v => spawn w x p v
  | .ordinary x t a => edit w x (Commands.modify t (Commands.applyEdit a))

variable (cover : ∀ f, f ∈ fields)
include cover

theorem commute (a b : Command E T F V) (free : conflict fields a b = false)
    (w : State E T F V) : commit (commit w a) b = commit (commit w b) a := by
  cases a <;> cases b <;> simp only [conflict, commit] at free ⊢ <;> try contradiction
  case destroy.destroy => exact destroysCommute ..
  case detach.detach => exact detachesCommute ..
  case detach.destroy => exact (detachDestroyIff ..).mpr (.inl (by simpa using free))
  case destroy.detach => exact ((detachDestroyIff ..).mpr (.inl (by simpa using free))).symm
  case ordinary.destroy => exact editDestroy ..
  case destroy.ordinary => exact (editDestroy ..).symm
  case ordinary.detach => exact editLink ..
  case detach.ordinary => exact (editLink ..).symm
  case ordinary.attach => exact editAttach ..
  case attach.ordinary => exact (editAttach ..).symm
  case ordinary.spawn => exact editSpawn _ _ _ _ _ _ (by simpa using free)
  case spawn.ordinary => exact (editSpawn _ _ _ _ _ _ (by simpa using free)).symm
  case ordinary.ordinary x t a y u b =>
    apply modifyCommutes
    intro _ s
    cases s with
    | none => rfl
    | some n =>
      apply congrArg some
      apply congrArg (Prod.mk n.1)
      apply modifyCommutes
      intro eq
      subst u
      exact Commands.editCommutes fields cover a b (by simpa [Commands.conflict] using free)

theorem checkedSchedules [DecidableEq H] (members : List H)
    (issue : H → List (Command E T F V)) (priority : H → H → Option Bool) (edge : H → H → Bool)
    (checked : checkOrder members (fun h k =>
      decideBlocks (conflict fields) (issue h) (issue k) (priority h k)) edge)
    (w : State E T F V) :
    Legal ⟨members, fun x y => edge x y⟩ members ∧
    Independent ⟨members, fun x y => edge x y⟩ Eq
      (fun xs => xs.foldl (fun s h => (issue h).foldl commit s) w) := by
  obtain ⟨order, pairs⟩ := checkedOrder checked
  refine ⟨order, commutingFold _ _ _ ?_⟩
  intro h k free
  have ok := freeBlocks (pairs h k free)
  exact foldsCommute commit _ _ fun a ha b hb => commute fields cover _ _ (ok a ha b hb)

end Cactus.Schedule.Hierarchy
