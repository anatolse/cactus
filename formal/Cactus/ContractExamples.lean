import Cactus.Contracts

namespace Cactus.Schedule.Contracts.Examples

open Effects

theorem wrongKind :
    missing [.write "Health.hp" "Assign"] [.write "Health.hp" "Accum"] =
      [.write "Health.hp" "Accum"] := by decide

theorem generalKind :
    missing [.write "Health.hp" "General"] [.write "Health.hp" "Accum"] = [] := by decide

theorem missingActions :
    missing [.effect "input" false, .command "remove Marker"]
      [.effect "input" true, .emit "Hit", .command "destroy"] =
      [.effect "input" true, .emit "Hit", .command "destroy"] := by decide

namespace Camera

def active := "std.camera.viewport.Viewport.active"
def logField := "effects.Log.was_active"

def enter : Program Bool :=
  .step (.effect "editor" true) (fun _ => true) fun _ =>
    .step (.read active) id fun enabled =>
      if enabled then .step (.write active "Assign") (fun _ => false) fun _ => .stop
      else .stop

def sample : Program Bool :=
  .step (.read active) id fun enabled =>
    .step (.write logField "Assign") (fun _ => enabled) fun _ => .stop

def declared : Contract := [.effect "editor" true, .effect "editor" false]
def readOnly : Contract := .read active :: declared
def corrected : Contract := .write active "Assign" :: readOnly
def reader : Contract := [.read active, .read logField, .write logField "Assign"]

def start (enabled : Bool) : State Bool :=
  fun k => k == .field active && enabled

theorem uncovered :
    missing declared (execute enter (start true)).1 = [.read active, .write active "Assign"] :=
  by decide

theorem readAloneInsufficient :
    missing readOnly (execute enter (start false)).1 = [] ∧ ¬ Complete readOnly enter := by
  refine ⟨by decide, fun ok => ?_⟩
  have impossible := checked.mpr (ok (start true))
  revert impossible
  decide

theorem violatesFrame : ¬ Sound (declared.map use) (run enter) := by
  intro ok
  have eq := ok.state.unchanged (start true) (.field active) (by simp [access, declared, use])
  revert eq
  decide

private theorem both (x : Bool) : x ∈ [false, true] := by cases x <;> simp

theorem enterComplete : Complete corrected enter := certified both (by decide)

theorem sampleComplete : Complete reader sample := certified both (by decide)

theorem unordered :
    decideBlocks conflict (declared.map use) (reader.map use) none = .free := by decide

theorem mustOrder :
    decideBlocks conflict (corrected.map use) (reader.map use) none = .reject := by decide

def body (h : Bool) := if h then sample else enter
def contract (h : Bool) := if h then reader else corrected

theorem ordered (s : Output Bool) :
    Independent ⟨[false, true], fun a b => !a && b⟩ Same
      (fun xs => xs.foldl (fun w h => pass (run (body h)) w) s) := by
  apply Contracts.checkedSchedules [false, true] contract (fun a _ => some (!a))
    (fun a b => !a && b) body s
  · intro h _
    cases h
    · exact enterComplete
    exact sampleComplete
  decide

theorem differentLogs (s : State Bool) (enabled : s (.field active) = true) :
    (run sample (run enter s).host).host (.field logField) = false ∧
    (run enter (run sample s).host).host (.field logField) = true := by
  unfold active at enabled
  simp [run, execute, sample, enter, put, use, enabled, active, logField]

/-- `Enter` of `checks/effects.cactus`. The contract declares its write; `x = false` joins with `and`. -/
def direct : Program Bool := .step (.write active "Join and") (fun _ => false) fun _ => .stop
def writer : Contract := [.read active, .write active "Join and"]

theorem directComplete : Complete writer direct := certified both (by decide)

theorem directMustOrder :
    decideBlocks conflict (writer.map use) (reader.map use) none = .reject := by decide

theorem directOrdered (s : Output Bool) :
    Independent ⟨[false, true], fun a b => !a && b⟩ Same
      (fun xs => xs.foldl (fun w h => pass (run (if h then sample else direct)) w) s) := by
  apply Contracts.checkedSchedules [false, true] (fun h => if h then reader else writer)
    (fun a _ => some (!a)) (fun a b => !a && b) (fun h => if h then sample else direct) s
  · intro h _
    cases h
    · exact directComplete
    exact sampleComplete
  decide

end Camera

end Cactus.Schedule.Contracts.Examples
