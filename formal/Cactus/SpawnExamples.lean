import Cactus.SpawnOlder
import Cactus.DeterminismExamples

namespace Cactus.Schedule.Spawn.Examples

open Determinism

inductive Site where
  | coin | gem | child
  deriving DecidableEq

open Site

def pickup (s : Site) := s != child
def coins (s : Site) := s == coin

def issue (h : Bool) : List Site := if h then [gem] else [coin]

def plan (order : Option Bool) : Plan Bool :=
  let members := if order == some false then [true, false] else [false, true]
  ⟨members, fun a b => a != b && order == some b, fun _ => [], 0, []⟩

def winner (xs : List Site) := (first pickup xs).map fun s => if s == coin then 1 else 2

theorem unobserved : certify (plan none) [] issue = true := by decide
theorem oneDomain : certify (plan none) [coins] issue = true := by decide
theorem queryRejected : certify (plan none) [pickup] issue = false := by decide
theorem coinFirst : certify (plan (some true)) [pickup] issue = true := by decide
theorem gemFirst : certify (plan (some false)) [pickup] issue = true := by decide
theorem reusedSite : certify (plan none) [] (fun _ => [coin]) = false := by decide

/-- The left binding takes only coins and the right one only other pickups, yet `older` tells the orders apart. -/
theorem olderTwoTraits :
    let gems := fun s => s == gem
    crosses coins gems [coin] [gem] = true ∧
      older [coin, gem] coin gem = true ∧ older [gem, coin] coin gem = false := by decide

theorem olderOneSpawner : crosses coins coins [coin] [gem] = false := by decide

theorem counterexample :
    ¬ Independent (plan none).group Eq (fun xs => winner (sites (plan none) issue xs)) := by
  intro same
  have eq := same [false, true] [true, false]
    ⟨.refl _, by simp [Ordered, Plan.group, plan]⟩
    ⟨.swap _ _ _, by simp [Ordered, Plan.group, plan]⟩
  exact (by decide : (some 1 : Option Nat) ≠ some 2) eq

theorem queryResults :
    let result := fun xs : List Site => (winner xs, winner xs.reverse)
    result [coin, gem] = (some 1, some 2) ∧ result [gem, coin] = (some 2, some 1) := by decide

theorem orderedWinner (xs : List Bool) (legal : Legal (plan (some true)).group xs) :
    winner (sites (plan (some true)) issue xs) = some 1 := by
  have eq := (allocation _ _ coinFirst xs legal).2.2 pickup (by simp)
  unfold winner first
  rw [← eq]
  rfl

theorem ordinalsDiffer :
    ¬ ∀ i, i < [coin, gem].length → slot [coin, gem] [gem, coin] i = i := by
  exact mt ((preservesOrdinals (.swap gem coin []) (by decide)).mp) (by decide)

def family (h : Bool) : List Site := if h then [gem] else [coin, child]
def parent : Site → List (Unit ⊕ Site)
  | child => [.inr coin]
  | _ => [.inl ()]

theorem parentMoves :
    (resolve [coin, child, gem] (Sum.inr coin : Unit ⊕ Site)).map
      (rename [coin, child, gem] [gem, coin, child]) = some (.inr 1) := by decide

theorem familyRows (values : Site → Nat) :
    ((materialize values parent [coin, child, gem]).map
      (rekey [coin, child, gem] [gem, coin, child])).Perm
        (materialize values parent [gem, coin, child]) := by
  have ok : certify (plan none) [coins] family := by decide
  exact (checkedWorlds _ _ ok values parent [false, true] [true, false]
    ⟨.refl _, by simp [Ordered, Plan.group, plan]⟩
    ⟨.swap _ _ _, by simp [Ordered, Plan.group, plan]⟩).2.2.2

namespace Repeated

-- One handler creates a coin labeled by the event it received. False sends 1, true sends 2.
def spawner (kind : Nat) : List Nat := [kind]
def sent (sender : Bool) : List Nat := if sender then [2] else [1]
def coins (senders : List Bool) : List Nat := (senders.flatMap sent).flatMap spawner

def senders (ordered : Bool) : Dispatch Bool := ⟨[false, true], fun a b => ordered ∧ !a ∧ b⟩

theorem runsConflict : conflict [fun _ => true] (spawner 1) (spawner 2) = true := by decide

theorem oldest : (coins [false, true]).head? = some 1 ∧ (coins [true, false]).head? = some 2 := by
  decide

theorem counterexample : ¬ Independent (senders false) Eq fun xs => (coins xs).head? := by
  intro same
  have eq := same [false, true] [true, false]
    ⟨.refl _, by simp [Ordered, senders]⟩ ⟨.swap _ _ _, by simp [Ordered, senders]⟩
  exact (by decide : (some 1 : Option Nat) ≠ some 2) eq

theorem orderedSenders (xs : List Bool) (legal : Legal (senders true) xs) :
    (coins xs).head? = some 1 := by
  have agree : Independent (senders true) Eq fun xs => (coins xs).head? := by
    apply localToGlobal _ (same := Eq) ⟨Eq.refl, Eq.symm, Eq.trans⟩
    intro pre a b tail ok free
    have unique := ok.1.nodup_iff.mpr (by decide : [false, true].Nodup)
    cases a <;> cases b <;> simp_all [Unordered, senders]
  exact agree xs [false, true] legal ⟨.refl _, by simp [Ordered, senders]⟩

end Repeated

namespace Partners

-- Unit n owns bar n.
def owns (unit bar : Nat) : Bool := bar == unit

-- Units on the left stay visible although each bar has only one.
theorem leftUnits : pairs owns [1, 2] [1, 2] ≠ pairs owns [2, 1] [1, 2] := by decide
theorem rightUnits : pairs (fun bar unit => owns unit bar) [1, 2] [1, 2] =
    pairs (fun bar unit => owns unit bar) [1, 2] [2, 1] := by decide

end Partners

section Combined

open Determinism.Examples Job

def awards : Job → List Site
  | onRed => [coin]
  | onBlue => [gem]
  | _ => []

theorem eventsChecked : certify Determinism.Examples.plan [coins] awards = true := by decide

theorem eventsConflict : certify Determinism.Examples.plan [pickup] awards = false := by decide

noncomputable def combined := ops.product (passes [coins] awards)

theorem mixed (s : Determinism.Examples.World) :
    let start := (s, world [coins] [])
    let machine := scenario combined
    ∃ out, machine.Runs beginWork start out ∧
      (∀ other, machine.Runs beginWork start other → other = out) ∧
      ∀ path, path 0 = (beginWork, start) → machine.Follows path →
        ∃ n, path n = (Cactus.Activation.finished, out) :=
  (scenario combined).determinate delivery inv [red, blue, onRed, onBlue]
    (by intro h; cases h <;> simp) (scenarioValid combined (by decide)) _ _ (.inl rfl)

end Combined

end Cactus.Schedule.Spawn.Examples
