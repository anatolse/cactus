import Cactus.Rows
import Cactus.BodyExamples

namespace Cactus.Schedule.Bodies.Examples

open Entity Field

theorem applyFree : applyFacts.free := by decide

theorem copyOrdered : copyFacts.free = false ∧ copyFacts.exposed = [(a, velocity)] := by decide

-- Free by its facts alone, but these facts do not cover the body.
theorem hiddenReadNotCovered :
    let hidden := { copyFacts with namedReads := [] }
    hidden.free = true ∧ covers hidden copyFromA = false := by decide

-- A named read of a field that the pass leaves alone.
theorem steadyReadFree :
    let body : Code := .write (.own velocity) (.read (.named a push)) .done
    let facts : Facts := ⟨[velocity, push], [(velocity, .assign)], [(a, push)], []⟩
    covers facts body = true ∧ facts.free = true := by decide

-- A[...].best = request
def lastWins : Code := .write (.named a best) (.read (.own request)) .done
def lastFacts : Facts := ⟨[request, best], [(best, .assign)], [(a, best)], [(a, best)]⟩

theorem namedWriteOrdered : covers lastFacts lastWins = true ∧ lastFacts.free = false := by decide

def whole : Meaning Int where
  input name := if name == "1" then 1 else 0
  call _ x := x
  pair x y := x + y
  truth x := x != 0

-- `false` is the entity that the source names.
private def rows (b : Code) (order : List Bool) (s : Store (Bool × Field) Int) :=
  pass (fun _ => whole) (fun _ : Entity => false) b (fun _ => 0) order s

private def start : Store (Bool × Field) Int
  | (row, request) => if row then 4 else 3
  | (row, follow) => if row then 1 else 0
  | (row, push) => if row then 0 else 1
  | _ => 0

-- motion.velocity = A[Motion].velocity + copy.push
def addFromA : Code := .write (.own velocity) (.call "+" (.pair (.read (.named a velocity)) (.read (.own push)))) .done

theorem addOrdered : covers copyFacts addFromA = true := by decide

theorem copyDependsOnOrder :
    rows addFromA [false, true] start (true, velocity) = 1 ∧
    rows addFromA [true, false] start (true, velocity) = 0 := by decide

theorem lastWinsDependsOnOrder :
    rows lastWins [false, true] start (false, best) = 4 ∧
    rows lastWins [true, false] start (false, best) = 3 := by decide

-- score += 1
def count : Code := .write (.own score) (.call "+" (.pair (.read (.own score)) (.input "1"))) .done

theorem visitsShow :
    rows count [false, true] start (false, score) = 1 ∧
    rows count [false, false, true] start (false, score) = 2 ∧
    rows count [true] start (false, score) = 0 := by decide

-- Assigning the same request twice leaves no trace.
theorem repeatedAssignHidden (k : Fin 2) :
    let row := k = 0
    rows applyRequest [false, false, true] start (row, velocity) =
      rows applyRequest [false, true] start (row, velocity) := by revert k; decide

-- score = self == A
def own : Code := .write (.own score) (.call "==" (.pair (.input "self") (.input "A"))) .done
def ownFacts : Facts := ⟨[score], [(score, .assign)], [], []⟩

theorem ownFree : covers ownFacts own = true ∧ ownFacts.free = true := by decide

-- An entity is its number, and `self` is the number of the row.
def numbered (row : Bool) : Meaning Int where
  input name := if name == "self" then (if row then 1 else 0) else 0
  call _ x := x
  pair x y := if x == y then 1 else 0
  truth x := x != 0

theorem ownDiffers (k : Fin 2) :
    let order := if k = 0 then [false, true] else [true, false]
    let world := pass numbered (fun _ : Entity => false) own (fun _ => 0) order start
    world (false, score) = 1 ∧ world (true, score) = 0 := by revert k; decide

-- One meaning for all rows describes another program.
theorem oneSelfHidesTheRow :
    pass (fun _ => numbered false) (fun _ : Entity => false) own (fun _ => 0) [false, true] start (true, score) = 1 := by
  decide

theorem visits :
    accepts [1, 2, 3] [3, 1, 2] = true ∧ accepts [1, 2, 3] [3, 1, 1, 2] = false ∧
    accepts [1, 2, 3] [3, 1] = false ∧ accepts [1, 2] [2, 3] = false := by decide

theorem applyAnyOrder {E V : Type} [DecidableEq E] (I : E → Meaning V) (at_ : Entity → E) (locals : Nat → V)
    {xs ys : List E} (perm : xs.Perm ys) (s : Store (E × Field) V) :
    pass I at_ applyRequest locals xs s = pass I at_ applyRequest locals ys s :=
  anyOrder I at_ applyCovered applyFree locals perm s

end Cactus.Schedule.Bodies.Examples
