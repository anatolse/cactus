import Cactus.Access
import Cactus.Hierarchy

namespace Cactus.Schedule.Footprint

variable {K V E : Type}

structure Change (K V : Type) where
  inputs : List K
  outputs : List K
  update : (K → Option V) → K → Option V

section
variable [DecidableEq K]

namespace Change

def access (c : Change K V) : Access K :=
  ⟨fun k => k ∈ c.inputs ∨ k ∈ c.outputs, fun k => k ∈ c.outputs⟩

def run (c : Change K V) (w : Store K V) : Store K V :=
  let view := fun k => if k ∈ c.inputs then some (w k) else none
  fun k => if k ∈ c.outputs then (c.update view k).getD (w k) else w k

theorem sound (c : Change K V) : Respects c.access c.run where
  unchanged w k h := by simp [run, show k ∉ c.outputs from h]
  depends w v agree k out := by
    have same : (fun i => if i ∈ c.inputs then some (w i) else none) =
        (fun i => if i ∈ c.inputs then some (v i) else none) := by
      funext i
      split
      · rename_i h
        rw [agree i (.inl h)]
      · rfl
    simp only [run, same, agree k (.inr out)]

end Change

def touches (a b : Change K V) : Bool :=
  a.outputs.any fun k => b.inputs.contains k || b.outputs.contains k

def conflict (a b : Change K V) := touches a b || touches b a

theorem commute (a b : Change K V) (safe : conflict a b = false) (w : Store K V) :
    b.run (a.run w) = a.run (b.run w) := by
  simp [conflict, touches] at safe
  apply separateCommute a.sound b.sound
  unfold Separate Change.access
  simp only
  grind

end

theorem ownRows {a b : Access K} {f g : Store K V → Store K V}
    (fa : Respects a f) (gb : Respects b g) (owner : K → E) (left right : E → Prop)
    (disjoint : ∀ e, left e → ¬ right e)
    (ownA : ∀ k, a.writes k → left (owner k)) (ownB : ∀ k, b.writes k → right (owner k))
    (readsA : ∀ k, a.reads k → ¬ b.writes k) (readsB : ∀ k, b.reads k → ¬ a.writes k)
    (w : Store K V) : g (f w) = f (g w) :=
  separateCommute fa gb ⟨fun k h t => disjoint _ (ownA k h) (ownB k t), readsA, readsB⟩ w

-- A conservative domain must also cover descendants reached after earlier commands.
theorem destroyFootprint {root : E} (domain : E → Prop)
    (cover : ∀ (w : Hierarchy.World E V) x, Hierarchy.Below w root x → domain x) :
    Respects (⟨fun _ => True, domain⟩ : Access E)
      (fun w : Hierarchy.World E V => Hierarchy.destroy w root) where
  unchanged w x outside := by
    have h : ¬ Hierarchy.Below w root x := fun hit => outside (cover w x hit)
    simp [Hierarchy.destroy, h]
  depends w v agree _ _ := by rw [show w = v from funext fun i => agree i trivial]

end Cactus.Schedule.Footprint
