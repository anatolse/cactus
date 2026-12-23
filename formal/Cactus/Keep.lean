import Cactus.Slot

namespace Cactus.Keep

structure Bounds where
  lo : Int
  hi : Int

inductive Ref where
  | pending
  | unavailable
  | available (bounds : Bounds)

abbrev World (Key : Type) := Key → Ref

structure Field (α Key : Type) where
  read : α → Int
  key : α → Key

inductive Command (α Key : Type) where
  | write (value : α) (world : World Key)
  | remove
  | skip

variable {α Key : Type}

def Ref.admits (x : Int) : Ref → Bool
  | .available b => decide (b.lo ≤ x ∧ x < b.hi)
  | _ => false

variable (fields : List (Field α Key))

def passes (v : α) (w : World Key) : Bool :=
  fields.all fun f => (w (f.key v)).admits (f.read v)

def guarded (v : α) (ok : Bool) (s : Slot α) := if ok then some v else s

def step (s : Slot α) : Command α Key → Slot α
  | .write v w => guarded v (passes fields v w) s
  | .remove => none
  | .skip => s

theorem failed (s : Slot α) (v : α) (w : World Key) (h : passes fields v w = false) :
    step fields s (.write v w) = s := by
  simp [step, guarded, h]

theorem accepted (s : Slot α) (v : α) (w : World Key) (h : passes fields v w = true) :
    step fields s (.write v w) = some v := by
  simp [step, guarded, h]

theorem unrestricted (s : Slot α) (v : α) (w : World Key) :
    step [] s (.write v w) = some v := by rfl

-- The history retains the world at each accepted write since the last removal.
abbrev History (α Key : Type) := List (α × World Key)

def record (history : History α Key) : Command α Key → History α Key
  | .write v w => if passes fields v w then (v, w) :: history else history
  | .remove => []
  | .skip => history

def Valid (s : Slot α) (history : History α Key) : Prop :=
  s = history.head?.map Prod.fst ∧ ∀ entry ∈ history, passes fields entry.1 entry.2 = true

theorem validStep {s : Slot α} {history : History α Key} (h : Valid fields s history)
    (c : Command α Key) : Valid fields (step fields s c) (record fields history c) := by
  cases c with
  | skip => exact h
  | remove => simp [Valid, step, record]
  | write v w =>
    cases ok : passes fields v w with
    | false => simpa [step, guarded, record, ok] using h
    | true =>
      simp [Valid, step, guarded, record, ok]
      exact fun a b => h.2 (a, b)

theorem validRun (commands : List (Command α Key)) {s : Slot α} {history : History α Key}
    (h : Valid fields s history) :
    Valid fields (commands.foldl (step fields) s) (commands.foldl (record fields) history) := by
  induction commands generalizing s history with
  | nil => exact h
  | cons c cs ih => exact ih (validStep fields h c)

namespace Ref

def resolve : Option Bounds → Ref
  | none => .unavailable
  | some b => .available b

def atKeep (spawnPos keepPos : Nat) (outcome : Option Bounds) :=
  if spawnPos < keepPos then resolve outcome else pending

theorem settledAtKeep (commit : Nat → Nat) (ordered : ∀ i j, i < j → commit i < commit j)
    {issue publish read keep : Nat} (issued : issue < publish)
    (published : publish ≤ read) (observed : read ≤ keep) (outcome : Option Bounds) :
    atKeep (commit issue) (commit keep) outcome ≠ pending := by
  have earlier := ordered issue keep (Nat.lt_of_lt_of_le issued (Nat.le_trans published observed))
  cases outcome <;> simp [atKeep, earlier, resolve]

inductive Evolves (start : Ref) : Ref → Prop where
  | refl : Evolves start start
  | spawn : Evolves start pending → (outcome : Option Bounds) → Evolves start (resolve outcome)
  | lose {b : Bounds} : Evolves start (.available b) → Evolves start unavailable

theorem stable {start stop : Ref} (settled : start ≠ pending) (h : Evolves start stop) :
    stop = start ∨ stop = unavailable := by
  induction h with
  | refl => exact .inl rfl
  | spawn _ _ ih =>
    rcases ih with eq | eq
    · exact (settled eq.symm).elim
    · contradiction
  | lose => exact .inr rfl

end Ref

def SettledRun (v : α) (before after : World Key) : Prop :=
  ∀ f ∈ fields, before (f.key v) ≠ .pending ∧ Ref.Evolves (before (f.key v)) (after (f.key v))

theorem laterSuccess {v : α} {before after : World Key} (h : SettledRun fields v before after)
    (ok : passes fields v after = true) : passes fields v before = true := by
  rw [passes, List.all_eq_true] at ok ⊢
  intro f hf
  have acceptedAfter := ok f hf
  obtain ⟨settled, steps⟩ := h f hf
  rcases Ref.stable settled steps with eq | eq
  · exact eq ▸ acceptedAfter
  · simp [eq, Ref.admits] at acceptedAfter

theorem skipIff (v : α) (p q : Bool) :
    (∀ s, guarded v q (guarded v p s) = guarded v p s) ↔ (q = true → p = true) := by
  constructor
  · intro same later
    have empty := same none
    cases p <;> simp [guarded, later] at empty ⊢
  · intro implies s
    cases later : q with
    | false => rfl
    | true => simp [guarded, implies later]

theorem skipSettled {v : α} {before after : World Key} (h : SettledRun fields v before after)
    (s : Slot α) :
    step fields (step fields s (.write v before)) (.write v after) =
    step fields s (.write v before) :=
  (skipIff v _ _).mpr (laterSuccess fields h) s

end Cactus.Keep
