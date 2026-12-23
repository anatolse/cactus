import Cactus.FieldConflicts

namespace Cactus.Schedule.Fields.Examples

inductive Field where
  | x | v
  deriving DecidableEq

open Field

def keys := [x, v]

def move : Contract Field
  | x => .accum
  | v => .read

def stop : Contract Field
  | x => .accum
  | v => .assign

theorem deltaNeedsEdge : decidePair keys move stop none = .right := by decide

theorem missingEdgeRejected :
    check keys [false, true] (fun h => if h then move else stop)
      (fun _ _ => none) (fun _ _ => false) = false := by decide

theorem reversedOrderRejected :
    check keys [true, false] (fun h => if h then move else stop)
      (fun _ _ => none) (fun a b => !a && b) = false := by decide

theorem duplicateRejected :
    check keys [false, false] (fun _ => move)
      (fun _ _ => none) (fun _ _ => false) = false := by decide

theorem selfEdgeRejected :
    check keys [false] (fun _ => move)
      (fun _ _ => none) (fun _ _ => true) = false := by decide

theorem observedAccumRejected :
    decidePair [()] (fun _ => Mode.accum.finalize true) (fun _ => .accum) none = .reject :=
  by decide

theorem differentJoinsRejected :
    decidePair [()] (fun _ => .joinOr) (fun _ => .joinAnd) none = .reject := by decide

theorem explicitOrderResolves :
    decidePair [()] (fun _ => .joinOr) (fun _ => .joinAnd) (some false) = .right := by decide

def wrapping : Algebra Field Int32 where
  op _ _ := (· + ·)
  assoc _ _ _ := Int32.add_assoc
  comm _ _ _ := Int32.add_comm

def movePass : Pass Field Int32 where
  mode := move
  operand s _ := s v
  sound _ _ agree _ _ := agree v rfl

def stopPass : Pass Field Int32 where
  mode := stop
  operand _ k := if k = x then 1 else 0
  sound _ _ _ _ _ := rfl

theorem missingEdgeChangesResult :
    let s : Store Field Int32 := fun k => if k = x then 0 else 5
    run wrapping stopPass (run wrapping movePass s) x = 6 ∧
    run wrapping movePass (run wrapping stopPass s) x = 1 := by decide

def add (delta : Int32) : Pass Field Int32 where
  mode k := if k = x then .accum else .idle
  operand _ _ := delta
  sound _ _ _ _ _ := rfl

theorem wrappingIndependent (a b : Int32) (s : Store Field Int32) :
    Independent ⟨[false, true], fun _ _ => False⟩ Eq
      (fun xs => xs.foldl (fun t h => run wrapping (add (if h then a else b)) t) s) := by
  have cover (k : Field) : k ∈ keys := by cases k <;> simp [keys]
  have ok : check keys [false, true] (fun _ => (add 0).mode)
      (fun _ _ => none) (fun _ _ => false) := by decide
  simpa using (checkedSchedules wrapping keys cover [false, true]
    (fun h => add (if h then a else b)) (fun _ _ => none) (fun _ _ => false) ok s).2

end Cactus.Schedule.Fields.Examples
