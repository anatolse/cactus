import Cactus.Plans
import Cactus.Hierarchy

namespace Cactus.Schedule.Plans

open Fields

-- What a command does. `other` stands for commands outside the model.
inductive Act (T : Type) where
  | spawn (outside : Bool)
  | destroy
  | attach
  | detach
  | add (trait : T)
  | remove (trait : T)
  | set (trait : T)
  | other
  deriving DecidableEq, Repr

-- One entry of a contract. `only` names the entity if all its commands act on one named entity.
structure Entry (N T F : Type) where
  act : Act T
  fields : List F
  only : Option N
  deriving DecidableEq, Repr

section Clash

variable {N T F : Type} [DecidableEq N] [DecidableEq T] [DecidableEq F]

def Entry.elsewhere (e f : Entry N T F) : Bool := e.only.isNone || e.only != f.only

def Entry.clash (e f : Entry N T F) : Bool :=
  match e.act, f.act with
  | .other, _ | _, .other | .spawn _, .spawn _ => true
  | .destroy, .spawn outside | .spawn outside, .destroy => outside
  | .destroy, .attach | .destroy, .detach | .attach, .destroy | .detach, .destroy => e.elsewhere f
  | .attach, .attach | .attach, .detach | .detach, .attach => true
  | .add t, .add u => t == u && !(e.fields.isEmpty && f.fields.isEmpty)
  | .set t, .set u => t == u && e.fields.any f.fields.contains
  | .add t, .remove u | .add t, .set u | .remove t, .add u | .remove t, .set u
  | .set t, .add u | .set t, .remove u => t == u
  | _, _ => false

end Clash

-- `native` lists the events that the runtime consumes in order of arrival.
-- A handler that is not `known` can do anything.
structure Summary (K N T F D : Type) where
  access : Contract K
  entries : List (Entry N T F)
  native : List D
  known : Bool

section Decide

variable {H K N T F D : Type} [DecidableEq N] [DecidableEq T] [DecidableEq F] [DecidableEq D]

def Summary.clashBy (test : Entry N T F → Entry N T F → Bool) (keys : List K) (m n : Summary K N T F D) : Bool :=
  decidePair keys m.access n.access none != .free ||
    m.entries.any (fun e => n.entries.any (test e)) || m.native.any n.native.contains

def Summary.clash (keys : List K) (m n : Summary K N T F D) : Bool :=
  !m.known || !n.known || m.clashBy Entry.clash keys n

-- `next` gives the handlers that a handler starts directly, `starts` all that it starts.
structure Program (H K N T F D : Type) where
  summary : H → Summary K N T F D
  next : H → List H
  starts : H → List H

variable (keys : List K) (p : Program H K N T F D)

def Program.clash (a b : H) : Bool := (p.summary a).clash keys (p.summary b)

def Program.race (a b : H) : Bool := (p.starts a).any fun x => (p.starts b).any (p.clash keys x)

variable [DecidableEq H]

def Program.complete (members : List H) : Bool :=
  members.all fun h => (p.next h).all (p.starts h).contains &&
    (p.starts h).all fun a => (p.next a).all (p.starts h).contains

-- A conflict of fields may give the direction. Any other conflict needs one from the source.
def Program.decision (source : Source H K) (a b : H) : Decision :=
  match source.decision keys a b with
  | .free => decideConflict (p.clash keys a b || p.race keys a b) (source.direction a b)
  | need => need

def Program.accept (source : Source H K) (plan : Plan H) : Bool :=
  agrees (p.decision keys source) source plan && p.complete source.required

end Decide

section Run

variable {K C N E T F V R D X : Type}

abbrev World (E T F V R : Type) [DecidableEq E] [DecidableEq T] [Inhabited V] := Hierarchy.State E T F V × R

variable [DecidableEq E] [DecidableEq T] [Inhabited V]

inductive Order (E T F V R : Type) [DecidableEq E] [DecidableEq T] [Inhabited V] where
  | known (command : Hierarchy.Command E T F V)
  | other (change : World E T F V R → World E T F V R)

noncomputable def Order.apply (w : World E T F V R) : Order E T F V R → World E T F V R
  | .known c => (Hierarchy.commit w.1 c, w.2)
  | .other g => g w

-- `seen` is the world that handlers read. `after` collects their commands.
structure Live (K C E T F V R D X : Type) [DecidableEq E] [DecidableEq T] [Inhabited V] where
  cells : Store K C
  seen : World E T F V R
  after : World E T F V R
  host : D → List X

-- One run of a handler, for one event or one phase.
inductive Job (K C E T F V R D X : Type) [DecidableEq E] [DecidableEq T] [Inhabited V] where
  | plain (pass : World E T F V R → Pass K C)
      (orders : World E T F V R → Store K C → List (Order E T F V R))
      (posts : World E T F V R → Store K C → List (D × X))
  | wild (step : Live K C E T F V R D X → Live K C E T F V R D X)

variable [DecidableEq D] (alg : Algebra K C)

def post (h : D → List X) (m : D × X) : D → List X := fun d => if d = m.1 then h d ++ [m.2] else h d

noncomputable def Job.run (s : Live K C E T F V R D X) : Job K C E T F V R D X → Live K C E T F V R D X
  | .plain pass orders posts =>
    ⟨Fields.run alg (pass s.seen) s.cells, s.seen, (orders s.seen s.cells).foldl Order.apply s.after,
      (posts s.seen s.cells).foldl post s.host⟩
  | .wild step => step s

variable (name : N → E)

def Entry.at (e : Entry N T F) (x : E) : Prop := ∀ n, e.only = some n → x = name n

-- `Bodies.declared` and `Bodies.promised` give this for the commands of a covered body.
def Entry.allows (e : Entry N T F) : Order E T F V R → Prop
  | .other _ => e.act = .other
  | .known (.destroy r) => e.act = .destroy ∧ e.at name r
  | .known (.detach x) => e.act = .detach ∧ e.at name x
  | .known (.attach x _) => e.act = .attach ∧ e.at name x
  | .known (.spawn _ parent _) => ∃ outside, e.act = .spawn outside ∧ (parent.isSome → outside)
  | .known (.ordinary _ t .marker) => e.act = .add t
  | .known (.ordinary _ t (.add _)) => e.act = .add t ∧ e.fields ≠ []
  | .known (.ordinary _ t .remove) => e.act = .remove t
  | .known (.ordinary _ t (.set patch)) => e.act = .set t ∧ ∀ f, (patch f).isSome → f ∈ e.fields

def mentions (x : E) : Order E T F V R → Prop
  | .other _ => False
  | .known (.destroy r) => r = x
  | .known (.detach a) => a = x
  | .known (.attach a q) => a = x ∨ q = x
  | .known (.spawn y q _) => y = x ∨ q = some x
  | .known (.ordinary a _ _) => a = x

-- `b` does not name the entity that `a` creates.
def Unaware (a b : Order E T F V R) : Prop :=
  ∀ x q v, a = .known (.spawn x q v) → ¬ mentions x b

structure Fits (m : Summary K N T F D) (pass : World E T F V R → Pass K C)
    (orders : World E T F V R → Store K C → List (Order E T F V R))
    (posts : World E T F V R → Store K C → List (D × X)) : Prop where
  mode : ∀ v, (pass v).mode = m.access
  reads : ∀ v s t, (∀ k, (m.access k).observes → s k = t k) → orders v s = orders v t ∧ posts v s = posts v t
  listed : ∀ v s, ∀ o ∈ orders v s, ∃ e ∈ m.entries, e.allows name o
  native : ∀ v s, ∀ x ∈ posts v s, x.1 ∈ m.native

def Job.fits (m : Summary K N T F D) : Job K C E T F V R D X → Prop
  | .plain pass orders posts => Fits name m pass orders posts
  | .wild _ => m.known = false

def Job.unaware : Job K C E T F V R D X → Job K C E T F V R D X → Prop
  | .plain _ xs _, .plain _ ys _ => ∀ v s, ∀ a ∈ xs v s, ∀ b ∈ ys v s, Unaware a b ∧ Unaware b a
  | _, _ => True

section Laws

variable [DecidableEq N] [DecidableEq F] (fields : List F) (cover : ∀ f, f ∈ fields)

-- P1. If two entries do not clash, neither do the commands that they stand for.
theorem entriesEnough {e f : Entry N T F} (free : e.clash f = false) {c d : Hierarchy.Command E T F V}
    (left : e.allows name (.known c : Order E T F V R)) (right : f.allows name (.known d : Order E T F V R))
    (apart : Unaware (.known c : Order E T F V R) (.known d) ∧ Unaware (.known d : Order E T F V R) (.known c)) :
    Hierarchy.conflict fields c d = false := by
  have same (off : e.elsewhere f = false) {x y : E} (hx : e.at name x) (hy : f.at name y) : x = y := by
    simp only [Entry.elsewhere, Bool.or_eq_false_iff, Option.isNone_eq_false_iff, Option.isSome_iff_exists,
      bne_eq_false_iff_eq] at off
    obtain ⟨⟨n, hn⟩, eq⟩ := off
    rw [hx n hn, hy n (eq ▸ hn)]
  obtain ⟨act, fs, only⟩ := e
  obtain ⟨act', fs', only'⟩ := f
  cases c with
  | destroy r | detach r | attach r q =>
    obtain ⟨rfl, here⟩ := left
    cases d with
    | destroy | detach | attach =>
      obtain ⟨rfl, there⟩ := right
      simp only [Entry.clash] at free
      first
        | rfl
        | contradiction
        | simp [Hierarchy.conflict, same free here there]
    | spawn x p v =>
      obtain ⟨outside, rfl, links⟩ := right
      have new := apart.2 x p v rfl
      simp only [mentions] at new
      simp only [Entry.clash] at free
      cases p <;> simp_all [Hierarchy.conflict]
      all_goals exact fun h => new h.symm
    | ordinary => rfl
  | spawn x p v =>
    obtain ⟨outside, rfl, links⟩ := left
    have new := apart.1 x p v rfl
    cases d with
    | spawn =>
      obtain ⟨_, rfl, -⟩ := right
      cases free
    | destroy | detach | attach =>
      obtain ⟨rfl, there⟩ := right
      simp only [mentions] at new
      simp only [Entry.clash] at free
      cases p <;> simp_all [Hierarchy.conflict]
      all_goals exact fun h => new h.symm
    | ordinary =>
      simp only [mentions] at new
      simp [Hierarchy.conflict, new]
  | ordinary x t a =>
    cases d with
    | destroy | detach | attach => rfl
    | spawn y p v =>
      have new := apart.2 y p v rfl
      simp only [mentions] at new
      simp [Hierarchy.conflict, new]
    | ordinary y u b =>
      cases a <;> cases b <;> simp only [Entry.allows] at left right <;>
        simp_all [Entry.clash, Hierarchy.conflict, Commands.conflict, Commands.overlap]
      intro eq g _ given
      refine Option.eq_none_iff_forall_ne_some.mpr fun _ h => ?_
      exact absurd (right.2 g (by simp [h])) (free eq g (left.2 g given))

variable {alg}
include cover

-- P2. Two runs whose handlers do not clash commute.
theorem jobsCommute (keys : List K) (all : ∀ k, k ∈ keys) {m n : Summary K N T F D}
    (free : m.clash keys n = false) {a b : Job K C E T F V R D X} (left : a.fits name m) (right : b.fits name n)
    (apart : a.unaware b) (s : Live K C E T F V R D X) :
    (a.run alg s |> b.run alg) = (b.run alg s |> a.run alg) := by
  simp only [Summary.clash, Summary.clashBy, Bool.or_eq_false_iff, Bool.not_eq_false', bne_eq_false_iff_eq] at free
  obtain ⟨⟨knownA, knownB⟩, ⟨store, quiet⟩, host⟩ := free
  cases a with
  | wild => simp [Job.fits, knownA] at left
  | plain p xs us =>
  cases b with
  | wild => simp [Job.fits, knownB] at right
  | plain q ys vs =>
    obtain ⟨modeA, readsA, listedA, nativeA⟩ := left
    obtain ⟨modeB, readsB, listedB, nativeB⟩ := right
    have fieldsFree : decidePair keys (p s.seen).mode (q s.seen).mode none = .free := by rw [modeA, modeB, store]
    have still := keepsReads (alg := alg) keys all fieldsFree s.cells
    have sameB := readsB s.seen (Fields.run alg (p s.seen) s.cells) s.cells fun k h => still.1 k (modeB _ ▸ h)
    have sameA := readsA s.seen (Fields.run alg (q s.seen) s.cells) s.cells fun k h => still.2 k (modeA _ ▸ h)
    simp only [Job.run, sameA, sameB, Live.mk.injEq, true_and]
    refine ⟨Fields.freeCommutes alg keys all _ _ none fieldsFree _, ?_, ?_⟩
    · refine foldsCommute Order.apply _ _ (fun o ho u hu w => ?_) _
      obtain ⟨e, he, isA⟩ := listedA _ _ o ho
      obtain ⟨f, hf, isB⟩ := listedB _ _ u hu
      have clear : e.clash f = false := by
        have h := List.any_eq_false.mp quiet e he
        simpa using List.any_eq_false.mp (Bool.eq_false_iff.mpr h) f hf
      cases o with
      | other =>
        rw [Entry.allows] at isA
        simp [Entry.clash, isA] at clear
      | known c =>
      cases u with
      | other =>
        rw [Entry.allows] at isB
        cases h : e.act <;> simp [Entry.clash, isB, h] at clear
      | known d =>
        refine Prod.ext (Hierarchy.commute fields cover c d ?_ w.1) rfl
        exact entriesEnough name fields clear isA isB (apart _ _ _ ho _ hu)
    · refine foldsCommute post _ _ (fun x hx y hy h => ?_) _
      have ne : x.1 ≠ y.1 := by
        intro eq
        have bad := List.any_eq_false.mp host _ (nativeA _ _ x hx)
        exact bad (by simpa [eq] using nativeB _ _ y hy)
      funext d
      simp only [post]
      by_cases hd : d = x.1 <;> by_cases hd' : d = y.1 <;> simp_all

end Laws

-- Work that starts at one point of the activation. `settle` is all that happens before it, such as a commit.
structure Stage (H J S : Type) where
  settle : S → S
  jobs : H → List J

def Stage.play {H J S : Type} (step : S → J → S) (order : List H) (s : S) (stage : Stage H J S) : S :=
  order.foldl (fun s h => (stage.jobs h).foldl step s) (stage.settle s)

variable {H J : Type} [DecidableEq H] [DecidableEq N] [DecidableEq F]
variable {keys : List K} {p : Program H K N T F D} {source : Source H K} {plan : Plan H}

abbrev Program.Started (p : Program H K N T F D) : H → H → Prop := Relation.TransGen fun a b => b ∈ p.next a

omit [DecidableEq N] [DecidableEq T] [DecidableEq F] [DecidableEq D] in
-- P3. The listed handlers include all that a chain of deliveries reaches.
theorem startsAll {members : List H} (ok : p.complete members) {h a : H} (mem : h ∈ members)
    (chain : p.Started h a) : a ∈ p.starts h := by
  have here := List.all_eq_true.mp ok h mem
  simp only [Bool.and_eq_true, List.all_eq_true, List.contains_iff_mem] at here
  induction chain with
  | single step => exact here.1 _ step
  | tail _ step ih => exact here.2 _ ih _ step

private theorem separate (ok : p.accept keys source plan) {a b : H}
    (free : FreePair (plan.dispatch source.required) a b) :
    p.clash keys a b = false ∧ ∀ x ∈ p.starts a, ∀ y ∈ p.starts b, p.clash keys x y = false := by
  obtain ⟨agreed, -⟩ := (Bool.and_eq_true _ _).mp ok
  obtain ⟨perm, -, pairs⟩ := agreement agreed
  have none := (checkedOrder pairs).2 a b ⟨perm.mem_iff.mpr free.1, perm.mem_iff.mpr free.2.1, free.2.2⟩
  simp only [Program.decision] at none
  split at none
  · have clear := freeConflict none
    simp only [Bool.or_eq_false_iff, Program.race, List.any_eq_false, Bool.not_eq_true] at clear
    exact ⟨clear.1, fun x hx y hy => clear.2 x hx y hy⟩
  · contradiction

-- P4. Every legal order ends in the same state, after any number of stages that the group starts.
theorem oneState (fields : List F) (cover : ∀ f, f ∈ fields) (all : ∀ k, k ∈ keys)
    (ok : p.accept keys source plan) (owner : J → H) (work : J → Job K C E T F V R D X)
    (fits : ∀ j, (work j).fits name (p.summary (owner j)))
    (apart : ∀ i j, i ≠ j → (work i).unaware (work j)) (first : H → J) (own : ∀ h, owner (first h) = h)
    (stages : List (Stage H J (Live K C E T F V R D X)))
    (started : ∀ l ∈ stages, ∀ h ∈ source.required, ∀ j ∈ l.jobs h, p.Started h (owner j))
    (s : Live K C E T F V R D X) :
    Independent (plan.dispatch source.required) Eq fun order =>
      (⟨id, fun h => [first h]⟩ :: stages).foldl (Stage.play (fun s j => (work j).run alg s) order) s := by
  have pairs := fun a b free => separate (keys := keys) (p := p) ok (a := a) (b := b) free
  have complete := ((Bool.and_eq_true _ _).mp ok).2
  have swap (i j : J) (clear : p.clash keys (owner i) (owner j) = false) (s : Live K C E T F V R D X) :
      (work j).run alg ((work i).run alg s) = (work i).run alg ((work j).run alg s) := by
    by_cases same : i = j
    · rw [same]
    · exact jobsCommute name fields cover keys all clear (fits i) (fits j) (apart i j same) s
  have stage (l : Stage H J (Live K C E T F V R D X))
      (clear : ∀ a b, FreePair (plan.dispatch source.required) a b →
        ∀ i ∈ l.jobs a, ∀ j ∈ l.jobs b, p.clash keys (owner i) (owner j) = false) (s) :
      Independent (plan.dispatch source.required) Eq
        fun order => l.play (fun s j => (work j).run alg s) order s :=
    commutingFold _ _ _ fun a b free => foldsCommute _ _ _ fun i hi j hj => swap i j (clear a b free i hi j hj)
  intro xs ys hx hy
  have begin := stage ⟨id, fun h => [first h]⟩ (fun a b free i hi j hj => by
    simp only [List.mem_singleton] at hi hj
    rw [hi, hj, own, own]
    exact (pairs a b free).1) s xs ys hx hy
  dsimp only at begin ⊢
  simp only [List.foldl_cons, begin]
  generalize Stage.play _ ys s _ = t
  clear begin
  induction stages generalizing t with
  | nil => rfl
  | cons l rest ih =>
    have here := started l (by simp)
    have next := stage l (fun a b free i hi j hj => (pairs a b free).2 _
      (startsAll complete free.1 (here a free.1 i hi)) _ (startsAll complete free.2.1 (here b free.2.1 j hj)))
      t xs ys hx hy
    simp only [List.foldl_cons, next]
    exact ih (fun k hk => started k (List.mem_cons_of_mem _ hk)) _

omit [DecidableEq E] [DecidableEq T] [Inhabited V] in
-- P5. Without commands, events and unknown handlers, only the conflicts of fields decide.
theorem onlyFields [DecidableEq T] (access : ∀ h, (p.summary h).access = source.contract h)
    (known : ∀ h, (p.summary h).known) (still : ∀ h, (p.summary h).entries = [])
    (mute : ∀ h, (p.summary h).native = []) (alone : ∀ h, p.starts h = []) (a b : H) :
    p.decision keys source a b = source.decision keys a b := by
  unfold Program.decision
  split
  · rename_i free
    have none : decidePair keys (source.contract a) (source.contract b) none = .free := by
      unfold Source.decision decidePair at free
      unfold decidePair
      dsimp only at free ⊢
      split at free
      · rename_i h; rw [ite_eq_left h]
      · split at free <;> simp_all [apply_ite (fun x => x = Decision.free)]
    simp [Program.clash, Summary.clash, Summary.clashBy, Program.race, access, known, still, mute, alone, none, free,
      decideConflict]
  · rfl

end Run

end Cactus.Schedule.Plans
