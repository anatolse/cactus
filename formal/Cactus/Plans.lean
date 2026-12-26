import Cactus.FieldConflicts

namespace Cactus.Schedule.Plans

open Fields

variable {H K V : Type} [DecidableEq H]

-- What the source requires of the handlers of one trigger.
structure Source (H K : Type) where
  required : List H
  orders : List (H × H)
  contract : H → Contract K

structure Plan (H : Type) where
  order : List H
  edges : List (H × H)

def Plan.edge (plan : Plan H) (a b : H) : Bool := plan.edges.contains (a, b)

def Plan.dispatch (plan : Plan H) (members : List H) : Dispatch H :=
  ⟨members, fun a b => plan.edge a b⟩

def grow (orders : List (H × H)) : Nat → List H → List H
  | 0, seen => seen
  | n + 1, seen =>
    grow orders n (seen ++ (orders.filter fun o => seen.contains o.1 && !seen.contains o.2).map (·.2))

def follows (orders : List (H × H)) (a b : H) : Bool :=
  (grow orders orders.length ((orders.filter (·.1 == a)).map (·.2))).contains b

def Source.direction (source : Source H K) (a b : H) : Option Bool :=
  if follows source.orders a b then some true
  else if follows source.orders b a then some false
  else none

def Source.decision (source : Source H K) (keys : List K) (a b : H) : Decision :=
  decidePair keys (source.contract a) (source.contract b) (source.direction a b)

def covers (source : Source H K) (plan : Plan H) : Bool :=
  decide (plan.order.Perm source.required)

def keepsOrders (source : Source H K) (plan : Plan H) : Bool :=
  source.orders.all fun (a, b) => plan.edge a b

def ordersConflicts (keys : List K) (source : Source H K) (plan : Plan H) : Bool :=
  check keys plan.order source.contract source.direction plan.edge

def accept (keys : List K) (source : Source H K) (plan : Plan H) : Bool :=
  covers source plan && keepsOrders source plan && ordersConflicts keys source plan

private theorem growSound {orders : List (H × H)} {a : H} (n : Nat) (seen : List H)
    (known : ∀ b ∈ seen, Relation.TransGen (fun x y => (x, y) ∈ orders) a b) :
    ∀ b ∈ grow orders n seen, Relation.TransGen (fun x y => (x, y) ∈ orders) a b := by
  induction n generalizing seen with
  | zero => exact known
  | succ n ih =>
    apply ih
    intro b mem
    rcases List.mem_append.mp mem with old | new
    · exact known b old
    · obtain ⟨⟨x, y⟩, found, rfl⟩ := List.mem_map.mp new
      obtain ⟨step, fresh⟩ := List.mem_filter.mp found
      simp only [Bool.and_eq_true, List.contains_iff_mem] at fresh
      exact .tail (known x fresh.1) step

-- A direction taken from the source always comes from a chain of its orderings.
theorem followsSound {orders : List (H × H)} {a b : H} (found : follows orders a b) :
    Relation.TransGen (fun x y => (x, y) ∈ orders) a b := by
  apply growSound _ _ _ b (List.contains_iff_mem.mp found)
  intro c mem
  obtain ⟨⟨x, y⟩, start, rfl⟩ := List.mem_map.mp mem
  obtain ⟨step, same⟩ := List.mem_filter.mp start
  have same : x = a := by simpa using same
  exact .single (same ▸ step)

variable {keys : List K} {source : Source H K} {plan : Plan H}

private theorem parts (ok : accept keys source plan) :
    plan.order.Perm source.required ∧ (∀ a b, (a, b) ∈ source.orders → plan.edge a b) ∧
    ordersConflicts keys source plan := by
  simp only [accept, Bool.and_eq_true] at ok
  refine ⟨of_decide_eq_true ok.1.1, ?_, ok.2⟩
  intro a b mem
  exact List.all_eq_true.mp ok.1.2 (a, b) mem

private theorem transport {members others xs : List H} (perm : members.Perm others)
    (legal : Legal (plan.dispatch members) xs) : Legal (plan.dispatch others) xs :=
  ⟨legal.1.trans perm, legal.2⟩

-- T1. The listed order holds each required handler once and respects its edges.
theorem coverage (ok : accept keys source plan) :
    Legal (plan.dispatch source.required) plan.order := by
  obtain ⟨perm, -, pairs⟩ := parts ok
  exact transport perm (checkedOrder pairs).1

-- T2. Every legal order keeps the orderings of the source.
theorem sourceOrder (ok : accept keys source plan) {a b : H} (mem : (a, b) ∈ source.orders)
    (ha : a ∈ source.required) (hb : b ∈ source.required) {xs : List H}
    (legal : Legal (plan.dispatch source.required) xs) : [a, b].Sublist xs := by
  obtain ⟨perm, orders, pairs⟩ := parts ok
  have edge := orders a b mem
  have ne : a ≠ b := by
    rintro rfl
    have self := List.all_eq_true.mp (List.all_eq_true.mp
      (Bool.and_eq_true _ _ |>.mp pairs).2 a (perm.mem_iff.mpr ha)) a (perm.mem_iff.mpr ha)
    simp [edge] at self
  obtain ⟨left, right, rfl⟩ := List.append_of_mem (legal.1.mem_iff.mpr ha)
  rcases List.mem_append.mp (legal.1.mem_iff.mpr hb) with before | after
  · have wrong := (List.pairwise_append.mp legal.2).2.2 b before a (by simp)
    exact absurd edge wrong.2
  · have later : b ∈ right := (List.mem_cons.mp after).resolve_left ne.symm
    exact ((List.singleton_sublist.mpr later).cons_cons a).trans (List.sublist_append_right left _)

-- T3. All legal orders of the required handlers give the same store.
theorem oneResult (alg : Algebra K V) (cover : ∀ k, k ∈ keys) (pass : H → Pass K V)
    (contracts : ∀ h, (pass h).mode = source.contract h) (ok : accept keys source plan)
    (s : Store K V) :
    Independent (plan.dispatch source.required) Eq
      (fun xs => xs.foldl (fun t h => run alg (pass h) t) s) := by
  obtain ⟨perm, -, pairs⟩ := parts ok
  have same : (fun h => (pass h).mode) = source.contract := funext contracts
  have all := (checkedSchedules alg keys cover plan.order pass source.direction plan.edge
    (same ▸ pairs) s).2
  exact fun xs ys hx hy => all xs ys (transport perm.symm hx) (transport perm.symm hy)

-- T4. The plan orders each conflict in the direction the source requires.
theorem direction (ok : accept keys source plan) {a b : H} (ne : a ≠ b)
    (ha : a ∈ source.required) (hb : b ∈ source.required)
    (first : source.decision keys a b = .left) : plan.edge a b := by
  obtain ⟨perm, -, pairs⟩ := parts ok
  have pair := List.all_eq_true.mp (List.all_eq_true.mp
    (Bool.and_eq_true _ _ |>.mp pairs).2 a (perm.mem_iff.mpr ha)) b (perm.mem_iff.mpr hb)
  simp only [Source.decision] at first
  simpa [ne, first, Decision.respected] using pair

end Cactus.Schedule.Plans
