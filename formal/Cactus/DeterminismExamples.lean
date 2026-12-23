import Cactus.Determinism
import Cactus.FieldExamples
import Cactus.ContractExamples

namespace Cactus.Schedule.Determinism.Examples

open Cactus.Activation Occurrences Fields.Examples

inductive Job where
  | red | blue | onRed | onBlue
  deriving DecidableEq

open Job

def points : Job → Int32
  | red => 1
  | blue => 2
  | onRed => 4
  | onBlue => 8

theorem allKeys (k : Field) : k ∈ keys := by cases k <;> simp [keys]

def score := fields wrapping keys allKeys (fun h => add (points h))

abbrev Cmd := Hierarchy.Command Bool Unit Unit Bool

def issue : Job → List Cmd
  | red => [.detach false]
  | blue => [.detach true]
  | _ => []

def flag : Job → String
  | red | onRed => "Red.ready"
  | blue | onBlue => "Blue.ready"

def body (h : Job) : Contracts.Program Bool :=
  if h == red || h == blue then
    .step (.effect "input" false) id fun pressed =>
      .step (.write (flag h) "Assign") (fun _ => pressed) fun _ => .stop
  else .step (.read (flag h)) id fun enabled =>
    if enabled then .step (.effect (flag h) true) (fun _ => true) fun _ => .stop
    else .stop

def contract (h : Job) : Contracts.Contract :=
  if h == red || h == blue then [.effect "input" false, .write (flag h) "Assign"]
  else [.read (flag h), .effect (flag h) true]

theorem complete (h : Job) : Contracts.Complete (contract h) (body h) := by
  apply Contracts.certified (values := [false, true]) (by intro b; cases b <;> simp)
  cases h <;> decide

abbrev World := Store Field Int32 × Hierarchy.State Bool Unit Unit Bool × Observed Bool

noncomputable def ops : Passes Job World :=
  score.product ((commands [()] (by simp) issue).product (programs contract body complete))

def plan : Plan Job where
  members := [red, blue]
  edge _ _ := false
  graph
    | red => [⟨onRed, .event, false⟩]
    | blue => [⟨onBlue, .event, false⟩]
    | _ => []
  depth := 0
  layers := [⟨.now 0 1, fun h => if h == red then [onRed] else [onBlue]⟩]

theorem accepted : plan.check ops = true := by decide

theorem bothOrders (s : World) :
    plan.play ops s [red, blue] = plan.play ops s [blue, red] := by
  obtain ⟨legal, same⟩ := plan.verified ops accepted s
  exact same _ _ legal ⟨.swap _ _ _, by simp [Ordered, Plan.group, plan]⟩

theorem unknownJobRejected : { plan with graph := fun _ => [] }.check ops = false := by decide

theorem fieldRejected :
    plan.check (fields wrapping keys allKeys (fun _ => stopPass)) = false := by decide

theorem downstreamRejected :
    let clash := fields wrapping keys allKeys fun h =>
      if h == onRed || h == onBlue then stopPass else add (points h)
    plan.check clash = false := by decide

theorem delayedRejected :
    let delayed := { plan with
      graph := fun _ => [⟨onRed, .event, true⟩]
      layers := [⟨.delayed, fun _ => [onRed]⟩] }
    let clash := fields wrapping keys allKeys fun h =>
      if h == onRed then stopPass else add (points h)
    delayed.check clash = false := by decide

theorem commandsRejected :
    let race := commands [()] (by simp) (fun h => if h == red then
      [Hierarchy.Command.destroy false] else [(.detach true : Cmd)])
    plan.check race = false := by decide

theorem effectRejected :
    let act := programs (fun _ : Job => [.effect "input" true])
      (fun _ => Contracts.Program.step (.effect "input" true) Bool.not (fun _ => .stop))
      (fun _ => Contracts.certified (values := [false, true])
        (by intro b; cases b <;> simp) (by decide))
    plan.check act = false := by decide

theorem missingNativeWrite :
    ¬ Contracts.Complete Contracts.Examples.Camera.declared Contracts.Examples.Camera.enter :=
  fun complete => Contracts.Examples.Camera.violatesFrame (Contracts.sound complete)

open Contracts.Examples.Camera in
theorem cameraRejected :
    let p : Plan Bool := ⟨[false, true], fun _ _ => false, fun _ => [], 0, []⟩
    let camera := programs Contracts.Examples.Camera.contract Contracts.Examples.Camera.body
      (by intro h; cases h; exact enterComplete; exact sampleComplete)
    p.check camera = false := by decide

def beginWork : Work Job := ⟨[red, blue], [], [], 0⟩
def pending : Work Job := ⟨[], [], [red, blue], 0⟩

variable {S : Type}

def scenario (actions : Passes Job S) : Machine Job S where
  plan w _ := if w.ready.isEmpty then { plan with members := [], layers := [] } else plan
  ops _ _ := actions
  advance w s := (if w.ready.isEmpty then finished else pending, s)

noncomputable def exampleMachine := scenario ops

def inv (w : Work Job) (_ : S) := w = beginWork ∨ w = pending ∨ w = finished

def delivery (a b : Job) := ∃ e ∈ plan.graph a, e.consumer = b

theorem scenarioValid (actions : Passes Job S) (ok : plan.check actions) :
    (scenario actions).Valid delivery inv := by
  rintro w s (rfl | rfl | rfl) active
  · refine ⟨ok, ?_, Or.inr (Or.inl rfl)⟩
    exact Step.generation (edge := delivery) (jobs := [red, blue]) (waiting := [])
      (commands := []) (k := 0) (emitted := []) (issued := [red, blue])
      (by simp) (by simp [From]) (by simp)
  · refine ⟨?_, ?_, Or.inr (Or.inr rfl)⟩
    · rfl
    exact Step.commit (edge := delivery) (commands := [red, blue]) (delivered := [])
      (kept := []) (k := 0) (by simp) (by simp [From]) (by simp)
  exact (active rfl).elim

theorem valid : exampleMachine.Valid delivery inv := scenarioValid ops accepted

theorem uniqueResult (s : World) :
    ∃ out, exampleMachine.Runs beginWork s out ∧
      (∀ other, exampleMachine.Runs beginWork s other → other = out) ∧
      ∀ path, path 0 = (beginWork, s) → exampleMachine.Follows path →
        ∃ n, path n = (finished, out) :=
  exampleMachine.determinate _ inv [red, blue, onRed, onBlue]
    (by intro h; cases h <;> simp) valid beginWork s (.inl rfl)

theorem finalScore (tree : Hierarchy.State Bool Unit Unit Bool) (host : Observed Bool)
    (out : World) (path : exampleMachine.Runs beginWork (fun _ => 0, tree, host) out) :
    out.1 .x = 15 := by
  let start : World := (fun _ => 0, tree, host)
  obtain ⟨_, _, unique, _⟩ := uniqueResult start
  have canonical : exampleMachine.Runs beginWork start (plan.play ops start plan.members) :=
    .more (by simp [beginWork, finished]) plan.members (plan.verified ops accepted start).1
      (.more (by simp [exampleMachine, scenario, Machine.resume, beginWork, pending, finished]) []
        ⟨.refl _, .nil⟩ (.done _))
  rw [(unique _ path).trans (unique _ canonical).symm]
  rfl

end Cactus.Schedule.Determinism.Examples
