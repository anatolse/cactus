import Cactus.Occurrences
import Cactus.MergedRoutes

namespace Cactus.Schedule.Occurrences.Examples

inductive Job where
  | left | right | relay | assign
  deriving DecidableEq

open Job

def writes (a b : Job) := a == assign && b == assign

def chain (kind : Kind) : Graph Job
  | left => [⟨assign, kind, false⟩]
  | right => [⟨relay, .event, false⟩]
  | relay => [⟨assign, kind, false⟩]
  | assign => []

theorem incomplete :
    detect (next .isolated (chain .lifecycle)) writes left right 0 = none := by decide

theorem separateGenerations :
    detect (next .isolated (chain .event)) writes left right 1 = some false := by decide

theorem sameCommit :
    detect (next .isolated (chain .lifecycle)) writes left right 1 = some true := by decide

def cycle : Graph Job
  | assign => [⟨assign, .event, true⟩]
  | j => chain .event j

theorem delayedRace :
    detect (next .isolated cycle) writes left right 2 = some true := by decide

theorem commutingConsumer :
    detect (next .isolated cycle) (fun _ _ => false) left right 2 = some false := by decide

theorem incompleteRejected :
    decision (next .isolated (chain .lifecycle)) writes left right 0 none = .reject := by decide

def lifecycleLoop : Graph Job
  | assign => [⟨assign, .lifecycle, true⟩]
  | j => chain .lifecycle j

theorem widenedLoopUnresolved :
    detect (next .merged lifecycleLoop) writes left right 3 = none := by decide

def loopRank : Job → Nat
  | left | right => 0
  | relay => 1
  | assign => 2

-- The same loop, with positions bounded by the immediate edges.
theorem widenedLoopEnds :
    detect (nextBounded lifecycleLoop loopRank) writes left right 5 = some true := by decide

theorem loopRanked : Ranked lifecycleLoop loopRank := by
  intro h e mem now
  cases h <;> simp [lifecycleLoop, chain] at mem <;> subst mem <;> simp_all [loopRank]

namespace Merged

inductive Handler where
  | loop | paint | other | onMark | onBlue
  deriving DecidableEq

open Handler

def graph : Graph Handler
  | loop => [⟨onMark, .lifecycle, true⟩]
  | paint => [⟨onBlue, .lifecycle, false⟩]
  | other => [⟨onMark, .lifecycle, false⟩]
  | onMark => [⟨loop, .event, true⟩, ⟨paint, .event, false⟩]
  | onBlue => []

def observing (h : Handler) := h == onMark || h == onBlue
def conflict (a b : Handler) := observing a && observing b

theorem missed :
    detect (next .isolated graph) conflict loop paint 4 = some false := by decide

theorem caught :
    detect (next .merged graph) conflict loop paint 4 = some true := by decide

def rank : Handler → Nat
  | loop | other => 0
  | onMark => 1
  | paint => 2
  | onBlue => 3

theorem ranked : Ranked graph rank := by
  intro h e mem now
  cases h <;> simp [graph] at mem <;> grind [rank]

theorem caughtBounded :
    detect (nextBounded graph rank) conflict loop paint 4 = some true := by decide

theorem noIsolatedRace : ¬ Race (next .isolated graph) conflict loop paint := by
  intro race
  exact Bool.noConfusion ((detection _ _ _ _ _ _ missed).mpr race)

theorem mergedRace : Race (next .merged graph) conflict loop paint :=
  (detection _ _ _ _ _ _ caught).mp rfl

-- Each marker starts absent. Keep one notification at its first touch.
def notifications (producers : List Handler) : List Handler :=
  let edges := producers.flatMap graph
  let consumers := (edges.map Edge.consumer).eraseDups
  consumers.filter fun h => edges.any fun e => e.consumer == h && !e.delayed

def observe (xs : List Handler) : Nat :=
  (notifications (xs ++ [other])).foldl (fun last h =>
    if h == onMark then 1 else if h == onBlue then 2 else last) 0

def pulse : Dispatch Handler := ⟨[loop, paint], fun _ _ => False⟩

def check (policy : Policy) (priority : Handler → Handler → Option Bool)
    (edge : Handler → Handler → Bool) :=
  checkOrder pulse.members (fun a b => decision (next policy graph) conflict a b 4 (priority a b)) edge

def loopFirst (a _ : Handler) := some (a == loop)
def ordered (a b : Handler) := a == loop && b == paint

theorem originalAccepted :
    check .isolated (fun _ _ => none) (fun _ _ => false) = true := by decide

theorem mergedRejected :
    check .merged (fun _ _ => none) (fun _ _ => false) = false := by decide

theorem edgeRequired : check .merged loopFirst (fun _ _ => false) = false := by decide
theorem orderedAccepted : check .merged loopFirst ordered = true := by decide

theorem firstTouch :
    notifications [loop, paint, other] = [onMark, onBlue] ∧
    notifications [paint, loop, other] = [onBlue, onMark] := by decide

theorem outcomes : observe [loop, paint] = 2 ∧ observe [paint, loop] = 1 := by decide

theorem counterexample : ¬ Independent pulse Eq observe := by
  intro same
  have eq := same [loop, paint] [paint, loop]
    ⟨.refl _, by simp [Ordered, pulse]⟩ ⟨.swap _ _ _, by simp [Ordered, pulse]⟩
  exact (by decide : (2 : Nat) ≠ 1) (outcomes.1.symm.trans (eq.trans outcomes.2))

theorem explicitResult (xs : List Handler)
    (valid : Legal ⟨pulse.members, fun a b => ordered a b⟩ xs) : observe xs = 2 := by
  have agree : Independent ⟨pulse.members, fun a b => ordered a b⟩ Eq observe := by
    apply localToGlobal _ (same := Eq) ⟨Eq.refl, Eq.symm, Eq.trans⟩
    intro pre a b tail ok free
    have ha := ok.1.mem_iff.mp (show a ∈ pre ++ a :: b :: tail by simp)
    have hb := ok.1.mem_iff.mp (show b ∈ pre ++ a :: b :: tail by simp)
    simp [pulse] at ha hb
    rcases ha with rfl | rfl <;> rcases hb with rfl | rfl <;> simp [Unordered, ordered] at free
  exact (agree xs _ valid (checkedOrder orderedAccepted).1).trans outcomes.1

end Merged
end Cactus.Schedule.Occurrences.Examples
