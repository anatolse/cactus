import Cactus.Passes
import Cactus.RowExamples

namespace Cactus.Schedule.Bodies.Examples

open Entity Field

private abbrev Scenes := Scene (List Bool) Bool Field Int

-- `a` names the partner. where: partner.score, limit: 1 per own; velocity = partner.request
def partnerScore : List (Expr Entity Field) := [.read (.named a score)]
def nearest : Code := .write (.own velocity) (.read (.named a request)) .done
def nearestFacts : Facts := ⟨[velocity, request, score], [(velocity, .assign)], [(a, request), (a, score)], []⟩

private def pairOf (row partner : Bool) : Run Entity Bool Int := ⟨whole, row, fun _ => partner, fun _ => 0⟩

-- For each entity, the first partner with a score.
private def first : Choice (List Bool) Entity Bool Field Int := fun w =>
  w.outside.flatMap fun row => ((w.outside.filter fun p => w.cells (p, score) != 0).take 1).map (pairOf row)

theorem nearestQuiet : quiet [] nearestFacts (guarded partnerScore nearest) = true := by decide

theorem lostClauseRead :
    missingReads { nearestFacts with reads := [velocity, request], namedReads := [(a, request)] }
      (guarded partnerScore nearest) = [.named a score] := by decide

theorem firstSees : first.sees (guarded partnerScore nearest) := by
  intro m s t same
  have score := fun e => same e (.named a score) (by simp [guarded, partnerScore, Body.reads, Expr.reads])
  simp only [Place.field] at score
  simp only [first, score]

theorem nearestAllOrNothing (events : List (Event (List Bool) Bool Field Int))
    (complete : ∀ e ∈ events, e.complete nearestFacts) (w : Scenes) :
    (whenChanged [] first (guarded partnerScore nearest) events (w, true)).1 =
      always [] first (guarded partnerScore nearest) events w :=
  allOrNothing nearestQuiet firstSees events complete w

private def before : Scenes :=
  ⟨[false, true], fun | (row, request) => if row then 4 else 3 | (row, score) => if row then 1 else 0 | _ => 0⟩

private def set (row : Bool) (field : Field) (value : Int) (w : Scenes) : Scenes :=
  { w with cells := fun k => if k = (row, field) then value else w.cells k }

private def outcome (choose : Choice (List Bool) Entity Bool Field Int) (b : Code)
    (next : Scenes → Scenes) (recorded : Bool) : Int × Int :=
  let act := .activate (fun _ => true) whole.input
  let events := [act, .change next fun _ => recorded, act]
  ((whenChanged [] choose b events (before, true)).1.cells (true, velocity),
    (always [] choose b events before).cells (true, velocity))

-- Only the choice reads the score, and it now finds another partner.
theorem unrecordedChoice :
    let b := guarded partnerScore nearest
    outcome first b (set false score 1) true = (3, 3) ∧ outcome first b (set false score 1) false = (4, 3) := by decide

theorem unrecordedWrite :
    let b := guarded partnerScore nearest
    outcome first b (set true velocity 9) true = (4, 4) ∧
      outcome first b (set true velocity 9) false = (9, 4) := by decide

theorem unrecordedMember :
    let leave := fun w : Scenes => { w with outside := [false] }
    let back := fun w : Scenes => { set true request 7 w with outside := [false, true] }
    let b := guarded partnerScore nearest
    outcome first b (back ∘ leave) true = (7, 7) ∧ outcome first b (back ∘ leave) false = (4, 7) := by decide

-- velocity = velocity + 1 for each pair
def grow : Code := .write (.own velocity) (.call "+" (.pair (.read (.own velocity)) (.input "1"))) .done
def growFacts : Facts := ⟨[velocity], [(velocity, .accum)], [], []⟩

theorem growNotQuiet : covers growFacts grow = true ∧ quiet ["1"] growFacts grow = false := by decide

private def every : Choice (List Bool) Entity Bool Field Int := fun w =>
  w.outside.flatMap fun row => w.outside.map (pairOf row)

theorem growDiffers :
    let events := [.activate (fun _ => true) whole.input, .activate (fun _ => true) whole.input]
    (whenChanged ["1"] every grow events (before, true)).1.cells (true, velocity) = 2 ∧
    (always ["1"] every grow events before).cells (true, velocity) = 4 := by decide

-- Both bindings may be one entity, and a pass may write the partner.
def push_ : Code := .write (.named a velocity) (.read (.own request)) .done
def pushFacts : Facts := ⟨[velocity, request], [(velocity, .assign)], [(a, velocity)], [(a, velocity)]⟩

theorem pushQuiet : quiet [] pushFacts push_ = true := by decide

end Cactus.Schedule.Bodies.Examples
