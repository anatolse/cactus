import Cactus.Spawn
import Cactus.Keep

namespace Cactus.Schedule.Spawn.Ranged

open Cactus.Keep

variable {A O V : Type} [DecidableEq A] {xs ys : List A}

def table {B : Type} (xs ys : List A) (move : V → B) (t : Id O → V) : Id O → B :=
  fun e => move (t (rename ys xs e))

-- The bounds move with their container, including a failed or stale container.
def relocate (xs ys : List A) (w : Keep.World (Id O)) := table xs ys id w

def command (xs ys : List A) (move : V → V) : Command V (Id O) → Command V (Id O)
  | .write v w => .write (move v) (relocate xs ys w)
  | .remove => .remove
  | .skip => .skip

structure Preserves (xs ys : List A) (fields : List (Field V (Id O))) (move : V → V) : Prop where
  read : ∀ f ∈ fields, ∀ v, f.read (move v) = f.read v
  key : ∀ f ∈ fields, ∀ v, f.key (move v) = rename xs ys (f.key v)

variable {fields : List (Field V (Id O))} {move : V → V}
    (perm : xs.Perm ys) (unique : xs.Nodup) (valid : Preserves xs ys fields move)
include perm unique valid

theorem sameCheck (v : V) (w : Keep.World (Id O)) :
    Keep.passes fields (move v) (relocate xs ys w) = Keep.passes fields v w := by
  apply Bool.eq_iff_iff.mpr
  simp only [Keep.passes, List.all_eq_true]
  apply forall_congr'
  intro f
  apply forall_congr'
  intro hf
  simp only [valid.read f hf, valid.key f hf, relocate, table, id_eq, inverse perm unique]

theorem sameStep (s : Slot V) (c : Command V (Id O)) :
    step fields (s.map move) (command xs ys move c) = (step fields s c).map move := by
  cases c with
  | skip | remove => rfl
  | write v w =>
    simp only [step, command, sameCheck perm unique valid, guarded]
    split <;> rfl

theorem sameRun (cs : Id O → Command V (Id O)) (s : Id O → Slot V) :
    run fields (table xs ys (command xs ys move) cs) (table xs ys (Option.map move) s) =
      table xs ys (Option.map move) (run fields cs s) := by
  funext e
  exact sameStep perm unique valid _ _

theorem sameNarrowed (mask : Id O → Bool) {previous next : Id O → Command V (Id O)}
    (repeatable : ∀ e, mask e = false → Repeats fields (previous e) (next e))
    (s : Id O → Slot V) :
    let translate := table xs ys (command xs ys move)
    run fields (narrowed (table xs ys id mask) (translate next))
        (run fields (translate previous) (table xs ys (Option.map move) s)) =
      table xs ys (Option.map move) (run fields next (run fields previous s)) := by
  have maskEq : narrowed (table xs ys id mask) (table xs ys (command xs ys move) next) =
      table xs ys (command xs ys move) (narrowed mask next) := by
    funext e
    by_cases chosen : mask (rename ys xs e) = true <;> simp [narrowed, table, chosen, command]
  dsimp only
  rw [maskEq, sameRun perm unique valid, sameRun perm unique valid,
      narrowedRun fields mask repeatable]

end Cactus.Schedule.Spawn.Ranged
