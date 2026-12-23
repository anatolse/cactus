import Cactus.Order

namespace Cactus.Schedule.Occurrences

variable {H : Type}

inductive Position where
  | now (round generation : Nat)
  | delayed
  deriving DecidableEq

inductive Kind where
  | event | lifecycle
  deriving DecidableEq

def advance : Position → Kind → Bool → Position
  | .delayed, _, _ | _, _, true => .delayed
  | .now r g, .event, false => .now r (g + 1)
  | .now r _, .lifecycle, false => .now (r + 1) 0

structure Edge (H : Type) where
  consumer : H
  kind : Kind
  delayed : Bool

structure Run (H : Type) where
  handler : H
  pos : Position
  deriving DecidableEq

abbrev Graph (H : Type) := H → List (Edge H)

inductive Policy where
  | isolated | merged
  deriving DecidableEq

def routes (policy : Policy) (edge : Edge H) : List Bool :=
  if policy == .merged && edge.kind == .lifecycle && edge.delayed then
    [true, false]
  else [edge.delayed]

def next (policy : Policy) (graph : Graph H) (run : Run H) : List (Run H) :=
  (graph run.handler).flatMap fun e =>
    (routes policy e).map fun delay => ⟨e.consumer, advance run.pos e.kind delay⟩

-- The first touch orders a notification. All its causes decide the route.
theorem mergedRoute (graph : Graph H) (first : Run H) (consumer : H)
    (delay : Bool) (others : List Bool)
    (edge : ⟨consumer, .lifecycle, delay⟩ ∈ graph first.handler) :
    (⟨consumer, advance first.pos .lifecycle ((delay :: others).all id)⟩ : Run H) ∈
      next .merged graph first := by
  refine List.mem_flatMap.mpr ⟨_, edge, List.mem_map.mpr ⟨_, ?_, rfl⟩⟩
  cases delay <;> cases h : others.all id <;> simp [routes, h]

def start (producer : H) : Run H := ⟨producer, .now 0 0⟩

variable (follow : Run H → List (Run H))

-- A producer counts as a reached run only when a delivery leads back to it.
inductive Arrives (p : H) : Run H → Prop where
  | first {r} : r ∈ follow (start p) → Arrives p r
  | more {r s} : Arrives p r → s ∈ follow r → Arrives p s

theorem Arrives.mono {other : Run H → List (Run H)} (sub : ∀ r, follow r ⊆ other r)
    {p : H} {r : Run H} (path : Arrives follow p r) : Arrives other p r := by
  induction path with
  | first edge => exact .first (sub _ edge)
  | more _ edge ih => exact .more ih (sub _ edge)

theorem includesIsolated (graph : Graph H) (r : Run H) :
    next .isolated graph r ⊆ next .merged graph r := by
  intro s mem
  obtain ⟨e, he, step⟩ := List.mem_flatMap.mp mem
  obtain ⟨delay, timing, rfl⟩ := List.mem_map.mp step
  refine List.mem_flatMap.mpr ⟨e, he, List.mem_map.mpr ⟨delay, ?_, rfl⟩⟩
  simp [routes] at timing
  cases hk : e.kind <;> cases hd : e.delayed <;> simp [routes, hk, hd, timing]

variable [DecidableEq H]

def expand (p : H) : Nat → List (Run H)
  | 0 => (follow (start p)).eraseDups
  | n + 1 =>
    let seen := expand p n
    (seen ++ seen.flatMap follow).eraseDups

def closed (seen : List (Run H)) : Bool :=
  seen.all fun r => (follow r).all fun s => seen.contains s

theorem reached (p : H) (n : Nat) (r : Run H) (mem : r ∈ expand follow p n) :
    Arrives follow p r := by
  induction n generalizing r with
  | zero => exact .first (List.mem_eraseDups.mp mem)
  | succ n ih =>
    simp only [expand, List.mem_eraseDups, List.mem_append, List.mem_flatMap] at mem
    rcases mem with prev | ⟨u, prev, edge⟩
    · exact ih r prev
    · exact .more (ih u prev) edge

theorem exactClosure (p : H) (n : Nat)
    (done : closed follow (expand follow p n)) (r : Run H) :
    r ∈ expand follow p n ↔ Arrives follow p r := by
  refine ⟨reached follow p n r, ?_⟩
  intro path
  induction path with
  | first edge =>
    clear done
    induction n with
    | zero => exact List.mem_eraseDups.mpr edge
    | succ _ ih => exact List.mem_eraseDups.mpr (List.mem_append.mpr (.inl ih))
  | more _ edge ih =>
    have step := List.all_eq_true.mp (List.all_eq_true.mp done _ ih) _ edge
    simpa using step

variable (conflict : H → H → Bool)

def clash (a b : Run H) : Bool :=
  a.pos == b.pos && conflict a.handler b.handler

def Race (p q : H) : Prop :=
  ∃ a b, Arrives follow p a ∧ Arrives follow q b ∧ a.pos = b.pos ∧ conflict a.handler b.handler

omit [DecidableEq H] in
theorem preservesRaces (graph : Graph H) (p q : H)
    (race : Race (next .isolated graph) conflict p q) :
    Race (next .merged graph) conflict p q := by
  obtain ⟨a, b, ha, hb, eq, bad⟩ := race
  exact ⟨a, b, Arrives.mono _ (includesIsolated graph) ha,
    Arrives.mono _ (includesIsolated graph) hb, eq, bad⟩

-- An incomplete search cannot certify a free pair.
def detect (p q : H) (n : Nat) : Option Bool :=
  let left := expand follow p n
  let right := expand follow q n
  if closed follow left && closed follow right then
    some (left.any fun a => right.any (clash conflict a))
  else none

theorem detection (p q : H) (n : Nat) (answer : Bool)
    (ok : detect follow conflict p q n = some answer) :
    answer = true ↔ Race follow conflict p q := by
  unfold detect at ok
  dsimp only at ok
  split at ok
  · rename_i done
    obtain ⟨left, right⟩ := (Bool.and_eq_true ..).mp done
    cases ok
    simp only [List.any_eq_true, clash, Bool.and_eq_true, beq_iff_eq,
      exactClosure follow p n left, exactClosure follow q n right, Race]
    constructor
    · rintro ⟨a, ha, b, hb, eq, bad⟩
      exact ⟨a, b, ha, hb, eq, bad⟩
    · rintro ⟨a, b, ha, hb, eq, bad⟩
      exact ⟨a, ha, b, hb, eq, bad⟩
  · contradiction

def decision (p q : H) (n : Nat) (priority : Option Bool) : Decision :=
  match detect follow conflict p q n with
  | some race => decideConflict race priority
  | none => .reject

variable {J S : Type}

structure Layer (H J : Type) where
  pos : Position
  jobs : H → List J

def Covered (handler : J → H) (members : List H) (layer : Layer H J) : Prop :=
  ∀ p ∈ members, ∀ job ∈ layer.jobs p, Arrives follow p ⟨handler job, layer.pos⟩

def play (step : S → J → S) (order : List H) (s : S) (layer : Layer H J) : S :=
  order.foldl (fun w h => (layer.jobs h).foldl step w) s

theorem acrossLayers (d : Dispatch H) (n : Nat) (handler : J → H) (step : S → J → S)
    (commute : ∀ a b, conflict (handler a) (handler b) = false →
      ∀ s, step (step s a) b = step (step s b) a)
    (safe : ∀ p q, FreePair d p q → detect follow conflict p q n = some false)
    (layers : List (Layer H J)) (covered : ∀ l ∈ layers, Covered follow handler d.members l)
    (startState : S) :
    Independent d Eq (fun xs => layers.foldl (play step xs) startState) := by
  intro xs ys validX validY
  induction layers generalizing startState with
  | nil => rfl
  | cons l rest ih =>
    have here := covered l (by simp)
    have one : Independent d Eq (fun order => play step order startState l) := by
      apply commutingFold
      intro p q pair
      apply foldsCommute
      intro a ha b hb
      apply commute
      apply Bool.eq_false_iff.mpr
      intro bad
      have race : Race follow conflict p q :=
        ⟨_, _, here p pair.1 a ha, here q pair.2.1 b hb, rfl, bad⟩
      exact Bool.noConfusion ((detection follow conflict p q n false (safe p q pair)).mpr race)
    simp only [List.foldl_cons, one xs ys validX validY]
    exact ih (fun k hk => covered k (List.mem_cons_of_mem _ hk)) _

theorem checkedSchedules (members : List H) (n : Nat)
    (priority : H → H → Option Bool) (edge : H → H → Bool)
    (checked : checkOrder members (fun p q => decision follow conflict p q n (priority p q)) edge)
    (handler : J → H) (step : S → J → S)
    (commute : ∀ a b, conflict (handler a) (handler b) = false →
      ∀ s, step (step s a) b = step (step s b) a)
    (layers : List (Layer H J)) (covered : ∀ l ∈ layers, Covered follow handler members l)
    (startState : S) :
    Legal ⟨members, fun a b => edge a b⟩ members ∧
    Independent ⟨members, fun a b => edge a b⟩ Eq
      (fun xs => layers.foldl (play step xs) startState) := by
  obtain ⟨order, pairs⟩ := checkedOrder checked
  refine ⟨order, acrossLayers follow conflict _ n handler step commute ?_ layers covered startState⟩
  intro p q pair
  have ok := pairs p q pair
  unfold decision at ok
  split at ok
  · unfold decideConflict at ok
    split at ok
    · split at ok <;> contradiction
    · grind
  · contradiction

end Cactus.Schedule.Occurrences
