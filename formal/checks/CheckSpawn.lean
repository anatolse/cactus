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
  let count := "    on tick:\n        Board[Winner].kind = query.count[Pickup]()\n"
  let cases : List (String × String × Readers Site) :=
    [("first", query, [pickup]), ("all", last, [pickup]),
     ("limit", limit, [pickup]), ("single", narrow, [coins]),
     ("grow", grow, []), ("count", count, [])]
  for (name, reader, domains) in cases do
    let template := if name == "single" then common else base
    for order in [none, some true, some false] do
      let code := ordered (template ++ "rule PickFirst:\n" ++ reader) order
      let actual ← compile code
      let predicted := certify (plan order) domains issue
      IO.println s!"{name}, coin first = {order}, Lean = {predicted}, Cactus = {actual}"
      if (name == "first" || name == "all") && order.isNone then
        unless actual && !predicted do throw (IO.userError s!"Recheck the query.{name} witness")
      else unless actual == predicted do
        throw (IO.userError s!"Unexpected spawn-order decision for {name}")
