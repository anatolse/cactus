import Cactus.Effects
import Cactus.FieldConflicts

namespace Cactus.Schedule.Effects.Examples

inductive Domain where
  | input | editor
  deriving DecidableEq

open Domain

def readInput : List (Use Domain) := [⟨input, false⟩]
def actEditor : List (Use Domain) := [⟨editor, true⟩]

theorem twoReaders : decideBlocks conflict readInput readInput none = .free := by decide

theorem mixed :
    decideBlocks conflict (readInput ++ [⟨input, true⟩]) readInput none = .reject := by decide

theorem ordered :
    decideBlocks conflict actEditor [⟨editor, false⟩] (some false) = .right := by decide

abbrev Call := Nat × Bool

def sample (source : Domain) (arg : Nat) : Handler Domain Bool Call := fun s =>
  ⟨s, fun d => if d == input then [⟨false, (arg, s source)⟩] else []⟩

theorem sampleSound (arg : Nat) : Sound readInput (sample input arg) := by
  constructor
  · exact ⟨fun _ _ _ => rfl, by simp [access, readInput]⟩
  · intro s t agree
    have eq := agree input (by simp [access, readInput])
    simp [sample, eq]
  · intro s d r mem
    cases d <;> simp [sample] at mem
    subst r
    simp [access, readInput]

def start : Result Domain Bool Call := ⟨fun _ => false, fun _ => []⟩

theorem differentArguments (s : Result Domain Bool Call) :
    Same (pass (sample input 1) (pass (sample input 2) s))
         (pass (sample input 2) (pass (sample input 1) s)) :=
  commute (sampleSound 2) (sampleSound 1) (separate twoReaders) s

theorem actionBarrier :
    ¬ Equivalent [⟨true, 0⟩, ⟨false, 1⟩] [⟨false, 1⟩, ⟨true, 0⟩] := by
  intro p
  have eq := firstAction (r := ⟨true, 0⟩) rfl p rfl
  contradiction

def enable : Handler Domain Bool Call := fun s =>
  ⟨fun d => if d == editor then true else s d,
   fun d => if d == editor then [⟨true, (0, true)⟩] else []⟩

theorem enableSound : Sound actEditor enable := by
  constructor
  · constructor
    · intro s d idle
      cases d <;> simp [enable, access, actEditor] at *
    · intro s t _ d act
      cases d <;> simp [enable, access, actEditor] at *
  · exact fun _ _ _ => rfl
  · intro s d r mem
    cases d <;> simp [access, actEditor, enable] at *

theorem disjoint : decideBlocks conflict actEditor readInput none = .free := by decide

theorem separateDomains (s : Result Domain Bool Call) :
    Same (pass (sample input 1) (pass enable s)) (pass enable (pass (sample input 1) s)) :=
  commute enableSound (sampleSound 1) (separate disjoint) s

-- The observer reports input but takes its response from the editor bit.
theorem hiddenRead :
    let a := pass (sample editor 1) (pass enable start)
    let b := pass enable (pass (sample editor 1) start)
    a.host = b.host ∧ ¬ Same a b := by
  refine ⟨rfl, fun eq => ?_⟩
  have mem := (perm (eq.2 input)).mem_iff.mp
    (show (⟨false, (1, true)⟩ : Record Call) ∈
      (pass (sample editor 1) (pass enable start)).trace input by decide)
  revert mem
  decide

theorem missingDependency : ¬ Sound readInput (sample editor 1) := by
  intro bad
  exact hiddenRead.2 (commute enableSound bad (separate disjoint) start)

namespace Viewport

structure Scene where
  active : Bool
  wasActive : Bool

def enter (s : Scene) := { s with active := false }
def inspect (s : Scene) := { s with wasActive := s.active }

theorem effectOnly : decideBlocks conflict actEditor [] none = .free := by decide

theorem nativeWrite (s : Scene) (active : s.active = true) :
    (inspect (enter s)).wasActive = false ∧ (enter (inspect s)).wasActive = true :=
  ⟨rfl, active⟩

theorem withField :
    Fields.decidePair [()] (fun _ => .assign) (fun _ => .read) none = .left := by decide

end Viewport

end Cactus.Schedule.Effects.Examples
