import Cactus.Spawn

namespace Cactus.Schedule.Spawn

variable {A : Type} [DecidableEq A] {left right : List A}

def either (a b x : A) : Bool := x == a || x == b

/-- `a` was created before `b` in the list of creations. -/
def older (sites : List A) (a b : A) : Bool := a != b && first (either a b) sites == some a

/-- One binding meets one block and the other binding the other block. -/
def crosses (p q : A → Bool) (left right : List A) : Bool :=
  (left.any p && right.any q) || (right.any p && left.any q)

private theorem apart (unique : (left ++ right).Nodup) {a b : A} {p q : A → Bool} (pa : p a) (qb : q b)
    (free : crosses p q left right = false) : conflict [either a b] left right = false := by
  have disjoint := (List.nodup_append.mp unique).2.2
  apply Bool.eq_false_iff.mpr
  intro hit
  simp only [conflict, List.any_cons, List.any_nil, Bool.or_false, Bool.and_eq_true, List.any_eq_true,
    either, Bool.or_eq_true, beq_iff_eq] at hit
  obtain ⟨⟨x, hx, xe⟩, y, hy, ye⟩ := hit
  have no : ¬ crosses p q left right = true := by simp [free]
  apply no
  simp only [crosses, Bool.or_eq_true, Bool.and_eq_true, List.any_eq_true]
  rcases xe with rfl | rfl <;> rcases ye with rfl | rfl
  · exact (disjoint _ hx _ hy rfl).elim
  · exact .inl ⟨⟨_, hx, pa⟩, _, hy, qb⟩
  · exact .inr ⟨⟨_, hy, pa⟩, _, hx, qb⟩
  · exact (disjoint _ hx _ hy rfl).elim

/-- Swapping two blocks that no pair of bindings crosses keeps every result of `older`. -/
theorem olderStays (pre : List A) (unique : (left ++ right).Nodup) {a b : A} {p q : A → Bool}
    (pa : p a) (qb : q b) (free : crosses p q left right = false) :
    older (pre ++ left ++ right) a b = older (pre ++ right ++ left) a b := by
  have same := swap left right (apart unique pa qb free) (world [either a b] pre)
  have same := (worldEq.mp same).2 (either a b) (by simp)
  simp only [older, first, same]

private theorem firstOf {xs ys : List A} {a b : A} (ha : a ∈ xs) (hb : b ∉ xs) :
    first (either a b) (xs ++ ys) = some a := by
  unfold first
  rw [List.filter_append, List.head?_append]
  have all : ∀ x ∈ xs.filter (either a b), x = a := by
    intro x hx
    obtain ⟨mem, eq⟩ := List.mem_filter.mp hx
    simp only [either, Bool.or_eq_true, beq_iff_eq] at eq
    rcases eq with eq | eq
    · exact eq
    · exact (hb (eq ▸ mem)).elim
  have mem : a ∈ xs.filter (either a b) := List.mem_filter.mpr ⟨ha, by simp [either]⟩
  cases h : xs.filter (either a b) with
  | nil => simp [h] at mem
  | cons c tail => simp [all c (by simp [h])]

/-- `older` tells two blocks apart exactly when a pair of bindings crosses them. -/
theorem olderIff (unique : (left ++ right).Nodup) (p q : A → Bool) :
    crosses p q left right = true ↔
      ∃ a b, p a ∧ q b ∧ older (left ++ right) a b ≠ older (right ++ left) a b := by
  constructor
  · intro hit
    have disjoint := (List.nodup_append.mp unique).2.2
    simp only [crosses, Bool.or_eq_true, Bool.and_eq_true, List.any_eq_true] at hit
    rcases hit with ⟨⟨a, ha, pa⟩, b, hb, qb⟩ | ⟨⟨a, ha, pa⟩, b, hb, qb⟩
    · have ne := disjoint a ha b hb
      have one := firstOf (ys := right) ha (fun h => disjoint b h b hb rfl)
      have two := firstOf (ys := left) hb (fun h => disjoint a ha a h rfl)
      have flip : either b a = either a b := by funext x; simp [either, Bool.or_comm]
      rw [flip] at two
      exact ⟨a, b, pa, qb, by simp [older, one, two, ne, ne.symm]⟩
    · have ne := (disjoint b hb a ha).symm
      have one := firstOf (ys := left) ha (fun h => disjoint b hb b h rfl)
      have two := firstOf (ys := right) hb (fun h => disjoint a h a ha rfl)
      have flip : either b a = either a b := by funext x; simp [either, Bool.or_comm]
      rw [flip] at two
      exact ⟨a, b, pa, qb, by simp [older, one, two, ne, ne.symm]⟩
  · rintro ⟨a, b, pa, qb, ne⟩
    cases free : crosses p q left right with
    | true => rfl
    | false => exact (ne (by simpa using olderStays [] unique pa qb free)).elim

end Cactus.Schedule.Spawn
