import Cactus.Delivery

namespace Cactus.Activation

open Cactus.Delivery

variable {H : Type} (edge : H → H → Prop)

structure Work (H : Type) where
  ready : List H
  incoming : List H
  commands : List H
  keeps : Nat

def finished : Work H := ⟨[], [], [], 0⟩

-- Project each command to its producer and each delivery to its consumer.
def From (sources targets : List H) := ∀ c ∈ targets, Now edge sources c

theorem fromCauses {sources targets : List H}
    (routes : ∀ c ∈ targets, ∃ causes, causes ⊆ sources ∧ Now edge causes c) :
    From edge sources targets := by
  intro c hc
  obtain ⟨_, sub, p, mem, immediate⟩ := routes c hc
  exact ⟨p, sub mem, immediate⟩

inductive Step : Work H → Work H → Prop where
  | generation {jobs waiting commands emitted issued : List H} {k : Nat}
      (active : jobs ≠ [] ∨ waiting ≠ [])
      (deliveries : From edge jobs emitted) (writes : issued ⊆ jobs) :
      Step ⟨jobs, waiting, commands, k⟩ ⟨waiting ++ emitted, [], commands ++ issued, k⟩
  | commit {commands delivered kept : List H} {k : Nat}
      (active : commands ≠ [] ∨ k ≠ 0)
      (deliveries : From edge commands delivered) (keepOnly : k = 0 → kept = []) :
      Step ⟨[], [], commands, k⟩ ⟨delivered, [], kept, k - 1⟩

theorem terminal (s : Work H) : (¬ ∃ t, Step edge s t) ↔ s = finished := by
  constructor
  · rintro stuck
    obtain ⟨jobs, waiting, commands, k⟩ := s
    have noJobs : ¬ (jobs ≠ [] ∨ waiting ≠ []) := by
      intro active
      exact stuck ⟨_, .generation (emitted := []) (issued := []) active
        (by simp [From]) (by simp)⟩
    obtain ⟨rfl, rfl⟩ : jobs = [] ∧ waiting = [] := by simpa using noJobs
    have noCommands : ¬ (commands ≠ [] ∨ k ≠ 0) := by
      intro active
      exact stuck ⟨_, .commit (delivered := []) (kept := []) active
        (by simp [From]) (by simp)⟩
    obtain ⟨rfl, rfl⟩ : commands = [] ∧ k = 0 := by simpa using noCommands
    rfl
  · rintro rfl ⟨_, step⟩
    cases step with
    | generation active | commit active => simp at active

variable {edge} (r : Ranking edge)

def peak : List H → Nat
  | [] => 0
  | p :: ps => max (r.height p) (peak ps)

theorem peak_le {xs : List H} {n : Nat} :
    peak r xs ≤ n ↔ ∀ p ∈ xs, r.height p ≤ n := by
  induction xs with
  | nil => simp [peak]
  | cons x xs ih => simp [peak, Nat.max_le, ih]

theorem peak_bound (xs : List H) : peak r xs ≤ r.bound :=
  (peak_le r).mpr fun p _ => r.bounded p

private theorem peak_subset {xs ys : List H} (sub : xs ⊆ ys) : peak r xs ≤ peak r ys :=
  (peak_le r).mpr fun p hp => (peak_le r).mp (Nat.le_refl _) p (sub hp)

private theorem peak_pred {xs ys : List H} (next : From edge xs ys) :
    peak r ys ≤ peak r xs - 1 := by
  have upper := (peak_le r (xs := xs)).mp (Nat.le_refl _)
  apply (peak_le r).mpr
  intro c hc
  obtain ⟨producer, mem, link⟩ := next c hc
  exact Nat.le_sub_one_of_lt (Nat.lt_of_lt_of_le (r.drop link) (upper producer mem))

theorem peak_drop {xs ys : List H} (active : xs ≠ []) (next : From edge xs ys) :
    peak r ys < peak r xs := by
  obtain ⟨p, hp⟩ := List.exists_mem_of_ne_nil xs active
  have pos := Nat.lt_of_lt_of_le (r.positive p) ((peak_le r).mp (Nat.le_refl _) p hp)
  have := peak_pred r next
  omega

private theorem peak_append (xs ys : List H) :
    peak r (xs ++ ys) = max (peak r xs) (peak r ys) := by
  induction xs with
  | nil => simp [peak]
  | cons x xs ih => simp [peak, ih, Nat.max_assoc]

-- Incoming delays can start at any height, once after the initial dispatch.
def generations (s : Work H) :=
  if s.incoming.isEmpty then peak r s.ready else r.bound + 1

-- Each remaining keep depth may refill the command buffer at full height.
def rounds (s : Work H) :=
  if s.keeps = 0 then max (peak r s.commands) (max (peak r s.ready) (peak r s.incoming))
  else r.bound + s.keeps

theorem generationBound (s : Work H) : generations r s ≤ r.bound + 1 := by
  unfold generations
  split
  · exact Nat.le_succ_of_le (peak_bound r _)
  · exact Nat.le_refl _

theorem roundBound (s : Work H) : rounds r s ≤ r.bound + s.keeps := by
  unfold rounds
  split
  · have := peak_bound r s.commands
    have := peak_bound r s.ready
    have := peak_bound r s.incoming
    omega
  · exact Nat.le_refl _

def Work.commitCost (s : Work H) :=
  if s.ready.isEmpty && s.incoming.isEmpty then 1 else 0

theorem decreases {s t : Work H} (st : Step edge s t) :
    (s.commitCost = 1 ∧ rounds r t < rounds r s) ∨
    (s.commitCost = 0 ∧ rounds r t ≤ rounds r s ∧ generations r t < generations r s) := by
  cases st with
  | @generation jobs waiting commands emitted issued k active deliveries writes =>
    refine .inr ⟨?_, ?_, ?_⟩
    · rcases active with h | h <;> simp [Work.commitCost, h]
    · have sub := peak_subset r writes
      have le := peak_pred r deliveries
      simp only [rounds, peak_append, peak]
      split <;> omega
    · cases waiting with
      | nil =>
        have nonempty := active.resolve_right (by simp)
        simpa [generations] using peak_drop r nonempty deliveries
      | cons w ws =>
        exact Nat.lt_succ_of_le (peak_bound r _)
  | @commit commands delivered kept k active deliveries keepOnly =>
    refine .inl ⟨rfl, ?_⟩
    cases k with
    | zero =>
      have nonempty := active.resolve_right (by simp)
      simpa [rounds, peak, keepOnly rfl] using peak_drop r nonempty deliveries
    | succ k =>
      apply Nat.lt_of_le_of_lt (roundBound r _)
      simp [rounds]

theorem termination (ranking : Ranking edge) :
    WellFounded (fun t s => Step edge s t) := by
  let cost (s : Work H) := (rounds ranking s, generations ranking s)
  refine Subrelation.wf ?_ (InvImage.wf cost (Prod.lex Nat.lt_wfRel Nat.lt_wfRel).wf)
  intro t s st
  rcases decreases ranking st with ⟨_, lt⟩ | ⟨_, le, lt⟩
  · exact Prod.Lex.left _ _ lt
  · rcases Nat.lt_or_eq_of_le le with less | eq
    · exact Prod.Lex.left _ _ less
    · change Prod.Lex (· < ·) (· < ·) (rounds ranking t, _) (rounds ranking s, _)
      rw [eq]
      exact Prod.Lex.right _ lt

theorem finiteGraphTermination (edge : H → H → Prop) (handlers : List H)
    (covers : ∀ h, h ∈ handlers) : WellFounded (fun t s => Step edge s t) :=
  termination (finiteRanking edge handlers covers)

theorem eventuallyFinished (handlers : List H) (covers : ∀ h, h ∈ handlers)
    (run : Nat → Work H) (progress : ∀ i, run i ≠ finished → Step edge (run i) (run (i + 1))) :
    ∃ i, run i = finished := by
  have wf := finiteGraphTermination edge handlers covers
  suffices ∀ s, (∃ i, run i = s) → ∃ i, run i = finished from this _ ⟨0, rfl⟩
  intro s
  induction s using wf.induction with
  | h s ih =>
    rintro ⟨i, rfl⟩
    by_cases done : run i = finished
    · exact ⟨i, done⟩
    · exact ih _ (progress i done) ⟨i + 1, rfl⟩

inductive Trace (edge : H → H → Prop) : Work H → Nat → Nat → Work H → Prop where
  | nil (s) : Trace edge s 0 0 s
  | cons {s t u steps commits} : Step edge s t → Trace edge t steps commits u →
      Trace edge s (steps + 1) (commits + s.commitCost) u

private theorem traceCost {s t : Work H} {n k : Nat} (trace : Trace edge s n k t) :
    k + rounds r t ≤ rounds r s ∧ (k = 0 → n + generations r t ≤ generations r s) := by
  induction trace with
  | nil => simp
  | cons st _ ih =>
    rcases decreases r st with ⟨cost, lt⟩ | ⟨cost, le, lt⟩ <;> omega

theorem traceBounds (ranking : Ranking edge) {s t : Work H} {n k : Nat}
    (trace : Trace edge s n k t) :
    k ≤ ranking.bound + s.keeps ∧ (k = 0 → n ≤ ranking.bound + 1) := by
  have := traceCost ranking trace
  have := roundBound ranking s
  have := generationBound ranking s
  omega

end Cactus.Activation
