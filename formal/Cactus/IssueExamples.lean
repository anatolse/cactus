import Cactus.Incremental
import Cactus.Issues

namespace Cactus.Schedule.Bodies.IssueExamples

inductive Entity where
  | game
  deriving DecidableEq

inductive Field where
  | power | armed | victim
  deriving DecidableEq

open Entity Field

abbrev Code := Body Entity Field
abbrev Facts := Contract Entity Field

private def own (f : Field) : Expr Entity Field := .read (.own f)
private def self : Expr Entity Field := .input "self"
private def nothing : Expr Entity Field := .input "()"

private def add (trait : String) (to : Expr Entity Field) : Issue Entity Field := ⟨.add, trait, [], [to], [], nothing⟩
private def hit : Issue Entity Field := ⟨.emit, "Hit", [], [own victim], [], own power⟩
private def score : Issue Entity Field := ⟨.set, "Score", ["points"], [.input "Game"], [], .input "1"⟩

-- if armed: emit Hit to victim: power = power
-- set Score on Game: points = 1
-- let bomb = spawn Bomb
-- add Lit to bomb
def strike : Code :=
  .branch (own armed) (.issue hit .done) .done <|
  .issue score <| .issue ⟨.spawn, "Bomb", [], [], [], nothing⟩ <| .set 0 (.input "spawned 0") <|
  .issue (add "Lit" (.slot 0)) .done

def facts : Facts := ⟨[armed, victim, power], [], [], []⟩

private def onHit : Entry Entity := ⟨.emit, "Hit", [], [], []⟩
private def onScore : Entry Entity := ⟨.set, "Score", ["points"], [some (.named game)], []⟩
private def onBomb : Entry Entity := ⟨.spawn, "Bomb", [], [], []⟩
private def onLit : Entry Entity := ⟨.add, "Lit", [], [some (.fresh "Bomb")], []⟩

private def handles : List (String × Target Entity) :=
  [("self", .own), ("Game", .named game), ("spawned 0", .fresh "Bomb")]

private def with_ (entries : List (Entry Entity)) : Declared Entity := ⟨entries, handles, [(.own, "Plot")]⟩

theorem strikeCovered : covers facts strike ∧ declares (with_ [onHit, onScore, onBomb, onLit]) strike := by decide

theorem lostEntryRejected :
    declares (with_ [onScore, onBomb, onLit]) strike = false ∧ declares (with_ [onHit, onBomb, onLit]) strike = false ∧
    declares (with_ [onHit, onScore, onLit]) strike = false ∧
    declares (with_ [onHit, onScore, onBomb]) strike = false := by decide

theorem lostFieldRejected :
    declares (with_ [onHit, { onScore with fields := [] }, onBomb, onLit]) strike = false := by decide

theorem lostDataRejected :
    covers { facts with reads := [armed, victim] } strike = false ∧
    covers { facts with reads := [armed, power] } strike = false := by decide

theorem falsePromiseRejected :
    declares (with_ [onHit, { onScore with targets := [some .own] }, onBomb, onLit]) strike = false ∧
    declares (with_ [onHit, onScore, onBomb, { onLit with targets := [some (.fresh "Other")] }]) strike = false := by
  decide

theorem openTargetCovered :
    declares (with_ [onHit, { onScore with targets := [none] }, onBomb, { onLit with targets := [] }]) strike := by
  decide

-- A second value for the local hides which entity it holds.
theorem changedLocalIsOpen :
    let body : Code := .set 0 (.input "spawned 0") <| .set 0 (own victim) <| .issue (add "Lit" (.slot 0)) .done
    declares (with_ [onLit]) body = false ∧ declares (with_ [{ onLit with targets := [none] }]) body = true := by decide

-- add Owns(self, victim)
theorem onlyRequiredEndIsSure :
    let body : Code := .issue ⟨.add, "Owns", [], [self, own victim], ["Plot", "Farmer"], nothing⟩ .done
    let owns (sure : List Bool) := with_ [⟨.add, "Owns", [], [], sure⟩]
    declares (owns [true, false]) body = true ∧ declares (owns [false, true]) body = false ∧
    declares { owns [true, false] with carries := [] } body = false := by decide

private def numbers (row : Nat) : Meaning Nat where
  input name := if name == "self" then row else 0
  call _ x := x
  pair _ y := y
  truth x := x != 0

private def noNamed : Entity → Nat := fun _ => 9
private def zeros : Nat → Nat := fun _ => 0
private def sentBy (b : Code) (rows : List Nat) (s : Store (Nat × Field) Nat) :=
  ((outbox numbers noNamed b zeros rows s).flatMap (·.2)).map fun m => (m.target, m.entities, m.data)

-- emit Hit: power = power, without a declared read of `power`.
theorem undeclaredDataShows :
    let body : Code := .issue ⟨.emit, "Hit", [], [], [], own power⟩ .done
    covers (⟨[], [], [], []⟩ : Facts) body = false ∧
    sentBy body [1] (fun _ => 0) ≠ sentBy body [1] (fun _ => 5) := by decide

-- Each row issues the same, but a reader of the events sees which row came first.
theorem eventsShowOrder :
    let body : Code := .issue ⟨.emit, "Hit", [], [], [], self⟩ .done
    (facts.free = true) ∧ sentBy body [1, 2] (fun _ => 0) = [("Hit", [], 1), ("Hit", [], 2)] ∧
    sentBy body [2, 1] (fun _ => 0) = [("Hit", [], 2), ("Hit", [], 1)] := by decide

private def mark : Sent Nat → Unit × Commands.Edit Unit Nat := fun m => ((), .add fun _ => m.data)
private def after (b : Code) (rows : List Nat) :=
  commitAll id mark (outbox numbers noNamed b zeros rows fun _ => 7) (fun _ => some fun _ => none) 7 |>.bind (· ())
    |>.map (· ())

-- Every row adds a trait to entity 7, so the last one wins. Such a contract cannot promise the own row.
theorem sharedTargetShowsOrder :
    let body : Code := .issue ⟨.add, "Burning", [], [own victim], [], self⟩ .done
    after body [1, 2] = some 2 ∧ after body [2, 1] = some 1 ∧
    declares (with_ [⟨.add, "Burning", [], [some .own], []⟩]) body = false := by decide

theorem ownMarkerIsOwn :
    let d := with_ [⟨.add, "Burning", [], [some .own], []⟩]
    d.ownOnly = true ∧ declares d (.issue (add "Burning" self) .done : Code) = true := by decide

-- The fields allow running such a row again at any time, and yet it emits once more.
theorem settledRowStillEmits :
    let body : Code := .issue ⟨.emit, "Hit", [], [], [], self⟩ .done
    settles ["self"] (⟨[], [], [], []⟩ : Facts) body = true ∧ body.issues.isEmpty = false ∧
    sentBy body [1, 1] (fun _ => 0) = [("Hit", [], 1), ("Hit", [], 1)] := by decide

end Cactus.Schedule.Bodies.IssueExamples
