import Cactus.Schedule

namespace Cactus.Schedule

inductive Decision where
  | free | left | right | reject
  deriving DecidableEq

def Decision.respected (ab ba : Bool) : Decision → Bool
  | .free => true
  | .left => ab
  | .right => ba
  | .reject => false

variable {H : Type} [DecidableEq H]

def checkOrder (members : List H) (pair : H → H → Decision) (edge : H → H → Bool) : Bool :=
  decide (members.Pairwise fun a b => a ≠ b ∧ edge b a = false) &&
  members.all fun a => members.all fun b =>
    if a = b then !(edge a b) else (pair a b).respected (edge a b) (edge b a)

theorem checkedOrder {members : List H} {pair : H → H → Decision} {edge : H → H → Bool}
    (checked : checkOrder members pair edge) :
    Legal ⟨members, fun a b => edge a b⟩ members ∧
    ∀ a b, FreePair ⟨members, fun x y => edge x y⟩ a b → pair a b = .free := by
  obtain ⟨order, pairs⟩ := Bool.and_eq_true _ _ |>.mp checked
  refine ⟨⟨.refl _, ?_⟩, ?_⟩
  · simpa [Ordered] using of_decide_eq_true order
  intro a b free
  obtain ⟨ha, hb, ne, ba, ab⟩ := free
  have ok := List.all_eq_true.mp (List.all_eq_true.mp pairs a ha) b hb
  rw [ite_eq_right ne] at ok
  change ¬edge b a = true at ba
  change ¬edge a b = true at ab
  cases h : pair a b <;> simp [h, Decision.respected, ab, ba] at ok ⊢

section Blocks

variable {C S : Type}

def decideConflict (conflicting : Bool) (priority : Option Bool) : Decision :=
  if conflicting then
    match priority with
    | some true => .left
    | some false => .right
    | none => .reject
  else .free

theorem freeConflict {conflicting : Bool} {priority : Option Bool}
    (free : decideConflict conflicting priority = .free) : conflicting = false := by
  unfold decideConflict at free
  split at free
  · split at free <;> contradiction
  · simp_all

def decideBlocks (conflict : C → C → Bool) (xs ys : List C) (priority : Option Bool) : Decision :=
  decideConflict (xs.any (fun a => ys.any (conflict a))) priority

theorem freeBlocks {conflict : C → C → Bool} {xs ys : List C} {priority : Option Bool}
    (free : decideBlocks conflict xs ys priority = .free) :
    ∀ a ∈ xs, ∀ b ∈ ys, conflict a b = false := by
  unfold decideBlocks decideConflict at free
  split at free
  · split at free <;> contradiction
  · rename_i safe
    simpa using safe

variable (step : S → C → S)

private theorem slide (a : C) (ys : List C)
    (ok : ∀ b ∈ ys, ∀ w, step (step w a) b = step (step w b) a) (w : S) :
    ys.foldl step (step w a) = step (ys.foldl step w) a := by
  induction ys generalizing w with
  | nil => rfl
  | cons b ys ih =>
    simp only [List.foldl_cons, ok b (by simp)]
    exact ih (fun c hc => ok c (List.mem_cons_of_mem _ hc)) _

theorem foldsCommute (xs ys : List C)
    (ok : ∀ a ∈ xs, ∀ b ∈ ys, ∀ w, step (step w a) b = step (step w b) a) (w : S) :
    ys.foldl step (xs.foldl step w) = xs.foldl step (ys.foldl step w) := by
  induction xs generalizing w with
  | nil => rfl
  | cons a xs ih =>
    simp only [List.foldl_cons]
    rw [ih (fun c hc => ok c (List.mem_cons_of_mem _ hc)), slide step a ys (ok a (by simp))]

end Blocks

end Cactus.Schedule
