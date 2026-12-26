import Cactus.Bodies

namespace Cactus.Schedule.Bodies.Examples

open Fields (Mode)

inductive Entity where
  | a
  deriving DecidableEq

inductive Field where
  | request | velocity | follow | push | score | best
  deriving DecidableEq

open Entity Field

abbrev Code := Body Entity Field
abbrev Facts := Contract Entity Field

private def own (f : Field) : Expr Entity Field := .read (.own f)
private def binary (name : String) (x y : Expr Entity Field) := Expr.call name (.pair x y)

-- motion.velocity = request.velocity, where: request.velocity >= 0.0
def applyRequest : Code :=
  .branch (binary ">=" (own request) (.input "0.0")) (.write (.own velocity) (own request) .done) .done .done

def applyFacts : Facts := ⟨[request, velocity], [(velocity, .assign)], [], []⟩

theorem applyCovered : covers applyFacts applyRequest := by decide

theorem widerCovered : covers { applyFacts with reads := score :: applyFacts.reads } applyRequest := by decide

theorem lostReadRejected :
    covers { applyFacts with reads := [velocity] } applyRequest = false ∧
    missingReads { applyFacts with reads := [velocity] } applyRequest = [.own request, .own request] := by decide

theorem lostWriteRejected :
    covers { applyFacts with writes := [] } applyRequest = false ∧
    missingWrites { applyFacts with writes := [] } applyRequest = [.own velocity] := by decide

-- motion.velocity = A[Motion].velocity * copy.follow + copy.push
def copyFromA : Code :=
  .write (.own velocity)
    (binary "+" (binary "*" (.read (.named a velocity)) (own follow)) (own push)) .done

def copyFacts : Facts :=
  ⟨[velocity, follow, push], [(velocity, .assign)], [(a, velocity)], []⟩

theorem copyCovered : covers copyFacts copyFromA := by decide

-- The field stays in the contract, so only the entity reveals the lost read.
theorem lostNamedReadRejected :
    covers { copyFacts with namedReads := [] } copyFromA = false ∧
    missingReads { copyFacts with namedReads := [] } copyFromA = [.named a velocity] := by decide

-- if push: score = follow
def oneBranch : Code :=
  .branch (own push) (.write (.own score) (own follow) .done) .done .done

theorem branchReadRejected :
    covers ⟨[push, score], [(score, .assign)], [], []⟩ oneBranch = false ∧
    covers ⟨[push, score, follow], [(score, .assign)], [], []⟩ oneBranch = true := by decide

-- if push: return
-- score = follow
def early : Code := .branch (own push) .stop .done (.write (.own score) (own follow) .done)

theorem codeAfterReturnCounts : covers ⟨[push, score], [(score, .assign)], [], []⟩ early = false := by decide

private def add (f : Field) (x : Expr Entity Field) : Code → Code :=
  .write (.own f) (binary "+" (own f) x)

def twoSums : Code := add score (own follow) (add score (own push) .done)
def sumFacts (m : Mode) : Facts := ⟨[score, follow, push], [(score, m)], [], []⟩

theorem sumCovered : covers (sumFacts .accum) twoSums ∧ covers (sumFacts .general) twoSums := by decide

theorem wrongReductionRejected : covers (sumFacts .max) twoSums = false := by decide

theorem maximumIsNoSum :
    let body : Code := .write (.own score) (binary "max" (own follow) (own score)) .done
    covers (sumFacts .max) body = true ∧ covers (sumFacts .accum) body = false := by decide

theorem literalJoins :
    let body (value : String) : Code := .write (.own score) (.input value) .done
    covers (sumFacts .joinOr) (body "true") = true ∧ covers (sumFacts .joinAnd) (body "false") = true ∧
    covers (sumFacts .joinOr) (body "false") = false := by decide

-- score += 1
-- best = score
def observedSum : Code := add score (.input "1") (.write (.own best) (own score) .done)
def observedFacts (m : Mode) : Facts := ⟨[score, best], [(score, m), (best, .assign)], [], []⟩

theorem observedSumRejected :
    covers (observedFacts .accum) observedSum = false ∧
    covers (observedFacts .general) observedSum = true := by decide

def numbers : Meaning (List Int) where
  input name := if name == "1" then [1] else [0]
  call name x := if name == "+" then [x.sum] else x
  pair x y := x ++ y
  truth x := x != [0]

private def world (v : Int) : Store (Entity × Field) (List Int) := fun k => if k.2 = score then [v] else [0]
private def result (v : Int) :=
  (run numbers a id observedSum ⟨fun _ => [0], world v, false⟩).cells (a, best)

-- Calling it a sum would hide that `best` depends on the old score.
theorem observedSumDepends : result 0 = [1] ∧ result 5 = [6] := by decide

-- The same field read through another entity spoils the sum as well.
theorem namedReadSpoilsSum :
    covers ⟨[score], [(score, .accum)], [(a, score)], []⟩
      (add score (.read (.named a score)) .done : Code) = false := by decide

theorem writeWithoutReadRejected :
    covers ⟨[], [(score, .assign)], [], []⟩ (.write (.own score) (.input "1") .done : Code) = false := by decide

-- Without this rule the old value at an unwritten cell would be an unlisted input.
theorem unlistedReadRejected :
    covers ⟨[], [(score, .assign)], [], []⟩ (.done : Code) = false := by decide

theorem copyRespects {E V : Type} [DecidableEq E] (I : Meaning V) (row : E) (at_ : Entity → E) (locals : Nat → V) :
    Respects (copyFacts.access row at_)
      (fun s => (run I row at_ copyFromA ⟨locals, s, false⟩).cells) :=
  coverage I row at_ copyCovered locals

end Cactus.Schedule.Bodies.Examples
