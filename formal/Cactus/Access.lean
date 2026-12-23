import Cactus.Schedule

namespace Cactus.Schedule

variable {Key Value H : Type}

structure Access (Key : Type) where
  reads : Key → Prop
  writes : Key → Prop

abbrev Store (Key Value : Type) := Key → Value

structure Respects (a : Access Key) (run : Store Key Value → Store Key Value) : Prop where
  unchanged : ∀ s k, ¬ a.writes k → run s k = s k
  depends : ∀ s t, (∀ k, a.reads k → s k = t k) → ∀ k, a.writes k → run s k = run t k

def Separate (a b : Access Key) :=
  (∀ k, a.writes k → ¬ b.writes k) ∧
  (∀ k, a.reads k → ¬ b.writes k) ∧
  (∀ k, b.reads k → ¬ a.writes k)

theorem separateCommute {a b : Access Key} {f g : Store Key Value → Store Key Value}
    (fa : Respects a f) (gb : Respects b g) (sep : Separate a b) (s : Store Key Value) :
    g (f s) = f (g s) := by
  funext k
  by_cases wa : a.writes k
  · rw [gb.unchanged (f s) k (sep.1 k wa)]
    exact fa.depends s (g s) (fun i hi => (gb.unchanged s i (sep.2.1 i hi)).symm) k wa
  rw [fa.unchanged (g s) k wa]
  by_cases wb : b.writes k
  · exact gb.depends (f s) s (fun i hi => fa.unchanged s i (sep.2.2 i hi)) k wb
  rw [gb.unchanged (f s) k wb, gb.unchanged s k wb, fa.unchanged s k wa]

theorem separateSchedules (d : Dispatch H) (access : H → Access Key)
    (run : H → Store Key Value → Store Key Value) (start : Store Key Value)
    (sound : ∀ h ∈ d.members, Respects (access h) (run h))
    (ordered : ∀ a b, FreePair d a b → Separate (access a) (access b)) :
    Independent d Eq (fun xs => xs.foldl (fun s h => run h s) start) :=
  commutingFold d _ start fun a b pair =>
    separateCommute (sound a pair.1) (sound b pair.2.1) (ordered a b pair)

theorem sharedJoin (op : Value → Value → Value)
    (assoc : ∀ x y z, op (op x y) z = op x (op y z))
    (comm : ∀ x y, op x y = op y x) (v a b : Value) :
    op (op v a) b = op (op v b) a := by
  rw [assoc, comm a b, ← assoc]

end Cactus.Schedule
