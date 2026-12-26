import Cactus.Bodies
import Lean.Data.Json

open Cactus.Schedule Cactus.Schedule.Bodies
open Cactus.Schedule.Fields (Mode)

private abbrev Code := Body String String
private abbrev Value := Expr String String
private abbrev Facts := Contract String String

private structure Handler where
  name : String
  trigger : String
  unsupported : List String
  body : Code
  contract : Facts

private def kinds : List (String × Mode) :=
  [("Assign", .assign), ("General", .general), ("Accum", .accum), ("Join max", .max),
    ("Join min", .min), ("Join or", .joinOr), ("Join and", .joinAnd)]

private def parts (json : Lean.Json) : Except String (String × List Lean.Json) := do
  match (← json.getArr?).toList with
  | kind :: rest => return (← kind.getStr?, rest)
  | [] => throw "An empty node"

private def parsePlace (json : Lean.Json) : Except String (Place String String) := do
  match ← parts json with
  | ("own", [f]) => return .own (← f.getStr?)
  | ("named", [n, f]) => return .named (← n.getStr?) (← f.getStr?)
  | (kind, _) => throw s!"Unknown place {kind}"

private partial def parseValue (json : Lean.Json) : Except String Value := do
  match ← parts json with
  | ("input", [name]) => return .input (← name.getStr?)
  | ("slot", [i]) => return .slot (← i.getNat?)
  | ("pair", [x, y]) => return .pair (← parseValue x) (← parseValue y)
  | ("call", [name, x]) => return .call (← name.getStr?) (← parseValue x)
  | ("choose", [c, x, y]) => return .choose (← parseValue c) (← parseValue x) (← parseValue y)
  | _ => return .read (← parsePlace json)

private partial def parseBody (json : Lean.Json) : Except String Code := do
  (← json.getArr?).foldrM (init := .done) fun item next => do
    match ← parts item with
    | ("stop", []) => return .stop
    | ("set", [i, x]) => return .set (← i.getNat?) (← parseValue x) next
    | ("write", [p, x]) => return .write (← parsePlace p) (← parseValue x) next
    | ("branch", [c, yes, no]) => return .branch (← parseValue c) (← parseBody yes) (← parseBody no) next
    | (kind, _) => throw s!"Unknown statement {kind}"

private def parse (json : Lean.Json) : Except String Handler := do
  let get := fun (A : Type) [Lean.FromJson A] (key : String) => json.getObjValAs? A key
  let writes ← (← get (List (String × String)) "writes").mapM fun (f, kind) =>
    match kinds.lookup kind with
    | some m => return (f, m)
    | none => throw s!"Unknown write kind {kind}"
  return {
    name := ← get String "handler", trigger := ← get String "trigger"
    unsupported := ← get (List String) "unsupported"
    body := ← parseBody (← json.getObjVal? "body")
    contract := ⟨← get (List String) "reads", writes, ← get (List (String × String)) "namedReads",
      ← get (List (String × String)) "namedWrites"⟩ }

private inductive Verdict where
  | covered
  | rejected (reason : String)
  | unsupported (reason : String)
  deriving BEq

private def Verdict.text : Verdict → String
  | .covered => "covered"
  | .rejected reason => s!"rejected, {reason}"
  | .unsupported reason => s!"unsupported, {reason}"

private def placeText : Place String String → String
  | .own f => f
  | .named n f => s!"{f} of {n}"

private def kindText (m : Mode) : String := ((kinds.find? (·.2 == m)).map (·.1)).getD "?"

private def writesComponent (f : String) : Code → Bool
  | .done | .stop => false
  | .set _ _ next => writesComponent f next
  | .write p x next => (p.field == f && match x with
      | .call name _ => name.startsWith "with "
      | _ => false) || writesComponent f next
  | .branch _ yes no next => writesComponent f yes || writesComponent f no || writesComponent f next

private def judge (h : Handler) : Verdict := Id.run do
  unless h.unsupported.isEmpty do return .unsupported (", ".intercalate h.unsupported)
  if covers h.contract h.body then return .covered
  if let p :: _ := missingReads h.contract h.body then return .rejected s!"missing read of {placeText p}"
  if let p :: _ := missingWrites h.contract h.body then return .rejected s!"missing write of {placeText p}"
  if let (f, m) :: _ := wrongKinds h.contract h.body then
    -- The model has no reduction on one component of a value.
    if writesComponent f h.body then return .unsupported s!"{kindText m} on a component of {f}"
    return .rejected s!"{f} is not only a {kindText m}"
  return .rejected "a write that is not listed as a read"

private def fail {A : Type} (text : String) : IO A := throw (IO.userError text)

private def load (probe program : String) (search : List String := []) : IO (List Handler) := do
  -- Programs checked at the same time must not share compiled modules.
  let modules := ".lake/footprints/" ++ program.map fun c => if c.isAlphanum then c else '_'
  let result ← IO.Process.output { cmd := probe, args := #[modules, program] ++ search.toArray }
  if result.exitCode != 0 then fail s!"Footprint probe failed ({result.exitCode}) {result.stderr}"
  IO.ofExcept do (← (← Lean.Json.parse result.stdout).getArr?).toList.mapM parse

private def report (h : Handler) : IO Unit := IO.println s!"{h.name} on {h.trigger}: {(judge h).text}"

private def damage (h : Handler) (change : String) (contract : Facts) (reason : String) : IO Unit := do
  let found := judge { h with contract }
  unless found == .rejected reason do
    fail s!"{h.name}, {change}: expected a rejection, {reason}, found {found.text}"
  IO.println s!"  {change} → rejected, {reason}"

-- Each field access of the fixture is made in one way only, except the own and named velocity.
private def damageEach (h : Handler) : IO Unit := do
  let c := h.contract
  let places := h.body.reads ++ h.body.writes
  let first := fun (list : List (Place String String)) (f : String) =>
    ((list.find? (·.field == f)).map placeText).getD s!"an unused {f}"
  for f in c.reads do
    damage h s!"lost read {f}" { c with reads := c.reads.filter (· != f) } s!"missing read of {first places f}"
  for (f, m) in c.writes do
    damage h s!"lost write {f}" { c with writes := c.writes.filter (·.1 != f) }
      s!"missing write of {first h.body.writes f}"
    for (kind, other) in kinds do
      if other.reduces && other != m then
        damage h s!"{f} called {kind}" { c with writes := c.writes.map fun w => if w.1 == f then (f, other) else w }
          s!"{f} is not only a {kind}"
  for (n, f) in c.namedReads do
    damage h s!"lost read {f} of {n}" { c with namedReads := c.namedReads.filter (· != (n, f)) }
      s!"missing read of {f} of {n}"
  for (n, f) in c.namedWrites do
    damage h s!"lost write {f} of {n}" { c with namedWrites := c.namedWrites.filter (· != (n, f)) }
      s!"missing write of {f} of {n}"

private def own (f : String) : Place String String := .own s!"footprint.{f}"
private def ofA (f : String) : Place String String := .named "footprint.A" s!"footprint.{f}"
private def binary (name : String) (x y : Value) : Value := .call name (.pair x y)

private def bodies : List (String × Code) :=
  let velocity := own "Motion.velocity"
  let request : Value := .read (own "Request.velocity")
  let score := fun (f : String) => own s!"Score.{f}"
  [("ApplyRequest",
      .branch (binary ">=" request (.input "0.0")) (.write velocity request .done) .done .done),
    ("AcceptRequest", .write velocity (binary "footprint.accepted" request (.read velocity)) .done),
    ("CopyFromA",
      .write velocity (binary "+" (binary "*" (.read (ofA "Motion.velocity")) (.read (own "Copy.follow")))
        (.read (own "Copy.push"))) .done),
    ("Keep",
      .write (score "points") (binary "+" (.read (score "points")) (.input "1")) <|
      .write (score "best") (binary "max" (.read (score "best")) (.read velocity)) <|
      .write (score "worst") (binary "min" (.read velocity) (.read (score "worst"))) <|
      .write (score "seen") (.input "true") <|
      .write (score "quiet")
        (binary "and" (.read (score "quiet")) (binary "==" (.read velocity) (.input "0.0"))) .done),
    ("Report",
      .set 0 (binary "*" (.read (own "Copy.push")) (.input "2.0")) <|
      .branch (binary ">" (.slot 0) (.input "1.0"))
        (.write (ofA "Log.level") (.slot 0) .done)
        (.write (own "Log.level") (.read (own "Copy.follow")) .done) .done)]

private def reasons : List (String × String) :=
  [("Resize", "native call std.math.abs"), ("Enter", "native call std.editor.camera_enter"),
    ("Remove", "commands"), ("Ambiguous", "one name for two traits")]

private def checkFixture (probe : String) : IO Unit := do
  let handlers := (← load probe "checks/footprint.cactus").filter (·.name.startsWith "footprint.")
  unless handlers.map (·.name) == (bodies.map (·.1) ++ reasons.map (·.1)).map ("footprint." ++ ·) do
    fail "The exported handlers differ from footprint.cactus"
  for h in handlers do
    report h
    let name := (h.name.drop "footprint.".length).toString
    if let some reason := reasons.lookup name then
      unless judge h == .unsupported reason do fail s!"{h.name}: expected unsupported, {reason}"
    else
      unless bodies.lookup name == some h.body do fail s!"{h.name}: the exported body differs from the source"
      unless judge h == .covered do fail s!"{h.name}: expected covered"
      damageEach h

def main (args : List String) : IO Unit := do
  match args with
  | [probe] => checkFixture probe
  | probe :: program :: search =>
    let handlers ← load probe program search
    handlers.forM report
    let count := fun (test : Verdict → Bool) => (handlers.filter (test ∘ judge)).length
    IO.println s!"{count (· == .covered)} of {handlers.length} handlers covered"
    if count (· matches .rejected _) > 0 then fail "A contract does not cover its handler"
  | [] => fail "Pass the path of the C++ footprint probe, then optionally a program and its module directories"
