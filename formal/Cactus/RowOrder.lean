import Cactus.Commands
import Cactus.Spawn

namespace Cactus.Schedule.RowOrder

variable {E V : Type}

abbrev Pair (E : Type) := E × E

structure Rows (E V : Type) where
  keys : List (Pair E)
  value : Pair E → Option V

def ends (alive : E → Bool) (p : Pair E) := alive p.1 && alive p.2

def retain (keep : Pair E → Bool) (s : Rows E V) : Rows E V :=
  ⟨s.keys.filter keep, fun p => if keep p then s.value p else none⟩

theorem removals (f g : Pair E → Bool) (s : Rows E V) :
    retain f (retain g s) = retain g (retain f s) := by
  simp only [retain, Rows.mk.injEq, List.filter_filter]
  constructor
  · simp [Bool.and_comm]
  · funext p
    cases f p <;> cases g p <;> rfl

abbrev dropEnds (alive : E → Bool) (s : Rows E V) := retain (ends alive) s

theorem dropUnique (alive : E → Bool) (s : Rows E V) (ok : s.keys.Nodup) :
    (dropEnds alive s).keys.Nodup := ok.filter _

variable [DecidableEq E]

def touch (k : Pair E) (xs : List (Pair E)) := if k ∈ xs then xs else xs ++ [k]

def put (k : Pair E) (v : V) (s : Rows E V) : Rows E V :=
  ⟨touch k s.keys, Commands.modify k (fun _ => some v) s.value⟩

def add (alive : E → Bool) (k : Pair E) (v : V) (s : Rows E V) :=
  if ends alive k then put k v s else s

theorem unique (k : Pair E) (v : V) (s : Rows E V) (ok : s.keys.Nodup) :
    (put k v s).keys.Nodup := by
  by_cases h : k ∈ s.keys <;> simp [put, touch, h, List.nodup_append, ok]
  grind

theorem contents {a b : Pair E} (ne : a ≠ b) (x y : V) (s : Rows E V) :
    (put b y (put a x s)).value = (put a x (put b y s)).value :=
  Commands.modifyCommutes a b (fun _ => some x) (fun _ => some y) (fun h => False.elim (ne h)) s.value

theorem order {a b : Pair E} (ne : a ≠ b) (xs : List (Pair E)) :
    touch b (touch a xs) = touch a (touch b xs) ∨
    (touch b (touch a xs) = xs ++ [a,b] ∧ touch a (touch b xs) = xs ++ [b,a]) := by
  by_cases ha : a ∈ xs <;> by_cases hb : b ∈ xs <;> simp [touch, ha, hb, ne, Ne.symm ne]

theorem updateExisting {a b : Pair E} (ne : a ≠ b) (x y : V) (s : Rows E V)
    (present : a ∈ s.keys) : put b y (put a x s) = put a x (put b y s) := by
  simp only [put, Rows.mk.injEq]
  refine ⟨?_, contents ne x y s⟩
  by_cases other : b ∈ s.keys <;> simp [touch, present, other]

theorem readers {a b : Pair E} (ne : a ≠ b) (xs : List (Pair E))
    (rs : Spawn.Readers (Pair E)) (safe : Spawn.conflict rs [a] [b] = false) :
    Spawn.Same rs (touch b (touch a xs)) (touch a (touch b xs)) := by
  rcases order ne xs with eq | ⟨ab, ba⟩
  · rw [eq]
    exact ⟨.refl _, fun _ _ => rfl⟩
  rw [ab, ba]
  refine ⟨List.Perm.append_left xs (.swap _ _ _), ?_⟩
  intro r hr
  have separate := List.any_eq_false.mp safe r hr
  cases ha : r a <;> cases hb : r b <;> simp [ha, hb] at separate ⊢

theorem eraseAdd (alive : E → Bool) (k : Pair E) (v : V) (s : Rows E V) :
    dropEnds alive (put k v s) = add alive k v (dropEnds alive s) := by
  cases h : ends alive k <;> simp only [add, h, Bool.false_eq_true, ite_false, ite_true,
    dropEnds, retain, put, Rows.mk.injEq] <;> constructor
  all_goals first
    | (funext i; by_cases same : i = k <;> simp [Commands.modify, same, h])
    | (by_cases present : k ∈ s.keys <;> simp [touch, present, h])

end Cactus.Schedule.RowOrder
