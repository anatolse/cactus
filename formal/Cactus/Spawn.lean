import Cactus.Determinism

namespace Cactus.Schedule.Spawn

open Determinism

variable {A H O S : Type}

-- A names creation sites including the invocation, local index and child path.
abbrev Readers (A : Type) := List (A → Bool)

def Same (readers : Readers A) (xs ys : List A) : Prop :=
  xs.Perm ys ∧ ∀ r ∈ readers, xs.filter r = ys.filter r

def views (readers : Readers A) : Setoid (List A) where
  r := Same readers
  iseqv :=
    ⟨fun _ => ⟨.refl _, fun _ _ => rfl⟩,
     fun p => ⟨p.1.symm, fun r hr => (p.2 r hr).symm⟩,
     fun p q => ⟨p.1.trans q.1, fun r hr => (p.2 r hr).trans (q.2 r hr)⟩⟩

abbrev World (readers : Readers A) := Quotient (views readers)

def world (readers : Readers A) (xs : List A) : World readers := Quotient.mk _ xs

variable {readers : Readers A} {xs ys : List A}

theorem worldEq : world readers xs = world readers ys ↔ Same readers xs ys :=
  ⟨Quotient.exact, fun p => Quotient.sound (s := views readers) p⟩

theorem fullOrder (all : (fun _ => true) ∈ readers) (eq : Same readers xs ys) : xs = ys := by
  have keep (l : List A) : l.filter (fun _ => true) = l := List.filter_eq_self.mpr fun _ _ => rfl
  simpa only [keep] using eq.2 _ all

theorem narrow (same : Same readers xs ys) {domain : A → Bool} (listed : domain ∈ readers)
    (actual : A → Bool) (covers : ∀ a ∈ xs, actual a → domain a) :
    xs.filter actual = ys.filter actual := by
  have reduce (zs : List A) (sub : zs ⊆ xs) :
      (zs.filter domain).filter actual = zs.filter actual := by
    rw [List.filter_filter]
    apply List.filter_congr
    intro a ha
    cases h : actual a with
    | false => rfl
    | true => simp [covers a (sub ha) h]
  rw [← reduce xs (fun _ h => h), same.2 domain listed]
  exact reduce ys (fun _ h => same.1.mem_iff.mpr h)

def append (w : World readers) (block : List A) : World readers :=
  Quotient.lift (fun xs => world readers (xs ++ block)) (by
    intro xs ys eq
    exact worldEq.mpr ⟨eq.1.append_right _, fun r hr => by simp [eq.2 r hr]⟩) w

def conflict (readers : Readers A) (left right : List A) : Bool :=
  readers.any fun r => left.any r && right.any r

theorem swap (left right : List A) (safe : conflict readers left right = false)
    (w : World readers) : append (append w left) right = append (append w right) left := by
  induction w using Quotient.inductionOn with
  | _ pre =>
    change world readers (pre ++ left ++ right) = world readers (pre ++ right ++ left)
    rw [worldEq, List.append_assoc, List.append_assoc]
    refine ⟨List.perm_append_comm.append_left pre, ?_⟩
    intro r hr
    have no := List.any_eq_false.mp safe r hr
    by_cases h : left.any r
    · have empty : right.filter r = [] :=
        List.filter_eq_nil_iff.mpr (List.any_eq_false.mp (by simpa [h] using no))
      simp [empty]
    · have empty : left.filter r = [] :=
        List.filter_eq_nil_iff.mpr (List.any_eq_false.mp (Bool.eq_false_iff.mpr h))
      simp [empty]

def passes (readers : Readers A) (issue : H → List A) : Passes H (World readers) where
  step w h := append w (issue h)
  conflict a b := conflict readers (issue a) (issue b)
  swap a b := swap (issue a) (issue b)

def first (r : A → Bool) (sites : List A) := (sites.filter r).head?

private theorem selected {r : A → Bool} (seen : xs.any r) :
    ∃ a ∈ xs, first r xs = some a := by
  obtain ⟨x, hx, rx⟩ := List.any_eq_true.mp seen
  have mem : x ∈ xs.filter r := List.mem_filter.mpr ⟨hx, rx⟩
  unfold first
  cases h : xs.filter r with
  | nil => simp [h] at mem
  | cons a tail =>
    exact ⟨a, (List.mem_filter.mp (by rw [h]; simp : a ∈ xs.filter r)).1, rfl⟩

theorem conflictIff (unique : (xs ++ ys).Nodup) :
    conflict readers xs ys = true ↔
      ∃ r ∈ readers, first r (xs ++ ys) ≠ first r (ys ++ xs) := by
  constructor
  · intro hit
    obtain ⟨r, hr, both⟩ := List.any_eq_true.mp hit
    obtain ⟨l, r'⟩ := Bool.and_eq_true _ _ |>.mp both
    obtain ⟨a, ha, left⟩ := selected l
    obtain ⟨b, hb, right⟩ := selected r'
    have ne := (List.nodup_append.mp unique).2.2 a ha b hb
    refine ⟨r, hr, ?_⟩
    unfold first at *
    simp [left, right, ne]
  · rintro ⟨r, hr, ne⟩
    cases h : conflict readers xs ys with
    | true => rfl
    | false =>
      have eq : Same readers (xs ++ ys) (ys ++ xs) := by
        have e := swap xs ys h (world readers [])
        exact worldEq.mp e
      exact (ne (congrArg List.head? (eq.2 r hr))).elim

theorem fold (readers : Readers A) (issue : H → List A) (order : List H) (pre : List A) :
    order.foldl (passes readers issue).step (world readers pre) =
      world readers (pre ++ order.flatMap issue) := by
  induction order generalizing pre with
  | nil => simp
  | cons h tail ih =>
    simp only [List.foldl_cons, List.flatMap_cons, ← List.append_assoc]
    exact ih (pre ++ issue h)

def sites (p : Plan H) (issue : H → List A) (order : List H) :=
  (order ++ p.layers.flatMap (fun l => order.flatMap l.jobs)).flatMap issue

theorem play (p : Plan H) (issue : H → List A) (order : List H) :
    p.play (passes readers issue) (world readers []) order = world readers (sites p issue order) := by
  have eq := fold readers issue (order ++ p.layers.flatMap (fun l => order.flatMap l.jobs)) []
  simp only [List.foldl_append, List.foldl_flatMap, List.nil_append] at eq
  exact eq

theorem checked [DecidableEq H] (p : Plan H) (issue : H → List A)
    (ok : p.check (passes readers issue)) :
    Independent p.group (Same readers) (sites p issue) := by
  intro a b ha hb
  have eq := (p.verified _ ok (world readers [])).2 _ _ ha hb
  simpa only [play, worldEq] using eq

theorem commutingReader (agree : Same readers xs ys) (step : S → A → S)
    (commute : ∀ a b s, step (step s a) b = step (step s b) a) (s : S) :
    xs.foldl step s = ys.foldl step s := by
  have perm := agree.1
  clear agree
  induction perm generalizing s with
  | nil => rfl
  | cons _ _ ih => exact ih _
  | swap => simp only [List.foldl_cons, commute]
  | trans _ _ left right => exact (left s).trans (right s)

section Allocation

variable [DecidableEq A]

-- Old includes stale handles. Fresh slots are disjoint from all of them.
abbrev Id (O : Type) := Sum O Nat

def slot (xs ys : List A) (i : Nat) : Nat :=
  if h : i < xs.length then ys.idxOf xs[i] else i

def rename (xs ys : List A) : Id O → Id O := Sum.map id (slot xs ys)

theorem fixesOld (x : O) : rename xs ys (.inl x) = .inl x := rfl

theorem fresh (perm : xs.Perm ys) {i : Nat} (hi : i < xs.length) :
    slot xs ys i < ys.length := by
  rw [slot, dite_eq_left hi]
  exact List.idxOf_lt_length_iff.mpr (perm.mem_iff.mp (List.getElem_mem hi))

theorem sameSite (perm : xs.Perm ys) {i : Nat} (hi : i < xs.length) :
    ys[slot xs ys i]'(fresh perm hi) = xs[i] := by
  simp only [slot, dite_eq_left hi]
  exact List.getElem_idxOf _

theorem inverse (perm : xs.Perm ys) (unique : xs.Nodup) (x : Id O) :
    rename ys xs (rename xs ys x) = x := by
  cases x with
  | inl => rfl
  | inr i =>
    change Sum.inr (slot ys xs (slot xs ys i)) = (Sum.inr i : Id O)
    by_cases hi : i < xs.length
    · rw [slot, dite_eq_left (fresh perm hi), sameSite perm hi, unique.idxOf_getElem]
    · have hy : ¬ i < ys.length := by rw [← perm.length_eq]; exact hi
      simp [slot, hi, hy]

theorem bijection (perm : xs.Perm ys) (unique : xs.Nodup) :
    (∀ x : Id O, rename ys xs (rename xs ys x) = x) ∧
    (∀ y : Id O, rename xs ys (rename ys xs y) = y) :=
  ⟨inverse perm unique, inverse perm.symm (perm.nodup_iff.mp unique)⟩

theorem equality (perm : xs.Perm ys) (unique : xs.Nodup) (x y : Id O) :
    rename xs ys x = rename xs ys y ↔ x = y := by
  refine ⟨fun eq => ?_, congrArg _⟩
  simpa only [inverse perm unique] using congrArg (rename ys xs) eq

theorem preservesOrdinals (perm : xs.Perm ys) (unique : xs.Nodup) :
    (∀ i, i < xs.length → slot xs ys i = i) ↔ xs = ys := by
  constructor
  · intro fixed
    apply List.ext_get perm.length_eq
    intro i hi hj
    have eq := sameSite perm hi
    simp only [fixed i hi] at eq
    exact eq.symm
  · rintro rfl i hi
    exact (dite_eq_left hi).trans (unique.idxOf_getElem i hi)

def resolve (xs : List A) : O ⊕ A → Option (Id O)
  | .inl old => some (.inl old)
  | .inr a => if a ∈ xs then some (.inr (xs.idxOf a)) else none

theorem distinct {a b : A} (ha : a ∈ xs) (hb : b ∈ xs) (ne : a ≠ b) :
    resolve xs (.inr a : O ⊕ A) ≠ resolve xs (.inr b) := by
  simp only [resolve, ha, hb, ite_true, ne_eq, Option.some.injEq, Sum.inr.injEq]
  intro eq
  have left := List.getElem_idxOf (List.idxOf_lt_length_iff.mpr ha)
  simp only [eq] at left
  exact ne (left.symm.trans (List.getElem_idxOf (List.idxOf_lt_length_iff.mpr hb)))

theorem transport (perm : xs.Perm ys) (link : O ⊕ A) :
    (resolve xs link).map (rename xs ys) = resolve ys link := by
  cases link with
  | inl => rfl
  | inr a =>
    by_cases h : a ∈ xs
    · have lt := List.idxOf_lt_length_iff.mpr h
      simp [resolve, h, perm.mem_iff.mp h, rename, slot, lt, List.getElem_idxOf]
    simp [resolve, h, mt perm.mem_iff.mpr h]

variable {V : Type}

structure Row (O V : Type) where
  entity : Id O
  data : V
  refs : List (Option (Id O))

def materialize (data : A → V) (refs : A → List (O ⊕ A)) (xs : List A) : List (Row O V) :=
  xs.map fun a => ⟨.inr (xs.idxOf a), data a, (refs a).map (resolve xs)⟩

def rekey (xs ys : List A) (r : Row O V) : Row O V :=
  ⟨rename xs ys r.entity, r.data, r.refs.map (Option.map (rename xs ys))⟩

theorem rows (perm : xs.Perm ys) (data : A → V) (refs : A → List (O ⊕ A)) :
    ((materialize data refs xs).map (rekey xs ys)).Perm (materialize data refs ys) := by
  unfold materialize
  rw [List.map_map]
  refine List.Perm.trans ?_ (perm.map _)
  apply List.Perm.of_eq
  apply List.map_congr_left
  intro a ha
  have lt := List.idxOf_lt_length_iff.mpr ha
  simp only [Function.comp_apply, rekey, List.map_map]
  congr 1
  · simp [rename, slot, lt, List.getElem_idxOf]
  exact List.map_congr_left fun link _ => transport perm link

def certify [DecidableEq H] (p : Plan H) (readers : Readers A) (issue : H → List A) :=
  p.check (passes readers issue) && decide (sites p issue p.members).Nodup

theorem allocation [DecidableEq H] (p : Plan H) (issue : H → List A)
    (ok : certify p readers issue) (order : List H) (legal : Legal p.group order) :
    (sites p issue order).Nodup ∧ Same readers (sites p issue p.members) (sites p issue order) := by
  obtain ⟨valid, unique⟩ := Bool.and_eq_true _ _ |>.mp ok
  have canonical := (p.verified _ valid (world readers [])).1
  have same := checked p issue valid _ _ canonical legal
  exact ⟨same.1.nodup_iff.mp (of_decide_eq_true unique), same⟩

theorem checkedWorlds [DecidableEq H] (p : Plan H) (issue : H → List A)
    (ok : certify p readers issue) (data : A → V) (refs : A → List (O ⊕ A))
    (left right : List H) (hl : Legal p.group left) (hr : Legal p.group right) :
    let a := sites p issue left
    let b := sites p issue right
    Same readers a b ∧
    (∀ x : Id O, rename b a (rename a b x) = x) ∧
    (∀ y : Id O, rename a b (rename b a y) = y) ∧
    ((materialize data refs a).map (rekey a b)).Perm (materialize data refs b) := by
  have unique := (allocation p issue ok left hl).1
  have valid := (Bool.and_eq_true _ _ |>.mp ok).1
  have same := checked p issue valid left right hl hr
  obtain ⟨forward, backward⟩ := bijection (O := O) same.1 unique
  exact ⟨same, forward, backward, rows same.1 data refs⟩

end Allocation

end Cactus.Schedule.Spawn
