import Cactus.Folds
import Cactus.RowExamples

namespace Cactus.Schedule.Bodies.Examples

open Entity Field

private def nine : Meaning Int := { whole with input := fun name => if name == "9" then 9 else whole.input name }

private abbrev Mine := Member (List Bool) Entity Bool Field Int
private abbrev Rest := Outside (List Bool) Bool Field Int
private abbrev World_ := Scene (List Bool) Bool Field Int

-- velocity = request, then velocity = 9 where: score
def baseLayer : Layer Entity Field :=
  ⟨⟨[velocity, request], [(velocity, .assign)], [], []⟩, .write (.own velocity) (.read (.own request)) .done, [], none⟩

def markLayer : Layer Entity Field :=
  ⟨⟨[velocity, score], [(velocity, .assign)], [], []⟩,
    .branch (.read (.own score)) (.write (.own velocity) (.input "9") .done) .done .done, [], none⟩

-- For each entity, the request of its first partner with a `push`.
def pairLayer : Layer Entity Field :=
  ⟨⟨[velocity, best, push], [(velocity, .assign)], [(a, best), (a, push)], []⟩,
    guarded [.read (.named a push)] (.write (.own velocity) (.read (.named a best)) .done), [], none⟩

private def rows (l : Layer Entity Field) : Mine :=
  rowMember l id (fun _ => true) (fun _ => nine) (fun _ => false) (fun _ => 0)

private def partners : Choice (List Bool) Entity Bool Field Int := fun w =>
  w.outside.flatMap fun row =>
    ((w.outside.filter fun p => w.cells (p, push) != 0).take 1).map fun p => ⟨nine, row, fun _ => p, fun _ => 0⟩

private def group : List Mine := [rows baseLayer, rows markLayer, wholeMember pairLayer partners]

theorem groupLayered : layered ["9"] (group.map (·.toLayer)) = true := by decide

theorem groupSees : ∀ l ∈ group, l.Sees := by
  simp only [group, List.mem_cons, List.not_mem_nil, or_false, forall_eq_or_imp, forall_eq]
  refine ⟨rowSees _ rfl _ _ (fun _ _ _ _ => rfl) .., rowSees _ rfl _ _ (fun _ _ _ _ => rfl) ..,
    wholeSees _ _ fun w v outside same => ?_⟩
  have pushes := fun e => same e push (by decide)
  simp only [partners, outside, pushes]

theorem groupHolds : Holds group fun k => k.2 = velocity := by
  constructor
  · simp [group, rows, rowMember, wholeMember, baseLayer, markLayer, pairLayer, Layer.written]
  · intro k held
    exact ⟨rows baseLayer, by simp [group], by simp [rows, rowMember, baseLayer, Layer.written, held]⟩

theorem groupRuns (events : List (Moment (List Bool) Entity Bool Field Int))
    (fits : ∀ m ∈ events, m.Fits group fun k => k.2 = velocity) (w : World_) :
    (changedEntities ["9"] events (w, fun _ => true)).1 = everyEntity ["9"] events w :=
  changedEqualsAll groupLayered groupSees groupHolds events fits w

private def before : World_ :=
  ⟨[false, true], fun | (row, request) => if row then 4 else 3 | (row, score) => if row then 1 else 0 | _ => 0⟩

private def set (row : Bool) (field : Field) (value : Int) (w : World_) : World_ :=
  { w with cells := fun k => if k = (row, field) then value else w.cells k }

private def idle : Rest := ⟨id, fun _ _ => false⟩
private def phase (ls : List Mine) (between : Rest := idle) : Phase (List Bool) Entity Bool Field Int :=
  ls.zipIdx.map fun (l, i) => (l, if i = 0 then between else idle)

-- One field of one entity after a change between two activations: changed entities only, then all.
private def outcome (ls : List Mine) (change : World_ → World_) (recorded : Bool → Bool) (shown : Bool × Field)
    (between : Rest := idle) : Int × Int :=
  let act := .activate nine.input (fun _ => false) (phase ls between)
  let events := [act, .change ⟨change, fun _ => recorded⟩, act]
  ((changedEntities ["9", "1"] events (before, fun _ => true)).1.cells shown,
    (everyEntity ["9", "1"] events before).cells shown)

private def two : List Mine := [rows baseLayer, rows markLayer]

theorem leavesTopLayer : outcome two (set true score 0) (· == true) (true, velocity) = (4, 4) := by decide

-- Only the top layer runs for the entity that left it.
theorem oneLayerRecord :
    let after := (set true score 0 (sweep ["9"] nine.input (fun _ => true) (phase two) before))
    (sweep ["9"] nine.input (· == true) (phase [rows markLayer]) after).cells (true, velocity) = 9 ∧
      (sweep ["9"] nine.input (· == true) (phase two) after).cells (true, velocity) = 4 := by decide

theorem unrecordedInput : outcome two (set false request 7) (fun _ => false) (false, velocity) = (3, 7) := by decide

theorem unrecordedResult :
    outcome two (set false velocity 8) (· == false) (false, velocity) = (3, 3) ∧
      outcome two (set false velocity 8) (fun _ => false) (false, velocity) = (8, 3) := by decide

-- velocity = velocity + 1 above a layer that writes only some entities
def growLayer : Layer Entity Field :=
  ⟨⟨[velocity], [(velocity, .accum)], [], []⟩,
    .write (.own velocity) (.call "+" (.pair (.read (.own velocity)) (.input "1"))) .done, [], none⟩

theorem growNotLayered : layered ["9", "1"] [markLayer, growLayer] = false := by decide

theorem growthDiffers :
    outcome [rows markLayer, rows growLayer] id (fun _ => false) (false, velocity) = (1, 2) := by decide

-- A[Motion].velocity = request.velocity: the target is not the row.
def reachLayer : Layer Entity Field :=
  ⟨⟨[velocity, request], [(velocity, .assign)], [(a, velocity)], [(a, velocity)]⟩,
    .write (.named a velocity) (.read (.own request)) .done, [], none⟩

theorem reachNotLayered :
    covers reachLayer.contract reachLayer.body = true ∧ layered [] [baseLayer, reachLayer] = false := by decide

theorem reachDiffers :
    outcome [rows baseLayer, rows reachLayer] (set false request 7) (· == false) (false, velocity) = (7, 4) := by decide

private def copyOut : Rest := ⟨fun w => set false follow (w.cells (true, velocity)) w, fun _ _ => false⟩
private def lateInput : Rest := ⟨set true score 0, fun _ _ => true⟩

theorem betweenDecided :
    let clear := clear [baseLayer, markLayer] [markLayer]
    clear [follow, request] [follow, request] [] = true ∧ clear [velocity] [] [] = false ∧
      clear [velocity] [velocity] [velocity] = true ∧ clear [score] [score] [] = false := by decide

-- Between the layers the velocity is 4 in a full run, and still 9 for an entity that was left out.
theorem readerBetween : outcome two id (fun _ => false) (false, follow) copyOut = (9, 4) := by decide

-- The change of the score comes after the entities were found.
theorem writerBetween :
    let start := sweep ["9"] nine.input (fun _ => true) (phase two) before
    (sweep ["9"] nine.input (fun _ => false) (phase two lateInput) start).cells (true, velocity) = 9 ∧
      (sweep ["9"] nine.input (fun _ => true) (phase two lateInput) start).cells (true, velocity) = 4 := by decide

end Cactus.Schedule.Bodies.Examples
