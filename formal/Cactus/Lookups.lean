import Cactus.Folds

namespace Cactus.Schedule.Bodies

variable {N F E V M K : Type}

section Decision

variable [DecidableEq N] [DecidableEq F]

-- The body, its clauses included, reads only the written binding and `partner`.
def Layer.looks (l : Layer N F) (partner : N) : Bool := l.binding.isSome && l.body.reads.all fun
  | .own _ => false
  | .named n _ => l.binding == some n || n == partner

-- An expression about one side of a pair. `foreign` is the input that names the other entity.
def Expr.within (n : N) (foreign : String) : Expr N F → Bool
  | .input name => name != foreign
  | .slot _ | .read (.own _) => false
  | .read (.named m _) => m == n
  | .pair x y => x.within n foreign && y.within n foreign
  | .call _ x => x.within n foreign
  | .choose c x y => c.within n foreign && x.within n foreign && y.within n foreign

def Expr.ands : Expr N F → List (Expr N F)
  | .call name (.pair x y) => if name = "and" then x.ands ++ y.ands else [.call name (.pair x y)]
  | x => [x]

def equation (x y : Expr N F) : Expr N F := .call "==" (.pair x y)

-- Every pair that passes the clauses has equal keys. The first side of `key` belongs to the target.
def keyed (clauses : List (Expr N F)) (target partner : N × String) (key : Expr N F × Expr N F) : Bool :=
  key.1.within target.1 partner.2 && key.2.within partner.1 target.2 &&
    (clauses.flatMap Expr.ands).any fun c => c == equation key.1 key.2 || c == equation key.2 key.1

end Decision

-- A rule that finds the partners of a target by an equal key. `pick` holds the other clauses and the limit.
structure Lookup (M N E F V K : Type) extends Layer N F where
  partner : N
  gate : Scene M E F V → Bool
  targets : M → List E
  partners : M → List E
  targetKey : Scene M E F V → E → K
  partnerKey : Scene M E F V → E → K
  pick : Scene M E F V → E → List E → List (Run N E V)

section Proof

variable (l : Lookup M N E F V K)

-- What the rule reads of one entity, on either side.
def Lookup.own (w : Scene M E F V) (e : E) : {f // f ∈ l.reads} → V := fun f => w.cells (e, f.1)

structure Lookup.Lawful : Prop where
  gates : ∀ w v, w.outside = v.outside → (∀ e, ∀ f ∈ l.asks, w.cells (e, f) = v.cells (e, f)) → l.gate w = l.gate v
  targetKeys : ∀ {w v e}, l.own w e = l.own v e → l.targetKey w e = l.targetKey v e
  partnerKeys : ∀ {w v e}, l.own w e = l.own v e → l.partnerKey w e = l.partnerKey v e
  picks : ∀ {w v e ps}, l.own w e = l.own v e → (∀ p ∈ ps, l.own w p = l.own v p) → l.pick w e ps = l.pick v e ps
  names : ∀ {w e ps}, ∀ r ∈ l.pick w e ps, (∀ n, l.binding = some n → r.entity n = e) ∧ r.entity l.partner ∈ ps

variable [DecidableEq E] [DecidableEq K]

def Lookup.found (w : Scene M E F V) (e : E) : List E :=
  (l.partners w.outside).filter fun p => l.partnerKey w p = l.targetKey w e

def Lookup.member : Member M N E F V where
  toLayer := l.toLayer
  choose w := if l.gate w then (l.targets w.outside).flatMap fun e => l.pick w e (l.found w e) else []
  View := Bool × List E × ({f // f ∈ l.reads} → V) × List (E × ({f // f ∈ l.reads} → V))
  view w e := (l.gate w, (l.targets w.outside).filter (· = e), l.own w e, (l.found w e).map fun p => (p, l.own w p))

variable {l}

omit [DecidableEq E] [DecidableEq K] in
private theorem listed {w v : Scene M E F V} {ps qs : List E}
    (same : ps.map (fun p => (p, l.own w p)) = qs.map fun p => (p, l.own v p)) :
    ps = qs ∧ ∀ p ∈ ps, l.own w p = l.own v p := by
  obtain rfl : ps = qs := by simpa [Function.comp_def] using congrArg (List.map Prod.fst) same
  exact ⟨rfl, fun p mem => congrArg Prod.snd (List.map_inj_left.mp same p mem)⟩

private theorem oneTarget (law : l.Lawful) {n : N} (binding : l.binding = some n) (w : Scene M E F V) (e : E)
    (ts : List E) :
    (ts.flatMap fun t => l.pick w t (l.found w t)).filter (l.member.target · = e) =
      (ts.filter (· = e)).flatMap fun _ => l.pick w e (l.found w e) := by
  induction ts with
  | nil => rfl
  | cons t rest ih =>
    have aim : ∀ r ∈ l.pick w t (l.found w t), l.member.target r = t := fun r mem => by
      simpa [Member.target, Lookup.member, binding] using (law.names r mem).1 n binding
    rw [List.flatMap_cons, List.filter_append, ih]
    by_cases hit : t = e
    · subst hit
      rw [List.filter_eq_self.mpr fun r mem => by simpa using aim r mem]
      simp
    · rw [List.filter_eq_nil_iff.mpr fun r mem => by simpa [aim r mem] using hit]
      simp [hit]

-- K2. A rule that finds pairs by a key can be a layer.
theorem lookupSees [DecidableEq N] (law : l.Lawful) (looks : l.looks l.partner) : l.member.Sees := by
  simp only [Layer.looks, Bool.and_eq_true, Option.isSome_iff_exists, List.all_eq_true] at looks
  obtain ⟨⟨n, binding⟩, reads⟩ := looks
  constructor
  · intro w v e same
    simp only [Lookup.member, Prod.mk.injEq] at same
    obtain ⟨gates, targets, own, found⟩ := same
    obtain ⟨equal, others⟩ := listed found
    have runs := fun w : Scene M E F V => oneTarget law binding w e (l.targets w.outside)
    simp only [Lookup.member, gates]
    split
    · refine (runs w).trans (Eq.trans ?_ (runs v).symm)
      rw [targets, ← equal, law.picks own others]
    · rfl
  · intro w v e same r mem hit p read
    simp only [Lookup.member, Prod.mk.injEq] at same
    obtain ⟨-, -, own, found⟩ := same
    obtain ⟨equal, others⟩ := listed found
    simp only [Lookup.member] at mem
    split at mem
    case isFalse => simp at mem
    obtain ⟨t, -, picked⟩ := List.mem_flatMap.mp mem
    obtain ⟨names, partner⟩ := law.names r picked
    have aim : t = e := by simpa [Member.target, Lookup.member, binding, names n binding] using hit
    subst aim
    have at_ : ∀ {x}, l.own w x = l.own v x → w.cells (x, p.field) = v.cells (x, p.field) := fun same =>
      congrFun same ⟨p.field, List.mem_append_left _ (List.mem_map_of_mem read)⟩
    have side := reads p read
    cases p with
    | own f => simp at side
    | named m f =>
      simp only [Bool.or_eq_true, beq_iff_eq] at side
      rcases side with target | rfl
      · simpa [cell, names m target, Place.field] using at_ own
      · exact at_ (others _ partner)
  · intro w v outside same e
    have own : ∀ x, l.own w x = l.own v x := fun x => funext fun f => same x f.1 f.2
    simp only [Lookup.member, Lookup.found, Prod.mk.injEq, outside, own, law.targetKeys (own e),
      fun x => law.partnerKeys (own x), and_true]
    exact law.gates w v outside fun a f ask => same a f (List.mem_append_right _ ask)

-- The targets that a run looks up: the changed ones, and those under the old and the new key of a changed partner.
def Lookup.noted (l : Lookup M N E F V K) (changed : E → Bool) (w v : Scene M E F V) (e : E) : Bool :=
  changed e || (l.partners w.outside).any (fun p => changed p && l.partnerKey w p = l.targetKey v e) ||
    (l.partners v.outside).any (fun p => changed p && l.partnerKey v p = l.targetKey v e)

-- K1. An entity that is not looked up keeps its partners, their order and their values.
theorem oldAndNewKeys (law : l.Lawful) {changed : E → Bool} {w v : Scene M E F V} (gates : l.gate w = l.gate v)
    (own : ∀ e, changed e = false → l.own w e = l.own v e)
    (targets : ∀ e, changed e = false → (l.targets w.outside).filter (· = e) = (l.targets v.outside).filter (· = e))
    (partners : (l.partners w.outside).filter (!changed ·) = (l.partners v.outside).filter (!changed ·))
    {e : E} (left : l.noted changed w v e = false) : l.member.view v e = l.member.view w e := by
  simp only [Lookup.noted, Bool.or_eq_false_iff, List.any_eq_false, Bool.and_eq_true, decide_eq_true_eq] at left
  obtain ⟨⟨quiet, before⟩, after⟩ := left
  have key := law.targetKeys (own e quiet)
  have calm : ∀ u : Scene M E F V, (∀ p ∈ l.partners u.outside, ¬ (changed p ∧ l.partnerKey u p = l.targetKey v e)) →
      ((l.partners u.outside).filter fun p => l.partnerKey u p = l.targetKey v e) =
        ((l.partners u.outside).filter (!changed ·)).filter fun p => l.partnerKey u p = l.targetKey v e := by
    intro u none
    rw [List.filter_filter]
    refine List.filter_congr fun p mem => ?_
    have := none p mem
    cases h : changed p <;> simp_all
  have found : l.found w e = l.found v e := by
    simp only [Lookup.found, key]
    rw [calm w before, calm v after, partners]
    refine List.filter_congr fun p mem => ?_
    rw [law.partnerKeys (own p (by simpa using (List.mem_filter.mp mem).2))]
  simp only [Lookup.member, Prod.mk.injEq, gates, targets e quiet, own e quiet, found, true_and]
  refine List.map_congr_left fun p mem => ?_
  obtain ⟨inside, equal⟩ := List.mem_filter.mp mem
  have still : changed p = false := by
    cases h : changed p
    · rfl
    · exact (after p inside ⟨h, by simpa using equal⟩).elim
  rw [own p still]

-- What a record says about the start `v` of an activation, the start `w` of the one before, and its end `last`.
structure Lookup.Recorded (l : Lookup M N E F V K) (held : E × F → Prop) (changed : E → Bool)
    (w last v : Scene M E F V) : Prop where
  gates : l.gate w = l.gate v
  own : ∀ e, changed e = false → l.own w e = l.own v e
  targets : ∀ e, changed e = false → (l.targets w.outside).filter (· = e) = (l.targets v.outside).filter (· = e)
  partners : (l.partners w.outside).filter (!changed ·) = (l.partners v.outside).filter (!changed ·)
  results : ∀ e, changed e = false → ∀ f, held (e, f) → v.cells (e, f) = last.cells (e, f)

-- Each activation runs at least the targets that a complete record leads to.
def Lookup.Followed [DecidableEq N] [DecidableEq F] (l : Lookup M N E F V K) (fixed : List String)
    (held : E × F → Prop) :
    List (Turn M N E F V) → Scene M E F V → Scene M E F V → Prop
  | [], _, _ => True
  | t :: rest, w, last =>
    (∃ changed, l.Recorded held changed w last (t.change last) ∧
      ∀ e, t.dirty e = false → l.noted changed w (t.change last) e = false) ∧
    l.Followed fixed held rest (t.change last) (sweep fixed t.input (fun _ => true) t.phase (t.change last))

-- K4. Running the pairs of changed rows equals running all pairs.
theorem changedPairs [DecidableEq N] [DecidableEq F] {fixed : List String} (law : l.Lawful)
    (looks : l.looks l.partner) (ok : layered fixed [l.toLayer]) {held : E × F → Prop} (holds : Holds [l.member] held)
    (input : String → V) {phase : Phase M N E F V} (layers : phase.map (·.1) = [l.member])
    (calm : phase.Calm [l.member] held) (later : List (Turn M N E F V))
    (fits : ∀ t ∈ later, t.phase.map (·.1) = [l.member] ∧ t.phase.Calm [l.member] held) (w : Scene M E F V)
    (followed : l.Followed fixed held later w (sweep fixed input (fun _ => true) phase w)) :
    turns fixed (·.dirty) later (sweep fixed input (fun _ => true) phase w) =
      turns fixed (fun _ _ => true) later (sweep fixed input (fun _ => true) phase w) := by
  have compared : ∀ (later : List (Turn M N E F V)) (w last : Scene M E F V), l.Followed fixed held later w last →
      Compared fixed [l.member] held later w last := by
    intro later
    induction later with
    | nil => exact fun _ _ _ => trivial
    | cons t rest ih =>
      intro w last ⟨⟨changed, record, found⟩, next⟩
      refine ⟨fun e quiet => ⟨fun m mem => ?_, record.results e ?_⟩, ih _ _ next⟩
      · obtain rfl := List.mem_singleton.mp mem
        exact oldAndNewKeys law record.gates record.own record.targets record.partners (found e quiet)
      · have quiet := found e quiet
        simp only [Lookup.noted, Bool.or_eq_false_iff] at quiet
        exact quiet.1.1
  exact comparedEqualsAll (by simpa [Lookup.member] using ok) (by simpa using lookupSees law looks) holds input layers calm
    later fits w (compared later w _ followed)

end Proof

section Key

variable [DecidableEq N] [DecidableEq F]

-- The two laws about operations that a key needs.
structure Meaning.Tests (I : Meaning V) : Prop where
  both : ∀ {x y}, I.truth (I.call "and" (I.pair x y)) → I.truth x ∧ I.truth y
  equal : ∀ {x y}, I.truth (I.call "==" (I.pair x y)) → x = y

omit [DecidableEq N] [DecidableEq F] in
private theorem andParts {I : Meaning V} (tests : I.Tests) (row : E) (entity : N → E) (s : State E F V)
    (c : Expr N F) (holds : I.truth (eval I row entity c s)) :
    ∀ x ∈ c.ands, I.truth (eval I row entity x s) := by
  fun_induction Expr.ands c with
  | case1 x y left right =>
    obtain ⟨one, two⟩ := tests.both holds
    intro z mem
    rcases List.mem_append.mp mem with h | h
    · exact left one z h
    · exact right two z h
  | case2 => simpa using holds
  | case3 => simpa using holds

-- A pair that passes the clauses is found by its key.
theorem keyHolds {clauses : List (Expr N F)} {target partner : N × String} {key : Expr N F × Expr N F}
    (ok : keyed clauses target partner key) {I : Meaning V} (tests : I.Tests) (row : E) (entity : N → E)
    (s : State E F V) (holds : ∀ c ∈ clauses, I.truth (eval I row entity c s)) :
    eval I row entity key.1 s = eval I row entity key.2 s := by
  simp only [keyed, Bool.and_eq_true, List.any_eq_true, List.mem_flatMap, Bool.or_eq_true, beq_iff_eq] at ok
  obtain ⟨-, x, ⟨c, mem, part⟩, equal⟩ := ok
  have := andParts tests row entity s c (holds c mem) x part
  rcases equal with rfl | rfl
  · exact tests.equal this
  · exact (tests.equal this).symm

-- The value of a side does not depend on the other entity.
omit [DecidableEq F] in
theorem sideAlone {n : N} {foreign : String} {x : Expr N F} (side : x.within n foreign) {I J : Meaning V}
    (same : I.call = J.call ∧ I.pair = J.pair ∧ I.truth = J.truth)
    (inputs : ∀ name, name ≠ foreign → I.input name = J.input name) {row other : E} {one two : N → E}
    {s t : State E F V} (cells : ∀ f, .named n f ∈ x.reads → s.cells (one n, f) = t.cells (two n, f)) :
    eval I row one x s = eval J other two x t := by
  obtain ⟨calls, pairs, truths⟩ := same
  induction x with
  | input name => exact inputs name (by simpa [Expr.within] using side)
  | slot => simp [Expr.within] at side
  | read p =>
    cases p with
    | own => simp [Expr.within] at side
    | named m f =>
      obtain rfl : m = n := by simpa [Expr.within] using side
      exact cells f (by simp [Expr.reads])
  | pair x y left right =>
    simp only [Expr.within, Bool.and_eq_true] at side
    simp only [eval, pairs, left side.1 fun f h => cells f (by simp [Expr.reads, h]),
      right side.2 fun f h => cells f (by simp [Expr.reads, h])]
  | call _ x ih => simp only [eval, calls, ih side cells]
  | choose c x y test left right =>
    simp only [Expr.within, Bool.and_eq_true] at side
    simp only [eval, truths, test side.1.1 fun f h => cells f (by simp [Expr.reads, h]),
      left side.1.2 fun f h => cells f (by simp [Expr.reads, h]),
      right side.2 fun f h => cells f (by simp [Expr.reads, h])]

-- Looking up by the key loses no pair, so the first pair that passes is the same.
theorem keyOnly {A : Type} (passes key : A → Bool) (holds : ∀ p, passes p → key p) (ps : List A) :
    (ps.filter key).filter passes = ps.filter passes := by
  rw [List.filter_filter]
  refine List.filter_congr fun p _ => ?_
  have := holds p
  cases h : passes p <;> simp_all

end Key

end Cactus.Schedule.Bodies
