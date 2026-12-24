import Cactus.Keep

namespace Cactus.Keep.Examples

def fields : List (Field Int Unit) := [⟨id, fun _ => ()⟩]
def board : World Unit := fun _ => .available ⟨0, 4⟩
def gone : World Unit := fun _ => .unavailable

def update := step fields

theorem valid : update none (.write 3 board) = some 3 := by rfl
theorem upperBound : update (some 3) (.write 4 board) = some 3 := by rfl
theorem newcomer : update none (.write 4 board) = none := by rfl
theorem recovery : update (update none (.write 4 board)) (.write 2 board) = some 2 := by rfl
theorem lostContainer : update (update none (.write 3 board)) (.write 2 gone) = some 3 := by rfl
theorem leaves : update (update (some 3) (.write 4 board)) .remove = none := by rfl

theorem historyAfterLoss : Valid fields (some 3) [(3, board)] := by
  exact validRun fields [.write 3 board, .skip, .write 2 gone]
    (s := none) (history := []) (by simp [Valid])

def pending : World Unit := fun _ => .pending

theorem spawnSuccess : Ref.atKeep 1 2 (some ⟨0, 4⟩) = board () := by rfl
theorem spawnFailure : Ref.atKeep 1 2 none = gone () := by rfl
theorem spawnTooLate : Ref.atKeep 2 1 (some ⟨0, 4⟩) = pending () := by rfl

theorem pendingCanResolve : Ref.Evolves (pending ()) (board ()) :=
  .spawn .refl (some ⟨0, 4⟩)

theorem pendingCounterexample :
    update (update none (.write 2 pending)) (.write 2 board) ≠
    update none (.write 2 pending) := by decide

theorem bothFail : update (update none (.write 4 board)) (.write 4 board) = none := by rfl
theorem bothPass : update (update none (.write 2 board)) (.write 2 board) = some 2 := by rfl
theorem passesThenFails :
    update (update none (.write 2 board)) (.write 2 gone) = some 2 := by rfl

theorem changedCandidate :
    update (update none (.write 4 board)) (.write 2 board) ≠
    update none (.write 4 board) := by decide

theorem interveningRemoval :
    let removed := update (update none (.write 2 board)) .remove
    update removed (.write 2 board) ≠ removed := by decide

theorem lossAllowsSkip (s : Slot Int) :
    update (update s (.write 2 board)) (.write 2 gone) = update s (.write 2 board) := by
  apply skipSettled
  intro f _
  exact ⟨by simp [board], .lose .refl⟩

-- Two recipients: `true` is evaluated again, `false` is not.
def firstRun : Bool → Command Int Unit := fun _ => .write 2 board
def secondRun : Bool → Command Int Unit
  | true => .write 4 board
  | false => .write 2 gone
def changedRun : Bool → Command Int Unit := fun _ => .write 3 board
def empty : Bool → Slot Int := fun _ => none

theorem narrowedAgrees :
    run fields (narrowed id secondRun) (run fields firstRun empty) =
    run fields secondRun (run fields firstRun empty) := by
  apply narrowedRun
  intro e skipped
  cases e with
  | true => contradiction
  | false => exact .write fun _ _ => ⟨by simp [board], .lose .refl⟩

theorem skippedChangeDiffers :
    run fields (narrowed id changedRun) (run fields firstRun empty) false ≠
    run fields changedRun (run fields firstRun empty) false := by decide

-- Without the projection a passing check stores a value outside the bounds.
theorem rawEscapes :
    step [crossing] none (.write ⟨0, 4, 7⟩ (own 0)) = some ⟨0, 4, 7⟩ := by rfl

end Cactus.Keep.Examples
