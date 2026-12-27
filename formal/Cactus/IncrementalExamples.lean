import Cactus.Incremental
import Cactus.RowExamples

namespace Cactus.Schedule.Bodies.Examples

open Entity Field

theorem applySettles : settles ["0.0"] applyFacts applyRequest = true := by decide

-- A named read: one change at A concerns every row.
theorem copyNotSettled : settles [] copyFacts copyFromA = false := by decide

-- x = y; y = 1
def shift : Code :=
  .write (.own velocity) (.read (.own request)) (.write (.own request) (.input "1") .done)
def shiftFacts : Facts := ⟨[velocity, request], [(velocity, .assign), (request, .general)], [], []⟩

theorem shiftNotSettled : covers shiftFacts shift = true ∧ settles ["1"] shiftFacts shift = false := by decide

private abbrev Cells := Store (Bool × Field) Int

private def place : Entity → Bool := fun _ => false
private def locals : Nat → Int := fun _ => 0
private def at_ (cells : Cells) (rows : List Bool) : World Bool Field Int := ⟨rows, cells⟩
private def zero : Cells := fun _ => 0
private def with_ (cells : Cells) (row : Bool) (field : Field) (value : Int) : Cells :=
  fun k => if k = (row, field) then value else cells k

theorem shiftChangesAgain :
    let start := with_ zero true request 4
    pass (fun _ => whole) place shift locals [true] start (true, velocity) = 4 ∧
    pass (fun _ => whole) place shift locals [true, true] start (true, velocity) = 1 := by decide

private def lost (change : World Bool Field Int → World Bool Field Int) : List (Step Bool Field Int) :=
  [.activate (fun _ => whole.input), .outside change (fun _ _ => false), .activate (fun _ => whole.input)]

private def reported (change : World Bool Field Int → World Bool Field Int) (row : Bool) : List (Step Bool Field Int) :=
  [.activate (fun _ => whole.input), .outside change (fun _ r => r == row), .activate (fun _ => whole.input)]

private def result (steps : List (Step Bool Field Int)) (w : World Bool Field Int) : Int :=
  (incremental (fun _ => whole) place applyRequest locals steps ⟨w, fun _ => true⟩).world.cells (true, velocity)

private def expected (steps : List (Step Bool Field Int)) (w : World Bool Field Int) : Int :=
  (full (fun _ => whole) place applyRequest locals steps w).cells (true, velocity)

private def setRequest (w : World Bool Field Int) := { w with cells := with_ w.cells true request 4 }
private def setVelocity (w : World Bool Field Int) := { w with cells := with_ w.cells true velocity 9 }
private def enter (w : World Bool Field Int) := { w with rows := [false, true] }

theorem lostRead :
    result (lost setRequest) (at_ zero [false, true]) = 0 ∧
    result (reported setRequest true) (at_ zero [false, true]) = 4 ∧
    expected (lost setRequest) (at_ zero [false, true]) = 4 := by decide

theorem lostWrite :
    let start := at_ (with_ zero true request 4) [false, true]
    result (lost setVelocity) start = 9 ∧ result (reported setVelocity true) start = 4 ∧
    expected (lost setVelocity) start = 4 := by decide

theorem lostEntry :
    let start := at_ (with_ zero true request 4) [false]
    result (lost enter) start = 0 ∧ result (reported enter true) start = 4 ∧
    expected (lost enter) start = 4 := by decide

theorem wrongRow : result (reported setRequest false) (at_ zero [false, true]) = 0 := by decide

-- velocity = tick.dt
def payload : Code := .write (.own velocity) (.input "tick.dt") .done
def payloadFacts : Facts := ⟨[velocity], [(velocity, .assign)], [], []⟩

theorem payloadNotSettled :
    covers payloadFacts payload = true ∧ settles ["1"] payloadFacts payload = false ∧
    varying ["1"] payload = ["tick.dt"] := by decide

theorem ownSettles : settles ["self", "A"] ownFacts own = true := by decide

theorem payloadChanges :
    let steps : List (Step Bool Field Int) := [.activate (fun _ _ => 1), .activate (fun _ _ => 2)]
    let start := at_ zero [true]
    (incremental (fun _ => whole) place payload locals steps ⟨start, fun _ => true⟩).world.cells (true, velocity) = 1 ∧
    (full (fun _ => whole) place payload locals steps start).cells (true, velocity) = 2 := by decide

theorem applyEveryRun {E V : Type} [DecidableEq E] (I : E → Meaning V) (entity : Entity → E) (slots : Nat → V)
    (steps : List (Step E Field V)) (complete : ∀ s ∈ steps, s.complete I ["0.0"] applyFacts) (w : World E Field V) :
    (incremental I entity applyRequest slots steps ⟨w, fun _ => true⟩).world =
      full I entity applyRequest slots steps w :=
  everyRun I entity applyCovered applySettles slots steps complete w

end Cactus.Schedule.Bodies.Examples
