import Cactus.Footprint
import Cactus.FieldConflicts
import Cactus.Keep
import Cactus.State

namespace Cactus.Schedule.ConflictLaws

variable {E T V F : Type}

def assign (domain : E → Bool) (x : V) (w : Store E V) : Store E V :=
  fun e => if domain e then x else w e

theorem assignSound (domain : E → Bool) (x : V) :
    Respects (⟨fun _ => False, fun e => domain e⟩ : Access E) (assign domain x) where
  unchanged _ _ h := ite_eq_right h
  depends _ _ _ _ h := (ite_eq_left h).trans (ite_eq_left h).symm

-- An empty state exposes the entire composition of two replacements.
theorem stateIff {P : T → Type} (final : T → Bool) (x y : State.Cell P) :
    (∀ s, State.step final (State.step final s x) y = State.step final (State.step final s y) x) ↔
      State.step final x y = State.step final y x := by
  constructor
  · intro h
    exact h none
  · intro h s
    by_cases lock : State.locked final s = true
    · simp [State.step, lock]
    simpa [State.step, lock] using h

-- Start with the surviving owner, if any. An earlier successful grant reserves the slot.
def claim (e : E) (s : Option E) := s.or (some e)

theorem claimIff (a b : E) :
    (∀ s, claim b (claim a s) = claim a (claim b s)) ↔ a = b := by
  constructor
  · intro h
    exact Option.some.inj (h none)
  · rintro rfl s
    rfl

theorem distinctClaims [DecidableEq T] (i j : T) (sep : i ≠ j) (a b : E) (s : T → Option E) :
    Commands.modify j (claim b) (Commands.modify i (claim a) s) =
      Commands.modify i (claim a) (Commands.modify j (claim b) s) :=
  Commands.modifyCommutes _ _ _ _ (fun h => False.elim (sep h)) _

def patch (defaults : F → V) (p : F → Option V) (s : Option (F → V)) : Option (F → V) :=
  some fun i => (p i).getD (s.getD defaults i)

def Agree (p q : F → Option V) :=
  ∀ i x y, p i = some x → q i = some y → x = y

theorem patchIff (d : F → V) (p q : F → Option V) :
    (∀ s, patch d q (patch d p s) = patch d p (patch d q s)) ↔ Agree p q := by
  constructor
  · intro h i x y hx hy
    have same := congrFun (Option.some.inj (h none)) i
    simpa [hx, hy] using same.symm
  · intro h s
    apply congrArg some
    funext i
    simp only [patch, Option.getD_some]
    cases hp : p i <;> cases hq : q i <;> simp
    exact (h i _ _ hp hq).symm

abbrev Entry (F V : Type) := Option (F → V)
abbrev Effective (F V : Type) := Option (F → Option V)

def applyPatch (d : F → V) (p : Effective F V) (s : Entry F V) :=
  match p with
  | none => s
  | some fields => patch d fields s

theorem guarded (d : F → V) (p q : Entry F V → Effective F V) (s : Entry F V)
    (stableP : p (applyPatch d (q s) s) = p s) (stableQ : q (applyPatch d (p s) s) = q s)
    (ok : ∀ a b, p s = some a → q s = some b → Agree a b) :
    applyPatch d (q (applyPatch d (p s) s)) (applyPatch d (p s) s) =
    applyPatch d (p (applyPatch d (q s) s)) (applyPatch d (q s) s) := by
  rw [stableP, stableQ]
  cases hp : p s <;> cases hq : q s <;> try rfl
  exact (patchIff d _ _).mpr (ok _ _ hp hq) s

theorem projectors [DecidableEq E] (d : F → V) (p q : F → Option V)
    (a b : E) (ok : a = b → Agree p q) (w : E → Option (F → V)) :
    Commands.modify b (patch d q) (Commands.modify a (patch d p) w) =
    Commands.modify a (patch d p) (Commands.modify b (patch d q) w) :=
  Commands.modifyCommutes _ _ _ _ (fun same => (patchIff d p q).mpr (ok same)) _

-- Finite binary deltas use a common power-of-two unit.
theorem exactInterval (finish : Int → V) (base : Int) {xs ys : List Int} (perm : xs.Perm ys) :
    finish (xs.foldl (· + ·) base) = finish (ys.foldl (· + ·) base) := by
  induction perm generalizing base with
  | nil => rfl
  | cons _ _ ih => exact ih _
  | swap =>
    simp only [List.foldl_cons]
    rw [sharedJoin (· + ·) Int.add_assoc Int.add_comm base]
  | trans _ _ left right => exact (left base).trans (right base)

def readClamped (lo hi x : Int) := (Keep.project lo hi x, x)

theorem clampedRead (lo hi base : Int) (xs ys : List Int) :
    let midway := readClamped lo hi (xs.foldl (· + ·) base)
    Keep.project lo hi (ys.foldl (· + ·) midway.2) =
      Keep.project lo hi ((xs ++ ys).foldl (· + ·) base) := by
  simp [readClamped, List.foldl_append]

-- Positive integers through 2^24 + 1 and the single midpoint tie at the top.
def roundWitness (x : Int) : Int := if x = 16777217 then 16777216 else x

theorem earlyRounding :
    let step := fun (x y : Int) => roundWitness (x + y)
    step (step 16777216 1) (-16777216) = 0 ∧
    step (step 16777216 (-16777216)) 1 = 1 := by decide

end Cactus.Schedule.ConflictLaws
