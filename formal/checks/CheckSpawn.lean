import Cactus.SpawnExamples

open Cactus.Schedule.Spawn Cactus.Schedule.Spawn.Examples

private def ordered (src : String) (order : Option Bool) : String :=
  match order with
  | none => src
  | some coinFirst =>
    let (a, b) := if coinFirst then ("SpawnCoins", "SpawnGems") else ("SpawnGems", "SpawnCoins")
    src.replace s!"rule {b}:\n" s!"rule {b}:\n    after:\n        {a}\n"

private def compile (src : String) : IO Bool := do
  let path := ".lake/spawn_query.cactus"
  IO.FS.writeFile path src
  let result ← IO.Process.output {
    cmd := "../build-clang-o3-release/cactus.exe",
    args := #[path, "--output", ".lake/spawn_query.generated.cpp"] }
  if result.exitCode == 0 then return true
  let errors := (result.stderr.splitOn "\n").filter (·.contains "error:")
  unless errors.length == 1 && ["the order of spawns", "SpawnCoins", "SpawnGems", "PickFirst"].all
      (fun part => errors.any (·.contains part)) do
    throw (IO.userError result.stderr)
  return false

def main : IO Unit := do
  let source := (← IO.FS.readFile "checks/spawn_query.cactus").replace "\r\n" "\n"
  let [base, queries] := source.splitOn "rule PickFirst:\n" | throw (IO.userError "Missing reader")
  let [query, last] := queries.splitOn "rule PickLast:\n" | throw (IO.userError "Missing last reader")
  let common := base.replace "template Coin:\n" "trait OnlyCoin\n\ntemplate Coin:\n    OnlyCoin\n"
  let limit := "    each: Pickup as p\n    limit: 1\n    on tick:\n        Board[Winner].kind = p.kind\n"
  let narrow := limit.replace "    each: Pickup as p" "    each:\n        Pickup as p\n        OnlyCoin"
  let grow := "    each: Pickup as p\n    on tick:\n        p.kind += 1\n"
  let pair := fun left right clauses body =>
    s!"    pairs:\n        {left}\n        {right}\n{clauses}    on tick:\n{body}"
  let (board, item, bar) := ("board: Winner", "item: Pickup", "bar: Bar")
  let write := "        board[Winner].kind = item[Pickup].kind\n"
  let emit := fun target => s!"        emit Seen to {target}\n"
  let n := "        n = count()\n"
  let counted := fun target => s!"        if n > 0:\n            emit Seen to {target}\n"
  let owned := "    where: bar[Bar].owner == item\n"
  let keepNear := "group links:\n    phase: tick\n\nrule KeepNear:\n    pairs:\n        item: Pickup\n" ++
    "        board: Winner\n    group: links\n    keep Near(item, board)\n"
  let cases : List (String × String × Readers Site) :=
    [("first", query, [pickup]), ("all", last, [pickup]),
     ("limit", limit, [pickup]), ("single", narrow, [coins]),
     ("grow", grow, []),
     ("pairLimit", pair board item "    limit: 1 per board\n" write, [pickup]),
     ("pairLimitRight", pair item board "    limit: 1 per board\n" write, [pickup]),
     ("pairLimitOwn", pair item board "    limit: 1 per item\n" "        item[Pickup].kind = 1\n", []),
     ("pairEmit", pair board item "" (emit "board"), [pickup]),
     ("pairCount", pair board item ("    reduce per board:\n" ++ n) (counted "board"), []),
     ("pairGroups", pair board item ("    reduce per item:\n" ++ n) (counted "item"), [pickup]),
     ("pairCountAll", pair board item ("    reduce:\n" ++ n) "        Board[Winner].kind = n\n", []),
     ("rowCountAll", "    each: Pickup\n    reduce:\n" ++ n ++ "    on tick:\n        Board[Winner].kind = n\n", []),
     ("fixedRight", pair bar item owned (emit "bar"), []),
     ("fixedLeft", pair item bar owned (emit "bar"), [pickup]),
     ("fixedLeftLimit", pair item bar (owned ++ "    limit: 1 per bar\n")
       "        bar[Bar].kind = item[Pickup].kind\n", []),
     ("keptRows", "    each: Near as r\n    after: links\n    limit: 1\n    on tick:\n" ++
       "        Board[Winner].kind = r.from[Pickup].kind\n" ++ keepNear, [pickup])]
  let gems := fun s : Site => s == .gem
  let ruby := fun (text : String) => text.replace "template Gem:\n" "trait OnlyGem\n\ntemplate Gem:\n    OnlyGem\n"
  let age := fun (left right : String) =>
    s!"rule PickFirst:\n    pairs:\n        a: {left}\n        b: {right}\n    where: older(a, b)\n" ++
      "    reduce per b:\n        n = count()\n    on tick:\n        b[Pickup].kind = n\n"
  let ages : List (String × String × String × (Site → Bool) × (Site → Bool)) :=
    [("older", "Pickup", "Pickup", pickup, pickup), ("olderTwoTraits", "OnlyCoin", "Pickup, OnlyGem", coins, gems),
     ("olderOneSpawner", "OnlyCoin", "Pickup, OnlyCoin", coins, coins)]
  for (name, left, right, p, q) in ages do
    for order in [none, some true, some false] do
      let actual ← compile (ordered (ruby common ++ age left right) order)
      let predicted := certify (plan order) [] issue && (order.isSome || !crosses p q (issue false) (issue true))
      IO.println s!"{name}, coin first = {order}, Lean = {predicted}, Cactus = {actual}"
      unless actual == predicted do
        throw (IO.userError s!"Unexpected spawn-order decision for {name}")
  for (name, reader, domains) in cases do
    let template := if name == "single" then common else base
    for order in [none, some true, some false] do
      let code := ordered (template ++ "rule PickFirst:\n" ++ reader) order
      let actual ← compile code
      let predicted := certify (plan order) domains issue
      IO.println s!"{name}, coin first = {order}, Lean = {predicted}, Cactus = {actual}"
      unless actual == predicted do
        throw (IO.userError s!"Unexpected spawn-order decision for {name}")
