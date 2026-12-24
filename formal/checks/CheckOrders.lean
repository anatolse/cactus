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

def main (args : List String) : IO Unit := do
  let audit := args == ["effects-audit"]
  let own := args == ["hierarchy-own"]
  let (name, first, second) ← match args with
    | ["hierarchy"] | ["hierarchy-own"] => pure ("hierarchy", "Detach", "DeleteRoot")
    | ["occurrences"] => pure ("occurrences", "Loop", "Paint")
    | ["effects"] | ["effects-audit"] => pure ("effects", "Enter", "Sample")
    | ["spawn_query"] => pure ("spawn_query", "SpawnCoins", "SpawnGems")
    | [fixture] =>
      unless ["row_order", "end_trait", "range_loss"].contains fixture do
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
  let rule := s!"rule {second}:"
  let [head, body] := source.splitOn rule | throw (IO.userError "Missing rule to order")
  let before :: on :: tail := body.splitOn "    on " | throw (IO.userError "Missing handler")
  let ordered := head ++ rule ++ before ++ s!"    after:\n        {first}\n    on " ++
    String.intercalate "    on " (on :: tail)
  for variant in ["unordered", "ordered"] do
    let dir := s!".lake/{name}-{variant}" ++ (if audit then "-audit" else if own then "-own" else "")
    IO.FS.createDirAll dir
    let input := s!"{dir}/{name}.cactus"
    let exe := dir ++ "/probe.exe"
    IO.FS.writeFile input (if variant == "ordered" then ordered else source)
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
    let modes := if variant == "ordered" then ["ordered"] else ["stable", "swap"]
    for mode in modes do
      if audit then expectAudit exe mode else run exe #[mode]
