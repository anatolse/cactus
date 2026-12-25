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
    collision (.attach child root) (.destroy child) = false ∧
    collision (.attach root child) (.detach child) = true ∧
    collision (.attach root child) (.attach child root) = true ∧
    collision (.spawn child (some root) (fun _ => none)) (.destroy root) = true := by decide

-- Three identities: the new entity is none of the ones other commands name.
theorem spawnCases :
    let issue := conflict (E := Fin 3) (T := Unit) (F := Unit) (V := Unit) [()]
    issue (.spawn 2 none (fun _ => none)) (.destroy 0) = false ∧
    issue (.spawn 2 (some 1) (fun _ => none)) (.destroy 0) = true ∧
    issue (.spawn 2 (some 1) (fun _ => none)) (.attach 0 1) = false ∧
    issue (.spawn 2 (some 1) (fun _ => none)) (.detach 0) = false ∧
    issue (.spawn 2 (some 1) (fun _ => none)) (.spawn 1 none (fun _ => none)) = true := by decide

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

private theorem linkedBelow (w : World Entity Unit) (x y : Entity)
    (up : (w x).bind Prod.fst = some y) (live : (w y).isSome) : Below w y x :=
  .cons (c := y) ⟨up, live⟩ (.refl _)

-- Two opposite attachments: the first one wins, whatever the targets' selections are.
theorem attachmentsRace :
    attach (attach roots child root) root child ≠ attach (attach roots root child) child root := by
  have first (x y : Entity) (ne : x ≠ y) :
      attach (attach roots x y) y x = link roots x (some y) := by
    have safe := noParent y x ne.symm
    have made : attach roots x y = link roots x (some y) := by rw [attach, ite_eq_right safe]
    have cycle : Below (link roots x (some y)) y x := by
      apply linkedBelow <;> simp [link, Commands.modify, roots, ne.symm]
    rw [made, attach, ite_eq_left cycle]
  rw [first child root (by decide), first root child (by decide)]
  intro same
  have h := congrFun same root
  simp [link, Commands.modify, roots] at h

-- The attachment applies only when the child is detached first.
theorem attachDetachRace :
    attach (detach linked child) root child ≠ detach (attach linked root child) child := by
  have blocked : Below linked root child := linkedBelow linked child root rfl rfl
  have open' : ¬ Below (detach linked child) root child := by
    intro path
    cases path with
    | cons e _ => exact ((detachEdge ..).mp e).1 rfl
  rw [attach, ite_eq_right open', attach, ite_eq_left blocked]
  intro same
  have h := congrFun same root
  simp [link, detach, Commands.modify, linked] at h

-- Entity 1 already stores the dead identity 2.
def stale : World (Fin 3) Unit := fun x =>
  if x = 0 then some (none, ()) else if x = 1 then some (some 2, ()) else none

-- Without freshness the new entity closes a path from 1 to 0, and the cycle check sees it.
theorem staleSpawnRace :
    ¬ Fresh stale 2 ∧
    attach (spawn stale 2 (some 0) ()) 0 1 ≠ spawn (attach stale 0 1) 2 (some 0) () := by
  refine ⟨fun fresh => fresh.2 1 rfl, fun same => ?_⟩
  have path : Below (spawn stale 2 (some 0) ()) 0 1 :=
    .cons (c := 2) ⟨rfl, rfl⟩ (.cons (c := 0) ⟨rfl, rfl⟩ (.refl _))
  have safe : ¬ Below stale 0 1 := by
    intro path
    cases path with
    | cons e _ =>
      have to : (2 : Fin 3) = _ := Option.some.inj e.1
      subst to
      exact absurd e.2 (by simp [stale])
  rw [attach, ite_eq_left path, attach, ite_eq_right safe] at same
  have h := congrFun same 0
  simp [spawn, link, Commands.modify, stale] at h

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
