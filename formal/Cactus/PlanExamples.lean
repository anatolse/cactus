import Cactus.Plans

namespace Cactus.Schedule.Plans.Examples

open Fields

inductive Handler where
  | apply | integrate | follow | stranger
  deriving DecidableEq

inductive Field where
  | request | velocity | place | log
  deriving DecidableEq

open Handler Field

def keys := [request, velocity, place, log]

-- `follow` has `after: Integrate` and shares no field with the others.
def source : Source Handler Field where
  required := [integrate, apply, follow]
  orders := [(integrate, follow)]
  contract
    | .apply, .request | .integrate, .velocity => .read
    | .apply, .velocity | .follow, .log => .assign
    | .integrate, .place => .accum
    | _, _ => .idle

def linked : Plan Handler := ⟨[apply, integrate, follow], [(apply, integrate), (integrate, follow)]⟩

theorem linkedAccepted : accept keys source linked := by decide

theorem extraEdgeAccepted :
    accept keys source { linked with edges := (apply, follow) :: linked.edges } := by decide

theorem missingRejected : covers source ⟨[apply, follow], []⟩ = false := by decide

theorem repeatedRejected :
    covers source { linked with order := [apply, apply, integrate, follow] } = false := by decide

theorem unknownRejected :
    covers source { linked with order := [apply, integrate, follow, stranger] } = false := by decide

theorem reversedListRejected :
    accept keys source { linked with order := [integrate, apply, follow] } = false := by decide

def reversed : Plan Handler := ⟨[integrate, apply, follow], [(integrate, apply), (integrate, follow)]⟩

-- The list respects its own edges, so only the contracts reveal the wrong direction.
theorem reversedPlanRejected :
    accept keys source reversed = false ∧ Legal (reversed.dispatch reversed.order) reversed.order :=
  ⟨by decide, (checkedOrder (pair := fun _ _ => .free) (by decide)).1⟩

theorem lostConflictRejected :
    accept keys source { linked with edges := [(integrate, follow)] } = false := by decide

def unordered : Plan Handler := { linked with edges := [(apply, integrate)] }

theorem lostAfterRejected : accept keys source unordered = false := by decide

-- `Fields.check` alone sees neither the lost handler nor the lost `after:`.
theorem conflictCheckIsNotEnough :
    check keys [apply, follow] source.contract source.direction (fun _ _ => false) = true ∧
    check keys unordered.order source.contract source.direction unordered.edge = true := by decide

-- Two assignments of one field need an order from the source. An edge alone does not count.
theorem twoWayConflictRejected :
    let both : Source Handler Field :=
      ⟨[apply, integrate], [], fun _ k => if k = velocity then .assign else .idle⟩
    accept keys both ⟨[apply, integrate], [(apply, integrate)]⟩ = false ∧
    accept keys { both with orders := [(apply, integrate)] }
      ⟨[apply, integrate], [(apply, integrate)]⟩ = true := by decide

-- An authored order can point from the reader to the writer.
theorem sourceOrderWins :
    let authored := { source with orders := [(integrate, apply)] }
    accept keys authored ⟨[integrate, apply, follow], [(integrate, apply)]⟩ = true ∧
    accept keys authored linked = false := by decide

-- An authored order also decides a conflict between handlers it joins only through a third one.
theorem transitiveOrder :
    let chain : Source Handler Field :=
      { source with orders := [(integrate, follow), (follow, apply)] }
    chain.direction integrate apply = some true ∧ chain.direction apply integrate = some false := by decide

theorem linkedOneResult (alg : Algebra Field Int32) (pass : Handler → Pass Field Int32)
    (contracts : ∀ h, (pass h).mode = source.contract h) (s : Store Field Int32) :
    Independent (linked.dispatch source.required) Eq
      (fun xs => xs.foldl (fun t h => run alg (pass h) t) s) :=
  oneResult alg (fun k => by cases k <;> simp [keys]) pass contracts linkedAccepted s

end Cactus.Schedule.Plans.Examples
