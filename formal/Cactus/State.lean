import Cactus.Slot

namespace Cactus.State

variable {Tag : Type} {Payload : Tag → Type}

abbrev Cell {Tag : Type} (Payload : Tag → Type) := Slot (Sigma Payload)

theorem uniqueVariant (s : Cell Payload) (present : s ≠ none) :
    ∃ tag, s.map Sigma.fst = some tag ∧ ∀ t, s.map Sigma.fst = some t → t = tag := by
  cases s with
  | none => contradiction
  | some v => exact ⟨v.fst, rfl, fun _ h => (Option.some.inj h).symm⟩

variable (final : Tag → Bool)

def locked (s : Cell Payload) : Bool := s.any (fun v => final v.fst)

def step (s next : Cell Payload) := if locked final s then s else next

def run (start : Cell Payload) (commands : List (Cell Payload)) :=
  commands.foldl (step final) start

-- An empty list gives skip, while remove gives replace none.
inductive Action {Tag : Type} (Payload : Tag → Type) where
  | skip
  | replace (value : Cell Payload)

open Action

def act (a : Action Payload) (s : Cell Payload) :=
  match a with
  | skip => s
  | replace v => step final s v

def compose (a b : Action Payload) : Action Payload :=
  match a, b with
  | skip, _ => b
  | _, skip => a
  | replace x, replace y => replace (step final x y)

theorem identity (a : Action Payload) :
    compose final skip a = a ∧ compose final a skip = a := by
  cases a <;> exact ⟨rfl, rfl⟩

theorem idempotent (a : Action Payload) : compose final a a = a := by
  cases a <;> simp [compose, step]

private theorem step_assoc (x y z : Cell Payload) :
    step final (step final x y) z = step final x (step final y z) := by
  cases h : locked final x <;> simp [step, h]

theorem associative (a b c : Action Payload) :
    compose final (compose final a b) c = compose final a (compose final b c) := by
  cases a <;> cases b <;> cases c <;> simp [compose, step_assoc]

theorem closure (a b : Action Payload) (s : Cell Payload) :
    act final b (act final a s) = act final (compose final a b) s := by
  cases a <;> cases b <;> simp [act, compose, step_assoc]

def summary (commands : List (Cell Payload)) : Action Payload :=
  match commands.find? (locked final) <|> commands.getLast? with
  | none => skip
  | some v => replace v

private theorem summary_cons (x : Cell Payload) (xs : List (Cell Payload)) :
    summary final (x :: xs) = compose final (replace x) (summary final xs) := by
  cases xs with
  | nil => cases hx : locked final x <;> simp [summary, hx, compose]
  | cons y ys =>
    cases hx : locked final x <;>
      cases h : (y :: ys).find? (locked final) <;>
      simp [summary, hx, h, compose, step, List.getLast?]

theorem normalForm (start : Cell Payload) (commands : List (Cell Payload)) :
    run final start commands = act final (summary final commands) start := by
  induction commands generalizing start with
  | nil => rfl
  | cons x xs ih =>
    rw [summary_cons, ← closure]
    exact ih (step final start x)

end Cactus.State
