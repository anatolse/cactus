import Cactus.Footprint
import Cactus.Spawn
import Cactus.Delivery
import Cactus.Keep

namespace Cactus.Schedule.ConflictSchedule

variable {A H K V O : Type}

def countStep (r : A → Bool) (n : Nat) (a : A) := if r a then n + 1 else n

theorem countMatches (r : A → Bool) {xs ys : List A} (perm : xs.Perm ys) (n : Nat) :
    xs.foldl (countStep r) n = ys.foldl (countStep r) n := by
  have same : Spawn.Same [] xs ys := ⟨perm, by simp⟩
  apply Spawn.commutingReader same
  intro a b s
  cases ha : r a <;> cases hb : r b <;> simp [countStep, ha, hb]

theorem repeated (alg : Fields.Algebra K V) (keys : List K) (cover : ∀ k, k ∈ keys)
    (p q : Fields.Pass K V) (same : p.mode = q.mode)
    (ok : Fields.decidePair keys p.mode p.mode none = .free) (s : Store K V) :
    Fields.run alg q (Fields.run alg p s) = Fields.run alg p (Fields.run alg q s) :=
  Fields.freeCommutes alg keys cover _ _ none (by rw [← same]; exact ok) s

def commit [DecidableEq K] (s : Store K V) (c : Footprint.Change K V) := c.run s

theorem keepTables {E T : Type} [DecidableEq T] {a b : T} (distinct : a ≠ b)
    (f g : List (Keep.Field V K)) (p q : E → Keep.Command V K) (w : T → E → Slot V) :
    Commands.modify b (Keep.run g q) (Commands.modify a (Keep.run f p) w) =
    Commands.modify a (Keep.run f p) (Commands.modify b (Keep.run g q) w) :=
  Commands.modifyCommutes _ _ _ _ (fun h => False.elim (distinct h)) w

theorem keepBlocks [DecidableEq K] (xs ys : List (Footprint.Change K V))
    (ok : decideBlocks Footprint.conflict xs ys none = .free) (w : Store K V) :
    ys.foldl commit (xs.foldl commit w) = xs.foldl commit (ys.foldl commit w) :=
  foldsCommute commit xs ys (fun a ha b hb => Footprint.commute a b (freeBlocks ok a ha b hb)) w

theorem separateRoots (runs roots : A → H → Prop) (cover : ∀ r h, runs r h → roots r h)
    {a b : H} (disjoint : ∀ r, roots r a → ¬ roots r b) :
    ¬ ∃ r, runs r a ∧ runs r b := by
  rintro ⟨r, ha, hb⟩
  exact disjoint r (cover r a ha) (cover r b hb)

-- Edges must lift to the actual jobs. A handler ID can have many occurrences.
theorem orderedPath (edge : H → H → Prop) (rank : H → Nat)
    (forward : ∀ a b, edge a b → rank a < rank b) {a b : H}
    (path : Delivery.Reach edge a b) (ne : a ≠ b) : rank a < rank b := by
  induction path with
  | refl => contradiction
  | @cons a c b link _ ih =>
    by_cases last : c = b
    · subst b
      exact forward _ _ link
    exact Nat.lt_trans (forward _ _ link) (ih last)

open Occurrences

theorem laterCommit (r g : Nat) :
    advance (.now r g) .lifecycle false = .now (r + 1) 0 ∧ r < r + 1 :=
  ⟨rfl, Nat.lt_succ_self _⟩

theorem differentTriggers (trigger : H → A) (tag : A) (jobs : List H)
    (covers : ∀ h ∈ jobs, trigger h = tag) {a b : H} (ne : trigger a ≠ trigger b) :
    ¬ (a ∈ jobs ∧ b ∈ jobs) :=
  fun both => ne ((covers a both.1).trans (covers b both.2).symm)

theorem roundOrder (round : H → Nat) (trace : List H)
    (ordered : trace.Pairwise fun x y => round x ≤ round y)
    {i j : Nat} (hi : i < trace.length) (hj : j < trace.length)
    (earlier : round trace[i] < round trace[j]) : i < j := by
  rcases Nat.lt_trichotomy i j with lt | eq | gt
  · exact lt
  · subst j
    exact False.elim (Nat.lt_irrefl _ earlier)
  exact False.elim (Nat.not_le.mpr earlier (List.pairwise_iff_getElem.mp ordered j i hj hi gt))

theorem restriction {d e : Dispatch H} {same : O → O → Prop} {observe : List H → O}
    (safe : Independent d same observe) (legal : Legal e e.members)
    (subset : ∀ xs, Legal e xs → Legal d xs) :
    Legal e e.members ∧ Independent e same observe :=
  ⟨legal, fun xs ys hx hy => safe xs ys (subset xs hx) (subset ys hy)⟩

end Cactus.Schedule.ConflictSchedule
