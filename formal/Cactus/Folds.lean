import Cactus.Passes

namespace Cactus.Schedule.Bodies

variable {N F E V M : Type}

-- One rule of a group that writes the same fields. `binding` names the entity it writes, `none` is the own row.
-- `asks` holds the fields that its `when:` gate reads.
structure Layer (N F : Type) where
  contract : Contract N F
  body : Body N F
  asks : List F
  binding : Option N

def Layer.reads (l : Layer N F) : List F := l.body.reads.map Place.field ++ l.asks
def Layer.written (l : Layer N F) : List F := l.contract.writes.map (·.1)

section Decision

variable [DecidableEq N] [DecidableEq F]

def Layer.aims (l : Layer N F) : Bool := l.body.writes.all fun
  | .own _ => l.binding.isNone
  | .named n _ => l.binding == some n

def Layer.fits (fixed : List String) (written : List F) (l : Layer N F) : Bool :=
  covers l.contract l.body && l.aims && l.reads.all (!written.contains ·) && (varying fixed l.body).isEmpty

def layered (fixed : List String) (group : List (Layer N F)) : Bool :=
  group.all (·.fits fixed (group.flatMap Layer.written))

-- What a rule between two layers touches. `apart` holds the written fields that it touches on other entities only.
def clear (group later : List (Layer N F)) (touches writes apart : List F) : Bool :=
  touches.all (fun f => !(group.flatMap Layer.written).contains f || apart.contains f) &&
    writes.all fun f => !(later.flatMap Layer.reads).contains f

end Decision

-- A layer in a real group: which runs it makes, and what of a scene concerns one entity.
structure Member (M N E F V : Type) extends Layer N F where
  choose : Choice M N E F V
  View : Type
  view : Scene M E F V → E → View

def Member.target (l : Member M N E F V) (r : Run N E V) : E := l.binding.elim r.row r.entity

-- Anything else that runs. `recorded` tells for which entities it reports a change.
structure Outside (M E F V : Type) where
  next : Scene M E F V → Scene M E F V
  recorded : Scene M E F V → E → Bool

variable [DecidableEq E] [DecidableEq F]

-- The view decides the runs that write the entity, and what these runs read.
structure Member.Sees (l : Member M N E F V) : Prop where
  runs : ∀ {w v e}, l.view w e = l.view v e →
    (l.choose w).filter (l.target · = e) = (l.choose v).filter (l.target · = e)
  reads : ∀ {w v e}, l.view w e = l.view v e → ∀ r ∈ l.choose w, l.target r = e →
    ∀ p ∈ l.body.reads, w.cells (cell r.row r.entity p) = v.cells (cell r.row r.entity p)
  only : ∀ {w v}, w.outside = v.outside → (∀ e, ∀ f ∈ l.reads, w.cells (e, f) = v.cells (e, f)) →
    ∀ e, l.view w e = l.view v e

def Member.perform (fixed : List String) (input : String → V) (dirty : E → Bool) (l : Member M N E F V)
    (w : Scene M E F V) : Scene M E F V :=
  { w with cells := execute fixed input l.body ((l.choose w).filter fun r => dirty (l.target r)) w.cells }

-- The layers of one activation, each with what runs between it and the next one.
abbrev Phase (M N E F V : Type) := List (Member M N E F V × Outside M E F V)

def sweep (fixed : List String) (input : String → V) (dirty : E → Bool) :
    Phase M N E F V → Scene M E F V → Scene M E F V
  | [], w => w
  | (l, o) :: rest, w => sweep fixed input dirty rest (o.next (l.perform fixed input dirty w))

def noted (fixed : List String) (input : String → V) (dirty : E → Bool) :
    Phase M N E F V → Scene M E F V → E → Bool
  | [], _, _ => false
  | (l, o) :: rest, w, e =>
    let w := l.perform fixed input dirty w
    o.recorded w e || noted fixed input dirty rest (o.next w) e

-- `more` lets an activation run for entities without a change.
inductive Moment (M N E F V : Type) where
  | activate (input : String → V) (more : E → Bool) (phase : Phase M N E F V)
  | change (o : Outside M E F V)

def everyEntity (fixed : List String) : List (Moment M N E F V) → Scene M E F V → Scene M E F V
  | [], w => w
  | .activate input _ phase :: rest, w => everyEntity fixed rest (sweep fixed input (fun _ => true) phase w)
  | .change o :: rest, w => everyEntity fixed rest (o.next w)

def changedEntities (fixed : List String) :
    List (Moment M N E F V) → Scene M E F V × (E → Bool) → Scene M E F V × (E → Bool)
  | [], t => t
  | .activate input more phase :: rest, (w, changed) =>
    let dirty := fun e => changed e || more e
    changedEntities fixed rest (sweep fixed input dirty phase w, noted fixed input dirty phase w)
  | .change o :: rest, (w, changed) => changedEntities fixed rest (o.next w, fun e => changed e || o.recorded w e)

-- The cells that the group may write.
structure Holds (group : List (Member M N E F V)) (held : E × F → Prop) : Prop where
  targets : ∀ l ∈ group, ∀ w, ∀ r ∈ l.choose w, ∀ f ∈ l.written, held (l.target r, f)
  fields : ∀ k, held k → ∃ l ∈ group, k.2 ∈ l.written

def Outside.Complete (group : List (Member M N E F V)) (held : E × F → Prop) (o : Outside M E F V) : Prop :=
  ∀ w e, o.recorded w e = false →
    (∀ l ∈ group, l.view (o.next w) e = l.view w e) ∧ ∀ f, held (e, f) → (o.next w).cells (e, f) = w.cells (e, f)

-- What a rule between two layers may do.
structure Outside.Calm (held : E × F → Prop) (later : List (Member M N E F V)) (o : Outside M E F V) : Prop where
  members : ∀ w, (o.next w).outside = w.outside
  leaves : ∀ w k, held k → (o.next w).cells k = w.cells k
  blind : ∀ w v, w.outside = v.outside → (∀ k, ¬ held k → w.cells k = v.cells k) →
    ∀ k, ¬ held k → (o.next w).cells k = (o.next v).cells k
  inputs : ∀ w, ∀ l ∈ later, ∀ e, ∀ f ∈ l.reads, (o.next w).cells (e, f) = w.cells (e, f)

def Phase.Calm (group : List (Member M N E F V)) (held : E × F → Prop) : Phase M N E F V → Prop
  | [] => True
  | (_, o) :: rest => o.Complete group held ∧ o.Calm held (rest.map (·.1)) ∧ Phase.Calm group held rest

def Moment.Fits (group : List (Member M N E F V)) (held : E × F → Prop) : Moment M N E F V → Prop
  | .activate _ _ phase => phase.map (·.1) = group ∧ phase.Calm group held
  | .change o => o.Complete group held

section Proof

variable [DecidableEq N] {fixed : List String}

private def Good (fixed : List String) (group : List (Member M N E F V)) : Prop :=
  ∀ l ∈ group, l.Sees ∧ covers l.contract l.body ∧ l.toLayer.aims ∧ varying fixed l.body = [] ∧
    ∀ q ∈ group, ∀ f ∈ l.reads, f ∉ q.written

omit [DecidableEq E] in
private theorem good {group : List (Member M N E F V)} (ok : layered fixed (group.map (·.toLayer)))
    [DecidableEq E] (sees : ∀ l ∈ group, l.Sees) : Good fixed group := by
  intro l mem
  simp only [layered, List.all_eq_true, List.mem_map] at ok
  have fit := ok _ ⟨l, mem, rfl⟩
  simp only [Layer.fits, Bool.and_eq_true, List.isEmpty_iff, List.all_eq_true] at fit
  refine ⟨sees l mem, fit.1.1.1, fit.1.1.2, fit.2, fun q other f read written => ?_⟩
  have := fit.1.2 f read
  simp only [Bool.not_eq_true', List.contains_eq_mem, decide_eq_false_iff_not, List.mem_flatMap, List.mem_map] at this
  exact this ⟨_, ⟨q, other, rfl⟩, written⟩

variable {l : Member M N E F V}

-- A run writes only the fields of its layer on its target.
private theorem lands (ok : covers l.contract l.body) (aims : l.toLayer.aims) (I : Meaning V) (r : Run N E V)
    (s : Store (E × F) V) (k : E × F) (off : ¬ (l.target r = k.1 ∧ k.2 ∈ l.written)) :
    (run I r.row r.entity l.body ⟨r.slots, s, false⟩).cells k = s k := by
  refine (footprint I r.row r.entity l.body r.slots).unchanged s k ?_
  rintro ⟨p, write, rfl⟩
  apply off
  have field : p.field ∈ l.written := by
    simp only [covers, Bool.and_eq_true, List.isEmpty_iff] at ok
    have := List.filter_eq_nil_iff.mp ok.1.1.2 p write
    cases p <;> simp_all [Contract.allowsWrite, Layer.written, Place.field]
  have aim := List.all_eq_true.mp aims p write
  cases p <;> simp_all [cell, Member.target, Place.field]

private theorem keeps (ok : covers l.contract l.body) (aims : l.toLayer.aims) (input : String → V)
    (rs : List (Run N E V)) (s : Store (E × F) V) (k : E × F)
    (off : ∀ r ∈ rs, ¬ (l.target r = k.1 ∧ k.2 ∈ l.written)) : execute fixed input l.body rs s k = s k := by
  induction rs generalizing s with
  | nil => rfl
  | cons r rest ih =>
    exact (ih _ fun q mem => off q (by simp [mem])).trans (lands ok aims _ r s k (off r (by simp)))

private theorem stays (ok : covers l.contract l.body) (aims : l.toLayer.aims)
    (apart : ∀ f ∈ l.reads, f ∉ l.written) (I : Meaning V) (r : Run N E V) (s : Store (E × F) V) (e : E)
    {p : Place N F} (read : p ∈ l.body.reads) :
    (run I r.row r.entity l.body ⟨r.slots, s, false⟩).cells (e, p.field) = s (e, p.field) :=
  lands ok aims I r s _ fun ⟨_, written⟩ =>
    apart _ (List.mem_append_left _ (List.mem_map_of_mem read)) written

-- G1. Only the runs that target an entity matter for its cells.
private theorem alone (ok : covers l.contract l.body) (aims : l.toLayer.aims)
    (apart : ∀ f ∈ l.reads, f ∉ l.written) (input : String → V) (rs : List (Run N E V)) (e : E)
    {s t : Store (E × F) V} (agree : ∀ a, ∀ p ∈ l.body.reads, s (a, p.field) = t (a, p.field))
    (same : ∀ f, s (e, f) = t (e, f)) (f : F) :
    execute fixed input l.body rs s (e, f) = execute fixed input l.body (rs.filter (l.target · = e)) t (e, f) := by
  induction rs generalizing s t with
  | nil => exact same f
  | cons r rest ih =>
    by_cases hit : l.target r = e
    · rw [List.filter_cons_of_pos (by simpa using hit)]
      refine ih (fun a p read => ?_) fun g => ?_
      · exact (stays ok aims apart _ r s a read).trans ((agree a p read).trans (stays ok aims apart _ r t a read).symm)
      · rcases sameEffect _ r.row r.entity l.body r.slots (s := s) (t := t)
          (fun p read => by cases p <;> exact agree _ _ read) (e, g) (.inl (same g)) (x := s (e, g)) (y := t (e, g))
          with equal | ⟨left, right⟩
        · exact equal
        · exact left.trans ((same g).trans right.symm)
    · rw [List.filter_cons_of_neg (by simpa using hit)]
      refine ih (fun a p read => ?_) fun g => ?_
      · exact (stays ok aims apart _ r s a read).trans (agree a p read)
      · exact (lands ok aims _ r s (e, g) fun h => hit h.1).trans (same g)

private theorem sameRuns (ok : covers l.contract l.body) (aims : l.toLayer.aims)
    (apart : ∀ f ∈ l.reads, f ∉ l.written) (still : varying fixed l.body = []) (one two : String → V)
    (rs : List (Run N E V)) {s t : Store (E × F) V} (k : E × F) {x y : V}
    (agree : ∀ r ∈ rs, ∀ p ∈ l.body.reads, s (cell r.row r.entity p) = t (cell r.row r.entity p))
    (start : s k = t k ∨ s k = x ∧ t k = y) :
    execute fixed one l.body rs s k = execute fixed two l.body rs t k ∨
      execute fixed one l.body rs s k = x ∧ execute fixed two l.body rs t k = y := by
  rw [sameInputs still one two]
  induction rs generalizing s t with
  | nil => exact start
  | cons r rest ih =>
    refine ih (fun q mem p read => ?_) (sameEffect _ r.row r.entity l.body r.slots (agree r (by simp)) k start)
    have kept := fun s => stays ok aims apart
      { r.meaning with input := fun n => if n ∈ fixed then r.meaning.input n else two n } r s
      (cell q.row q.entity p).1 read
    have at_ : cell q.row q.entity p = ((cell q.row q.entity p).1, p.field) := by cases p <;> rfl
    rw [at_]
    refine (kept s).trans (Eq.trans ?_ (kept t).symm)
    rw [← at_]
    exact agree q (by simp [mem]) p read

variable {group : List (Member M N E F V)}

private theorem layerSame (ok : Good fixed group) (mem : l ∈ group) {one two : String → V} {dirty other : E → Bool}
    {w v : Scene M E F V} {e : E} (view : l.view w e = l.view v e) (hit : dirty e) (too : other e) (f : F) {x y : V}
    (start : w.cells (e, f) = v.cells (e, f) ∨ w.cells (e, f) = x ∧ v.cells (e, f) = y) :
    let w' := (l.perform fixed one dirty w).cells (e, f)
    let v' := (l.perform fixed two other v).cells (e, f)
    w' = v' ∨ w' = x ∧ v' = y := by
  obtain ⟨sees, covered, aims, still, apart⟩ := ok l mem
  have narrow : ∀ (d : E → Bool), d e → ∀ rs : List (Run N E V),
      (rs.filter fun r => d (l.target r)).filter (l.target · = e) = rs.filter (l.target · = e) := by
    intro d yes rs
    rw [List.filter_filter]
    refine List.filter_congr fun r _ => ?_
    by_cases h : l.target r = e <;> simp [h, yes]
  simp only [Member.perform]
  rw [alone covered aims (apart l mem) one _ e (fun _ _ _ => rfl) (fun _ => rfl) f,
    alone covered aims (apart l mem) two _ e (fun _ _ _ => rfl) (fun _ => rfl) f, narrow dirty hit,
    narrow other too, ← sees.runs view]
  refine sameRuns covered aims (apart l mem) still one two _ (e, f) (fun r inside p read => ?_) start
  obtain ⟨chosen, target⟩ := List.mem_filter.mp inside
  exact sees.reads view r chosen (by simpa using target) p read

private theorem layerEqual (ok : Good fixed group) (mem : l ∈ group) (input : String → V) {dirty other : E → Bool}
    {w v : Scene M E F V} {e : E} (view : l.view w e = l.view v e) (hit : dirty e) (too : other e) {f : F}
    (same : w.cells (e, f) = v.cells (e, f)) :
    (l.perform fixed input dirty w).cells (e, f) = (l.perform fixed input other v).cells (e, f) := by
  rcases layerSame ok mem (one := input) (two := input) view hit too f (.inl same) (x := w.cells (e, f))
    (y := v.cells (e, f)) with equal | ⟨left, right⟩
  · exact equal
  · exact left.trans (same.trans right.symm)

private theorem layerSkips (ok : Good fixed group) (mem : l ∈ group) (input : String → V) {dirty : E → Bool}
    (w : Scene M E F V) {e : E} (miss : dirty e = false) (f : F) :
    (l.perform fixed input dirty w).cells (e, f) = w.cells (e, f) := by
  obtain ⟨-, covered, aims, -, -⟩ := ok l mem
  refine keeps covered aims input _ _ _ fun r inside ⟨target, _⟩ => ?_
  have := (List.mem_filter.mp inside).2
  simp_all

private theorem layerLeaves (ok : Good fixed group) (mem : l ∈ group) {held : E × F → Prop} (holds : Holds group held)
    (input : String → V) (dirty : E → Bool) (w : Scene M E F V) (k : E × F) (off : ¬ held k) :
    (l.perform fixed input dirty w).cells k = w.cells k := by
  obtain ⟨-, covered, aims, -, -⟩ := ok l mem
  refine keeps covered aims input _ _ _ fun r inside ⟨target, written⟩ => off ?_
  have := holds.targets l mem w r (List.mem_filter.mp inside).1 k.2 written
  rwa [target] at this

private theorem layerReads (ok : Good fixed group) (mem : l ∈ group) {q : Member M N E F V} (other : q ∈ group)
    (input : String → V) (dirty : E → Bool) (w : Scene M E F V) (e : E) {f : F} (read : f ∈ q.reads) :
    (l.perform fixed input dirty w).cells (e, f) = w.cells (e, f) := by
  obtain ⟨-, covered, aims, -, -⟩ := ok l mem
  exact keeps covered aims input _ _ _ fun _ _ ⟨_, written⟩ => (ok q other).2.2.2.2 l mem f read written

private theorem layerViews (ok : Good fixed group) (mem : l ∈ group) {q : Member M N E F V} (other : q ∈ group)
    (input : String → V) (dirty : E → Bool) (w : Scene M E F V) (e : E) :
    q.view (l.perform fixed input dirty w) e = q.view w e :=
  (ok q other).1.only (w := l.perform fixed input dirty w) (v := w) rfl
    (fun a _ read => layerReads ok mem other input dirty w a read) e

-- The layers alone, for every entity.
private def plain (fixed : List String) (input : String → V) (ls : List (Member M N E F V)) (w : Scene M E F V) :
    Scene M E F V := ls.foldl (fun w l => l.perform fixed input (fun _ => true) w) w

-- G2. What the layers leave in a cell follows from the views of its entity.
private theorem plainSame (ok : Good fixed group) (one two : String → V) {ls : List (Member M N E F V)}
    (sub : ∀ l ∈ ls, l ∈ group) {w v : Scene M E F V} {e : E} (views : ∀ l ∈ ls, l.view w e = l.view v e) (f : F)
    {x y : V} (start : w.cells (e, f) = v.cells (e, f) ∨ w.cells (e, f) = x ∧ v.cells (e, f) = y) :
    let w' := (plain fixed one ls w).cells (e, f)
    let v' := (plain fixed two ls v).cells (e, f)
    w' = v' ∨ w' = x ∧ v' = y := by
  induction ls generalizing w v with
  | nil => exact start
  | cons l rest ih =>
    have mem := sub l (by simp)
    refine ih (fun q h => sub q (by simp [h])) (fun q h => ?_)
      (layerSame ok mem (views l (by simp)) rfl rfl f start)
    have other := sub q (by simp [h])
    rw [layerViews ok mem other, layerViews ok mem other]
    exact views q (by simp [h])

-- G5. What runs between the layers changes nothing of the group.
private theorem sweepPlain (ok : Good fixed group) {held : E × F → Prop} (input : String → V)
    {phase : Phase M N E F V} (sub : ∀ p ∈ phase, p.1 ∈ group) (calm : phase.Calm group held)
    {w v : Scene M E F V} (outside : w.outside = v.outside)
    (reads : ∀ p ∈ phase, ∀ a, ∀ f ∈ p.1.reads, w.cells (a, f) = v.cells (a, f)) {e : E} {f : F}
    (inside : held (e, f)) (same : w.cells (e, f) = v.cells (e, f)) :
    (sweep fixed input (fun _ => true) phase w).cells (e, f) =
      (plain fixed input (phase.map (·.1)) v).cells (e, f) := by
  induction phase generalizing w v with
  | nil => exact same
  | cons step rest ih =>
    obtain ⟨l, o⟩ := step
    obtain ⟨-, calm, later⟩ := calm
    have mem := sub (l, o) (by simp)
    refine ih (fun q h => sub q (by simp [h])) later ((calm.members _).trans outside) (fun q h a g read => ?_) ?_
    · have other := sub q (by simp [h])
      rw [calm.inputs _ q.1 (List.mem_map_of_mem h) a g read, layerReads ok mem other _ _ _ _ read,
        layerReads ok mem other _ _ _ _ read]
      exact reads q (by simp [h]) a g read
    · rw [calm.leaves _ _ inside]
      have view := (ok l mem).1.only outside (fun a g read => reads (l, o) (by simp) a g read) e
      exact layerEqual ok mem input (dirty := fun _ => true) (other := fun _ => true) view rfl rfl same

private theorem sweepBoth (ok : Good fixed group) {held : E × F → Prop} (holds : Holds group held) (input : String → V)
    {dirty : E → Bool} {phase : Phase M N E F V} (sub : ∀ p ∈ phase, p.1 ∈ group) (calm : phase.Calm group held)
    {w v : Scene M E F V} (outside : w.outside = v.outside) (off : ∀ k, ¬ held k → w.cells k = v.cells k)
    (on : ∀ e, dirty e → ∀ f, w.cells (e, f) = v.cells (e, f)) :
    let w' := sweep fixed input dirty phase w
    let v' := sweep fixed input (fun _ => true) phase v
    w'.outside = v'.outside ∧ (∀ k, ¬ held k → w'.cells k = v'.cells k) ∧
      ∀ e, dirty e → ∀ f, w'.cells (e, f) = v'.cells (e, f) := by
  induction phase generalizing w v with
  | nil => exact ⟨outside, off, on⟩
  | cons step rest ih =>
    obtain ⟨l, o⟩ := step
    obtain ⟨-, calm, later⟩ := calm
    have mem := sub (l, o) (by simp)
    have offLayer : ∀ k, ¬ held k → (l.perform fixed input dirty w).cells k =
        (l.perform fixed input (fun _ => true) v).cells k := fun k h => by
      rw [layerLeaves ok mem holds _ _ _ k h, layerLeaves ok mem holds _ _ _ k h, off k h]
    have offNext := calm.blind (l.perform fixed input dirty w) (l.perform fixed input (fun _ => true) v)
      outside offLayer
    refine ih (fun q h => sub q (by simp [h])) later
      ((calm.members _).trans (outside.trans (calm.members (l.perform fixed input (fun _ => true) v)).symm))
      offNext fun e hit f => ?_
    by_cases inside : held (e, f)
    · rw [calm.leaves _ _ inside, calm.leaves _ _ inside]
      have view := (ok l mem).1.only outside (fun a g read => off (a, g) fun h => by
        obtain ⟨q, other, written⟩ := holds.fields _ h
        exact (ok l mem).2.2.2.2 q other g read written) e
      exact layerEqual ok mem input (other := fun _ => true) view hit rfl (on e hit f)
    · exact offNext _ inside

private theorem sweepSkips (ok : Good fixed group) {held : E × F → Prop} (input : String → V) {dirty : E → Bool}
    {phase : Phase M N E F V} (sub : ∀ p ∈ phase, p.1 ∈ group) (calm : phase.Calm group held) (w : Scene M E F V)
    {e : E} (miss : dirty e = false) {f : F} (inside : held (e, f)) :
    (sweep fixed input dirty phase w).cells (e, f) = w.cells (e, f) := by
  induction phase generalizing w with
  | nil => rfl
  | cons step rest ih =>
    obtain ⟨-, calm, later⟩ := calm
    exact (ih (fun q h => sub q (by simp [h])) later _).trans
      ((calm.leaves _ _ inside).trans (layerSkips ok (sub step (by simp)) input w miss f))

private theorem sweepViews (ok : Good fixed group) {held : E × F → Prop} (input : String → V) {dirty : E → Bool}
    {phase : Phase M N E F V} (sub : ∀ p ∈ phase, p.1 ∈ group) (calm : phase.Calm group held) (w : Scene M E F V)
    {e : E} (quiet : noted fixed input dirty phase w e = false) {q : Member M N E F V} (mem : q ∈ group) :
    q.view (sweep fixed input dirty phase w) e = q.view w e := by
  induction phase generalizing w with
  | nil => rfl
  | cons step rest ih =>
    obtain ⟨complete, -, later⟩ := calm
    simp only [noted, Bool.or_eq_false_iff] at quiet
    exact (ih (fun q h => sub q (by simp [h])) later _ quiet.2).trans
      (((complete _ e quiet.1).1 q mem).trans (layerViews ok (sub step (by simp)) mem input dirty w e))

-- The layers change nothing for this entity now.
private def Rest (fixed : List String) (group : List (Member M N E F V)) (held : E × F → Prop) (w : Scene M E F V)
    (e : E) : Prop := ∀ input f, held (e, f) → (plain fixed input group w).cells (e, f) = w.cells (e, f)

-- G4. An entity stays at rest while nothing that concerns it changes.
private theorem rests (ok : Good fixed group) {held : E × F → Prop} {w v : Scene M E F V} {e : E}
    (rest : Rest fixed group held w e) (views : ∀ l ∈ group, l.view v e = l.view w e)
    (same : ∀ f, held (e, f) → v.cells (e, f) = w.cells (e, f)) : Rest fixed group held v e := by
  intro input f inside
  rcases plainSame ok input input (fun _ h => h) views f (.inl (same f inside))
    (x := v.cells (e, f)) (y := w.cells (e, f)) with equal | ⟨left, _⟩
  · exact equal.trans ((rest input f inside).trans (same f inside).symm)
  · exact left

-- G3. An activation puts at rest each entity that it does not record again.
private theorem settlesAll (ok : Good fixed group) {held : E × F → Prop} (input : String → V) {phase : Phase M N E F V}
    (layers : phase.map (·.1) = group) (calm : phase.Calm group held) (w v : Scene M E F V) {e : E}
    (views : ∀ l ∈ group, l.view v e = l.view w e)
    (final : ∀ f, held (e, f) → v.cells (e, f) = (sweep fixed input (fun _ => true) phase w).cells (e, f)) :
    Rest fixed group held v e := by
  intro other f inside
  have sub : ∀ p ∈ phase, p.1 ∈ group := fun p h => layers ▸ List.mem_map_of_mem h
  have ends := (final f inside).trans (sweepPlain ok input sub calm rfl (fun _ _ _ _ _ => rfl) inside rfl)
  rw [layers] at ends
  rcases plainSame ok other input (fun _ h => h) views f (.inr ⟨rfl, rfl⟩) with equal | ⟨kept, _⟩
  · exact equal.trans ends.symm
  · exact kept

-- An activation may leave out the entities that are at rest.
private theorem sweepEqual (ok : Good fixed group) {held : E × F → Prop} (holds : Holds group held) (input : String → V)
    {dirty : E → Bool} {phase : Phase M N E F V} (layers : phase.map (·.1) = group) (calm : phase.Calm group held)
    (w : Scene M E F V) (rest : ∀ e, dirty e = false → Rest fixed group held w e) :
    sweep fixed input dirty phase w = sweep fixed input (fun _ => true) phase w := by
  have sub : ∀ p ∈ phase, p.1 ∈ group := fun p h => layers ▸ List.mem_map_of_mem h
  obtain ⟨outside, off, on⟩ := sweepBoth ok holds input (dirty := dirty) sub calm (w := w) (v := w) rfl
    (fun _ _ => rfl) fun _ _ _ => rfl
  have cells : (sweep fixed input dirty phase w).cells = (sweep fixed input (fun _ => true) phase w).cells := by
    funext ⟨e, f⟩
    by_cases inside : held (e, f)
    · cases hit : dirty e with
      | true => exact on e hit f
      | false =>
        have full := sweepPlain ok input sub calm (w := w) (v := w) rfl (fun _ _ _ _ _ => rfl) inside rfl
        rw [layers, rest e hit input f inside] at full
        exact (sweepSkips ok input sub calm w hit inside).trans full.symm
    · exact off _ inside
  have whole := congr (congrArg Scene.mk outside) cells
  exact whole

private theorem follows (ok : Good fixed group) {held : E × F → Prop} (holds : Holds group held)
    (events : List (Moment M N E F V)) (fits : ∀ m ∈ events, m.Fits group held) (w : Scene M E F V) (changed : E → Bool)
    (rest : ∀ e, changed e = false → Rest fixed group held w e) :
    (changedEntities fixed events (w, changed)).1 = everyEntity fixed events w := by
  induction events generalizing w changed with
  | nil => rfl
  | cons event events ih =>
    have later := fun m mem => fits m (List.mem_cons_of_mem _ mem)
    cases event with
    | activate input more phase =>
      obtain ⟨layers, calm⟩ := fits (.activate input more phase) (by simp)
      have sub : ∀ p ∈ phase, p.1 ∈ group := fun p h => layers ▸ List.mem_map_of_mem h
      have equal := sweepEqual ok holds input (dirty := fun e => changed e || more e) layers calm w
        fun e quiet => rest e (by simp_all)
      simp only [changedEntities, everyEntity]
      rw [← equal]
      refine ih later _ _ fun e quiet => ?_
      exact settlesAll ok input layers calm w _ (fun l mem => sweepViews ok input sub calm w quiet mem)
        fun f _ => by rw [equal]
    | change o =>
      refine ih later _ _ fun e quiet => ?_
      simp only [Bool.or_eq_false_iff] at quiet
      obtain ⟨views, cells⟩ := fits (.change o) (by simp) w e quiet.2
      exact rests ok (rest e quiet.1) views cells

-- G6. Running the layers for the changed entities gives the world of running them for all.
theorem changedEqualsAll (ok : layered fixed (group.map (·.toLayer))) (sees : ∀ l ∈ group, l.Sees)
    {held : E × F → Prop} (holds : Holds group held) (events : List (Moment M N E F V))
    (fits : ∀ m ∈ events, m.Fits group held) (w : Scene M E F V) :
    (changedEntities fixed events (w, fun _ => true)).1 = everyEntity fixed events w :=
  follows (good ok sees) holds events fits w _ fun _ no => nomatch no

-- One more activation: what changes before it, and the entities that it runs for.
structure Turn (M N E F V : Type) where
  change : Scene M E F V → Scene M E F V
  dirty : E → Bool
  input : String → V
  phase : Phase M N E F V

def turns (fixed : List String) (choose : Turn M N E F V → E → Bool) :
    List (Turn M N E F V) → Scene M E F V → Scene M E F V
  | [], w => w
  | t :: rest, w => turns fixed choose rest (sweep fixed t.input (choose t) t.phase (t.change w))

-- Compares the start of each activation with the start `w` and the end `v` of the one before.
def Compared (fixed : List String) (group : List (Member M N E F V)) (held : E × F → Prop) :
    List (Turn M N E F V) → Scene M E F V → Scene M E F V → Prop
  | [], _, _ => True
  | t :: rest, w, v =>
    (∀ e, t.dirty e = false → (∀ l ∈ group, l.view (t.change v) e = l.view w e) ∧
      ∀ f, held (e, f) → (t.change v).cells (e, f) = v.cells (e, f)) ∧
    Compared fixed group held rest (t.change v) (sweep fixed t.input (fun _ => true) t.phase (t.change v))

-- K3. A record that compares two activations is enough. Changes that cancel out need no record.
theorem comparedEqualsAll (ok : layered fixed (group.map (·.toLayer))) (sees : ∀ l ∈ group, l.Sees)
    {held : E × F → Prop} (holds : Holds group held) (input : String → V) {phase : Phase M N E F V}
    (layers : phase.map (·.1) = group) (calm : phase.Calm group held) (later : List (Turn M N E F V))
    (fits : ∀ t ∈ later, t.phase.map (·.1) = group ∧ t.phase.Calm group held) (w : Scene M E F V)
    (compared : Compared fixed group held later w (sweep fixed input (fun _ => true) phase w)) :
    turns fixed (·.dirty) later (sweep fixed input (fun _ => true) phase w) =
      turns fixed (fun _ _ => true) later (sweep fixed input (fun _ => true) phase w) := by
  induction later generalizing input phase w with
  | nil => rfl
  | cons t rest ih =>
    obtain ⟨same, compared⟩ := compared
    have next := fits t (by simp)
    simp only [turns]
    rw [sweepEqual (good ok sees) holds t.input next.1 next.2 _ fun e quiet =>
      settlesAll (good ok sees) input layers calm w _ (same e quiet).1 (same e quiet).2]
    exact ih t.input next.1 next.2 (fun q mem => fits q (List.mem_cons_of_mem _ mem)) _ compared

-- A rule over single entities. A change of a named cell that it reads concerns every entity, as does its gate.
def rowMember (l : Layer N F) (rows : M → List E) (gate : Scene M E F V → Bool) (I : E → Meaning V) (entity : N → E)
    (slots : Nat → V) : Member M N E F V where
  toLayer := l
  choose w := if gate w then (rows w.outside).map fun e => ⟨I e, e, entity, slots⟩ else []
  View := Bool × List E × ({p // p ∈ l.body.reads} → V)
  view w e := (gate w, (rows w.outside).filter (· = e), fun p => w.cells (cell e entity p.1))

omit [DecidableEq F] [DecidableEq N] in
theorem rowSees (l : Layer N F) (own : l.binding = none) (rows : M → List E) (gate : Scene M E F V → Bool)
    (asked : ∀ w v, w.outside = v.outside → (∀ e, ∀ f ∈ l.asks, w.cells (e, f) = v.cells (e, f)) → gate w = gate v)
    (I : E → Meaning V) (entity : N → E) (slots : Nat → V) : (rowMember l rows gate I entity slots).Sees where
  runs {w v e} same := by
    obtain ⟨gates, members, -⟩ := by simpa only [rowMember, Prod.mk.injEq] using same
    simp only [rowMember, gates]
    split
    · simp only [Member.target, own, Option.elim, List.filter_map]
      exact congrArg _ members
    · rfl
  reads {w v e} same r mem hit p read := by
    obtain ⟨-, -, cells⟩ := by simpa only [rowMember, Prod.mk.injEq] using same
    have row : r.row = e := by simpa [rowMember, Member.target, own] using hit
    have names : r.entity = entity := by
      simp only [rowMember] at mem
      split at mem
      · obtain ⟨_, _, rfl⟩ := List.mem_map.mp mem; rfl
      · simp at mem
    rw [row, names]
    exact congrFun cells ⟨p, read⟩
  only {w v} outside same e := by
    simp only [rowMember, Prod.mk.injEq]
    refine ⟨asked w v outside fun a f ask => same a f (List.mem_append_right _ ask), by rw [outside], ?_⟩
    funext ⟨p, read⟩
    have := fun a => same a p.field (List.mem_append_left _ (List.mem_map_of_mem read))
    cases p <;> exact this _

-- A rule over pairs that runs whole. Each change concerns every entity.
def wholeMember (l : Layer N F) (choose : Choice M N E F V) : Member M N E F V where
  toLayer := l
  choose := choose
  View := List (Run N E V) × (E → {p // p ∈ l.body.reads} → V)
  view w _ := (choose w, fun e p => w.cells (e, p.1.field))

omit [DecidableEq F] [DecidableEq N] in
theorem wholeSees (l : Layer N F) (choose : Choice M N E F V)
    (sees : ∀ w v, w.outside = v.outside → (∀ e, ∀ f ∈ l.reads, w.cells (e, f) = v.cells (e, f)) →
      choose w = choose v) :
    (wholeMember l choose).Sees where
  runs same := by
    obtain ⟨runs, -⟩ := by simpa only [wholeMember, Prod.mk.injEq] using same
    simp only [wholeMember, runs, Member.target]
  reads same r _ _ p read := by
    obtain ⟨-, cells⟩ := by simpa only [wholeMember, Prod.mk.injEq] using same
    have := fun a => congrFun (congrFun cells a) ⟨p, read⟩
    cases p <;> exact this _
  only {w v} outside same _ := by
    simp only [wholeMember, Prod.mk.injEq]
    refine ⟨sees w v outside same, ?_⟩
    funext e ⟨p, read⟩
    exact same e p.field (List.mem_append_left _ (List.mem_map_of_mem read))

-- A rule that keeps to its contract and passes `clear` may run between two layers.
omit [DecidableEq E] [DecidableEq N] in
theorem clearCalm {group later : List (Member M N E F V)} {held : E × F → Prop}
    (fields : ∀ k, held k → ∃ l ∈ group, k.2 ∈ l.written) {touches writes apart : List F}
    (ok : clear (group.map (·.toLayer)) (later.map (·.toLayer)) touches writes apart)
    (footprint : M → Access (E × F)) (act : M → Store (E × F) V → Store (E × F) V)
    (respects : ∀ m, Respects (footprint m) (act m))
    (reads : ∀ m k, (footprint m).reads k → k.2 ∈ touches ∧ (k.2 ∈ apart → ¬ held k))
    (changes : ∀ m k, (footprint m).writes k → k.2 ∈ touches ∧ k.2 ∈ writes ∧ (k.2 ∈ apart → ¬ held k))
    (recorded : Scene M E F V → E → Bool) :
    Outside.Calm held later ⟨fun w => { w with cells := act w.outside w.cells }, recorded⟩ := by
  simp only [clear, Bool.and_eq_true, List.all_eq_true, Bool.or_eq_true, Bool.not_eq_true', List.contains_eq_mem,
    decide_eq_false_iff_not, decide_eq_true_eq, List.mem_flatMap, List.mem_map] at ok
  have free : ∀ k, k.2 ∈ touches → (k.2 ∈ apart → ¬ held k) → ¬ held k := fun k touched other inside => by
    obtain ⟨l, mem, written⟩ := fields k inside
    rcases ok.1 k.2 touched with none | listed
    · exact none ⟨_, ⟨l, mem, rfl⟩, written⟩
    · exact other listed inside
  refine ⟨fun _ => rfl, fun w k inside => ?_, fun w v outside same k off => ?_, fun w l mem e f read => ?_⟩
  · exact (respects _).unchanged _ _ fun write =>
      free k (changes _ k write).1 (changes _ k write).2.2 inside
  · simp only [outside]
    by_cases write : (footprint v.outside).writes k
    · exact (respects _).depends _ _ (fun q seen => same q (free q (reads _ q seen).1 (reads _ q seen).2)) k write
    · rw [(respects _).unchanged _ _ write, (respects _).unchanged _ _ write, same k off]
  · exact (respects _).unchanged _ _ fun write => ok.2 f (changes _ _ write).2.1 ⟨_, ⟨l, mem, rfl⟩, read⟩

end Proof

end Cactus.Schedule.Bodies
