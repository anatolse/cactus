import Cactus.Commands
import Cactus.Rows

namespace Cactus.Schedule.Bodies

variable {N F E V : Type}

-- `fresh` is an entity that the body itself spawned.
inductive Target (N : Type) where
  | own
  | named (entity : N)
  | fresh (template : String)
  deriving DecidableEq, Repr

-- One entry stands for all commands of one kind and target.
structure Entry (N : Type) where
  kind : Kind
  target : String
  fields : List String
  -- The entities it may act on. `none` or an empty list promises nothing.
  targets : List (Option (Target N))
  -- For each end of a row, whether it always carries the trait of that end.
  sure : List Bool
  deriving DecidableEq, Repr

structure Declared (N : Type) where
  entries : List (Entry N)
  -- What the inputs that hold an entity stand for.
  handles : List (String × Target N)
  -- The traits that the rule requires of an entity.
  carries : List (Target N × String)

def Body.issues : Body N F → List (Issue N F)
  | .done | .stop => []
  | .set _ _ next | .write _ _ next => next.issues
  | .branch _ yes no next => yes.issues ++ no.issues ++ next.issues
  | .issue o next => o :: next.issues

def Body.assigned (i : Nat) : Body N F → List (Expr N F)
  | .done | .stop => []
  | .set j x next => if i = j then x :: next.assigned i else next.assigned i
  | .write _ _ next | .issue _ next => next.assigned i
  | .branch _ yes no next => yes.assigned i ++ no.assigned i ++ next.assigned i

-- A local value counts only if it is set once, from a spawn.
def Expr.target (d : Declared N) (b : Body N F) : Expr N F → Option (Target N)
  | .input x => d.handles.lookup x
  | .slot i =>
    match b.assigned i with
    | [.input x] => (d.handles.lookup x).filter (· matches .fresh _)
    | _ => none
  | _ => none

section Check

variable [DecidableEq N] (d : Declared N) (b : Body N F)

def Entry.names (e : Entry N) (o : Issue N F) : Bool := e.kind == o.kind && e.target == o.target

def Entry.lacks (e : Entry N) (o : Issue N F) : List String := o.fields.filter (!e.fields.contains ·)

def Entry.reaches (e : Entry N) (o : Issue N F) : Bool :=
  e.targets.isEmpty || e.targets.contains none || o.entities.all fun x => e.targets.contains (x.target d b)

def Entry.sureOf (e : Entry N) (o : Issue N F) : Bool :=
  (e.sure.zip (o.entities.zip o.ends)).all fun (sure, x, trait) =>
    !sure || (x.target d b).any fun t => d.carries.contains (t, trait)

def Entry.allows (e : Entry N) (o : Issue N F) : Bool :=
  e.names o && (e.lacks o).isEmpty && e.reaches d b o && e.sureOf d b o

def declares : Bool := b.issues.all fun o => d.entries.any (·.allows d b o)

def Entry.ownChange (e : Entry N) : Bool := (e.kind == .add || e.kind == .remove) && e.targets == [some .own]

-- Each command adds or removes a trait of the row, so rows do not meet in them.
def Declared.ownOnly : Bool := d.entries.all Entry.ownChange

end Check

-- An issue with the values it had when the body reached it.
structure Sent (V : Type) where
  kind : Kind
  target : String
  fields : List String
  entities : List V
  data : V

section Run

variable (I : Meaning V) (row : E) (entity : N → E)

def send (o : Issue N F) (s : State E F V) : Sent V :=
  ⟨o.kind, o.target, o.fields, o.entities.map (eval I row entity · s), eval I row entity o.data s⟩

variable [DecidableEq E] [DecidableEq F]

def issued : Body N F → State E F V → List (Sent V)
  | .done, _ | .stop, _ => []
  | .set i x next, s => issued next (assign s i (eval I row entity x s))
  | .write p x next, s => issued next (store s (cell row entity p) (eval I row entity x s))
  | .branch c yes no next, s =>
    let t := if I.truth (eval I row entity c s) then run I row entity yes s else run I row entity no s
    (if I.truth (eval I row entity c s) then issued yes s else issued no s) ++
      if t.stopped then [] else issued next t
  | .issue o next, s => send I row entity o s :: issued next s

end Run

def Body.erase : Body N F → Body N F
  | .done => .done
  | .stop => .stop
  | .set i x next => .set i x next.erase
  | .write p x next => .write p x next.erase
  | .branch c yes no next => .branch c yes.erase no.erase next.erase
  | .issue _ next => next.erase

section Proofs

variable (I : Meaning V) (row : E) (entity : N → E) [DecidableEq E] [DecidableEq F]

-- C1. Commands and events change nothing that the body or another row can see during the pass.
theorem erased (b : Body N F) (s : State E F V) : run I row entity b.erase s = run I row entity b s := by
  induction b generalizing s with
  | done | stop => rfl
  | set i x next ih | write p x next ih => exact ih _
  | branch c yes no next hy hn ih => simp only [Body.erase, run, hy, hn, ih]
  | issue o next ih => exact ih _

variable {P : E × F → Prop} {s t : State E F V}

omit [DecidableEq E] [DecidableEq F] in
private theorem sameSent (o : Issue N F) (agree : Agree P s t) (seen : ∀ p ∈ o.reads, P (cell row entity p)) :
    send I row entity o s = send I row entity o t := by
  simp only [Issue.reads, List.mem_append, List.mem_flatMap] at seen
  simp only [send, Sent.mk.injEq, true_and]
  refine ⟨List.map_congr_left fun x mem => ?_, ?_⟩
  · exact sameValue I row entity x agree fun p h => seen p (.inl ⟨x, mem, h⟩)
  · exact sameValue I row entity o.data agree fun p h => seen p (.inr h)

private theorem sameIssued (b : Body N F) (seen : ∀ p ∈ b.reads, P (cell row entity p)) (agree : Agree P s t) :
    issued I row entity b s = issued I row entity b t := by
  induction b generalizing s t with
  | done | stop => rfl
  | set i x next ih =>
    simp only [Body.reads, List.mem_append] at seen
    have after := lockstep I row entity (.set i x .done)
      (fun p h => seen p (.inl (by simpa [Body.reads] using h))) agree
    exact ih (fun p h => seen p (.inr h)) after
  | write q x next ih =>
    simp only [Body.reads, List.mem_append] at seen
    have after := lockstep I row entity (.write q x .done)
      (fun p h => seen p (.inl (by simpa [Body.reads] using h))) agree
    exact ih (fun p h => seen p (.inr h)) after
  | branch c yes no next hy hn ih =>
    simp only [Body.reads, List.mem_append] at seen
    have same := sameValue I row entity c agree fun p h => seen p (.inl (.inl (.inl h)))
    have seenYes := fun p h => seen p (.inl (.inl (.inr h)))
    have seenNo := fun p h => seen p (.inl (.inr h))
    simp only [issued, same]
    split
    · have after := lockstep I row entity yes seenYes agree
      rw [hy seenYes agree, after.stopped, ih (fun p h => seen p (.inr h)) after]
    · have after := lockstep I row entity no seenNo agree
      rw [hn seenNo agree, after.stopped, ih (fun p h => seen p (.inr h)) after]
  | issue o next ih =>
    simp only [Body.reads, List.mem_append] at seen
    simp only [issued, sameSent I row entity o agree fun p h => seen p (.inl h),
      ih (fun p h => seen p (.inr h)) agree]

-- C3. Whatever a run issues stands in the tree.
theorem fromTree (b : Body N F) (s : State E F V) :
    ∀ m ∈ issued I row entity b s, ∃ o ∈ b.issues, ∃ t, m = send I row entity o t := by
  induction b generalizing s with
  | done | stop => simp [issued]
  | set i x next ih | write p x next ih => exact ih _
  | branch c yes no next hy hn ih =>
    have rest : ∀ u : State E F V, ∀ m ∈ if u.stopped then [] else issued I row entity next u,
        ∃ o ∈ next.issues, ∃ t, m = send I row entity o t := by
      intro u m mem
      split at mem
      · cases mem
      · exact ih u m mem
    intro m mem
    simp only [issued, List.mem_append] at mem
    simp only [Body.issues, List.mem_append]
    rcases mem with now | later
    · split at now
      · obtain ⟨o, h, found⟩ := hy _ m now
        exact ⟨o, .inl (.inl h), found⟩
      · obtain ⟨o, h, found⟩ := hn _ m now
        exact ⟨o, .inl (.inr h), found⟩
    · obtain ⟨o, h, found⟩ := rest _ m later
      exact ⟨o, .inr h, found⟩
  | issue o next ih =>
    intro m mem
    rcases List.mem_cons.mp mem with rfl | later
    · exact ⟨o, by simp [Body.issues], s, rfl⟩
    · obtain ⟨p, h, found⟩ := ih s m later
      exact ⟨p, by simp [Body.issues, h], found⟩

-- A body without issues loses nothing if it does not run again.
theorem silent (b : Body N F) (none : b.issues = []) (s : State E F V) : issued I row entity b s = [] := by
  refine List.eq_nil_iff_forall_not_mem.mpr fun m mem => ?_
  obtain ⟨o, h, -⟩ := fromTree I row entity b s m mem
  simp [none] at h

variable [DecidableEq N] {c : Contract N F} {b : Body N F} {d : Declared N}

-- C2. What a covered body issues, and in which order, depends only on declared reads.
theorem issuesDepend (ok : covers c b) (slots : Nat → V) {s t : Store (E × F) V}
    (agree : ∀ k, (c.access row entity).reads k → s k = t k) :
    issued I row entity b ⟨slots, s, false⟩ = issued I row entity b ⟨slots, t, false⟩ :=
  sameIssued I row entity (P := (c.access row entity).reads) b
    (fun p h => ⟨p, (coverParts ok).1 p (List.mem_append_left _ h), rfl⟩) ⟨rfl, rfl, agree⟩

omit [DecidableEq F] in
private theorem allowed (ok : declares d b) {o : Issue N F} (mem : o ∈ b.issues) :
    ∃ e ∈ d.entries, e.kind = o.kind ∧ e.target = o.target ∧ (∀ f ∈ o.fields, f ∈ e.fields) ∧
      e.reaches d b o ∧ e.sureOf d b o := by
  obtain ⟨e, listed, fits⟩ := List.any_eq_true.mp (List.all_eq_true.mp ok o mem)
  simp only [Entry.allows, Entry.names, Bool.and_eq_true, beq_iff_eq, List.isEmpty_iff, Entry.lacks,
    List.filter_eq_nil_iff] at fits
  obtain ⟨⟨⟨⟨kind, target⟩, fields⟩, reach⟩, sure⟩ := fits
  exact ⟨e, listed, kind, target, fun f h => by simpa using fields f h, reach, sure⟩

-- C3. Every issued command and event has an entry with its kind, target and fields.
theorem declared (ok : declares d b) (s : State E F V) :
    ∀ m ∈ issued I row entity b s, ∃ e ∈ d.entries,
      e.kind = m.kind ∧ e.target = m.target ∧ ∀ f ∈ m.fields, f ∈ e.fields := by
  intro m mem
  obtain ⟨o, h, t, rfl⟩ := fromTree I row entity b s m mem
  obtain ⟨e, listed, kind, target, fields, -⟩ := allowed ok h
  exact ⟨e, listed, kind, target, fields⟩

def Target.is (t : Target N) (e : E) : Prop :=
  match t with
  | .own => e = row
  | .named n => e = entity n
  | .fresh _ => True

-- `home` gives the entity that a value stands for. A handle stands for the entity it is listed with.
def Handled (home : V → E) (d : Declared N) : Prop :=
  ∀ x t, d.handles.lookup x = some t → t.is row entity (home (I.input x))

omit [DecidableEq E] [DecidableEq F] [DecidableEq N] in
-- C4. An expression with a known target stands for that entity, in every state.
theorem rightTarget (home : V → E) (right : Handled I row entity home d) (x : Expr N F) {t : Target N}
    (found : x.target d b = some t) (s : State E F V) : t.is row entity (home (eval I row entity x s)) := by
  cases x with
  | input name => exact right name t found
  | slot i =>
    simp only [Expr.target] at found
    split at found
    · obtain ⟨-, spawned⟩ := Option.filter_eq_some_iff.mp found
      cases t <;> first | trivial | cases spawned
    · cases found
  | read | pair | call | choose => cases found

-- C4. If the entry names one entity, every command it stands for acts on that entity.
theorem promised (home : V → E) (right : Handled I row entity home d) (ok : declares d b) {t : Target N}
    (s : State E F V) {m : Sent V} (mem : m ∈ issued I row entity b s)
    (only : ∀ e ∈ d.entries, e.kind = m.kind → e.target = m.target → e.targets = [some t]) :
    ∀ v ∈ m.entities, t.is row entity (home v) := by
  obtain ⟨o, h, u, rfl⟩ := fromTree I row entity b s m mem
  obtain ⟨e, listed, kind, target, -, reach, -⟩ := allowed ok h
  have one := only e listed kind target
  intro v at_
  obtain ⟨x, member, rfl⟩ := List.mem_map.mp at_
  simp only [Entry.reaches, one, List.isEmpty_cons, Bool.false_or, Bool.or_eq_true, List.all_eq_true,
    List.contains_iff_mem, List.mem_singleton] at reach
  rcases reach with absent | all
  · cases absent
  · exact rightTarget I row entity home right x (all x member) u

omit [DecidableEq F] [DecidableEq E] in
-- C4. An end that the contract calls sure is an entity of which the rule requires the trait.
theorem sureEnd (ok : declares d b) {o : Issue N F} (mem : o ∈ b.issues) :
    ∃ e ∈ d.entries, e.kind = o.kind ∧ e.target = o.target ∧
      ∀ x trait, (true, x, trait) ∈ e.sure.zip (o.entities.zip o.ends) →
        ∃ t, x.target d b = some t ∧ (t, trait) ∈ d.carries := by
  obtain ⟨e, listed, kind, target, -, -, sure⟩ := allowed ok mem
  refine ⟨e, listed, kind, target, fun x trait here => ?_⟩
  have found := List.all_eq_true.mp sure _ here
  simpa [Option.any_eq_true] using found

end Proofs

section Order

variable (I : E → Meaning V) (entity : N → E) [DecidableEq E] [DecidableEq F]

def outbox (b : Body N F) (slots : Nat → V) : List E → Store (E × F) V → List (E × List (Sent V))
  | [], _ => []
  | r :: rows, s =>
    (r, issued (I r) r entity b ⟨slots, s, false⟩) ::
      outbox b slots rows (run (I r) r entity b ⟨slots, s, false⟩).cells

variable [DecidableEq N] {c : Contract N F} {b : Body N F} {d : Declared N}

private theorem outboxStart (ok : covers c b) (free : c.free) (slots : Nat → V) (rows : List E) (once : rows.Nodup)
    (s : Store (E × F) V) :
    outbox I entity b slots rows s = rows.map fun r => (r, issued (I r) r entity b ⟨slots, s, false⟩) := by
  induction rows generalizing s with
  | nil => rfl
  | cons r rows ih =>
    obtain ⟨new, once⟩ := List.nodup_cons.mp once
    simp only [outbox, ih once, List.map_cons, List.cons.injEq, true_and]
    refine List.map_congr_left fun q mem => ?_
    have ne : r ≠ q := fun eq => new (eq ▸ mem)
    refine congrArg (Prod.mk q) (issuesDepend (I q) q entity ok slots fun k read => ?_)
    exact (coverage (I r) r entity ok slots).unchanged s k fun w => apart entity ok free ne k w read

-- C5. In every order of the rows, each row issues the same.
theorem outboxOrder (ok : covers c b) (free : c.free) (slots : Nat → V) {xs ys : List E} (once : xs.Nodup)
    (perm : xs.Perm ys) (s : Store (E × F) V) :
    (outbox I entity b slots xs s).Perm (outbox I entity b slots ys s) := by
  rw [outboxStart I entity ok free slots xs once, outboxStart I entity ok free slots ys (perm.nodup_iff.mp once)]
  exact perm.map _

variable {T G W : Type} [DecidableEq T] [Inhabited W]

-- `edit` gives the trait and the change that an issue stands for.
def commands (home : V → E) (edit : Sent V → T × Commands.Edit G W) (m : Sent V) : List (Commands.Command E T G W) :=
  m.entities.map fun v => ⟨home v, .edit (edit m).1 (edit m).2⟩

def commitAll (home : V → E) (edit : Sent V → T × Commands.Edit G W) (rows : List (E × List (Sent V)))
    (w : Commands.World E T G W) : Commands.World E T G W :=
  rows.foldl (fun w r => Commands.block w (r.2.flatMap (commands home edit))) w

omit [Inhabited W] [DecidableEq T] in
private theorem ownTargets (home : V → E) (right : ∀ r, Handled (I r) r entity home d) (ok : declares d b)
    (own : d.ownOnly) (edit : Sent V → T × Commands.Edit G W) (r : E) (s : State E F V) :
    ∀ a ∈ (issued (I r) r entity b s).flatMap (commands home edit), a.target = r := by
  intro a mem
  obtain ⟨m, sent, here⟩ := List.mem_flatMap.mp mem
  obtain ⟨v, at_, rfl⟩ := List.mem_map.mp here
  refine promised (I r) r entity home (right r) ok (t := .own) s sent (fun e listed _ _ => ?_) v at_
  have change := List.all_eq_true.mp own e listed
  simp only [Entry.ownChange, Bool.and_eq_true, beq_iff_eq] at change
  exact change.2

-- C6. Changes of the own row give the same traits and values in every order of the rows.
theorem ownAnyOrder (fields : List G) (cover : ∀ g, g ∈ fields) (home : V → E)
    (right : ∀ r, Handled (I r) r entity home d) (edit : Sent V → T × Commands.Edit G W)
    (ok : covers c b) (all : declares d b) (free : c.free) (own : d.ownOnly) (slots : Nat → V) {xs ys : List E}
    (once : xs.Nodup) (perm : xs.Perm ys) (s : Store (E × F) V) (w : Commands.World E T G W) :
    commitAll home edit (outbox I entity b slots xs s) w = commitAll home edit (outbox I entity b slots ys s) w := by
  refine (outboxOrder I entity ok free slots once perm s).foldl_eq' (fun x hx y hy w => ?_) w
  rw [outboxStart I entity ok free slots xs once] at hx hy
  obtain ⟨r, -, rfl⟩ := List.mem_map.mp hx
  obtain ⟨q, -, rfl⟩ := List.mem_map.mp hy
  by_cases same : r = q
  · subst same
    rfl
  · refine Commands.blocksCommute fields cover _ _ (fun a ha b' hb eq => absurd ?_ same) w
    rw [← ownTargets I entity home right all own edit r _ a ha, eq,
      ownTargets I entity home right all own edit q _ b' hb]

end Order

end Cactus.Schedule.Bodies
