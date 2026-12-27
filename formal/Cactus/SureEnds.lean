import Cactus.RowOrder

namespace Cactus.Schedule.SureEnds

open RowOrder

variable {E V : Type} [DecidableEq E]

-- One relation whose two ends need one trait.
structure World (E V : Type) where
  live : E → Bool
  node : E → Bool
  rows : Rows E V

def carries (w : World E V) (e : E) := w.live e && w.node e

inductive Step (E V : Type) where
  | give (a : E)
  | take (a : E)
  | kill (a : E)
  | link (k : Pair E) (v : V)

open Step

def settle (w : World E V) : World E V := { w with rows := dropEnds (carries w) w.rows }

def run (w : World E V) : Step E V → World E V
  | give a => { w with node := fun e => if e = a ∧ w.live a then true else w.node e }
  | take a => settle { w with node := fun e => if e = a then false else w.node e }
  | kill a => settle { w with live := fun e => if e = a then false else w.live e }
  | link k v => { w with rows := add (carries w) k v w.rows }

def Sure (w : World E V) (e : E) : Prop := w.live e → w.node e

theorem sureStays {w : World E V} {e : E} (s : Step E V) (keeps : s ≠ take e)
    (sure : Sure w e) : Sure (run w s) e := by
  cases s with
  | give a => simp only [Sure, run] at *; grind
  | take a =>
    have ne : e ≠ a := fun h => keeps (by rw [h])
    simpa [Sure, run, settle, ne] using sure
  | kill a => simp only [Sure, run, settle] at *; grind
  | link => exact sure

theorem sureFold {e : E} (steps : List (Step E V)) (keeps : take e ∉ steps) {w : World E V}
    (sure : Sure w e) : Sure (steps.foldl run w) e := by
  induction steps generalizing w with
  | nil => exact sure
  | cons s rest ih =>
    simp only [List.mem_cons, not_or] at keeps
    exact ih keeps.2 (sureStays s (Ne.symm keeps.1) sure)

private theorem addSame {f g : E → Bool} {k : Pair E} (same : ends f k = ends g k) {v : V}
    {s : Rows E V} : add f k v s = add g k v s := by
  unfold add
  rw [same]

theorem giveLink {w : World E V} {k : Pair E} (left : Sure w k.1) (right : Sure w k.2)
    (a : E) (v : V) : run (run w (give a)) (link k v) = run (run w (link k v)) (give a) := by
  have same : ends (carries (run w (give a))) k = ends (carries w) k := by
    simp only [ends, carries, run, Sure] at *
    grind
  change ({ run w (give a) with rows := add (carries (run w (give a))) k v w.rows } : World E V) = _
  rw [addSame same]
  rfl

-- The pair may stand anywhere in the commit.
theorem anyPosition {w : World E V} {k : Pair E} (left : Sure w k.1) (right : Sure w k.2)
    (a : E) (v : V) (pre post : List (Step E V))
    (keepsLeft : take k.1 ∉ pre) (keepsRight : take k.2 ∉ pre) :
    (pre ++ give a :: link k v :: post).foldl run w =
      (pre ++ link k v :: give a :: post).foldl run w := by
  simp only [List.foldl_append, List.foldl_cons]
  rw [giveLink (sureFold pre keepsLeft left) (sureFold pre keepsRight right)]

private theorem settleAdd {old new : E → Bool} (less : ∀ e, new e → old e) (k : Pair E) (v : V)
    (s : Rows E V) : dropEnds new (add old k v s) = add new k v (dropEnds new s) := by
  cases h : ends old k with
  | true => simpa [add, h] using eraseAdd new k v s
  | false =>
    have gone : ends new k = false := by
      simp only [ends] at *
      grind
    simp [add, h, gone]

theorem loseTrait (w : World E V) (a : E) (k : Pair E) (v : V) :
    run (run w (link k v)) (take a) = run (run w (take a)) (link k v) := by
  simp only [run, settle, World.mk.injEq, true_and]
  apply settleAdd
  simp only [carries]
  grind

theorem loseLife (w : World E V) (a : E) (k : Pair E) (v : V) :
    run (run w (link k v)) (kill a) = run (run w (kill a)) (link k v) := by
  simp only [run, settle, World.mk.injEq, true_and]
  apply settleAdd
  simp only [carries]
  grind

namespace Examples

def full : World Bool Nat := ⟨fun _ => true, fun _ => true, ⟨[], fun _ => none⟩⟩

def result (steps : List (Step Bool Nat)) := (steps.foldl run full).rows.keys

-- The last two commands would commute at the start of the commit.
theorem thirdCommand :
    result [take true, give true, link (true, false) 0] = [(true, false)] ∧
    result [take true, link (true, false) 0, give true] = [] ∧
    result [give true, link (true, false) 0] = result [link (true, false) 0, give true] := by decide

theorem oldRow :
    result [link (true, false) 1, link (false, false) 2, link (true, false) 3, take true] =
      [(false, false)] ∧
    result [link (true, false) 1, link (false, false) 2, take true, link (true, false) 3] =
      [(false, false)] := by decide

end Examples
end Cactus.Schedule.SureEnds
