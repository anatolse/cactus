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

-- A defaults-only keep never changes a trait that is present.
theorem defaultsKept (d : α) (commands : List (Command α Key))
    (only : ∀ c ∈ commands, ∀ v w, c = .write v w → v = d) (w : World Key) :
    let s := commands.foldl (step fields) none
    s ≠ none → step fields s (.write d w) = s := by
  have holds : ∀ (cs : List (Command α Key)) (s : Slot α),
      (∀ c ∈ cs, ∀ v w, c = .write v w → v = d) → s = none ∨ s = some d →
      cs.foldl (step fields) s = none ∨ cs.foldl (step fields) s = some d := by
    intro cs
    induction cs with
    | nil => exact fun _ _ start => start
    | cons c cs ih =>
      intro s only start
      refine ih _ (fun c' h => only c' (List.mem_cons_of_mem _ h)) ?_
      cases c with
      | skip => exact start
      | remove => exact .inl rfl
      | write v w =>
        have eq := only _ List.mem_cons_self v w rfl
        subst eq
        cases ok : passes fields v w with
        | false => simpa [step, guarded, ok] using start
        | true => exact .inr (by simp [step, guarded, ok])
  intro s carried
  rcases holds commands none only (.inl rfl) with eq | eq
  · exact (carried eq).elim
  · simp [s, eq, step, guarded]

-- A value that passes now is the one its last run stored.
theorem quietCheck {v : α} {before now : World Key} (h : SettledRun fields v before now)
    (ok : passes fields v now = true) (s : Slot α) :
    step fields s (.write v before) = some v :=
  accepted fields s v before (laterSuccess fields h ok)

inductive Repeats : Command α Key → Command α Key → Prop where
  | write {v : α} {before after : World Key} :
      SettledRun fields v before after → Repeats (.write v before) (.write v after)
  | remove : Repeats .remove .remove
  | skip : Repeats .skip .skip

theorem repeated {previous next : Command α Key} (h : Repeats fields previous next)
    (s : Slot α) :
    step fields (step fields s previous) next = step fields s previous := by
  cases h with
  | write settled => exact skipSettled fields settled s
  | remove => rfl
  | skip => rfl

variable {Entity : Type}

def run (commands : Entity → Command α Key) (slots : Entity → Slot α) : Entity → Slot α :=
  fun e => step fields (slots e) (commands e)

def narrowed (evaluated : Entity → Bool) (commands : Entity → Command α Key) :
    Entity → Command α Key :=
  fun e => if evaluated e then commands e else .skip

theorem narrowedRun (evaluated : Entity → Bool) {previous next : Entity → Command α Key}
    (same : ∀ e, evaluated e = false → Repeats fields (previous e) (next e))
    (slots : Entity → Slot α) :
    run fields (narrowed evaluated next) (run fields previous slots) =
    run fields next (run fields previous slots) := by
  funext e
  cases chosen : evaluated e with
  | true => simp [run, narrowed, chosen]
  | false =>
    simpa [run, narrowed, chosen, step] using (repeated fields (same e chosen) (slots e)).symm

def project (lo hi x : Int) : Int := max lo (min x hi)

theorem projectBounds {lo hi : Int} (h : lo ≤ hi) (x : Int) :
    lo ≤ project lo hi x ∧ project lo hi x ≤ hi := by
  unfold project; omega

theorem projectInside {lo hi x : Int} (low : lo ≤ x) (high : x ≤ hi) : project lo hi x = x := by
  unfold project; omega

theorem projectTwice {lo hi : Int} (h : lo ≤ hi) (x : Int) :
    project lo hi (project lo hi x) = project lo hi x :=
  projectInside (projectBounds h x).1 (projectBounds h x).2

structure Clamped where
  lo : Int
  hi : Int
  x : Int

def Clamped.normal (v : Clamped) : Clamped := { v with x := project v.lo v.hi v.x }

-- The bounds cross exactly when this check fails. Its key is the value's own `hi`.
def crossing : Field Clamped Int := ⟨Clamped.lo, Clamped.hi⟩
def own (least : Int) : World Int := fun hi => .available ⟨least, hi + 1⟩

theorem crossingChecks (v : Clamped) (least : Int) (h : least ≤ v.lo) :
    passes [crossing] v (own least) = true ↔ v.lo ≤ v.hi := by
  simp [passes, crossing, own, Ref.admits]; omega

theorem keptInside (v : Clamped) (least : Int) (h : least ≤ v.lo)
    (ok : passes [crossing] v.normal (own least) = true) :
    step [crossing] none (.write v.normal (own least)) = some v.normal ∧
      v.lo ≤ v.normal.x ∧ v.normal.x ≤ v.hi :=
  ⟨accepted _ _ _ _ ok, projectBounds ((crossingChecks v.normal least h).mp ok) v.x⟩

end Cactus.Keep
