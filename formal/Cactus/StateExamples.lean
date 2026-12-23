import Cactus.State

namespace Cactus.State.Examples

inductive Mode where
  | idle | chasing | attacking | dying

def fields : Mode → Type
  | .idle | .attacking => Unit
  | .chasing => Nat
  | .dying => Nat × Nat

def final : Mode → Bool
  | .dying => true
  | _ => false

def idle : Cell fields := some ⟨.idle, ()⟩
def dying (elapsed : Nat) : Cell fields := some ⟨.dying, (elapsed, 9)⟩

theorem empty : run final idle [] = idle := by rfl

theorem alreadyFinal : run final (dying 5) [dying 0, none] = dying 5 := by rfl

theorem firstFinal : run final none [dying 3, dying 9, none] = dying 3 := by rfl

theorem orc : run final idle [some ⟨.chasing, (1 : Nat)⟩, dying 5, some ⟨.attacking, ()⟩] =
    dying 5 := by rfl

theorem addRemove : run final none [idle, none] = none := by rfl

theorem removeAdd : run final none [none, idle] = idle := by rfl

end Cactus.State.Examples
