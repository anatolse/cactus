import Cactus.FieldConflicts
import Cactus.Hierarchy
import Cactus.Commands
import Cactus.Occurrences
import Cactus.Effects
import Cactus.ConflictExamples
import Cactus.Spawn

open Cactus.Schedule Cactus.Schedule.Fields

private def common : List (String × Mode) :=
  [("-", .idle), ("r", .read), ("=", .assign), ("?", .general)]

private def fieldCases : List (String × Contract Bool) :=
  let numbers := common ++ [("+", .accum), ("M", .max), ("m", .min), ("X", Mode.accum.finalize true)]
  let flags := common ++ [("o", .joinOr), ("a", .joinAnd), ("Y", Mode.joinOr.finalize true)]
  numbers.flatMap fun (x, a) => flags.map fun (flag, b) =>
    (x ++ flag, fun key => if key then b else a)

private inductive Trait where
  | data | other | tag
  deriving DecidableEq

private def commandCases : List (String × List (Commands.Action Trait Bool Nat)) :=
  let add := Commands.Action.edit Trait.data (.add (fun _ => 0))
  let mark := Commands.Action.edit Trait.tag (.marker (F := Bool) (V := Nat))
  let patch := fun (x : Bool) => Commands.Action.edit Trait.data
    (.set fun f => if f == x then some 1 else none)
  let both := Commands.Action.edit Trait.data (.set fun _ : Bool => some 1)
  [("!", []), ("!s", [.spawn (fun _ => none)]), ("!d", [.destroy]),
   ("!+", [mark]), ("!-", [.edit .tag .remove]), ("!a", [add]), ("!r", [.edit .data .remove]),
   ("!x", [patch false]), ("!y", [patch true]), ("!b", [both]), ("!*", [both]),
   ("!A", [.edit .other (.add (fun _ => 0))]), ("!R", [.edit .other .remove]),
   ("!+a", [mark, add]), ("!dx", [.destroy, patch false]), ("!yR", [patch true, .edit .other .remove])]

private def effectCases : List (String × List (Effects.Use String)) :=
  let domains := [("input", "i", "I"), ("editor", "e", "E"), ("external", "x", "X")]
  domains.foldl (fun cases (d, read, act) =>
    cases.flatMap fun (code, uses) =>
      [(code, uses), (code ++ read, ⟨d, false⟩ :: uses),
       (code ++ act, ⟨d, true⟩ :: uses), (code ++ read ++ act, ⟨d, false⟩ :: ⟨d, true⟩ :: uses)])
    [(":", [])]

section Chains

open Occurrences

private def chains : List (String × List Char) :=
  ["e", "ee", "eee", "a", "r", "ea", "eer", "ae", "ree", "aa", "era", "d", "ed", "de", "da", "erd"].map
    fun path => ("@" ++ path, path.toList)

private def prediction (left right : List Char) (priority : Option Bool) : Decision :=
  let path := fun (side : Bool) => if side then right else left
  let graph : Graph (Bool × Nat) := fun (side, i) =>
    let codes := path side
    let delayed := if i > 0 && codes[i - 1]? == some 'd' then
      [⟨(side, i), .event, true⟩] else []
    match codes[i]? with
    | none => delayed
    | some c =>
      let kind := if c == 'e' || c == 'd' then Kind.event else Kind.lifecycle
      ⟨(side, i + 1), kind, false⟩ :: delayed
  let writer := fun (side, i) => i == (path side).length
  let clash := fun a b => writer a && writer b
  decision (Occurrences.next .isolated graph) clash (false, 0) (true, 0)
    (max left.length right.length) priority

end Chains

private def code : Decision → String
  | .free => "-"
  | .left => "L"
  | .right => "R"
  | .reject => "!"

private def verify {A : Type} (predict : A → A → Option Bool → Decision)
    (a b : A) (explicitOrder : Bool) (edge first : Char) :
    Except String Nat := do
  let expected := predict a b (if explicitOrder then some true else none)
  if String.singleton edge != code expected then
    throw s!"Expected {code expected}, got {edge}"
  if edge == '!' then
    if first != '!' then throw "Unexpected order for a rejected pair"
    return 0
  if first != 'L' && first != 'R' then throw "Unknown order"
  let members := if first == 'L' then [false, true] else [true, false]
  let contract := fun (h : Bool) => if h then b else a
  let priority := fun (h _ : Bool) => if explicitOrder then some (!h) else none
  let before := fun (x y : Bool) =>
    x != y && (if x then edge == 'R' else edge == 'L' || explicitOrder)
  unless checkOrder members (fun x y => predict (contract x) (contract y) (priority x y)) before do
    throw "The graph or the topological order failed verification"
  return 1

private def compareSuite {A : Type} (probe name : String) (samples : List (String × A))
    (predict : A → A → Option Bool → Decision) : IO Unit := do
  let result ← IO.Process.output { cmd := probe, args := (samples.map Prod.fst).toArray }
  if result.exitCode != 0 then
    throw (IO.userError s!"Scheduler probe failed ({result.exitCode}) {result.stderr}")
  let rows := (result.stdout.replace "\r\n" "\n").trimAscii.toString.splitOn "\n" |>.toArray
  let mut count := 0
  let mut accepted := 0
  for (x, a) in samples do
    for (y, b) in samples do
      let some row := rows[count]? | throw (IO.userError s!"Missing result for {x} {y}")
      let label := x ++ y ++ " "
      unless row.startsWith label do throw (IO.userError s!"Unexpected row {row}")
      let [edge1, first1, edge2, first2] := (row.drop label.length).toString.toList
        | throw (IO.userError s!"Bad row {row}")
      for (explicitOrder, edge, first) in [(false, edge1, first1), (true, edge2, first2)] do
        match verify predict a b explicitOrder edge first with
        | .ok n => accepted := accepted + n
        | .error msg => throw (IO.userError s!"{row} (explicit order = {explicitOrder}) {msg}")
      count := count + 1
  if count != rows.size then throw (IO.userError "Unexpected extra results")
  IO.println s!"Matched {count * 2} scheduler decisions across {count} pairs of {name} contracts."
  IO.println s!"Verified {accepted} schedules and {count * 2 - accepted} rejections."

private def ownCases : List (String × Option Bool) :=
  [("#H", some true), ("#E", some false), ("#N", none)]

private def projectCases : List (String × Bool × Bool) :=
  [("%Ax", false, false), ("%Ay", false, true), ("%Bx", true, false), ("%By", true, true)]

private inductive RowCommand where
  | insert | sure | unsure | erase | valued | giveNode | takeNode | place | takeBoard | cell | destroy
  deriving DecidableEq

private def rowCases : List (String × RowCommand) :=
  [("~+", .insert), ("~s", .sure), ("~l", .unsure), ("~-", .erase), ("~v", .valued),
   ("~n", .giveNode), ("~m", .takeNode), ("~p", .place), ("~b", .takeBoard), ("~t", .cell),
   ("~d", .destroy)]

private inductive RowFact where
  | node | board | link | cost | spot
  deriving DecidableEq

-- What each command checks and changes. A sure end needs no check (`SureEnds.giveLink`), and
-- a command that takes an end away also erases the row (`loseTrait`, `loseLife`).
private def rowChange (c : RowCommand) : Footprint.Change RowFact Unit :=
  let (inputs, outputs) : List RowFact × List RowFact := match c with
    | .insert | .unsure => ([.node], [.link])
    | .sure => ([], [.link])
    | .erase => ([], [.link])
    | .valued => ([.node], [.cost])
    | .giveNode => ([], [.node])
    | .takeNode => ([], [.node])
    | .place => ([.board], [.spot])
    | .takeBoard | .destroy => ([], [.board])
    | .cell => ([.board], [])
  ⟨inputs, outputs, fun _ _ => none⟩

private def takes : RowCommand → Bool
  | .erase | .takeNode | .takeBoard | .destroy => true
  | _ => false

private def addsRow : RowCommand → Bool
  | .insert | .sure | .unsure | .valued => true
  | _ => false

private def rowConflict (a b : RowCommand) : Bool :=
  let commute := (takes a && takes b) || (a == .giveNode && b == .giveNode) ||
    (addsRow a && b == .takeNode) || (a == .takeNode && addsRow b)
  !commute && Footprint.conflict (rowChange a) (rowChange b)

private def recipients : List (String × List (Option Nat)) :=
  [("A", [some 0]), ("B", [some 1]), ("S", [none]), ("H", [none]), ("E", [none]), ("?", [none]),
   ("-", []), ("M", [some 0, some 1]), ("U", [some 0, none])]

private abbrev LinkCommand := Hierarchy.Command Nat Unit Unit Unit

private structure LinkCase where
  targets : List (Option Nat)
  -- The command on a target, or the spawn of a new identity.
  issue : Nat → LinkCommand
  spawns : Bool := false

-- Commands name 0, 1 and 2. The two handlers create 3 and 4.
private def hierarchyCases : List (String × LinkCase) :=
  let actions : List (String × (Nat → LinkCommand)) :=
    [("^D", .destroy), ("^R", .detach), ("^A", (.attach · 2))]
  let spawn := fun parent => { targets := [], spawns := true, issue := fun x => .spawn x parent fun _ => none }
  (actions.flatMap fun (action, issue) => recipients.map fun (code, targets) =>
    (action ++ code, { targets, issue })) ++
  [("^SF", spawn none), ("^SX", spawn (some 2)), ("^ST", spawn (some 2)), ("^SN", spawn (some 2))]

-- The compiler must assume different targets unless both can only be one named entity.
private def linkConflict (a b : LinkCase) : Bool :=
  let first := if a.spawns then 3 else 0
  let second := if b.spawns then 4 else if Hierarchy.sameRecipient a.targets b.targets then 0 else 1
  Hierarchy.conflict [()] (a.issue first) (b.issue second)

def main (args : List String) : IO Unit := do
  let [probe] := args | throw (IO.userError "Pass the path of the C++ scheduler probe")
  compareSuite probe "field" fieldCases (Fields.decidePair [false, true])
  compareSuite probe "command" commandCases (Commands.decidePair [false, true])
  compareSuite probe "occurrence" chains prediction
  compareSuite probe "effect" effectCases (decideBlocks Effects.conflict)
  compareSuite probe "own-row" ownCases fun a b =>
    decideConflict (a.isNone || b.isNone || a == b)
  compareSuite probe "projection" projectCases fun a b => decideConflict (a == b)
  let rows := fun a b => decideConflict (rowConflict a b)
  compareSuite probe "row-command" rowCases rows
  compareSuite probe "hierarchy" hierarchyCases fun a b => decideConflict (linkConflict a b)
  let firstRow := Spawn.conflict [fun _ => true] [false] [true]
  let endTrait := Footprint.conflict (ConflictExamples.give .node) ConflictExamples.insert
  for (name, other, danger) in [("F19 first row", RowCommand.insert, firstRow),
      ("F20 missing end", .giveNode, endTrait)] do
    unless rows .insert other none == .reject && decideConflict danger none == .reject do
      throw (IO.userError s!"Unexpected decision for {name}")
    IO.println s!"{name}: the scheduler asks for an order, as the witness needs."
