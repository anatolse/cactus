import Cactus.Access
import Cactus.Order

namespace Cactus.Schedule.Fields

inductive Mode where
  | idle | read | assign | general | accum | max | min | joinOr | joinAnd
  deriving DecidableEq

def Mode.writes (m : Mode) : Bool := m != .idle && m != .read

def Mode.reduces : Mode → Bool
  | .accum | .max | .min | .joinOr | .joinAnd => true
  | _ => false

def Mode.observes (m : Mode) : Bool := m == .read || m == .general

def Mode.finalize (m : Mode) (observed : Bool) : Mode :=
  if observed then (if m.writes then .general else .read) else m

-- A write is also in the scheduler's read set.
def feeds (a b : Mode) : Bool :=
  a.writes && b != .idle && !(a == b && b.reduces)

variable {K H V : Type}

abbrev Contract (K : Type) := K → Mode

def decidePair (keys : List K) (a b : Contract K) (priority : Option Bool) : Decision :=
  let ab := keys.any fun k => feeds (a k) (b k)
  let ba := keys.any fun k => feeds (b k) (a k)
  if !(ab || ba) then .free
  else match priority with
    | some true => .left
    | some false => .right
    | none => if ab == ba then .reject else if ab then .left else .right

structure Algebra (K V : Type) where
  op : K → Mode → V → V → V
  assoc : ∀ k m, m.reduces → ∀ x y z, op k m (op k m x y) z = op k m x (op k m y z)
  comm : ∀ k m, m.reduces → ∀ x y, op k m x y = op k m y x

structure Pass (K V : Type) where
  mode : Contract K
  operand : Store K V → K → V
  sound : ∀ s t, (∀ k, (mode k).observes → s k = t k) →
    ∀ k, (mode k).writes → operand s k = operand t k

variable (alg : Algebra K V)

def update (k : K) (m : Mode) (old arg : V) : V :=
  if m.writes then (if m.reduces then alg.op k m old arg else arg) else old

def run (p : Pass K V) (s : Store K V) (k : K) :=
  update alg k (p.mode k) (s k) (p.operand s k)

private theorem noFeed {keys : List K} {a b : Contract K} {priority : Option Bool}
    (ok : decidePair keys a b priority = .free) (k : K) (mem : k ∈ keys) :
    feeds (a k) (b k) = false ∧ feeds (b k) (a k) = false := by
  unfold decidePair at ok
  dsimp only at ok
  split at ok
  · rename_i empty
    simp only [Bool.not_eq_true', Bool.or_eq_false_iff, List.any_eq_false, Bool.not_eq_true] at empty
    exact ⟨empty.1 k mem, empty.2 k mem⟩
  · split at ok <;> simp_all [apply_ite (fun x => x = Decision.free)]

private theorem stable (p q : Pass K V) (s : Store K V)
    (safe : ∀ k, feeds (q.mode k) (p.mode k) = false) (k : K) :
    run alg p (run alg q s) k =
      update alg k (p.mode k) (run alg q s k) (p.operand s k) := by
  by_cases w : (p.mode k).writes
  · apply congrArg (update alg k (p.mode k) (run alg q s k))
    apply p.sound _ _ _ k w
    intro i reads
    have untouched : (q.mode i).writes = false := by
      have h := safe i
      cases hp : p.mode i <;> simp [hp, Mode.observes] at reads
      all_goals simpa [feeds, hp, Mode.reduces] using h
    simp [run, update, untouched]
  · simp [run, update, w]

-- A pass leaves alone what a pass without a conflict observes.
theorem keepsReads (keys : List K) (cover : ∀ k, k ∈ keys) {p q : Pass K V}
    (ok : decidePair keys p.mode q.mode none = .free) (s : Store K V) :
    (∀ k, (q.mode k).observes → run alg p s k = s k) ∧ ∀ k, (p.mode k).observes → run alg q s k = s k := by
  have quiet {a b : Mode} (safe : feeds a b = false) (reads : b.observes) : a.writes = false := by
    cases b <;> simp [Mode.observes] at reads
    all_goals simpa [feeds, Mode.reduces] using safe
  have safe := fun k => noFeed ok k (cover k)
  exact ⟨fun k h => by simp [run, update, quiet (safe k).1 h], fun k h => by simp [run, update, quiet (safe k).2 h]⟩

private theorem cell (k : K) (a b : Mode) (s x y : V)
    (ab : feeds a b = false) :
    update alg k b (update alg k a s x) y = update alg k a (update alg k b s y) x := by
  by_cases wa : a.writes
  · by_cases wb : b.writes
    · have active : b ≠ .idle := by intro h; simp [h, Mode.writes] at wb
      simp [feeds, wa, active] at ab
      obtain ⟨rfl, red⟩ := ab
      simp only [update, wa, red, ite_true]
      exact sharedJoin _ (alg.assoc k a red) (alg.comm k a red) s x y
    · simp [update, wb]
  · simp [update, wa]

theorem freeCommutes (keys : List K) (cover : ∀ k, k ∈ keys)
    (p q : Pass K V) (priority : Option Bool)
    (ok : decidePair keys p.mode q.mode priority = .free) (s : Store K V) :
    run alg q (run alg p s) = run alg p (run alg q s) := by
  have safe := fun k => noFeed ok k (cover k)
  funext k
  rw [stable alg q p s (fun i => (safe i).1), stable alg p q s (fun i => (safe i).2)]
  exact cell alg k _ _ _ _ _ (safe k).1

def check [DecidableEq H] (keys : List K) (members : List H) (contract : H → Contract K)
    (priority : H → H → Option Bool) (edge : H → H → Bool) : Bool :=
  checkOrder members (fun a b => decidePair keys (contract a) (contract b) (priority a b)) edge

theorem checkedSchedules [DecidableEq H] (keys : List K) (cover : ∀ k, k ∈ keys)
    (members : List H) (pass : H → Pass K V)
    (priority : H → H → Option Bool) (edge : H → H → Bool)
    (checked : check keys members (fun h => (pass h).mode) priority edge)
    (s : Store K V) :
    Legal ⟨members, fun a b => edge a b⟩ members ∧
    Independent ⟨members, fun a b => edge a b⟩ Eq
      (fun xs => xs.foldl (fun t h => run alg (pass h) t) s) := by
  obtain ⟨order, pairs⟩ := checkedOrder checked
  refine ⟨order, ?_⟩
  apply commutingFold
  intro a b pair t
  exact freeCommutes alg keys cover (pass a) (pass b) (priority a b) (pairs a b pair) t

end Cactus.Schedule.Fields
