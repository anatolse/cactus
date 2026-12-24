import Cactus.SpawnKeep

namespace Cactus.Schedule.Spawn.Ranged.Examples

open Cactus.Keep

abbrev Handle := Id Unit
abbrev Candidate := Int × Handle

def before := [false, true]
def after := [true, false]

theorem swapped : before.Perm after := .swap true false []

def bounds : Keep.World Handle
  | .inr 0 => .available ⟨0, 4⟩
  | .inr 1 => .available ⟨0, 2⟩
  | .inr _ => .pending
  | .inl _ => .unavailable

def fields : List (Field Candidate Handle) := [⟨Prod.fst, Prod.snd⟩]
def move (v : Candidate) : Candidate := (v.1, rename before after v.2)

theorem preserves : Preserves before after fields move := by
  constructor <;> simp [fields, move]

theorem boardMoves :
    move (3, .inr 0) = (3, .inr 1) ∧
    Keep.passes fields (3, .inr 0) bounds = true ∧
    Keep.passes fields (move (3, .inr 0)) (relocate before after bounds) = true ∧
    Keep.passes fields (3, .inr 0) (relocate before after bounds) = false := by decide

theorem upperBound (s : Slot Candidate) :
    step fields (s.map move) (command before after move (.write (4, .inr 0) bounds)) =
      s.map move := by
  rw [sameStep swapped (by decide) preserves, failed _ _ _ _ (by decide)]

def previous (_ : Handle) : Command Candidate Handle := .write (3, .inr 0) bounds
def chosen (e : Handle) : Bool := e == .inr 1
def next (e : Handle) : Command Candidate Handle :=
  if chosen e then .remove else .write (3, .inr 0) (fun _ => .unavailable)

def afterLoss (s : Handle → Slot Candidate) :=
  let translate := table before after (command before after move)
  run fields (narrowed (table before after id chosen) (translate next))
    (run fields (translate previous) (table before after (Option.map move) s))

theorem slotsAfterLoss (s : Handle → Slot Candidate) :
    afterLoss s (.inr 0) = none ∧ afterLoss s (.inr 1) = some (3, .inr 1) :=
  ⟨rfl, rfl⟩

theorem skipAfterLoss (s : Handle → Slot Candidate) :
    afterLoss s =
      table before after (Option.map move) (run fields next (run fields previous s)) := by
  apply sameNarrowed swapped (by decide) preserves
  intro e skipped
  simp only [next, skipped, Bool.false_eq_true, ite_false, previous]
  apply Repeats.write
  intro f hf
  obtain rfl := List.mem_singleton.mp hf
  exact ⟨by simp [bounds], .lose .refl⟩

end Cactus.Schedule.Spawn.Ranged.Examples
