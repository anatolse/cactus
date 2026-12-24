import Cactus.ContractExamples
import Lean.Data.Json

open Cactus.Schedule.Contracts Cactus.Schedule.Contracts.Examples.Camera

private def generate (path : String) : IO String := do
  let result ← IO.Process.output {
    cmd := "../build-clang-o3-release/cactus.exe", args := #[path, "--contract-audit"] }
  if result.exitCode != 0 then throw (IO.userError result.stderr)
  return result.stdout.replace "\r\n" "\n"

-- These fixtures use only literal string sets and pairs in the generated audit tables.
private def entries (name line : String) : Except String (List Lean.Json) := do
  let head := "contract." ++ name ++ " = "
  let row := line.trimAscii.toString
  unless row.startsWith head && row.endsWith ";" do throw s!"Unexpected table entry {row}"
  let data := ((row.drop head.length).dropEnd 1).toString
  let array ← Lean.Json.parse ((data.replace "{" "[").replace "}" "]")
  return (← array.getArr?).toList

private def parse (cpp handler : String) : Except String Contract := do
  let key := "contract_audit_contract(\"" ++ handler ++ "\");\n"
  let [_, body] := cpp.splitOn key | throw s!"Expected one table for {handler}"
  let reads :: writes :: traits :: emits :: commands :: effects :: closing :: _ := body.splitOn "\n"
    | throw "Incomplete table"
  unless closing.trimAscii == "}" do throw "Unexpected table layout"
  let _ ← entries "traits" traits
  let mut c : Contract := []
  for item in ← entries "reads" reads do
    c := .read (← item.getStr?) :: c
  for item in ← entries "writes" writes do
    let [field, kind] := (← item.getArr?).toList | throw "Invalid write"
    c := .write (← field.getStr?) (← kind.getStr?) :: c
  for item in ← entries "emits" emits do
    c := .emit (← item.getStr?) :: c
  for item in ← entries "commands" commands do
    c := .command (← item.getStr?) :: c
  for item in ← entries "effects" effects do
    let [mode, domain] := (← item.getStr?).splitOn " " | throw "Invalid effect"
    unless mode == "act" || mode == "observe" do throw s!"Unexpected effect {mode}"
    c := .effect domain (mode == "act") :: c
  return c.reverse

private def check (cpp handler : String) (required : Contract) (gaps : Contract := []) :
    IO Contract := do
  let c ← IO.ofExcept (parse cpp handler)
  let found := missing c required
  unless found == gaps do
    throw (IO.userError s!"{handler} expected gaps {repr gaps}, found {repr found}")
  IO.println s!"{handler} missing {repr found}"
  return c

def main : IO Unit := do
  let audit ← generate "../tests/fixtures/contract_audit/contract_audit.cactus"
  let tick := fun name => "contract_audit." ++ name ++ "/on std.core.tick"
  let _ ← check audit (tick "Heal")
    [.read "contract_audit.Health.regen", .write "contract_audit.Health.hp" "Assign",
     .write "contract_audit.Tally.healed" "Accum", .emit "contract_audit.Healed"]
  let _ ← check audit "contract_audit.Hear/on contract_audit.Healed"
    [.write "contract_audit.Tally.heard" "Accum"]
  let _ ← check audit (tick "Stamp") [.write "contract_audit.Tally.stamps" "Assign"]
  let fields := ["count", "found", "first", "all", "kids", "up", "pre", "post", "flat_x", "volume_x"]
  let _ ← check audit (tick "Look")
    ([.effect "world" false, .read "std.transform.flat.WorldTransform.position",
      .read "std.transform.volume.WorldTransform.position"] ++
      fields.map fun k => .write ("contract_audit.Lookup." ++ k) "Assign")
  let pos := "std.transform.volume.LocalTransform.position"
  let _ ← check audit "contract_audit.Slide/on std.core.late_tick" [.read pos, .write pos "Assign"]
  let _ ← check audit "contract_audit.LayTiles/on std.core.load" [.command "spawn contract_audit.TileAt"]
  let _ ← check audit (tick "Pick") [.read "contract_audit.Cursor.x", .read "contract_audit.Tile.x",
    .write "contract_audit.Cursor.hits" "Assign"]
  let hierarchy ← generate "../examples/stdlib-fixtures/hierarchy_order.cactus"
  let _ ← check hierarchy "hierarchy_order.Detach/on hierarchy_order.SaveChild" [.command "remove std.core.Parent"]
  let _ ← check hierarchy "hierarchy_order.DeleteRoot/on hierarchy_order.SaveChild" [.command "destroy"]
  let camera ← generate "checks/effects.cactus"
  let log ← check camera "effects.Sample/on effects.Inspect" (requirements [false, true] sample).eraseDups
  let control ← check camera "effects.Enter/on effects.Inspect" (requirements [false, true] enter).eraseDups
    [.read active, .write active "Assign"]
  unless decide (control.Perm declared ∧ log.Perm reader) do
    throw (IO.userError "Camera contracts differ from the proofs")
