import Cactus.Footprint

namespace Cactus.Schedule.ConflictExamples

open Footprint

inductive Fact where
  | live | node | other | link | order | container | spot
  deriving DecidableEq

open Fact

def start : Store Fact Bool := fun k => k == live || k == container

def give (key : Fact) : Change Fact Bool :=
  ⟨[live], [key], fun w _ => if w live == some true then some true else none⟩

-- B is a fixed live Node. Link(A,B) is the only possible row.
def insert : Change Fact Bool :=
  ⟨[live, node], [link, order], fun w _ =>
    if w live == some true && w node == some true then some true else none⟩

def place : Change Fact Bool :=
  ⟨[live, container], [spot], fun w _ =>
    if w live == some true && w container == some true then some true else none⟩

def lose : Change Fact Bool := ⟨[], [container], fun _ _ => some false⟩

theorem endTrait :
    insert.run ((give node).run start) link = true ∧
    (give node).run (insert.run start) link = false ∧
    conflict (give node) insert = true ∧ conflict (give node) (give other) = false := by decide

theorem containerLoss :
    lose.run (place.run start) spot = true ∧ place.run (lose.run start) spot = false ∧
    conflict place lose = true := by decide

theorem failedGuardReadsOld :
    ¬ Respects (⟨fun k => k = live ∨ k = node, fun k => k = link ∨ k = order⟩ : Access Fact)
      insert.run := by
  intro h
  have wrong := h.depends start (fun k => k == link || start k)
    (by intro k hk; rcases hk with rfl | rfl <;> rfl) link (.inl rfl)
  exact Bool.noConfusion wrong

end Cactus.Schedule.ConflictExamples
