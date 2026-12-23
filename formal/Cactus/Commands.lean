import Cactus.Order
import Cactus.Slot

namespace Cactus.Schedule.Commands

variable {E T F V H : Type}

abbrev Record (F V : Type) := F → V
abbrev Traits (T F V : Type) := T → Slot (Record F V)
abbrev World (E T F V : Type) := E → Slot (Traits T F V)

inductive Edit (F V : Type) where
  | marker
  | add (value : Record F V)
  | remove
  | set (patch : F → Option V)

inductive Action (T F V : Type) where
  | spawn (initial : Traits T F V)
  | destroy
  | edit (trait : T) (change : Edit F V)

structure Command (E T F V : Type) where
  target : E
  action : Action T F V

def overlap (fields : List F) : Edit F V → Edit F V → Bool
  | .marker, .marker | .remove, .remove => false
  | .set p, .set q => fields.any fun f => (p f).isSome && (q f).isSome
  | _, _ => true

def conflict [DecidableEq T] (fields : List F) : Action T F V → Action T F V → Bool
  | .edit t a, .edit u b => t == u && overlap fields a b
  | _, _ => false

def decidePair [DecidableEq T] (fields : List F) (xs ys : List (Action T F V))
    (priority : Option Bool) : Decision :=
  decideBlocks (conflict fields) xs ys priority

def Action.spawns : Action T F V → Bool
  | .spawn _ => true
  | _ => false

variable [DecidableEq T] [Inhabited V]

def applyEdit : Edit F V → Slot (Record F V) → Slot (Record F V)
  | .marker, _ => some (fun _ => default)
  | .add value, _ => some value
  | .remove, _ => none
  | .set patch, current => current.map fun r f => (patch f).getD (r f)

def modify {K A : Type} [DecidableEq K] (key : K) (change : A → A)
    (s : K → A) (k : K) : A :=
  if k = key then change (s k) else s k

def applyAction : Action T F V → Slot (Traits T F V) → Slot (Traits T F V)
  | .spawn initial, _ => some initial
  | .destroy, _ => none
  | .edit t a, current => current.map (modify t (applyEdit a))

def commit [DecidableEq E] (w : World E T F V) (c : Command E T F V) :=
  modify c.target (applyAction c.action) w

theorem modifyCommutes {K A : Type} [DecidableEq K] (i j : K) (f g : A → A)
    (same : i = j → ∀ x, g (f x) = f (g x)) (s : K → A) :
    modify j g (modify i f s) = modify i f (modify j g s) := by
  funext k
  unfold modify
  by_cases hi : k = i <;> by_cases hj : k = j <;> grind

variable (fields : List F) (cover : ∀ f, f ∈ fields)

include cover

theorem editCommutes (a b : Edit F V) (ok : overlap fields a b = false)
    (s : Slot (Record F V)) :
    applyEdit b (applyEdit a s) = applyEdit a (applyEdit b s) := by
  cases a <;> cases b <;> simp [overlap, applyEdit] at ok ⊢
  case set.set p q =>
    cases s with
    | none => rfl
    | some r =>
      apply congrArg some
      funext f
      have disjoint := ok f (cover f)
      cases hp : p f <;> cases hq : q f <;> simp [hp, hq] at disjoint ⊢

theorem actionCommutes (a b : Action T F V)
    (oldA : a.spawns = false) (oldB : b.spawns = false)
    (ok : conflict fields a b = false) (s : Slot (Traits T F V)) :
    applyAction b (applyAction a s) = applyAction a (applyAction b s) := by
  cases a <;> cases b <;> simp [Action.spawns, applyAction] at oldA oldB ⊢
  case edit.edit t a u b =>
    cases s with
    | none => rfl
    | some r =>
      apply congrArg some
      apply modifyCommutes
      intro eq
      subst u
      exact editCommutes fields cover a b (by simpa [conflict] using ok)

-- Reserved spawn identities must be private to their issuing block.
def Compatible (a b : Command E T F V) : Prop :=
  a.target = b.target →
    a.action.spawns = false ∧ b.action.spawns = false ∧ conflict fields a.action b.action = false

variable [DecidableEq E]

theorem commute (a b : Command E T F V) (ok : Compatible fields a b) (w : World E T F V) :
    commit (commit w a) b = commit (commit w b) a := by
  apply modifyCommutes
  intro eq
  obtain ⟨ha, hb, free⟩ := ok eq
  exact actionCommutes fields cover _ _ ha hb free

def block (w : World E T F V) (xs : List (Command E T F V)) := xs.foldl commit w

theorem blocksCommute (xs ys : List (Command E T F V))
    (ok : ∀ a ∈ xs, ∀ b ∈ ys, Compatible fields a b) (w : World E T F V) :
    block (block w xs) ys = block (block w ys) xs :=
  foldsCommute commit xs ys (fun a ha b hb => commute fields cover a b (ok a ha b hb)) w

theorem independent (d : Dispatch H) (issue : H → List (Command E T F V))
    (safe : ∀ h k, FreePair d h k → ∀ a ∈ issue h, ∀ b ∈ issue k, Compatible fields a b)
    (w : World E T F V) :
    Independent d Eq (fun xs => xs.foldl (fun s h => block s (issue h)) w) :=
  commutingFold d _ w fun h k free => blocksCommute fields cover _ _ (safe h k free)

theorem checkedSchedules [DecidableEq H] (members : List H)
    (issue : H → List (Command E T F V)) (priority : H → H → Option Bool) (edge : H → H → Bool)
    (checked : checkOrder members (fun h k => decidePair fields
      ((issue h).map Command.action) ((issue k).map Command.action) (priority h k)) edge)
    (privateIds : ∀ h k, FreePair ⟨members, fun x y => edge x y⟩ h k →
      ∀ a ∈ issue h, ∀ b ∈ issue k, a.target = b.target →
        a.action.spawns = false ∧ b.action.spawns = false)
    (w : World E T F V) :
    Legal ⟨members, fun x y => edge x y⟩ members ∧
    Independent ⟨members, fun x y => edge x y⟩ Eq
      (fun xs => xs.foldl (fun s h => block s (issue h)) w) := by
  obtain ⟨order, pairs⟩ := checkedOrder checked
  refine ⟨order, independent fields cover _ _ ?_ w⟩
  intro h k free a ha b hb eq
  obtain ⟨na, nb⟩ := privateIds h k free a ha b hb eq
  refine ⟨na, nb, ?_⟩
  have ok := freeBlocks (pairs h k free)
  exact ok _ (List.mem_map_of_mem ha) _ (List.mem_map_of_mem hb)

end Cactus.Schedule.Commands
