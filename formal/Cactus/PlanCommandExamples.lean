import Cactus.PlanCommands

namespace Cactus.Schedule.Plans.CommandExamples

open Fields

-- Entries: which pairs need an order, each next to a pair that does not.

abbrev Item := Entry Nat Nat Nat

def entry (act : Act Nat) (fields : List Nat := []) (only : Option Nat := none) : Item := ⟨act, fields, only⟩

theorem destroyAndLinks :
    (entry .destroy).clash (entry .attach) ∧ (entry .destroy).clash (entry .detach) ∧
    (entry .destroy [] (some 1)).clash (entry .attach [] (some 2)) ∧
    (entry .destroy [] (some 1)).clash (entry .attach [] (some 1)) = false := by decide

theorem destroyAndSpawn :
    (entry .destroy).clash (entry (.spawn true)) ∧
    (entry .destroy).clash (entry (.spawn false)) = false := by decide

theorem links :
    (entry .attach).clash (entry .attach) ∧ (entry .attach).clash (entry .detach) ∧
    (entry .detach).clash (entry .detach) = false := by decide

theorem additions :
    (entry (.add 1) [5]).clash (entry (.add 1) [5]) ∧
    (entry (.add 1)).clash (entry (.add 1)) = false ∧
    (entry (.add 1) [5]).clash (entry (.add 2) [5]) = false := by decide

theorem changes :
    (entry (.add 1)).clash (entry (.remove 1)) ∧ (entry (.set 1) [5]).clash (entry (.remove 1)) ∧
    (entry (.remove 1)).clash (entry (.remove 1)) = false ∧
    (entry (.add 1)).clash (entry (.remove 2)) = false := by decide

theorem patches :
    (entry (.set 1) [5, 6]).clash (entry (.set 1) [6]) ∧
    (entry (.set 1) [5]).clash (entry (.set 1) [6]) = false := by decide

theorem outsideModel :
    (entry .other).clash (entry .detach) ∧ (entry (.spawn false)).clash (entry (.spawn false)) := by decide

-- Handlers 0 and 1 share nothing. They start 2 and 3, which assign one field.

def assigns : Contract Unit := fun _ => .assign
def idle : Contract Unit := fun _ => .idle

abbrev Small := Summary Unit Nat Nat Nat Nat

def silent (access : Contract Unit) : Small := ⟨access, [], [], true⟩

def program (next : Nat → List Nat) (contracts : Nat → Contract Unit) : Program Nat Unit Nat Nat Nat Nat :=
  ⟨fun h => silent (contracts h), next, next⟩

def twoEvents := program (fun h => if h < 2 then [h + 2] else []) fun h => if h < 2 then idle else assigns
def oneEvent := program (fun h => if h < 2 then [2] else []) fun h => if h < 2 then idle else assigns

-- No rule of the group itself touches a field.
def rootsOnly (orders : List (Nat × Nat)) : Source Nat Unit := ⟨[0, 1], orders, fun _ => idle⟩

theorem startedRejected :
    twoEvents.accept [()] (rootsOnly []) ⟨[0, 1], []⟩ = false ∧
    twoEvents.accept [()] (rootsOnly [(0, 1)]) ⟨[0, 1], [(0, 1)]⟩ ∧
    accept [()] (rootsOnly []) ⟨[0, 1], []⟩ := by decide

theorem startedTwiceRejected :
    oneEvent.accept [()] (rootsOnly []) ⟨[0, 1], []⟩ = false ∧
    oneEvent.accept [()] (rootsOnly [(0, 1)]) ⟨[0, 1], [(0, 1)]⟩ := by decide

-- An edge alone does not count. The source must give the direction.
theorem edgeNeedsSource : twoEvents.accept [()] (rootsOnly []) ⟨[0, 1], [(0, 1)]⟩ = false := by decide

-- A table that misses a started handler is refused.
theorem shortTable :
    let short : Program Nat Unit Nat Nat Nat Nat := { twoEvents with starts := fun _ => [] }
    short.accept [()] (rootsOnly []) ⟨[0, 1], []⟩ = false := by decide

-- The orders that these rules refuse do give different results.

abbrev World := Plans.World Nat Nat Nat Nat Nat
abbrev State := Live Unit Nat Nat Nat Nat Nat Nat Nat Nat
abbrev Work := Job Unit Nat Nat Nat Nat Nat Nat Nat Nat

def empty : World := (⟨fun _ => False, fun _ => none, fun _ => .inr ⟨rfl, fun _ => nofun⟩⟩, 0)
def start : State := ⟨fun _ => 0, empty, empty, fun _ => []⟩
def sums : Algebra Unit Nat := ⟨fun _ _ => (· + ·), fun _ _ _ => Nat.add_assoc, fun _ _ _ => Nat.add_comm⟩

def store (n : Nat) : Work :=
  .plain (fun _ => ⟨assigns, fun _ _ => n, fun _ _ _ _ _ => rfl⟩) (fun _ _ => []) fun _ _ => []

-- Each producer starts a job that assigns its own number. This covers two events and one event sent twice.
theorem startedShows :
    let later : Stage Nat Nat State := ⟨id, fun h => [h]⟩
    let result := fun order => (later.play (fun s j => (store j).run sums s) order start).cells ()
    result [0, 1] = 1 ∧ result [1, 0] = 0 := by decide

-- A command whose data reads the field that `store` writes.
def copies : Work :=
  .plain (fun _ => ⟨fun _ => .read, fun _ _ => 0, fun _ _ _ _ _ => rfl⟩)
    (fun _ s => [.other fun w => (w.1, s ())]) fun _ _ => []

theorem dataShows :
    (copies.run sums ((store 7).run sums start)).after.2 = 7 ∧
    ((store 7).run sums (copies.run sums start)).after.2 = 0 ∧
    decidePair [()] assigns (fun _ => .read) none = .left := by decide

theorem eventsShow :
    let send := fun n : Nat => (.plain (fun _ => ⟨idle, fun _ _ => 0, fun _ _ _ _ _ => rfl⟩)
      (fun _ _ => []) fun _ _ => [(0, n)] : Work)
    (((send 2).run sums ((send 1).run sums start)).host 0 = [1, 2] ∧
      ((send 1).run sums ((send 2).run sums start)).host 0 = [2, 1]) ∧
    (⟨idle, [], [0], true⟩ : Small).clash [()] ⟨idle, [], [0], true⟩ := by decide

end Cactus.Schedule.Plans.CommandExamples
