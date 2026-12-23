import Cactus.Activation

namespace Cactus.Activation.Examples

open Cactus.Delivery

inductive Handler where
  | loop | react | other

open Handler

inductive Edge : Handler → Handler → Prop where
  | loopReact : Edge loop react
  | reactLoop : Edge react loop
  | otherReact : Edge other react

theorem loopDelayed : ¬ Immediate Edge loop react :=
  fun h => h.2 (.cons .reactLoop (.refl loop))

private theorem onlyOther {h t : Handler} (path : Reach Edge h t) (last : t = other) : h = other := by
  induction path with
  | refl => exact last
  | cons link _ ih =>
    have := ih last
    cases link <;> contradiction

theorem otherImmediate : Immediate Edge other react :=
  ⟨.otherReact, fun path => Handler.noConfusion (onlyOther path rfl)⟩

theorem loopFirst : Now Edge [loop, other] react :=
  ⟨other, by simp, otherImmediate⟩

theorem otherFirst : Now Edge [other, loop] react :=
  ⟨other, by simp, otherImmediate⟩

theorem onlyDelayed : ¬ Now Edge [loop, loop] react := by
  simp [Now, loopDelayed]

theorem finite : WellFounded (fun t s => Step Edge s t) :=
  finiteGraphTermination Edge [loop, react, other] (by intro h; cases h <;> simp)

private theorem consume : Step Edge ⟨[react], [], [], 0⟩ finished :=
  .generation (emitted := []) (issued := []) (by simp) (by simp [From]) (by simp)

theorem mergedChange :
    Trace Edge ⟨[loop, other], [], [], 0⟩ 3 1 finished := by
  have issue : Step Edge ⟨[loop, other], [], [], 0⟩ ⟨[], [], [loop, other], 0⟩ :=
    .generation (emitted := []) (issued := [loop, other]) (by simp) (by simp [From]) (by simp)
  have commit : Step Edge ⟨[], [], [loop, other], 0⟩ ⟨[react], [], [], 0⟩ :=
    .commit (by simp) (by simpa [From] using loopFirst) (by simp)
  exact .cons issue (.cons commit (.cons consume (.nil _)))

theorem incomingFirst (n : Nat) :
    Step Edge ⟨[other], [loop], [], 0⟩ ⟨loop :: List.replicate n react, [], [], 0⟩ := by
  refine .generation (emitted := List.replicate n react) (issued := []) (by simp) ?_ (by simp)
  intro c mem
  have : c = react := (List.mem_replicate.mp mem).2
  subst c
  exact ⟨other, by simp, otherImmediate⟩

theorem keepRefill :
    Trace Edge ⟨[], [], [], 1⟩ 4 3 finished := by
  have keep : Step Edge ⟨[], [], [], 1⟩ ⟨[], [], [other], 0⟩ :=
    .commit (by simp) (by simp [From]) (by simp)
  have deliver : Step Edge ⟨[], [], [other], 0⟩ ⟨[react], [], [], 0⟩ :=
    .commit (by simp) (by simp [From, Now, otherImmediate]) (by simp)
  have issue : Step Edge ⟨[react], [], [], 0⟩ ⟨[], [], [react], 0⟩ :=
    .generation (emitted := []) (issued := [react]) (by simp) (by simp [From]) (by simp)
  have drop : Step Edge ⟨[], [], [react], 0⟩ finished :=
    .commit (by simp) (by simp [From]) (by simp)
  exact .cons keep (.cons deliver (.cons issue (.cons drop (.nil _))))

def height : Ranking Edge where
  height h := match h with
    | other => 2
    | _ => 1
  bound := 2
  positive h := by cases h <;> decide
  bounded h := by cases h <;> decide
  drop := by
    rintro p c ⟨link, noReturn⟩
    cases link with
    | loopReact => exact (noReturn (.cons .reactLoop (.refl loop))).elim
    | reactLoop => exact (noReturn (.cons .loopReact (.refl react))).elim
    | otherReact => decide

theorem fullCascade :
    Trace Edge ⟨[loop], [other], [], 0⟩ (height.bound + 1) 0 finished := by
  have first : Step Edge ⟨[loop], [other], [], 0⟩ ⟨[other], [], [], 0⟩ :=
    .generation (emitted := []) (issued := []) (by simp) (by simp [From]) (by simp)
  have emit : Step Edge ⟨[other], [], [], 0⟩ ⟨[react], [], [], 0⟩ :=
    .generation (emitted := [react]) (issued := []) (by simp)
      (by simp [From, Now, otherImmediate]) (by simp)
  exact .cons first (.cons emit (.cons consume (.nil _)))

end Cactus.Activation.Examples
