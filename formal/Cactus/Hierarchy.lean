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

-- Paths into a root do not use its own link.
theorem linkPath {w : World E A} {a r : E} (same : a = r) (q : Option E) (x : E) :
    Below (link w a q) r x ↔ Below w r x := by
  have edge {i j : E} (ne : i ≠ a) : Parent (link w a q) i j ↔ Parent w i j := by
    simp [Parent, link, Commands.modify, ne]
    split <;> simp
  constructor
  · intro path
    induction path with
    | refl => exact .refl _
    | @cons i j t e rest ih =>
      by_cases eq : i = a
      · subst i; subst t; exact .refl _
      · exact .cons ((edge eq).mp e) (ih same)
  · intro path
    induction path with
    | refl => exact .refl _
    | @cons i j t e rest ih =>
      by_cases eq : i = a
      · subst i; subst t; exact .refl _
      · exact .cons ((edge eq).mpr e) (ih same)

theorem attachDestroy (w : World E A) (a p : E) :
    destroy (attach w a p) a = attach (destroy w a) a p := by
  have dead : destroy w a a = none := by simp [destroy, Delivery.Reach.refl]
  have still : attach (destroy w a) a p = destroy w a := by
    unfold attach
    split
    · rfl
    · funext x
      by_cases eq : x = a <;> simp [link, Commands.modify, eq, dead]
  rw [still]
  unfold attach
  split
  · rfl
  · funext x
    rw [destroy, linkPath rfl]
    by_cases hit : Below w a x
    · simp [destroy, hit]
    · have ne : x ≠ a := fun eq => hit (eq ▸ .refl _)
      simp [destroy, hit, link, Commands.modify, ne]

def edit (w : World E A) (a : E) (f : A → A) : World E A :=
  Commands.modify a (Option.map fun n => (n.1, f n.2)) w

-- A missing name covers every possible recipient, including a different self.
def sameRecipient (xs ys : List (Option Nat)) : Bool :=
  match xs, ys with
  | some e :: rest, y :: tail => (rest ++ y :: tail).all (· == some e)
  | _, _ => false

theorem oneRecipient {xs ys : List (Option Nat)} (same : sameRecipient xs ys)
    {a r : Nat} (ha : some a ∈ xs) (hr : some r ∈ ys) : a = r := by
  unfold sameRecipient at same
  split at same
  · simp at same ha hr
    grind
  · contradiction

theorem namedCommute {xs ys : List (Option Nat)} (same : sameRecipient xs ys)
    {a r : Nat} (ha : some a ∈ xs) (hr : some r ∈ ys) (w : World Nat A) :
    destroy (detach w a) r = detach (destroy w r) a ∧
    ∀ p, destroy (attach w a p) r = attach (destroy w r) a p := by
  obtain rfl := oneRecipient same ha hr
  exact ⟨(detachDestroyIff ..).mpr (.inl rfl), attachDestroy w a⟩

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

-- No live entity is x or stores it.
def Fresh (w : World E A) (x : E) : Prop :=
  w x = none ∧ ∀ y, (w y).bind Prod.fst ≠ some x

theorem spawnPath {w : World E A} {x : E} (fresh : Fresh w x) (p : Option E) (v : A)
    (r : E) {y : E} (ne : y ≠ x) : Below (spawn w x p v) r y ↔ Below w r y := by
  have edge {i j : E} (hi : i ≠ x) : Parent (spawn w x p v) i j ↔ Parent w i j ∧ j ≠ x := by
    by_cases hj : j = x
    · subst j; simp [Parent, spawn, Commands.modify, hi, fresh.2 i]
    · simp [Parent, spawn, Commands.modify, hi, hj]
  constructor
  · intro path
    induction path with
    | refl => exact .refl _
    | cons e _ ih => exact .cons ((edge ne).mp e).1 (ih ((edge ne).mp e).2)
  · intro path
    induction path with
    | refl => exact .refl _
    | @cons i j t e _ ih =>
      have next : j ≠ x := fun eq => fresh.2 i (eq ▸ e.1)
      exact .cons ((edge ne).mpr ⟨e, next⟩) (ih next)

theorem spawnDestroy {w : World E A} {x r : E} (fresh : Fresh w x) (ne : x ≠ r) (v : A) :
    destroy (spawn w x none v) r = spawn (destroy w r) x none v := by
  funext y
  by_cases eq : y = x
  · subst y
    have safe : ¬ Below (spawn w x none v) r x := by
      intro path
      cases path with
      | refl => contradiction
      | cons e _ => simp [Parent, spawn, Commands.modify] at e
    rw [destroy, ite_eq_right safe]
    simp [spawn, Commands.modify]
  · rw [destroy, spawnPath fresh none v r eq]
    simp [spawn, Commands.modify, eq, destroy]

theorem spawnAttach {w : World E A} {x a q : E} (fresh : Fresh w x) (ha : a ≠ x) (hq : q ≠ x)
    (p : Option E) (v : A) :
    attach (spawn w x p v) a q = spawn (attach w a q) x p v := by
  simp only [attach, spawnPath fresh p v a hq]
  split
  · rfl
  · apply modifyCommutes
    exact fun eq => (ha eq.symm).elim

theorem spawnDetach (w : World E A) {x a : E} (ha : a ≠ x) (p : Option E) (v : A) :
    detach (spawn w x p v) a = spawn (detach w a) x p v := by
  apply modifyCommutes
  exact fun eq => (ha eq.symm).elim

theorem spawnsCommute (w : World E A) {x y : E} (ne : x ≠ y) (p q : Option E) (u v : A) :
    spawn (spawn w x p u) y q v = spawn (spawn w y q v) x p u := by
  apply modifyCommutes
  exact fun eq => (ne eq).elim

omit [DecidableEq E] in
theorem Fresh.destroy {w : World E A} {x : E} (fresh : Fresh w x) (r : E) :
    Fresh (destroy w r) x := by
  constructor
  · simp [Hierarchy.destroy, fresh.1]
  · intro y
    unfold Hierarchy.destroy
    split
    · simp
    · exact fresh.2 y

theorem Fresh.link {w : World E A} {x : E} (fresh : Fresh w x) (a : E) {q : Option E}
    (ne : q ≠ some x) : Fresh (link w a q) x := by
  constructor
  · simp only [Hierarchy.link, Commands.modify, fresh.1]
    split <;> rfl
  · intro y
    by_cases eq : y = a
    · cases h : w a <;> simp [Hierarchy.link, Commands.modify, eq, h, ne]
    · simpa [Hierarchy.link, Commands.modify, eq] using fresh.2 y

theorem Fresh.attach {w : World E A} {x : E} (fresh : Fresh w x) (a : E) {q : E}
    (ne : x ≠ q) : Fresh (attach w a q) x := by
  unfold Hierarchy.attach
  split
  · exact fresh
  · exact fresh.link a (by simpa using ne.symm)

theorem Fresh.spawn {w : World E A} {x y : E} (fresh : Fresh w x) (ne : x ≠ y) {p : Option E}
    (hp : p ≠ some x) (v : A) : Fresh (spawn w y p v) x := by
  constructor
  · simp [Hierarchy.spawn, Commands.modify, ne, fresh.1]
  · intro z
    by_cases eq : z = y
    · simp [Hierarchy.spawn, Commands.modify, eq, hp]
    · simpa [Hierarchy.spawn, Commands.modify, eq] using fresh.2 z

theorem Fresh.edit {w : World E A} {x : E} (fresh : Fresh w x) (a : E) (f : A → A) :
    Fresh (edit w a f) x := by
  constructor
  · simp only [Hierarchy.edit, Commands.modify, fresh.1]
    split <;> rfl
  · intro y
    by_cases eq : y = a
    · have old := fresh.2 a
      cases h : w a <;> simp_all [Hierarchy.edit, Commands.modify]
    · simpa [Hierarchy.edit, Commands.modify, eq] using fresh.2 y

variable {T F V H : Type}

inductive Command (E T F V : Type) where
  | destroy (root : E)
  | detach (target : E)
  | attach (target parent : E)
  | spawn (id : E) (parent : Option E) (data : Commands.Traits T F V)
  | ordinary (target : E) (trait : T) (change : Commands.Edit F V)

variable [DecidableEq T] (fields : List F)

-- The name tests hold for every pair of handlers: neither can name what the other creates.
def conflict : Command E T F V → Command E T F V → Bool
  | .ordinary _ t a, .ordinary _ u b => Commands.conflict fields (.edit t a) (.edit u b)
  | .ordinary a _ _, .spawn x _ _ | .spawn x _ _, .ordinary a _ _ => a == x
  | .ordinary .., _ | _, .ordinary .. => false
  | .destroy _, .destroy _ | .detach _, .detach _ => false
  | .destroy r, .detach a | .detach a, .destroy r => a != r
  | .destroy r, .attach a _ | .attach a _, .destroy r => a != r
  | .destroy r, .spawn x p _ | .spawn x p _, .destroy r => p.isSome || x == r
  | .detach a, .spawn x _ _ | .spawn x _ _, .detach a => a == x
  | .attach a q, .spawn x _ _ | .spawn x _ _, .attach a q => a == x || q == x
  | .spawn x p _, .spawn y q _ => x == y || p == some y || q == some x
  | .attach .., _ | _, .attach .. => true

theorem conflictSymm (a b : Command E T F V) (free : conflict fields a b = false) :
    (∃ x p v, b = .spawn x p v) → conflict fields b a = false := by
  rintro ⟨x, p, v, rfl⟩
  cases a <;> simp_all [conflict]
  grind

variable [Inhabited V]

-- `known` holds every identity a command created or stored. All others are fresh.
@[ext] structure State (E T F V : Type) where
  known : E → Prop
  world : World E (Commands.Traits T F V)
  closed : ∀ x, known x ∨ Fresh world x

namespace State

variable (s : State E T F V)

def change (w : World E (Commands.Traits T F V)) (keeps : ∀ x, Fresh s.world x → Fresh w x) :
    State E T F V :=
  ⟨s.known, w, fun x => (s.closed x).imp id (keeps x)⟩

noncomputable def attach (x p : E) : State E T F V where
  known y := s.known y ∨ y = p
  world := Hierarchy.attach s.world x p
  closed y := by
    by_cases eq : y = p
    · exact .inl (.inr eq)
    · exact (s.closed y).imp .inl (·.attach x eq)

-- An identity is created once, so spawning a known one does not happen.
noncomputable def spawn (x : E) (p : Option E) (v : Commands.Traits T F V) : State E T F V where
  known y := s.known y ∨ y = x ∨ p = some y
  world := if s.known x then s.world else Hierarchy.spawn s.world x p v
  closed y := by
    by_cases named : y = x ∨ p = some y
    · exact .inl (.inr named)
    · obtain ⟨ne, other⟩ := not_or.mp named
      refine (s.closed y).imp .inl fun fresh => ?_
      split
      · exact fresh
      · exact fresh.spawn ne other v

end State

noncomputable def commit (s : State E T F V) : Command E T F V → State E T F V
  | .destroy r => s.change (destroy s.world r) fun _ h => h.destroy r
  | .detach x => s.change (detach s.world x) fun _ h => h.link x (by simp)
  | .attach x p => s.attach x p
  | .spawn x p v => s.spawn x p v
  | .ordinary x t a =>
    s.change (edit s.world x (Commands.modify t (Commands.applyEdit a))) fun _ h => h.edit x _

theorem spawnCommutes (s : State E T F V) (x : E) (p : Option E) (v : Commands.Traits T F V)
    (b : Command E T F V) (free : conflict fields (.spawn x p v) b = false) :
    commit (commit s (.spawn x p v)) b = commit (commit s b) (.spawn x p v) := by
  have fresh (new : ¬ s.known x) := (s.closed x).resolve_left new
  cases b with
  | destroy r =>
    simp only [conflict, Bool.or_eq_false_iff, Option.isSome_eq_false_iff, Option.isNone_iff_eq_none,
      beq_eq_false_iff_ne] at free
    obtain ⟨rfl, ne⟩ := free
    ext1
    · rfl
    · by_cases h : s.known x <;> simp only [commit, State.change, State.spawn, h, ite_true, ite_false]
      exact spawnDestroy (fresh h) ne v
  | detach a =>
    simp only [conflict, beq_eq_false_iff_ne] at free
    ext1
    · rfl
    · by_cases h : s.known x <;> simp only [commit, State.change, State.spawn, h, ite_true, ite_false]
      exact spawnDetach _ free p v
  | attach a q =>
    simp only [conflict, Bool.or_eq_false_iff, beq_eq_false_iff_ne] at free
    ext1
    · funext y; simp only [commit, State.attach, State.spawn, eq_iff_iff]; grind
    · by_cases h : s.known x <;>
        simp only [commit, State.attach, State.spawn, h, free.2.symm, or_false, ite_true, ite_false]
      exact spawnAttach (fresh h) free.1 free.2 p v
  | spawn y q u =>
    simp only [conflict, Bool.or_eq_false_iff, beq_eq_false_iff_ne] at free
    obtain ⟨⟨ne, hp⟩, hq⟩ := free
    ext1
    · funext z; simp only [commit, State.spawn, eq_iff_iff]; grind
    · by_cases h : s.known x <;> by_cases k : s.known y <;>
        simp only [commit, State.spawn, h, k, ne, ne.symm, hp, hq, or_false, ite_true, ite_false]
      exact spawnsCommute _ ne p q v u
  | ordinary a t e =>
    simp only [conflict, beq_eq_false_iff_ne] at free
    ext1
    · rfl
    · by_cases h : s.known x <;> simp only [commit, State.change, State.spawn, h, ite_true, ite_false]
      exact (editSpawn _ _ _ _ _ _ free).symm

variable (cover : ∀ f, f ∈ fields)
include cover

theorem commute (a b : Command E T F V) (free : conflict fields a b = false)
    (s : State E T F V) : commit (commit s a) b = commit (commit s b) a := by
  cases a with
  | spawn x p v => exact spawnCommutes fields s x p v b free
  | _ => ?_
  all_goals cases b with
  | spawn x p v =>
    exact (spawnCommutes fields s x p v _ (conflictSymm fields _ _ free ⟨x, p, v, rfl⟩)).symm
  | _ => ?_
  all_goals simp only [conflict] at free <;> try contradiction
  all_goals ext1 <;> try rfl
  all_goals simp only [commit, State.change, State.attach]
  case destroy.destroy => exact destroysCommute ..
  case detach.detach => exact detachesCommute ..
  case detach.destroy => exact (detachDestroyIff ..).mpr (.inl (by simpa using free))
  case destroy.detach => exact ((detachDestroyIff ..).mpr (.inl (by simpa using free))).symm
  case attach.destroy => obtain rfl : _ = _ := by simpa using free
                         exact attachDestroy ..
  case destroy.attach => obtain rfl : _ = _ := by simpa using free
                         exact (attachDestroy ..).symm
  case ordinary.destroy => exact editDestroy ..
  case destroy.ordinary => exact (editDestroy ..).symm
  case ordinary.detach => exact editLink ..
  case detach.ordinary => exact (editLink ..).symm
  case ordinary.attach => exact editAttach ..
  case attach.ordinary => exact (editAttach ..).symm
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
