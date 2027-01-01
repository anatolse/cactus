namespace Cactus.PrefixFold

variable {A I S : Type}

/-- One walk over matches and items. The state is given to an item once every match it sees is added. -/
def walk (sees : A → I → Bool) (add : S → A → S) : S → List A → List I → List S
  | _, _, [] => []
  | s, [], _ :: items => s :: walk sees add s [] items
  | s, m :: ms, i :: items =>
    if sees m i then walk sees add (add s m) ms (i :: items)
    else s :: walk sees add s (m :: ms) items
termination_by _ ms items => ms.length + items.length

/-- What the rule asks for: one fold per item over the matches that it sees. -/
def asked (sees : A → I → Bool) (add : S → A → S) (s : S) (ms : List A) (i : I) : S :=
  (ms.filter fun m => sees m i).foldl add s

/-- An item that misses a match misses all later ones, and a later item sees all that an earlier one sees. -/
structure Aligned (sees : A → I → Bool) (ms : List A) (items : List I) : Prop where
  matchesEnd : ∀ i ∈ items, ms.Pairwise fun m later => sees m i = false → sees later i = false
  itemsGrow : ∀ m ∈ ms, items.Pairwise fun i later => sees m i = true → sees m later = true

theorem onePass (sees : A → I → Bool) (add : S → A → S) (s : S) (ms : List A) (items : List I)
    (aligned : Aligned sees ms items) :
    walk sees add s ms items = items.map (asked sees add s ms) := by
  fun_induction walk sees add s ms items with
  | case1 => rfl
  | case2 s i items ih =>
    have rest : Aligned sees [] items := ⟨fun _ _ => .nil, fun _ h => by simp at h⟩
    simp [ih rest, asked]
  | case3 s m ms i items seen ih =>
    have rest : Aligned sees ms (i :: items) :=
      ⟨fun j hj => (List.pairwise_cons.mp (aligned.matchesEnd j hj)).2,
        fun n hn => aligned.itemsGrow n (List.mem_cons_of_mem _ hn)⟩
    rw [ih rest]
    apply List.map_congr_left
    intro j hj
    have sj : sees m j = true := by
      rcases List.mem_cons.mp hj with rfl | h
      · exact seen
      · exact (List.pairwise_cons.mp (aligned.itemsGrow m (by simp))).1 j h seen
    simp [asked, sj]
  | case4 s m ms i items missed ih =>
    have missed : sees m i = false := by simpa using missed
    have rest : Aligned sees (m :: ms) items :=
      ⟨fun j hj => aligned.matchesEnd j (List.mem_cons_of_mem _ hj),
        fun n hn => (List.pairwise_cons.mp (aligned.itemsGrow n hn)).2⟩
    have none : (m :: ms).filter (fun n => sees n i) = [] := by
      apply List.filter_eq_nil_iff.mpr
      intro n hn
      rcases List.mem_cons.mp hn with rfl | h
      · simp [missed]
      · simp [(List.pairwise_cons.mp (aligned.matchesEnd i (by simp))).1 n h missed]
    simp [ih rest, asked, none]

/-- Folding with a filter that reads only the match is folding the filtered matches. -/
theorem filtered (keep : A → Bool) (sees : A → I → Bool) (add : S → A → S) (s : S) (ms : List A) (i : I) :
    asked sees add s (ms.filter keep) i =
      (ms.filter fun m => keep m && sees m i).foldl add s := by
  simp [asked, List.filter_filter, Bool.and_comm]

variable (birth : A → Nat) (born : I → Nat)

/-- Each item gets the fold over its older matches, for every step and every filter on the match. -/
theorem older (keep : A → Bool) (add : S → A → S) (s : S) {ms : List A} {items : List I}
    (sorted : ms.Pairwise fun a b => birth a < birth b)
    (ordered : items.Pairwise fun a b => born a ≤ born b) :
    walk (fun m i => decide (birth m < born i)) add s (ms.filter keep) items =
      items.map fun i => (ms.filter fun m => keep m && decide (birth m < born i)).foldl add s := by
  rw [onePass]
  · exact List.map_congr_left fun i _ => filtered keep _ add s ms i
  · refine ⟨fun i _ => (sorted.filter _).imp ?_, fun m _ => ordered.imp ?_⟩
    · intro a b lt miss; simp at miss ⊢; omega
    · intro a b le seen; simp at seen ⊢; omega

/-- From the newest to the oldest, each item gets the fold over its newer matches if the steps commute. -/
theorem newer (keep : A → Bool) (add : S → A → S) (commute : ∀ s a b, add (add s a) b = add (add s b) a)
    (s : S) {ms : List A} {items : List I}
    (sorted : ms.Pairwise fun a b => birth a < birth b)
    (ordered : items.Pairwise fun a b => born a ≤ born b) :
    walk (fun m i => decide (born i < birth m)) add s (ms.filter keep).reverse items.reverse =
      items.reverse.map fun i => (ms.filter fun m => keep m && decide (born i < birth m)).foldl add s := by
  rw [onePass]
  · apply List.map_congr_left
    intro i _
    rw [← filtered keep (fun m i => decide (born i < birth m)) add s ms i, asked, asked, List.filter_reverse]
    exact (List.reverse_perm _).foldl_eq' (fun a _ b _ z => commute z a b) s
  · refine ⟨fun i _ => ?_, fun m _ => ?_⟩
    · rw [List.pairwise_reverse]
      refine (sorted.filter _).imp ?_
      intro a b lt miss; simp at miss ⊢; omega
    · rw [List.pairwise_reverse]
      refine ordered.imp ?_
      intro a b le seen; simp at seen ⊢; omega

end Cactus.PrefixFold
