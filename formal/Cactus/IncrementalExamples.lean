import Cactus.Incremental
import Cactus.RowExamples

namespace Cactus.Schedule.Bodies.Examples

open Entity Field

theorem applySettles : settles ["0.0"] applyFacts applyRequest = true := by decide

-- The named read is of a field that the body writes.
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
  [.activate (fun _ => true) (fun _ => whole.input), .outside change (fun _ _ => false), .activate (fun _ => true) (fun _ => whole.input)]

private def reported (change : World Bool Field Int → World Bool Field Int) (row : Bool) : List (Step Bool Field Int) :=
  [.activate (fun _ => true) (fun _ => whole.input), .outside change (fun _ r => r == row), .activate (fun _ => true) (fun _ => whole.input)]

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
    let steps : List (Step Bool Field Int) := [.activate (fun _ => true) (fun _ _ => 1), .activate (fun _ => true) (fun _ _ => 2)]
    let start := at_ zero [true]
    (incremental (fun _ => whole) place payload locals steps ⟨start, fun _ => true⟩).world.cells (true, velocity) = 1 ∧
    (full (fun _ => whole) place payload locals steps start).cells (true, velocity) = 2 := by decide

-- velocity = A.request
def show_ : Code := .write (.own velocity) (.read (.named a request)) .done
def showFacts : Facts := ⟨[velocity, request], [(velocity, .assign)], [(a, request)], []⟩

theorem showSettles : covers showFacts show_ = true ∧ settles [] showFacts show_ = true := by decide

private def shown (record : Bool → Bool) : Int × Int :=
  let change := fun w : World Bool Field Int => { w with cells := with_ w.cells false request 4 }
  let steps := [.activate (fun _ => true) (fun _ => whole.input), .outside change (fun _ => record),
    .activate (fun _ => true) (fun _ => whole.input)]
  let start := at_ zero [false, true]
  ((incremental (fun _ => whole) place show_ locals steps ⟨start, fun _ => true⟩).world.cells (true, velocity),
    (full (fun _ => whole) place show_ locals steps start).cells (true, velocity))

-- A change at A concerns every row, not only A.
theorem namedChange : shown (fun _ => true) = (4, 4) ∧ shown (· == false) = (0, 4) := by decide

-- The gate is A.score.
private def gated : List (Step Bool Field Int) :=
  let gate := fun w : World Bool Field Int => w.cells (false, score) != 0
  let open_ := fun w : World Bool Field Int => { w with cells := with_ w.cells false score 1 }
  [.activate (fun _ => true) (fun _ => whole.input), .outside setRequest (fun _ r => r == true),
    .activate gate (fun _ => whole.input), .outside open_ (fun _ _ => false), .activate gate (fun _ => whole.input)]

-- The open gate itself is not recorded: the closed one kept the changed row.
theorem closedGate :
    result (gated.take 3) (at_ zero [false, true]) = 0 ∧ result gated (at_ zero [false, true]) = 4 ∧
    expected gated (at_ zero [false, true]) = 4 := by decide

theorem clearedAtGate :
    let closed := incremental (fun _ => whole) place applyRequest locals (gated.take 3)
      ⟨at_ zero [false, true], fun _ => true⟩
    let next := fun t => (incremental (fun _ => whole) place applyRequest locals (gated.drop 3) t).world.cells
    next closed (true, velocity) = 4 ∧ next { closed with recorded := fun _ => false } (true, velocity) = 0 := by decide

-- The contract also lists what the gate reads.
theorem gateNotInPass :
    let facts := { applyFacts with namedReads := [(a, score)] }
    (facts.within applyRequest).namedReads = [] ∧ (showFacts.within show_).namedReads = [(a, request)] := by decide

theorem applyEveryRun {E V : Type} [DecidableEq E] (I : E → Meaning V) (entity : Entity → E) (slots : Nat → V)
    (steps : List (Step E Field V)) (complete : ∀ s ∈ steps, s.complete I entity ["0.0"] applyFacts) (w : World E Field V) :
    (incremental I entity applyRequest slots steps ⟨w, fun _ => true⟩).world =
      full I entity applyRequest slots steps w :=
  everyRun I entity applyCovered applySettles slots steps complete w

end Cactus.Schedule.Bodies.Examples
