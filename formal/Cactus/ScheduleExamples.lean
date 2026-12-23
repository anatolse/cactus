import Cactus.Access

namespace Cactus.Schedule.Examples

inductive Event where
  | hit | heal

open Event

def emitters : Dispatch Event := ⟨[hit, heal], fun _ _ => False⟩

def consume (_hp : Nat) : Event → Nat
  | hit => 0
  | heal => 10

def result (queue : List Event) := queue.foldl consume 5

theorem hitFirst : Legal emitters [hit, heal] :=
  ⟨.refl _, by simp [Ordered, emitters]⟩

theorem healFirst : Legal emitters [heal, hit] :=
  ⟨.swap _ _ _, by simp [Ordered, emitters]⟩

theorem queueConflict : ¬ Independent emitters Eq result := by
  intro same
  have equal := same _ _ hitFirst healFirst
  exact (by decide : (10 : Nat) ≠ 0) equal

def constrained : Dispatch Event := { emitters with before := fun a b => a = hit ∧ b = heal }

theorem reversedRejected : ¬ Legal constrained [heal, hit] := by
  simp [Legal, Ordered, constrained]

theorem duplicatedRejected : ¬ Legal emitters [hit, hit, heal] := by
  simp [Legal, Ordered]

theorem missingRejected : ¬ Legal emitters [hit] := by
  intro valid
  have := valid.1.length_eq
  simp [emitters] at this

theorem orderedResult : Independent constrained Eq result := by
  apply localToGlobal constrained (same := Eq) ⟨Eq.refl, Eq.symm, Eq.trans⟩
  intro _ a b _ _ free
  cases a <;> cases b <;> simp [Unordered, constrained] at free

inductive Pass where
  | burn | poison | flash

open Pass

def effects : Dispatch Pass := ⟨[burn, poison, flash], fun _ _ => False⟩

-- Quarter points keep the arithmetic in this example exact.
def applyEffect (s : Int × Bool) : Pass → Int × Bool
  | burn => (s.1 - 2, s.2)
  | poison => (s.1 - 1, s.2)
  | flash => (s.1, true)

theorem effectsLegal : Legal effects effects.members :=
  ⟨.refl _, by simp [Ordered, effects]⟩

theorem effectsIndependent (s : Int × Bool) :
    Independent effects Eq (fun xs => xs.foldl applyEffect s) := by
  apply commutingFold
  intro a b _ state
  cases a <;> cases b <;> simp [applyEffect] <;> omega

theorem allSix (xs : List Pass) (valid : Legal effects xs) :
    xs.foldl applyEffect (40, false) = (37, true) :=
  effectsIndependent (40, false) xs effects.members valid effectsLegal

def ticks : Nat → Int × Bool → Execution Pass (Int × Bool)
  | 0, s => .stop s
  | n + 1, s => .dispatch effects effects.members effectsLegal fun xs =>
      ticks n (xs.foldl applyEffect s)

theorem ticksCommute (n : Nat) (s : Int × Bool) : (ticks n s).Commutes Eq := by
  induction n generalizing s with
  | zero => exact True.intro
  | succ n ih =>
    rw [ticks, Execution.Commutes]
    refine ⟨?_, fun xs _ => ih _⟩
    intro pre a b tail ok free
    exact congrArg (fun t => (ticks n t).reference)
      (effectsIndependent s _ _ ok (swapLegal effects ok free))

theorem ticksUnique {n : Nat} {s x y : Int × Bool}
    (hx : (ticks n s).Produces x) (hy : (ticks n s).Produces y) : x = y :=
  Execution.determinate ⟨Eq.refl, Eq.symm, Eq.trans⟩ (ticksCommute n s) hx hy

def twoHandlers : Dispatch Bool := ⟨[false, true], fun _ _ => False⟩

def own (h : Bool) : Access Bool := ⟨fun _ => False, fun k => k = h⟩

def put (h : Bool) (s : Store Bool Nat) (k : Bool) := if k = h then 7 else s k

theorem separateWrites (start : Store Bool Nat) :
    Independent twoHandlers Eq (fun xs => xs.foldl (fun s h => put h s) start) := by
  apply separateSchedules twoHandlers own put start
  · intro h _
    constructor
    · intro s k outside
      exact ite_eq_right outside
    · intro s t _ k wk
      simp [put, show k = h from wk]
  · intro a b pair
    exact ⟨fun _ ka kb => pair.2.2.1 (Eq.trans (Eq.symm ka) kb),
      fun _ h => False.elim h, fun _ h => False.elim h⟩

def copyOrSet (s : Nat × Nat) (copy : Bool) :=
  if copy then (s.1, s.1) else (1, s.2)

theorem differentWritesStillRace :
    ¬ Independent twoHandlers Eq (fun xs => xs.foldl copyOrSet (0, 0)) := by
  intro same
  have eq := same [false, true] [true, false]
    ⟨.refl _, by simp [Ordered, twoHandlers]⟩ ⟨.swap _ _ _, by simp [Ordered, twoHandlers]⟩
  exact (by decide : (1, 1) ≠ ((1, 0) : Nat × Nat)) eq

def producers : Execution Event Nat :=
  .dispatch emitters [hit, heal] hitFirst fun xs => .stop (result xs)

theorem twoOutcomes :
    producers.Produces 10 ∧ producers.Produces 0 :=
  ⟨⟨[hit, heal], hitFirst, rfl⟩, ⟨[heal, hit], healFirst, rfl⟩⟩

theorem noLocalProof : ¬ producers.Commutes Eq := by
  intro commutes
  exact queueConflict (localToGlobal emitters ⟨Eq.refl, Eq.symm, Eq.trans⟩ commutes.1)

end Cactus.Schedule.Examples
