import Cactus.Commands

namespace Cactus.Schedule.Commands.Examples

abbrev Sample := Action Unit Bool Nat

def x : Sample := .edit () (.set fun f => if f then none else some 1)
def y : Sample := .edit () (.set fun f => if f then some 2 else none)
def add : Sample := .edit () (.add fun _ => 0)

theorem patchTable :
    decidePair [false, true] [x] [y] none = .free ∧
    decidePair [false, true] [x] [x] none = .reject ∧
    decidePair [false, true] [x] [add] none = .reject ∧
    decidePair [false, true] [.destroy, x] [add] (some false) = .right := by decide

theorem repeatedEdits :
    decidePair [false, true] [.edit () .marker] [.edit () .marker] (V := Nat) none = .free ∧
    decidePair [false, true] [.edit () .remove] [.edit () .remove] (V := Nat) none = .free ∧
    decidePair [false, true] [add] [add] none = .reject := by decide

theorem setNeedsTrait : applyAction x (some fun _ => none) = some (fun _ => none) := by
  apply congrArg some
  funext t
  cases t
  rfl

def spawn : Command Unit Unit Bool Nat := ⟨(), .spawn fun _ => none⟩
def destroy : Command Unit Unit Bool Nat := ⟨(), .destroy⟩

theorem privateIdsMatter :
    let w : World Unit Unit Bool Nat := fun _ => none
    (block w [spawn, destroy] ()).isSome = false ∧
    (block w [destroy, spawn] ()).isSome = true := by decide

namespace Hierarchy

inductive Entity where
  | root | child
  deriving DecidableEq

inductive Handler where
  | detach | deleteRoot
  deriving DecidableEq

open Entity Handler

-- The only trait is Parent, with one field pointing to the root.
abbrev Tree := World Entity Unit Unit Entity

def initial : Tree
  | root => some fun _ => none
  | child => some fun _ => some fun _ => root

instance : Inhabited Entity := ⟨root⟩

def issue : Handler → Command Entity Unit Unit Entity
  | detach => ⟨child, .edit () .remove⟩
  | deleteRoot => ⟨root, .destroy⟩

def attached (w : Tree) : Bool :=
  (w root).isSome && (w child).any fun traits => (traits ()).any fun parent => parent () == root

def step (w : Tree) (h : Handler) : Tree :=
  let next := commit w (issue h)
  if h == deleteRoot && attached w then commit next ⟨child, .destroy⟩ else next

def survives (xs : List Handler) := (xs.foldl step initial child).isSome

def group : Dispatch Handler := ⟨[detach, deleteRoot], fun _ _ => False⟩

theorem allowed :
    decidePair [()] [(issue detach).action] [(issue deleteRoot).action] none = .free ∧
    checkOrder group.members
      (fun a b => decidePair [()] [(issue a).action] [(issue b).action] none)
      (fun _ _ => false) = true := by decide

theorem differentOutcomes :
    survives [detach, deleteRoot] = true ∧ survives [deleteRoot, detach] = false := by decide

theorem counterexample : ¬ Independent group Eq survives := by
  intro same
  have h := same [detach, deleteRoot] [deleteRoot, detach]
    ⟨.refl _, by simp [Ordered, group]⟩ ⟨.swap _ _ _, by simp [Ordered, group]⟩
  exact Bool.noConfusion (differentOutcomes.1.symm.trans (h.trans differentOutcomes.2))

def ordered : Dispatch Handler :=
  { group with before := fun a b => a = detach ∧ b = deleteRoot }

theorem explicitOrderSavesChild :
    Legal ordered [detach, deleteRoot] ∧ ∀ xs, Legal ordered xs → survives xs = true := by
  have valid : Legal ordered [detach, deleteRoot] := ⟨.refl _, by simp [Ordered, ordered]⟩
  have deterministic : Independent ordered Eq survives := by
    apply localToGlobal ordered (same := Eq) ⟨Eq.refl, Eq.symm, Eq.trans⟩
    intro _ a b _ _ free
    cases a <;> cases b <;> simp [Unordered, ordered] at free
  exact ⟨valid, fun xs ok => (deterministic xs _ ok valid).trans differentOutcomes.1⟩

end Hierarchy

end Cactus.Schedule.Commands.Examples
