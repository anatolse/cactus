import Cactus.ConflictSchedule
import Cactus.ConflictExamples
import Cactus.FieldExamples

namespace Cactus.Schedule.ConflictSchedule.Examples

def allLabels (_ : Nat) := true

theorem queries :
    Spawn.first allLabels [1,2] ≠ Spawn.first allLabels [2,1] ∧
    Spawn.first allLabels [0,1,2] = Spawn.first allLabels [0,2,1] ∧
    [1,2].foldl (fun _ x => x) 0 ≠ [2,1].foldl (fun _ x => x) 0 ∧
    decideConflict (Spawn.conflict [allLabels] [1] [2]) none = .reject ∧
    decideConflict (Spawn.conflict [] [1] [2]) none = .free := by decide

theorem countBoth : [1,2].foldl (countStep allLabels) 0 = [2,1].foldl (countStep allLabels) 0 :=
  countMatches allLabels (.swap _ _ _) 0

open Fields.Examples in
theorem twoRuns (a b : Int32) (s : Store Field Int32) :
    Fields.run wrapping (add b) (Fields.run wrapping (add a) s) =
    Fields.run wrapping (add a) (Fields.run wrapping (add b) s) :=
  repeated wrapping keys (by intro k; cases k <;> simp [keys]) (add a) (add b) rfl rfl s

theorem keepAndDrop (w : Bool → Unit → Slot Int) :
    let put := Keep.run ([] : List (Keep.Field Int Unit)) (fun _ : Unit => .write 3 (fun _ => .unavailable))
    let drop := Keep.run ([] : List (Keep.Field Int Unit)) (fun _ : Unit => .remove)
    Commands.modify true drop (Commands.modify false put w) =
    Commands.modify false put (Commands.modify true drop w) := by
  apply keepTables
  decide

open ConflictExamples in
theorem commitInputs :
    decideBlocks Footprint.conflict [give .node] [give .other] none = .free ∧
    decideBlocks Footprint.conflict [give .node] [insert] none = .reject := by decide

open Determinism

def writes : Passes Nat Nat where
  step _ h := h
  conflict _ _ := true
  swap _ _ h := by contradiction

def plan (edge : Nat → Nat → Bool) : Plan Nat :=
  ⟨[0,1,2], edge, fun _ => [], 0, []⟩

def oneEdge := plan (fun a b => a == 0 && b == 1)

theorem orderChecks :
    (plan (· < ·)).check writes = true ∧
    oneEdge.check writes = false ∧
    (plan (fun a b => a != b)).check writes = false := by decide

theorem remainingConflict : ¬ Independent oneEdge.group Eq (oneEdge.play writes 0) := by
  intro same
  have wrong := same [0,1,2] [0,2,1]
    ⟨.refl _, by simp [Ordered, Plan.group, oneEdge, plan]⟩
    ⟨.cons _ (.swap _ _ _), by simp [Ordered, Plan.group, oneEdge, plan]⟩
  exact (by decide : (2 : Nat) ≠ 1) wrong

end Cactus.Schedule.ConflictSchedule.Examples
