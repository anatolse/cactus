import Cactus.Occurrences

namespace Cactus.Schedule.Occurrences

variable {H : Type} (graph : Graph H) (root : H → Prop)

-- Immediate runs of one activation. One immediate cause in the round decides the route.
inductive Fires : H → Nat → Nat → Prop where
  | dispatched {h} : root h → Fires h 0 0
  | event {h k r g} : Fires h r g → ⟨k, .event, false⟩ ∈ graph h → Fires k r (g + 1)
  | change {h k r g d i s} : Fires h r g → ⟨k, .lifecycle, d⟩ ∈ graph h →
      Fires i r s → ⟨k, .lifecycle, false⟩ ∈ graph i → Fires k (r + 1) 0

inductive Chain : H → Nat → Nat → Prop where
  | dispatched {h} : root h → Chain h 0 0
  | event {h k r g} : Chain h r g → ⟨k, .event, false⟩ ∈ graph h → Chain k r (g + 1)
  | change {h k r g} : Chain h r g → ⟨k, .lifecycle, false⟩ ∈ graph h → Chain k (r + 1) 0

theorem immediateChain {h : H} {r g : Nat} (run : Fires graph root h r g) :
    Chain graph root h r g := by
  induction run with
  | dispatched r => exact .dispatched r
  | event _ edge ih => exact .event ih edge
  | change _ _ _ cause _ ih => exact .change ih cause

-- A rank that grows along immediate edges exists because they form no cycle.
def Ranked (rank : H → Nat) : Prop :=
  ∀ h e, e ∈ graph h → e.delayed = false → rank h < rank e.consumer

theorem bounded {rank : H → Nat} (ranked : Ranked graph rank) {h : H} {r g : Nat}
    (run : Fires graph root h r g) : r + g ≤ rank h := by
  have path := immediateChain graph root run
  clear run
  induction path with
  | dispatched => exact Nat.zero_le _
  | event _ edge ih => have := ranked _ _ edge rfl; simp at this; omega
  | change _ edge ih => have := ranked _ _ edge rfl; simp at this; omega

def fits (rank : H → Nat) (r : Run H) : Bool :=
  match r.pos with
  | .now round generation => decide (round + generation ≤ rank r.handler)
  | .delayed => true

def nextBounded (rank : H → Nat) (r : Run H) : List (Run H) :=
  (next .merged graph r).filter (fits rank)

-- The producer runs at round `r0`, generation `g0`. Positions of `Run` count from there.
def Happens (r0 g0 : Nat) (x : Run H) : Prop :=
  match x.pos with
  | .now 0 g => Fires graph root x.handler r0 (g0 + g)
  | .now (r + 1) g => Fires graph root x.handler (r0 + r + 1) g
  | .delayed => True

inductive Actual (p : H) (r0 g0 : Nat) : Run H → Prop where
  | first {x} : x ∈ next .merged graph (start p) → Happens graph root r0 g0 x → Actual p r0 g0 x
  | more {x y} : Actual p r0 g0 x → y ∈ next .merged graph x → Happens graph root r0 g0 y →
      Actual p r0 g0 y

theorem happensFits {rank : H → Nat} (ranked : Ranked graph rank) {r0 g0 : Nat} {x : Run H}
    (real : Happens graph root r0 g0 x) : fits rank x = true := by
  obtain ⟨h, pos⟩ := x
  unfold Happens at real
  unfold fits
  cases pos with
  | delayed => rfl
  | now r g =>
    cases r with
    | zero =>
      have limit := bounded graph root ranked real
      simp only [decide_eq_true_eq] at limit ⊢
      omega
    | succ r =>
      have limit := bounded graph root ranked real
      simp only [decide_eq_true_eq] at limit ⊢
      omega

theorem missesNothing {rank : H → Nat} (ranked : Ranked graph rank) {p : H} {r0 g0 : Nat}
    {x : Run H} (real : Actual graph root p r0 g0 x) : Arrives (nextBounded graph rank) p x := by
  induction real with
  | first step ok => exact .first (List.mem_filter.mpr ⟨step, happensFits graph root ranked ok⟩)
  | more _ step ok ih =>
    exact .more ih (List.mem_filter.mpr ⟨step, happensFits graph root ranked ok⟩)

end Cactus.Schedule.Occurrences
