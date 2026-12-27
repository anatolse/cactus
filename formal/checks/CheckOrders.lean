private def run (cmd : String) (args : Array String) : IO Unit := do
  let p ← IO.Process.spawn { cmd, args }
  let status ← p.wait
  unless status == 0 do throw (IO.userError s!"{cmd} failed ({status})")

private def expectAudit (exe mode : String) : IO Unit := do
  let result ← IO.Process.output { cmd := exe, args := #[mode] }
  let traits := ["std.camera.viewport.Viewport", "std.editor.EditorCamera2D", "std.camera.flat.Camera"]
  let expected := traits.map fun trait =>
    "contract audit: handler effects.Enter/on effects.Inspect accesses " ++ trait ++
      " outside its contract at storage"
  let actual := (result.stderr.replace "\r\n" "\n").trimAscii.toString.splitOn "\n"
  let seen := if mode == "swap" then "true" else "false"
  unless result.exitCode == 1 && actual.mergeSort == expected.mergeSort &&
      result.stdout.trimAscii.toString.endsWith ("was_active = " ++ seen) do
    throw (IO.userError s!"Unexpected audit result ({mode})\n{result.stdout}{result.stderr}")
  IO.println s!"{mode} reproduced all three undeclared trait accesses, was_active = {seen}"

private def checkHierarchy (compiler input source : String) : IO Unit := do
  let dir := if source.contains "destroy self" then ".lake/identity-own" else ".lake/identity"
  IO.FS.createDirAll dir
  let path := dir ++ "/hierarchy.cactus"
  let alias := (source.replace "use std.core" "use std.core as core").replace "Parent" "core.Parent"
  IO.FS.writeFile path alias
  for file in [input, path] do
    let result ← IO.Process.output { cmd := compiler, args := #[file] }
    let expected := ["unorientable conflict", "hierarchy.Detach", "hierarchy.DeleteRoot",
      "std.core.Parent", "destroy", "remove"]
    unless result.exitCode != 0 && expected.all (fun s => result.stderr.contains s) do
      throw (IO.userError s!"Expected the hierarchy conflict, got {result.stderr}")
  let localTrait := (alias.replace "trait Root" "trait Parent\ntrait Root").replace
    "remove core.Parent" "remove Parent"
  IO.FS.writeFile path localTrait
  let report ← IO.Process.output { cmd := compiler, args := #[path, "--explain-rule", "hierarchy.Detach"] }
  unless report.exitCode == 0 && report.stdout.contains "remove hierarchy.Parent" do
    throw (IO.userError s!"Expected the unrelated local trait, got {report.stderr}{report.stdout}")
  if source.contains "destroy R" then
    let data := ((source.replace "trait Child" "trait Child:\n    var flag: bool = false").replace
      "        remove Parent" "        C[Child].flag = true\n        remove Parent").replace
      "        destroy R" "        if C[Child].flag:\n            destroy R"
    IO.FS.writeFile path data
    let order ← IO.Process.output { cmd := compiler, args := #[path, "--explain-rule", "hierarchy.DeleteRoot"] }
    unless order.exitCode == 0 && order.stdout.contains
        "after hierarchy.Detach/on hierarchy.Sweep: commands std.core.Parent: remove / destroy; writer before reader" do
      throw (IO.userError s!"Expected a data orientation, got {order.stderr}{order.stdout}")
  IO.println "Hierarchy conflict and unrelated namesake checked"

-- The compiler must reject the pair without an order and say why.
private def expectReject (compiler input : String) (parts : List String) : IO Unit := do
  let result ← IO.Process.output { cmd := compiler, args := #[input] }
  unless result.exitCode != 0 && parts.all (fun s => result.stderr.contains s) do
    throw (IO.userError s!"Expected a rejection that names {parts}, got {result.stderr}")
  IO.println "The pair without an order is rejected"

-- What the rejection of each closed witness must name, besides the two rules.
private def reasons : String → List String
  | "occurrences" => ["unorientable conflict", "occurrences.Mark (merged)", "occurrences.Log.last"]
  | "spawn_query" => ["the order of spawns by", "spawn_query.PickFirst"]
  | "row_order" => ["commands row_order.Link: add / add"]
  | "end_trait" => ["commands end_trait.Node: add / add end_trait.Link"]
  | "range_loss" => ["commands range_loss.Board: add range_loss.Spot / destroy"]
  | "repeated_spawn" => ["repeated_spawn.Create", "create entities in their order"]
  | _ => []

private def orderSource (source first second : String) : IO String := do
  let rule := s!"rule {second}:"
  let [head, body] := source.splitOn rule | throw (IO.userError "Missing rule to order")
  let before :: on :: tail := body.splitOn "    on " | throw (IO.userError "Missing handler")
  return head ++ rule ++ before ++ s!"    after:\n        {first}\n    on " ++
    String.intercalate "    on " (on :: tail)

def main (args : List String) : IO Unit := do
  let audit := args == ["effects-audit"]
  let own := args == ["hierarchy-own"]
  let (name, first, second) ← match args with
    | ["hierarchy"] | ["hierarchy-own"] => pure ("hierarchy", "Detach", "DeleteRoot")
    | ["occurrences"] => pure ("occurrences", "Loop", "Paint")
    | ["effects"] | ["effects-audit"] => pure ("effects", "Enter", "Sample")
    | ["spawn_query"] => pure ("spawn_query", "SpawnCoins", "SpawnGems")
    | [fixture] =>
      unless ["row_order", "end_trait", "range_loss", "repeated_spawn"].contains fixture do
        throw (IO.userError s!"Unknown order probe: {fixture}")
      pure (fixture, "First", "Second")
    | _ => throw (IO.userError "Pass one order probe name")
  let build := "../build-clang-o3-release"
  let source := (← IO.FS.readFile s!"checks/{name}.cactus").replace "\r\n" "\n"
  let mut source := source
  if own then
    for (old, replacement) in [("rule Detach:\n", "rule Detach:\n    each: Child\n"),
        ("rule DeleteRoot:\n", "rule DeleteRoot:\n    each: Root\n"),
        ("remove Parent from C", "remove Parent from self"), ("destroy R", "destroy self")] do
      let [pre, post] := source.splitOn old | throw (IO.userError s!"Expected one occurrence of {old}")
      source := pre ++ replacement ++ post
  let variants := if name == "effects" then ["unordered", "ordered"]
    else ["unordered", "ordered", "reverse"]
  for variant in variants do
    let dir := s!".lake/{name}-{variant}" ++ (if audit then "-audit" else if own then "-own" else "")
    IO.FS.createDirAll dir
    let input := s!"{dir}/{name}.cactus"
    let exe := dir ++ "/probe.exe"
    let program ← match variant with
      | "ordered" => orderSource source first second
      | "reverse" => orderSource source second first
      | _ => pure source
    IO.FS.writeFile input program
    if name == "hierarchy" && variant == "unordered" then
      checkHierarchy (build ++ "/cactus.exe") input source
      continue
    if variant == "unordered" && name != "effects" then
      expectReject (build ++ "/cactus.exe") input
        (reasons name ++ [s!"{name}.{first}", s!"{name}.{second}"])
      continue
    let flags := if audit then #["--contract-audit"] else #[]
    run (build ++ "/cactus.exe") (#[input, "--output", s!"{dir}/{name}.generated.cpp"] ++ flags)
    run "clang++" #[
      "-std=c++23", "-O0", "-DNDEBUG", "-D_DLL", "-D_MT", "-Xclang", "--dependent-lib=msvcrt",
      "-fuse-ld=lld-link", "-DCACTUS_RAYLIB_FAKE", "-ffp-contract=off", "-I" ++ dir,
      "-I../src", "-I../tests", "-I../src/backends/cpp-entt",
      "-I" ++ build ++ "/_deps/raylib-src/src", "-I" ++ build ++ "/_deps/entt-src/src",
      s!"checks/{name}.cpp", build ++ "/tests/cactus_runtime_cpp_entt_headless_fake.lib",
      build ++ "/tests/cactus_raylib_fake.lib", build ++ "/cactus_runtime_common.lib",
      build ++ "/_deps/raylib-build/raylib/raylib.lib", build ++ "/cactus_core_math.lib",
      build ++ "/cactus_common.lib", "-lopengl32", "-lglu32", "-lwinmm", "-luser32", "-lgdi32",
      "-lshell32", "-lole32", "-loleaut32", "-luuid", "-lcomdlg32", "-ladvapi32", "-o", exe]
    let modes := if variant == "unordered" then ["stable", "swap"] else [variant]
    for mode in modes do
      if audit then expectAudit exe mode else run exe #[mode]
