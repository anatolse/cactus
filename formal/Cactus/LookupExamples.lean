import Cactus.Lookups
import Cactus.FoldExamples

namespace Cactus.Schedule.Bodies.Examples

open Field

inductive Side where
  | target | partner
  deriving DecidableEq

open Side

-- Entities 0 and 1 are targets, 2 and 3 are partners. `score` is the key of all of them.
private abbrev Four := Fin 4
private abbrev Scenes := Scene (List Four) Four Field Int

-- where: partner.score == target.score and partner.push; target.velocity = partner.request
private def key : Expr Side Field × Expr Side Field := (.read (.named target score), .read (.named partner score))
private def clauses : List (Expr Side Field) :=
  [.call "and" (.pair (equation key.2 key.1) (.read (.named partner push)))]

def matchLayer : Layer Side Field :=
  ⟨⟨[velocity, score, push, request], [(velocity, .assign)],
      [(target, velocity), (target, score), (partner, score), (partner, push), (partner, request)],
      [(target, velocity)]⟩,
    guarded clauses (.write (.named target velocity) (.read (.named partner request)) .done), [], some target⟩

theorem matchLayered : layered [] [matchLayer] = true ∧ matchLayer.looks partner = true := by decide

theorem matchKeyed : keyed clauses (target, "@b") (partner, "@a") key = true := by decide

-- A key that is no clause, that is only one branch of an `or`, or that reads the other entity.
theorem keysRefused :
    let ok := fun cs => keyed cs (target, "@b") (partner, "@a")
    let loud : Expr Side Field := .read (.named partner push)
    ok clauses (key.1, .read (.named partner request)) = false ∧
      ok [.call "or" (.pair (equation key.1 key.2) loud)] key = false ∧
      ok [equation key.1 (.input "@b")] (key.1, .input "@b") = false ∧
      ok [equation key.2 key.2] (key.2, key.2) = false := by decide

private def pairOf (t p : Four) : Run Side Four Int :=
  ⟨whole, t, fun n => if n = target then t else p, fun _ => 0⟩

private def lookup (most : Nat) : Lookup (List Four) Side Four Field Int Int where
  toLayer := matchLayer
  partner := partner
  gate _ := true
  targets m := m.filter (· < 2)
  partners m := m.filter (2 ≤ ·)
  targetKey w e := w.cells (e, score)
  partnerKey w e := w.cells (e, score)
  pick w e ps := ((ps.filter fun p => w.cells (p, push) != 0).take most).map (pairOf e)

private theorem reads (f : Field) (h : f ∈ matchLayer.reads := by decide) {w v : Scenes} {e : Four}
    (same : (lookup 1).own w e = (lookup 1).own v e) : w.cells (e, f) = v.cells (e, f) := congrFun same ⟨f, h⟩

theorem lookupLawful : (lookup 1).Lawful where
  gates _ _ _ _ := rfl
  targetKeys same := reads score (same := same)
  partnerKeys same := reads score (same := same)
  picks _ others := by
    simp only [lookup]
    rw [List.filter_congr fun p mem => by rw [reads push (same := others p mem)]]
  names r mem := by
    obtain ⟨p, taken, rfl⟩ := List.mem_map.mp mem
    refine ⟨fun n binding => ?_, ?_⟩
    · obtain rfl : target = n := by simpa [lookup, matchLayer] using binding
      simp [pairOf]
    · simpa [pairOf, lookup] using (List.mem_filter.mp (List.mem_of_mem_take taken)).1

theorem lookupIsLayer : (lookup 1).member.Sees := lookupSees lookupLawful matchLayered.2

private def idle : Outside (List Four) Four Field Int := ⟨id, fun _ _ => true⟩

private theorem lookupHolds : Holds [(lookup 1).member] fun k => k.2 = velocity := by
  constructor
  · simp [Lookup.member, lookup, matchLayer, Layer.written]
  · intro k held
    exact ⟨_, List.mem_singleton_self _, by simp [Lookup.member, lookup, matchLayer, Layer.written, held]⟩

private theorem lookupCalm : Phase.Calm [(lookup 1).member] (fun k => k.2 = velocity) [((lookup 1).member, idle)] :=
  ⟨fun _ _ no => by simp [idle] at no,
    ⟨fun _ => rfl, fun _ _ _ => rfl, fun _ _ _ same k off => same k off, fun _ _ _ _ _ _ => rfl⟩, trivial⟩

private def turn (change : Scenes → Scenes) (dirty : Four → Bool) : Turn (List Four) Side Four Field Int :=
  ⟨change, dirty, whole.input, [((lookup 1).member, idle)]⟩

-- Any later change of fields and members: it is enough to run what the old and the new keys name.
theorem lookupRuns (change : Scenes → Scenes) (changed : Four → Bool) (w : Scenes) :
    let ran := sweep [] whole.input (fun _ => true) [((lookup 1).member, idle)] w
    (∀ e, changed e = false → (∀ f ∈ matchLayer.reads, (change ran).cells (e, f) = w.cells (e, f)) ∧
      (change ran).cells (e, velocity) = ran.cells (e, velocity)) →
    (change ran).outside.filter (!changed ·) = w.outside.filter (!changed ·) →
    let dirty := (lookup 1).noted changed w (change ran)
    turns [] (·.dirty) [turn change dirty] ran = turns [] (fun _ _ => true) [turn change dirty] ran := by
  intro ran cells members dirty
  have narrow : ∀ p : Four → Bool, ((change ran).outside.filter p).filter (!changed ·) =
      (w.outside.filter p).filter (!changed ·) := fun p => by
    have swap : ∀ ls : List Four, (ls.filter p).filter (!changed ·) = (ls.filter (!changed ·)).filter p := fun ls => by
      simp only [List.filter_filter, Bool.and_comm]
    rw [swap, swap, members]
  have own : ∀ e, changed e = false → (lookup 1).own w e = (lookup 1).own (change ran) e := fun e still =>
    funext fun f => ((cells e still).1 f.1 f.2).symm
  have one : ∀ {e}, changed e = false → ∀ ls : List Four,
      (ls.filter (· < 2)).filter (· = e) = ((ls.filter (· < 2)).filter (!changed ·)).filter (· = e) :=
    fun {e} still ls => by
      rw [List.filter_filter (l := ls.filter _)]
      refine List.filter_congr fun x _ => ?_
      by_cases h : x = e <;> simp [h, still]
  have targets : ∀ e, changed e = false → ((lookup 1).targets w.outside).filter (· = e) =
      ((lookup 1).targets (change ran).outside).filter (· = e) := fun e still => by
    simp only [lookup]
    rw [one still, one still, narrow]
  exact changedPairs lookupLawful matchLayered.2 matchLayered.1 lookupHolds _ rfl lookupCalm
    [turn change dirty] (by simp [turn, lookupCalm]) w ⟨⟨changed,
      ⟨rfl, own, targets, (narrow _).symm, fun e still f held => by
        obtain rfl : f = velocity := held
        exact (cells e still).2⟩,
      fun _ quiet => quiet⟩, trivial⟩

-- A rule over single entities below the rule with a key.
def lowLayer : Layer Side Field :=
  ⟨⟨[velocity, best], [(velocity, .assign)], [], []⟩, .write (.own velocity) (.read (.own best)) .done, [], none⟩

theorem mixedGroup :
    layered [] [lowLayer, matchLayer] = true ∧ ∀ l ∈ [rowMember lowLayer (id : List Four → List Four) (fun _ => true)
      (fun _ => whole) (fun _ => 0) (fun _ => 0), (lookup 1).member], l.Sees := by
  refine ⟨by decide, ?_⟩
  simp only [List.mem_cons, List.not_mem_nil, or_false, forall_eq_or_imp, forall_eq]
  exact ⟨rowSees _ rfl _ _ (fun _ _ _ _ => rfl) .., lookupIsLayer⟩

private def before : Scenes :=
  ⟨[0, 1, 2, 3], fun
    | (e, score) => if e = 1 then 2 else 1
    | (_, push) => 1
    | (e, request) => if e = 2 then 5 else 7
    | _ => 0⟩

private def set (e : Four) (field : Field) (value : Int) (w : Scenes) : Scenes :=
  { w with cells := fun k => if k = (e, field) then value else w.cells k }

-- The velocity of one target after a change: for the given targets only, then for all.
private def outcome (change : Scenes → Scenes) (dirty : Four → Bool) (shown : Four)
    (l : Lookup (List Four) Side Four Field Int Int := lookup 1) : Int × Int :=
  let phase := [(l.member, idle)]
  let ran := sweep [] whole.input (fun _ => true) phase before
  ((sweep [] whole.input dirty phase (change ran)).cells (shown, velocity),
    (sweep [] whole.input (fun _ => true) phase (change ran)).cells (shown, velocity))

private def moved : Scenes → Scenes := set 2 score 2

-- Partner 2 goes from target 0 to target 1.
theorem bothKeys :
    let dirty := (lookup 1).noted (· == 2) before (moved before)
    (dirty 0 && dirty 1) = true ∧ outcome moved dirty 0 = (7, 7) ∧ outcome moved dirty 1 = (5, 5) := by decide

theorem lostOldKey : outcome moved (· == 1) 0 = (5, 7) := by decide

theorem lostNewKey : outcome moved (· == 0) 1 = (0, 5) := by decide

-- Partner 2 passes key 2 on its way to key 3, and target 1 need not run.
theorem movedTwice :
    let twice := set 2 score 3 ∘ moved
    let dirty := (lookup 1).noted (· == 2) before (twice before)
    (dirty 0, dirty 1) = (true, false) ∧ outcome twice dirty 0 = (7, 7) ∧ outcome twice dirty 1 = (0, 0) := by decide

-- Two partners pass a test of halves, and a key of whole numbers finds only one.
theorem keyAndTest :
    let passes := fun p : Nat => p / 2 == 1
    let same := fun p : Nat => p == 2
    ([3, 2].filter passes).take 1 = [3] ∧ (([3, 2].filter same).filter passes).take 1 = [2] := by decide

-- limit: 1 per partner: each partner takes its first target, so target 1 depends on the key of target 0.
private def perPartner : Choice (List Four) Side Four Field Int := fun w =>
  (w.outside.filter (2 ≤ ·)).flatMap fun p =>
    ((w.outside.filter fun t => decide (t < 2) && w.cells (t, score) == w.cells (p, score)).take 1).map (pairOf · p)

theorem limitPerPartner :
    let start := set 1 score 1 before
    let runs := fun (w : Scenes) => (perPartner w).map (·.row)
    (runs start).contains 1 = false ∧ (runs (set 0 score 9 start)).contains 1 = true := by decide

-- target.velocity = partner.request, and a named entity gives a third value.
def thirdLayer : Layer Side Field :=
  { matchLayer with body := guarded clauses (.write (.named target velocity) (.read (.own best)) .done) }

theorem thirdRefused : thirdLayer.looks partner = false := by decide

end Cactus.Schedule.Bodies.Examples
