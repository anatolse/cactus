import Cactus.PrefixFold

namespace Cactus.PrefixFold

/-- Each item accepts one value, so no single running state serves both. -/
theorem itemFilter :
    let values := [1, 2]
    let accepts := fun (m i : Nat) => m == i
    [1, 2].map (fun i => (values.filter (accepts · i)).sum) = [1, 2] ∧
      ∀ state, [1, 2].map (fun _ => state) ≠ [1, 2] := by
  refine ⟨by decide, fun state same => ?_⟩
  simp at same
  omega

def digits (s d : Nat) : Nat := 10 * s + d

/-- Steps that do not commute: the walk from the newest match gives another state. -/
theorem newerNeedsCommuting :
    walk (fun m i => decide (i < m)) digits 0 [1, 2].reverse [0] = [21] ∧
      ([1, 2].filter fun m => decide (0 < m)).foldl digits 0 = 12 := by
  constructor
  · simp [walk, digits]
  · decide

end Cactus.PrefixFold
