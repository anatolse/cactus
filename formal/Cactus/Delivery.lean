namespace Cactus.Delivery

variable {H : Type} (edge : H → H → Prop)

inductive Reach : H → H → Prop where
  | refl (h : H) : Reach h h
  | cons {p c t : H} : edge p c → Reach c t → Reach p t

def Immediate (p c : H) := edge p c ∧ ¬ Reach edge c p

def Now (causes : List H) (c : H) :=
  ∃ p ∈ causes, Immediate edge p c

theorem orderIndependent {xs ys : List H} (perm : xs.Perm ys) (c : H) :
    Now edge xs c ↔ Now edge ys c := by
  simp only [Now, perm.mem_iff]

theorem selfDelayed (h : H) : ¬ Immediate edge h h :=
  fun link => link.2 (.refl h)

structure Ranking where
  height : H → Nat
  bound : Nat
  positive : ∀ h, 0 < height h
  bounded : ∀ h, height h ≤ bound
  drop : ∀ {p c}, Immediate edge p c → height c < height p

variable {edge}

theorem Ranking.acyclic (r : Ranking edge) :
    WellFounded (fun c p => Immediate edge p c) :=
  Subrelation.wf (fun h => r.drop h) (measure r.height).wf

private theorem strictCount (xs : List H) (small large : H → Bool)
    (sub : ∀ x, small x → large x) {p : H} (mem : p ∈ xs)
    (excluded : ¬ small p) (included : large p) :
    xs.countP small < xs.countP large := by
  obtain ⟨left, right, rfl⟩ := List.append_of_mem mem
  have mono (l : List H) : l.countP small ≤ l.countP large :=
    List.countP_mono_left fun x _ => sub x
  rw [List.countP_append, List.countP_append, List.countP_cons_of_neg excluded,
    List.countP_cons_of_pos included]
  exact Nat.add_lt_add_of_le_of_lt (mono left) (Nat.lt_succ_of_le (mono right))

open scoped Classical

-- On an immediate edge p → c, c can reach everything below it but cannot return to p.
noncomputable def finiteRanking (edge : H → H → Prop) (handlers : List H)
    (covers : ∀ h, h ∈ handlers) : Ranking edge where
  height p := handlers.countP fun x => decide (Reach edge p x)
  bound := handlers.length
  positive p := List.countP_pos_iff.mpr ⟨p, covers p, decide_eq_true (.refl p)⟩
  bounded _ := List.countP_le_length
  drop {p c} link := by
    apply strictCount _ _ _ _ (covers p)
    · simpa using link.2
    · exact decide_eq_true (.refl p)
    · intro x hx
      exact decide_eq_true (.cons link.1 (of_decide_eq_true hx))

end Cactus.Delivery
