import Cactus.Hierarchy
import Cactus.CommandExamples

namespace Cactus.Schedule.Hierarchy.Examples

open Commands.Examples.Hierarchy (Entity Handler group)
open Commands.Examples.Hierarchy.Entity

abbrev Cmd := Command Entity Unit Unit Unit

def issue : Handler → List Cmd
  | .detach => [.detach child]
  | .deleteRoot => [.destroy root]

def check (priority : Handler → Handler → Option Bool) (edge : Handler → Handler → Bool) :=
  checkOrder group.members
    (fun h k => decideBlocks (conflict [()]) (issue h) (issue k) (priority h k)) edge

def preferDetach (a _ : Handler) := some (a == .detach)
def edge (a b : Handler) := a == .detach && b == .deleteRoot

theorem rejectsOldSchedule : check (fun _ _ => none) (fun _ _ => false) = false := by decide
theorem missingEdge : check preferDetach (fun _ _ => false) = false := by decide
theorem acceptsOrdered : check preferDetach edge = true := by decide

theorem acceptsDestroyFirst :
    checkOrder group.members.reverse
      (fun h k => decideBlocks (conflict [()]) (issue h) (issue k) (some (h == .deleteRoot)))
      (fun a b => edge b a) = true := by decide

theorem recipientCases :
    sameRecipient [some 0] [some 0] = true ∧
    sameRecipient [some 0] [some 0, some 1] = false ∧
    sameRecipient [none] [none] = false ∧ sameRecipient [] [some 0] = false := by decide

theorem orderedResult (w : State Entity Unit Unit Unit) :
    Independent ⟨group.members, fun a b => edge a b⟩ Eq
      (fun xs => xs.foldl (fun s h => (issue h).foldl commit s) w) :=
  (checkedSchedules [()] (by simp) group.members issue preferDetach edge acceptsOrdered w).2

def collision (a b : Cmd) := conflict [()] a b

theorem structuralCases :
    collision (.destroy root) (.destroy child) = false ∧
    collision (.detach child) (.destroy child) = false ∧
    collision (.detach root) (.detach child) = false ∧
    collision (.ordinary child () .remove) (.destroy root) = false ∧
    collision (.attach child root) (.destroy root) = true ∧
    collision (.attach root child) (.detach child) = true ∧
    collision (.spawn child (some root) (fun _ => none)) (.destroy root) = true := by decide

theorem blockConflict :
    decideBlocks (conflict [()]) ([.ordinary root () .remove, .detach child] : List Cmd)
      [.destroy root] none = .reject := by decide

def linked : World Entity Unit
  | root => some (none, ())
  | child => some (some root, ())

theorem detachRace :
    destroy (detach linked child) root ≠ detach (destroy linked root) child := by
  have path : Below linked root child := .cons (c := root) ⟨rfl, rfl⟩ (.refl _)
  simp [detachDestroyIff, path]

def roots : World Entity Unit := fun _ => some (none, ())

private theorem noParent (x y : Entity) (different : x ≠ y) : ¬ Below roots y x := by
  intro path
  cases path with
  | refl => contradiction
  | cons link _ => simp [Parent, roots] at link

theorem attachRace :
    destroy (attach roots child root) root child = none ∧
    (attach (destroy roots root) child root child).isSome = true := by
  have safe := noParent root child (by decide)
  have path : Below (attach roots child root) root child := by
    rw [attach, ite_eq_right safe]
    exact .cons (c := root) ⟨rfl, rfl⟩ (.refl _)
  constructor
  · exact ite_eq_left path
  · unfold attach
    split <;> simp [link, Commands.modify, destroy, noParent child root (by decide), roots]

def single : World Entity Unit
  | root => some (none, ())
  | child => none

theorem spawnRace :
    destroy (spawn single child (some root) ()) root child = none ∧
    (spawn (destroy single root) child (some root) () child).isSome = true := by
  have path : Below (spawn single child (some root) ()) root child :=
    .cons (c := root) ⟨rfl, rfl⟩ (.refl _)
  exact ⟨ite_eq_left path, rfl⟩

end Cactus.Schedule.Hierarchy.Examples
