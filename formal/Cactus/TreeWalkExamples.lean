import Cactus.TreeWalk

namespace Cactus.TreeWalk

/-- A read of the target itself: one rule has no solution, another has many. -/
theorem ownRead :
    (¬ ∃ t : Unit → Nat, Solution (fun _ => 0) [fun e t _ => t e + 1] t) ∧
      ∀ t : Unit → Nat, Solution (fun _ => 0) [fun e t _ => t e] t := by
  refine ⟨fun ⟨t, s⟩ => ?_, fun t e => rfl⟩
  have := s ()
  simp [entry] at this

/-- The child `true` copies its parent `false`, and the parent is one more than its child. -/
def copyAndCount : Rule Bool Nat := fun e t _ => if e then t false else t true + 1

theorem bothDirections : ¬ ∃ t, Solution (fun _ => 0) [copyAndCount] t := by
  intro ⟨t, s⟩
  have child := s true
  have parent := s false
  simp [entry, copyAndCount] at child parent
  omega

/-- After a reparent: entity 0 is the child of the younger entity 1. -/
def moved : Nat → Option Nat := fun e => if e = 0 then some 1 else none

def depth : Rule Nat Nat := fun e t _ => match moved e with
  | some p => t p + 1
  | none => 7

theorem creationAfterReparent :
    [0, 1].foldl (visit [depth]) (fun _ => 0) 0 = 1 ∧
      [1, 0].foldl (visit [depth]) (fun _ => 0) 0 = 8 ∧
      ¬ Ordered (down moved) [0, 1] ∧ Ordered (down moved) [1, 0] := by
  refine ⟨by decide, by decide, ?_, ?_⟩ <;> simp [Ordered, down, moved]

/-- A chain 0 ← 1 ← 2. Rows fixed at the start see only the entries that exist then. -/
def chain : Nat → Option Nat := fun e => if e = 0 then none else some (e - 1)

def own : Rule Nat (Option Nat) := fun e t v => match chain e with
  | some p => (t p).map (· + 1)
  | none => v

theorem oneLevel :
    let start := fun e => if e = 0 then some 0 else none
    [0, 1, 2].map (fun e => own e start (start e)) = [some 0, some 1, none] ∧
      [0, 1, 2].map ([0, 1, 2].foldl (visit [own]) start) = [some 0, some 1, some 2] := by
  decide

end Cactus.TreeWalk
