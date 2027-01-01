import Cactus.TreeWalk

open Cactus.TreeWalk

private structure Case where
  name : String
  rules : String
  -- The reads of entries that the rules project, as the program states them.
  reads : List Step := []
  -- What a walk cannot have: a part of the error about it.
  banned : Option String := none
  -- The rules that the report must show in the walk.
  walk : List String := []

private def prelude := "module game
use std.core
trait Node:
    var own: int = 1
trait Stack
trait Grid
trait Total:
    var sum: int = 0
trait Other:
    var sum: int = 0
event Resized
event Done
entity Root:
    Node
    Stack
entity Kid:
    Node
    Grid
    Parent:
        parent = Root
rule Top:
    each: Node as n
    without: Parent
    on late_tick:
        project Total:
            sum = n.own
"

private def rule (name source step trigger body : String) (clauses : String := "") (folds : String := "") : String :=
  s!"rule {name}:\n    pairs:\n        item: Node, Parent\n        other: {source}\n{clauses}" ++
    s!"    where: {step}\n{folds}    on {trigger}:\n{body}"

private def toItem (value : String) (trait : String := "Total") : String :=
  s!"        project {trait} to item:\n            sum = {value}\n"

private def above := "item[Parent].parent == other"
private def below := "other[Parent].parent == item"
private def siblings := "other[Parent].parent == item[Parent].parent"
private def fold := "    reduce per item:\n        n = sum(other[Total].sum)\n"
private def tick := "late_tick"

private def downRule (name : String := "Down") (source : String := "Node, Total") (clauses : String := "") : String :=
  rule name source above tick (toItem "other[Total].sum + 1") clauses

private def cases : List Case := [
  { name := "down", rules := downRule, reads := [.parent], walk := ["Down"] },
  { name := "up", rules := rule "Up" "Node, Parent, Total" below tick (toItem "n") "" fold,
    reads := [.child], walk := ["Up"] },
  { name := "no own read", rules := rule "Copy" "Node" above tick (toItem "other[Node].own" "Other") },
  { name := "two rules", rules := downRule "InStack" "Stack, Total" ++ downRule "InGrid" "Grid, Total" "    after: InStack\n",
    reads := [.parent, .parent], walk := ["InStack", "InGrid"] },
  { name := "two traits",
    rules := rule "First" "Node, Other" above tick (toItem "other[Other].sum") ++
      rule "Second" "Node, Total" above tick (toItem "other[Total].sum" "Other"),
    reads := [.parent, .parent], walk := ["First", "Second"] },
  { name := "both directions",
    rules := rule "Up" "Node, Parent, Other" below tick (toItem "n") "" (fold.replace "Total" "Other") ++
      rule "Down" "Node, Total" above tick (toItem "other[Total].sum" "Other"),
    reads := [.child, .parent] },
  { name := "siblings", rules := rule "Beside" "Node, Parent, Total" siblings tick (toItem "n") "" fold,
    reads := [.elsewhere] },
  { name := "any other entity", rules := rule "All" "Node, Total" "other != item" tick (toItem "n") "" fold,
    reads := [.elsewhere] },
  { name := "event in a walk",
    rules := downRule ++ "        emit Done\n", reads := [.parent], banned := some "`emit`" },
  { name := "up without a fold",
    rules := rule "Up" "Node, Parent, Total" below tick (toItem "other[Total].sum"),
    reads := [.child], banned := some "needs `reduce per item:`" },
  { name := "no phase", rules := rule "Down" "Node, Total" above "Resized" (toItem "other[Total].sum"),
    reads := [.parent], banned := some "needs a phase" },
  { name := "a rule between two rules",
    rules := downRule "InStack" "Stack, Total" ++ downRule "InGrid" "Grid, Total" "    after: InStack\n" ++
      "rule Between:\n    after: InStack\n    before: InGrid\n    on late_tick:\n        Root[Node].own = 2\n",
    reads := [.parent, .parent], banned := some "belong to one walk" } ]

private def compile (compiler : String) (c : Case) : IO (UInt32 × String × String) := do
  let stem := ".lake/walk_" ++ c.name.map fun x => if x.isAlphanum then x else '_'
  IO.FS.createDirAll stem
  IO.FS.writeFile (stem ++ "/game.cactus") (prelude ++ c.rules)
  let result ← IO.Process.output { cmd := compiler, args := #[
    stem ++ "/game.cactus", "--module-path", "../stdlib", "--output", stem ++ "/game.generated.cpp", "--report-cost"] }
  return (result.exitCode, result.stdout, result.stderr)

private def Direction.text : Direction → String
  | .parentsFirst => "parents first"
  | .childrenFirst => "children first"

/-- What the compiler shows for a case: the rules with each direction, or its errors. -/
private def check (compiler : String) (c : Case) : IO Unit := do
  let fail := fun text => throw (IO.userError s!"{c.name}: {text}")
  let (exit, out, err) ← compile compiler c
  let model := direction c.reads
  let accepted := c.banned.isNone && (c.reads.isEmpty || model.isSome)
  if accepted != (exit == 0) then
    fail s!"the model {if accepted then "accepts" else "rejects"} it, the compiler does not agree\n{err}"
  unless accepted do
    let part := c.banned.getD "reads its own projection"
    unless err.contains part || (c.banned.isNone && err.contains "one `Parent` step") do
      fail s!"expected an error with {part}\n{err}"
    IO.println s!"{c.name}: rejected"
    return
  let lines := out.splitOn "\n"
  for line in lines do
    for d in [Direction.parentsFirst, .childrenFirst] do
      let expected := model == some d && c.walk.any fun r => line.contains s!"game.{r}/on"
      if line.contains (Direction.text d) != expected then fail s!"unexpected direction in {line}"
  let shown := lines.filter fun line => line.contains "parents first" || line.contains "children first"
  unless shown.length == c.walk.length do fail s!"expected {c.walk.length} rules in a walk, found {shown.length}"
  IO.println s!"{c.name}: {(model.map Direction.text).getD "no walk"}"

def main (args : List String) : IO Unit := do
  let [compiler] := args | throw (IO.userError "Pass the compiler")
  for c in cases do check compiler c
