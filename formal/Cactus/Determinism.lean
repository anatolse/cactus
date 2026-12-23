import Cactus.Activation
import Cactus.Contracts
import Cactus.FieldConflicts
import Cactus.Hierarchy
import Cactus.Occurrences

namespace Cactus.Schedule.Determinism

open Occurrences

variable {H S T K V E F : Type}

structure Passes (H S : Type) where
  step : S → H → S
  conflict : H → H → Bool
  swap : ∀ a b, conflict a b = false → ∀ s, step (step s a) b = step (step s b) a

def fields (alg : Fields.Algebra K V) (keys : List K) (cover : ∀ k, k ∈ keys)
    (pass : H → Fields.Pass K V) : Passes H (Store K V) where
  step s h := Fields.run alg (pass h) s
  conflict a b := Fields.decidePair keys (pass a).mode (pass b).mode none != .free
  swap a b ok := Fields.freeCommutes alg keys cover _ _ none (by simpa using ok)

noncomputable def commands [DecidableEq E] [DecidableEq T] [Inhabited V]
    (keys : List F) (cover : ∀ f, f ∈ keys) (issue : H → List (Hierarchy.Command E T F V)) :
    Passes H (Hierarchy.State E T F V) where
  step w h := (issue h).foldl Hierarchy.commit w
  conflict a b := decideBlocks (Hierarchy.conflict keys) (issue a) (issue b) none != .free
  swap a b ok := by
    have free : decideBlocks (Hierarchy.conflict keys) (issue a) (issue b) none = .free :=
      by simpa using ok
    exact foldsCommute Hierarchy.commit _ _ fun x hx y hy =>
      Hierarchy.commute keys cover x y (freeBlocks free x hx y hy)

-- A continuation can inspect the host and the trace up to observation swaps.
def observations (V : Type) : Setoid (Contracts.Output V) :=
  ⟨Effects.Same, Effects.sameEquivalence⟩

abbrev Observed (V : Type) := Quotient (observations V)

def observe (s : Contracts.Output V) : Observed V := Quotient.mk _ s

theorem observeIff {x y : Contracts.Output V} :
    observe x = observe y ↔ Effects.Same x y :=
  ⟨Quotient.exact, fun eq => Quotient.sound (s := observations V) eq⟩

def programs (contract : H → Contracts.Contract) (body : H → Contracts.Program V)
    (complete : ∀ h, Contracts.Complete (contract h) (body h)) : Passes H (Observed V) where
  step s h := Quotient.lift (fun t => observe (Effects.pass (Contracts.run (body h)) t))
    (fun _ _ eq => Quotient.sound (Effects.passSame _ eq)) s
  conflict a b := decideBlocks Effects.conflict
    ((contract a).map Contracts.use) ((contract b).map Contracts.use) none != .free
  swap a b ok s := by
    have free : decideBlocks Effects.conflict
        ((contract a).map Contracts.use) ((contract b).map Contracts.use) none = .free :=
      by simpa using ok
    induction s using Quotient.inductionOn with
    | _ s =>
      exact Quotient.sound (Effects.commute (Contracts.sound (complete a))
        (Contracts.sound (complete b)) (Effects.separate free) s)

def Passes.product (p : Passes H S) (q : Passes H T) : Passes H (S × T) where
  step s h := (p.step s.1 h, q.step s.2 h)
  conflict a b := p.conflict a b || q.conflict a b
  swap a b ok s := by
    obtain ⟨left, right⟩ := Bool.or_eq_false_iff.mp ok
    exact Prod.ext (p.swap a b left s.1) (q.swap a b right s.2)

structure Plan (H : Type) where
  members : List H
  edge : H → H → Bool
  graph : Graph H
  depth : Nat
  layers : List (Layer H H)

namespace Plan

variable (p : Plan H) (ops : Passes H S)

def group : Dispatch H := ⟨p.members, fun a b => p.edge a b⟩

def play (s : S) (order : List H) : S :=
  p.layers.foldl (Occurrences.play ops.step order) (order.foldl ops.step s)

variable [DecidableEq H]

def pair (a b : H) : Decision :=
  match detect (next .merged p.graph) ops.conflict a b p.depth with
  | none => .reject
  | some downstream =>
    let priority := if p.edge a b then some true else if p.edge b a then some false else none
    decideConflict (ops.conflict a b || downstream) priority

def check : Bool :=
  checkOrder p.members (p.pair ops) p.edge &&
  p.layers.all fun layer => p.members.all fun h =>
    (layer.jobs h).all fun j =>
      (expand (next .merged p.graph) h p.depth).contains ⟨j, layer.pos⟩

theorem verified (ok : p.check ops) (s : S) :
    Legal p.group p.members ∧ Independent p.group Eq (p.play ops s) := by
  obtain ⟨order, coverage⟩ := Bool.and_eq_true _ _ |>.mp ok
  obtain ⟨legal, pairs⟩ := checkedOrder order
  have safe (a b : H) (free : FreePair p.group a b) :
      ops.conflict a b = false ∧
      detect (next .merged p.graph) ops.conflict a b p.depth = some false := by
    have h := pairs a b free
    unfold pair at h
    split at h
    · contradiction
    · rename_i downstream found
      simp only [decideConflict] at h
      split at h
      · split at h <;> contradiction
      · rename_i clear
        obtain ⟨direct, later⟩ := Bool.or_eq_false_iff.mp (Bool.eq_false_iff.mpr clear)
        exact ⟨direct, found.trans (congrArg some later)⟩
  have covered : ∀ l ∈ p.layers, Covered (next .merged p.graph) id p.members l := by
    intro l hl h hh j hj
    have mem := List.all_eq_true.mp (List.all_eq_true.mp (List.all_eq_true.mp coverage l hl) h hh) j hj
    exact reached _ _ p.depth _ (by simpa using mem)
  have roots := commutingFold p.group ops.step s fun a b free => ops.swap a b (safe a b free).1
  refine ⟨legal, ?_⟩
  intro xs ys hx hy
  unfold play
  have equal : xs.foldl ops.step s = ys.foldl ops.step s := roots xs ys hx hy
  rw [equal]
  exact acrossLayers (next .merged p.graph) ops.conflict p.group p.depth id ops.step ops.swap
    (fun a b free => (safe a b free).2) p.layers covered _ xs ys hx hy

end Plan

open Cactus.Activation

structure Machine (H S : Type) where
  plan : Work H → S → Plan H
  ops : Work H → S → Passes H S
  advance : Work H → S → Work H × S

namespace Machine

variable (m : Machine H S)

def resume (w : Work H) (s : S) (xs : List H) : Work H × S :=
  m.advance w ((m.plan w s).play (m.ops w s) s xs)

inductive Runs : Work H → S → S → Prop where
  | done (s) : Runs finished s s
  | more {w s out} (active : w ≠ finished) (xs : List H)
      (legal : Legal (m.plan w s).group xs)
      (rest : Runs (m.resume w s xs).1 (m.resume w s xs).2 out) : Runs w s out

def Follows (path : Nat → Work H × S) : Prop :=
  ∀ i, (path i).1 ≠ finished →
    ∃ xs, Legal (m.plan (path i).1 (path i).2).group xs ∧
      path (i + 1) = m.resume (path i).1 (path i).2 xs

variable [DecidableEq H] (edge : H → H → Prop) (inv : Work H → S → Prop)

-- Only the listed order needs a progress proof.
def Valid : Prop :=
  ∀ w s, inv w s → w ≠ finished →
    let p := m.plan w s
    let nextState := m.resume w s p.members
    p.check (m.ops w s) ∧ Step edge w nextState.1 ∧ inv nextState.1 nextState.2

theorem determinate (handlers : List H) (covers : ∀ h, h ∈ handlers)
    (valid : m.Valid edge inv) (w : Work H) (s : S) (initial : inv w s) :
    ∃ out, m.Runs w s out ∧
      (∀ other, m.Runs w s other → other = out) ∧
      ∀ path, path 0 = (w, s) → m.Follows path → ∃ n, path n = (finished, out) := by
  induction w using (finiteGraphTermination edge handlers covers).induction generalizing s with
  | h w ih =>
    by_cases active : w = finished
    · subst w
      refine ⟨s, .done s, ?_, fun _ start _ => ⟨0, start⟩⟩
      intro other path
      cases path with
      | done => rfl
      | more running => exact False.elim (running rfl)
    obtain ⟨checked, progress, preserved⟩ := valid w s initial active
    obtain ⟨order, same⟩ := (m.plan w s).verified (m.ops w s) checked s
    obtain ⟨out, run, unique, terminates⟩ := ih _ progress _ preserved
    have canonical (xs) (legal : Legal (m.plan w s).group xs) :
        m.resume w s xs = m.resume w s (m.plan w s).members :=
      congrArg (m.advance w) (same _ _ legal order)
    refine ⟨out, .more active _ order run, ?_, ?_⟩
    · intro other path
      cases path with
      | done => exact False.elim (active rfl)
      | more _ xs legal rest =>
        rw [canonical xs legal] at rest
        exact unique other rest
    intro path start follows
    have first := follows 0 (by rw [start]; exact active)
    rw [start] at first
    obtain ⟨xs, legal, next⟩ := first
    have shift : m.Follows (fun i => path (i + 1)) := fun i => follows (i + 1)
    obtain ⟨n, done⟩ := terminates _ (next.trans (canonical xs legal)) shift
    exact ⟨n + 1, done⟩

end Machine

end Cactus.Schedule.Determinism
