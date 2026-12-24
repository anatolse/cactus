import Cactus.ConflictLaws
import Cactus.RowOrder
import Cactus.StateExamples

namespace Cactus.Schedule.ConflictLaws.Examples

open Cactus.State.Examples

theorem heroesAndEnemies {E : Type} (heroes enemies : E → Bool)
    (apart : ∀ e, heroes e → ¬ enemies e) (w : E → Nat) :
    assign enemies 2 (assign heroes 1 w) = assign heroes 1 (assign enemies 2 w) :=
  Footprint.ownRows (assignSound heroes 1) (assignSound enemies 2) id _ _ apart
    (fun _ h => h) (fun _ h => h) (by simp) (by simp) w

theorem unequalFinal :
    State.step final (State.step final none (dying 3)) (dying 9) ≠
    State.step final (State.step final none (dying 9)) (dying 3) := by
  intro eq
  have same : dying 3 = dying 9 := eq
  unfold dying at same
  cases same

theorem twoGivers :
    claim true (claim false none) ≠ claim false (claim true none) := by decide

def shift (i : Bool) : Option Int := if i then some 3 else none
def turn (i : Bool) : Option Int := if i then none else some 7

theorem defaults :
    patch (fun _ => 0) turn (patch (fun _ => 0) shift none) =
      some (fun i => if i then 3 else 7) := by
  apply congrArg some
  funext i
  cases i <;> rfl

theorem agree : Agree shift turn := by
  intro i x y a b
  cases i <;> simp [shift, turn] at a b

theorem clash :
    patch (fun _ => 0) (fun _ : Unit => some 7) (patch (fun _ => 0) (fun _ => some 3) none) ≠
    patch (fun _ => 0) (fun _ => some 3) (patch (fun _ => 0) (fun _ => some 7) none) := by
  intro eq
  have bad := congrArg (fun s => s.map (fun r => r ())) eq
  exact (by decide : (some 7 : Option Nat) ≠ some 3) bad

theorem clamp :
    Keep.project 0 4 5 = Keep.project 0 4 6 ∧
    readClamped 0 4 (4 + 1) = (4,5) ∧
    Keep.project 0 4 ((readClamped 0 4 (4 + 1)).2 - 1) = 4 ∧
    Keep.project 0 4 (Keep.project 0 4 (4 + 1) - 1) = 3 ∧
    Keep.project 0 4 (Keep.project 0 4 (4 - 1) + 1) = 4 ∧
    Keep.project 0 4 (4 + 1 - 1) = 4 ∧ Keep.project 0 4 (4 - 1 + 1) = 4 := by decide

theorem effectiveValues (s : Option (Unit → Int)) :
    let write := fun n => patch (fun _ => 0) (fun _ => some (Keep.project 0 4 n))
    write 6 (write 5 s) = some (fun _ => 4) ∧ write 5 (write 6 s) = some (fun _ => 4) :=
  ⟨rfl, rfl⟩

open RowOrder

def emptyRows : Rows Bool Nat := ⟨[], fun _ => none⟩
def a := (false, false)
def b := (true, true)

theorem firstRow :
    decideConflict (Spawn.conflict [fun _ => true] [a] [b]) none = .reject ∧
    (put b 2 (put a 1 emptyRows)).keys.head? = some a ∧
    (put a 1 (put b 2 emptyRows)).keys.head? = some b ∧
    (put a 9 (put b 2 (put a 1 emptyRows))).keys = [a,b] := by decide

theorem deadEnd :
    (dropEnds (fun i => i) (put (false,true) 1 emptyRows)).keys = [] ∧
    (add (fun i => i) (false,true) 1 emptyRows).keys = [] := by decide

end Cactus.Schedule.ConflictLaws.Examples
