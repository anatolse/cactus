import Cactus.Issues
import Cactus.Lookups
import Lean.Data.Json
import Std.Data.HashMap

open Cactus.Schedule Cactus.Schedule.Bodies
open Cactus.Schedule.Fields (Mode)

private abbrev Code := Body String String
private abbrev Value := Expr String String
private abbrev Facts := Contract String String

-- A group of rules that write the same fields, and all handlers from its first layer to its last, in the planned order.
private structure Fold where
  members : List String
  order : List String
  -- A handler and its side, a layer and its side: they share no entity.
  apart : List ((String × String) × String × String)
  follows : List String
  deriving Lean.FromJson

-- What the compiler follows for a handler that it runs by changes, and the selection of its rule.
private structure Followed where
  level : String
  requires : List String
  excludes : List String
  follows : List String
  lets : List String
  fold : Option Fold
  fused : Nat
  deriving Lean.FromJson

private structure Handler where
  name : String
  trigger : String
  order : String
  pairs : Bool
  unsupported : List String
  -- What it may change besides the listed fields.
  hidden : List String
  body : Code
  -- The body without the `when:` gate, which is tested once before the rows.
  pass : Code
  gate : List Value
  bindings : List String
  conditions : List Value
  -- The equalities that the compiler looks pairs up by, each with the binding of its first side.
  keys : List (String × Value × Value)
  -- `all` pairs that pass, or the binding that takes one.
  picks : String
  contract : Facts
  declared : Declared String
  -- The traits and states of which something can see the order of changes.
  visible : List String
  constants : List String
  unit : Option Followed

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

private def parseTarget (json : Lean.Json) : Except String (Target String) := do
  match ← parts json with
  | ("own", []) => return .own
  | ("named", [n]) => return .named (← n.getStr?)
  | ("fresh", [t]) => return .fresh (← t.getStr?)
  | (kind, _) => throw s!"Unknown target {kind}"

private def issueKinds : List (String × Kind) :=
  [("spawn", .spawn), ("destroy", .destroy), ("add", .add), ("remove", .remove), ("set", .set), ("emit", .emit)]

private def parseKind (json : Lean.Json) : Except String Kind := do
  let name ← json.getStr?
  let some kind := issueKinds.lookup name | throw s!"Unknown command {name}"
  return kind

private def parseEntry (json : Lean.Json) : Except String (Entry String) := do
  let [kind, target, fields, targets, sure] := (← json.getArr?).toList | throw "A malformed entry"
  return {
    kind := ← parseKind kind, target := ← target.getStr?, fields := ← Lean.fromJson? fields
    targets := ← (← targets.getArr?).toList.mapM fun t => if t.isNull then return none else some <$> parseTarget t
    sure := ← Lean.fromJson? sure }

private partial def parseBody (json : Lean.Json) : Except String Code := do
  (← json.getArr?).foldrM (init := .done) fun item next => do
    match ← parts item with
    | ("stop", []) => return .stop
    | ("set", [i, x]) => return .set (← i.getNat?) (← parseValue x) next
    | ("write", [p, x]) => return .write (← parsePlace p) (← parseValue x) next
    | ("branch", [c, yes, no]) => return .branch (← parseValue c) (← parseBody yes) (← parseBody no) next
    | ("issue", [kind, target, fields, entities, ends, data]) =>
      let item : Issue String String := {
        kind := ← parseKind kind, target := ← target.getStr?, fields := ← Lean.fromJson? fields
        entities := ← (← entities.getArr?).toList.mapM parseValue, ends := ← Lean.fromJson? ends
        data := ← parseValue data }
      return .issue item next
    | (kind, _) => throw s!"Unknown statement {kind}"

private def parse (json : Lean.Json) : Except String Handler := do
  let get := fun (A : Type) [Lean.FromJson A] (key : String) => json.getObjValAs? A key
  let writes ← (← get (List (String × String)) "writes").mapM fun (f, kind) =>
    match kinds.lookup kind with
    | some m => return (f, m)
    | none => throw s!"Unknown write kind {kind}"
  let clauses ← (← get (List Lean.Json) "clauses").mapM parseValue
  let conditions ← (← get (List Lean.Json) "where").mapM parseValue
  let keys ← (← get (List (String × Lean.Json × Lean.Json)) "keys").mapM fun (side, x, y) =>
    return (side, ← parseValue x, ← parseValue y)
  let entries ← (← get (List Lean.Json) "entries").mapM parseEntry
  let handles ← (← get (List (String × Lean.Json)) "handles").mapM fun (x, t) => return (x, ← parseTarget t)
  let carries ← (← get (List (Lean.Json × String)) "carries").mapM fun (t, trait) => return (← parseTarget t, trait)
  let pass := guarded (conditions ++ clauses) (← parseBody (← json.getObjVal? "body"))
  let gate ← (← get (List Lean.Json) "gate").mapM parseValue
  return {
    name := ← get String "handler", trigger := ← get String "trigger", order := ← get String "order"
    pairs := ← get Bool "pairs"
    unsupported := ← get (List String) "unsupported", hidden := ← get (List String) "hidden"
    body := gate.foldr (fun c inner => .branch c inner .done .done) pass, pass, gate
    bindings := ← get (List String) "bindings", conditions, keys, picks := ← get String "picks"
    contract := ⟨← get (List String) "reads", writes, ← get (List (String × String)) "namedReads",
      ← get (List (String × String)) "namedWrites"⟩
    declared := { entries, handles, carries }, visible := ← get (List String) "visible"
    constants := ← get (List String) "constants", unit := ← get (Option Followed) "unit" }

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
  | .named "relation" f => f
  | .named n f => s!"{f} of {n}"

private def kindText (m : Mode) : String := ((kinds.find? (·.2 == m)).map (·.1)).getD "?"

private def writesComponent (f : String) : Code → Bool
  | .done | .stop => false
  | .set _ _ next => writesComponent f next
  | .issue _ next => writesComponent f next
  | .write p x next => (p.field == f && match x with
      | .call name _ => name.startsWith "with "
      | _ => false) || writesComponent f next
  | .branch _ yes no next => writesComponent f yes || writesComponent f no || writesComponent f next

private def nameOf (kind : Kind) (target : String) : String :=
  let verb := ((issueKinds.find? (·.2 == kind)).map (·.1)).getD "?"
  if target.isEmpty then verb else s!"{verb} {target}"

private def issueFault (h : Handler) (o : Issue String String) : Option String := Id.run do
  let d := h.declared
  if d.entries.any (·.allows d h.body o) then return none
  let what := nameOf o.kind o.target
  let some e := d.entries.find? (·.names o) | return some s!"missing {what}"
  if let f :: _ := e.lacks o then return some s!"missing {f} of {what}"
  unless e.reaches d h.body o do return some s!"{what} can act on another entity"
  return some s!"{what} has an end that is not sure"

private def judge (h : Handler) : Verdict := Id.run do
  unless h.unsupported.isEmpty do return .unsupported (", ".intercalate h.unsupported)
  if covers h.contract h.body then
    if declares h.declared h.body then return .covered
    return .rejected ((h.body.issues.findSome? (issueFault h)).getD "?")
  if let p :: _ := missingReads h.contract h.body then return .rejected s!"missing read of {placeText p}"
  if let p :: _ := missingWrites h.contract h.body then return .rejected s!"missing write of {placeText p}"
  if let (f, m) :: _ := wrongKinds h.contract h.body then
    -- The model has no reduction on one component of a value.
    if writesComponent f h.body then return .unsupported s!"{kindText m} on a component of {f}"
    return .rejected s!"{f} is not only a {kindText m}"
  return .rejected "a write that is not listed as a read"

private inductive RowOrder where
  | none | free | creation | missed
  | unjustified (reason : String)
  deriving BEq

private def RowOrder.text : RowOrder → String
  | .none => ""
  | .free => ", free row order"
  | .creation => ", creation order"
  | .missed => ", creation order that the contract does not need"
  | .unjustified reason => s!", free row order without a reason, {reason}"

-- The order follows from the covered contract. The compiler's answer is only compared.
private def rowOrder (h : Handler) : RowOrder := Id.run do
  unless h.order != "none" && judge h == .covered do return .none
  let seen := h.declared.entries.find? fun e =>
    !e.ownChange || (e.target :: e.fields.filter (·.startsWith "state ")).any h.visible.contains
  if h.contract.free && seen.isNone then return if h.order == "free" then .free else .missed
  if h.order != "free" then return .creation
  if let some e := seen then
    let what := nameOf e.kind e.target
    return .unjustified (if e.ownChange then s!"the order of {what} can be seen" else s!"the pass has {what}")
  if let (n, f) :: _ := h.contract.namedWrites then return .unjustified s!"the pass writes {f} of {n}"
  if let (n, f) :: _ := h.contract.exposed then return .unjustified s!"the pass writes {f} and reads it from {n}"
  return .unjustified "unknown"

private inductive Skipping where
  | none | accepted
  -- Accepted, but only because this rule between the layers shares no entity with them.
  | acceptedApart (rule : String)
  | notCovered (reason : String)
  | missing (entry : String)
  | narrowed (read : String)
  deriving BEq

private def Skipping.text : Skipping → String
  | .none => ""
  | .accepted => ", skips unchanged rows"
  | .acceptedApart rule => s!", skips unchanged rows if {rule} shares no entity with the group"
  | .notCovered reason => s!", skipping not covered, {reason}"
  | .missing entry => s!", skipping without following {entry}"
  | .narrowed read => s!", running only changed rows with a read of {read}"

-- A `let` field changes only when its trait does.
private def needed (h : Handler) (u : Followed) : List String :=
  let trait := fun (f : String) => ".".intercalate (f.splitOn "." |>.dropLast)
  let fields := (h.contract.reads ++ h.contract.writes.map (·.1)).map fun f => if u.lets.contains f then trait f else f
  let named := (h.contract.within h.pass).namedReads.map fun (n, f) => if n == "relation" then f else trait f
  (u.requires ++ u.excludes ++ named ++ fields).eraseDups

-- A pair rule names both entities, so its target is the binding that it writes.
private def layerOf (h : Handler) : Layer String String where
  contract := h.contract.within h.pass
  body := h.pass
  asks := (h.gate.flatMap Expr.reads).map Place.field
  binding := h.pass.writes.findSome? fun | .named n _ => some n | .own _ => none

private partial def valueText : Value → String
  | .input name => name
  | .slot i => s!"slot {i}"
  | .read p => placeText p
  | .call name (.pair x y) => s!"{name}({valueText x}, {valueText y})"
  | .pair x y => s!"{valueText x}, {valueText y}"
  | .call name x => s!"{name}({valueText x})"
  | .choose .. => "a choice"

-- A read of another entity, in a rule that runs only changed rows or pairs.
private def unseenRead (h : Handler) : Option (Place String String) :=
  if h.unit.all (·.level == "full") then none else
    (h.pass.reads ++ h.pass.writes).find? fun
      | .own _ => h.pairs
      | .named n _ => !h.bindings.contains n

-- The compiler's keys only say where to look: each must be a condition of the rule.
private def lookupFault (h : Handler) : Option String := Id.run do
  let some target := (layerOf h).binding | return some "writes no side of its pairs"
  let some partner := h.bindings.find? (· != target) | return some "has no second binding"
  unless ["all", target].contains h.picks do return some "does not take all or the first partner of each target"
  if h.keys.isEmpty then return some "has no key"
  for (side, x, y) in h.keys do
    let (x, y) := if side == target then (x, y) else (y, x)
    unless keyed h.conditions (target, target) (partner, partner) (x, y) do
      return some s!"has the key {valueText x} and {valueText y}, which its where: does not demand"
  return none

private def layerFault (written : List String) (h : Handler) : Option String := Id.run do
  let l := layerOf h
  let some u := h.unit | return some "does not run by changes"
  unless judge h == .covered do return some "is outside the body model"
  unless h.pass.issues.isEmpty do return some "issues commands or events"
  if h.order == "none" && !h.pairs then return some "has no selection of single entities"
  if u.fused > 0 then return some "reads a fused projection"
  if h.pairs && u.level != "full" then if let some fault := lookupFault h then return some fault
  unless covers l.contract l.body do return some "has a contract that does not cover the pass"
  unless l.aims do return some "writes more than one entity"
  if let some f := l.reads.find? written.contains then return some s!"reads {f}, which the group writes"
  unless (varying h.constants h.body).isEmpty do return some "has an input that varies"
  return none

-- The sides on which a handler reaches a field. The own row has no name.
private def sides (h : Handler) (f : String) : List String :=
  (if h.pairs then [] else [""]) ++ ((h.contract.namedReads ++ h.contract.namedWrites).filter (·.2 == f)).map (·.1)

-- The written fields that `h` touches only on entities outside the group.
private def fieldsApart (g : Fold) (layers : List Handler) (h : Handler) : List String :=
  let writers := fun f => layers.filter fun l => (layerOf l).written.contains f
  ((layers.map layerOf).flatMap Layer.written).eraseDups.filter fun f =>
    !(sides h f).isEmpty && (sides h f).all fun side => (writers f).all fun l =>
      g.apart.contains ((h.name, side), l.name, (layerOf l).binding.getD "")

private def groupAnswer (all : List Handler) (trigger : String) (g : Fold) : Skipping := Id.run do
  let find := fun name => all.find? fun h => h.name == name && h.trigger == trigger
  let some layers := g.members.mapM find | return .notCovered "a layer that is not exported"
  let group := layers.map layerOf
  let written := group.flatMap Layer.written
  for h in layers do
    if let some fault := layerFault written h then return .notCovered s!"layer {h.name} {fault}"
    if let some read := unseenRead h then return .narrowed (placeText read)
  unless layered (layers.flatMap (·.constants)) group do return .notCovered "the group"
  unless g.order.filter g.members.contains == g.members do return .notCovered "the order of the layers"
  let mut trusted := none
  for name in g.order.filter (!g.members.contains ·) do
    let some h := find name | return .notCovered s!"{name} between the layers is not exported"
    if let part :: _ := h.hidden then return .notCovered s!"{name} between the layers has {part}"
    let rest := g.order.dropWhile (· != name)
    let later := layers.filter fun l => rest.contains l.name
    let named := h.contract.namedReads ++ h.contract.namedWrites
    let writes := h.contract.writes.map (·.1) ++ h.contract.namedWrites.map (·.2)
    let touches := h.contract.reads ++ writes ++ named.map (·.2)
    let outside := fieldsApart g layers h
    if clear group (later.map layerOf) touches writes outside then
      if touches.any written.contains then trusted := some name
      continue
    if let some f := touches.find? fun f => written.contains f && !outside.contains f then
      return .notCovered s!"{name} touches {f} between the layers"
    let some (layer, f) := later.findSome? (fun l => (writes.find? (layerOf l).reads.contains).map (l.name, ·))
      | return .notCovered name
    return .notCovered s!"{name} between the layers writes {f}, which layer {layer} reads"
  return trusted.elim .accepted .acceptedApart

-- The last test of a rule that may skip: its named reads and the changes that it follows.
private def followed (h : Handler) (u : Followed) (follows : List String) (answer : Skipping) : Skipping := Id.run do
  if let some read := unseenRead h then return .narrowed (placeText read)
  return ((needed h u).find? (!follows.contains ·)).elim answer .missing

-- `all` holds the handlers of the program. Only a group needs them.
private def skipping (h : Handler) (all : List Handler := []) : Skipping := Id.run do
  let some u := h.unit | return .none
  if let some g := u.fold then
    let answer := groupAnswer all h.trigger g
    unless answer matches .accepted | .acceptedApart _ do return answer
    return followed h u (u.follows ++ g.follows) answer
  unless judge h == .covered do return .notCovered "outside the body model"
  unless h.pass.issues.isEmpty do return .notCovered "commands or events"
  if h.order == "none" && !h.pairs then return .notCovered "no selection of single entities"
  if u.fused > 0 then return .notCovered "a fused projection"
  if h.pairs && u.level != "full" then
    if let some fault := layerFault (layerOf h).written h then return .notCovered s!"a rule that {fault}"
    unless layered h.constants [layerOf h] do return .notCovered "a rule that is no layer"
    return followed h u u.follows .accepted
  let contract := h.contract.within h.pass
  unless covers contract h.pass do return .notCovered "a contract that does not cover the pass"
  unless (if h.pairs then quiet else settles) h.constants contract h.pass do
    unless (reread contract h.pass).isEmpty do return .notCovered "a read of a field that it writes"
    return .notCovered "an input that varies"
  return followed h u u.follows .accepted

private def fail {A : Type} (text : String) : IO A := throw (IO.userError text)

private def load (probe program : String) (search : List String := []) : IO (List Handler) := do
  -- Programs checked at the same time must not share compiled modules.
  let modules := ".lake/footprints/" ++ program.map fun c => if c.isAlphanum then c else '_'
  let result ← IO.Process.output { cmd := probe, args := #[modules, program] ++ search.toArray }
  if result.exitCode != 0 then fail s!"Footprint probe failed ({result.exitCode}) {result.stderr}"
  IO.ofExcept do (← (← Lean.Json.parse result.stdout).getArr?).toList.mapM parse

private def report (all : List Handler) (h : Handler) : IO Unit :=
  IO.println s!"{h.name} on {h.trigger}: {(judge h).text}{(rowOrder h).text}{(skipping h all).text}"

private def damage (h : Handler) (change : String) (contract : Facts) (reason : String) : IO Unit := do
  let found := judge { h with contract }
  unless found == .rejected reason do
    fail s!"{h.name}, {change}: expected a rejection, {reason}, found {found.text}"
  unless rowOrder { h with contract } == .none do fail s!"{h.name}, {change}: a rejected contract got a row order"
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
      s!"missing read of {placeText (.named n f)}"
  for (n, f) in c.namedWrites do
    damage h s!"lost write {f} of {n}" { c with namedWrites := c.namedWrites.filter (· != (n, f)) }
      s!"missing write of {placeText (.named n f)}"

private def own (f : String) : Place String String := .own s!"footprint.{f}"
private def ofA (f : String) : Place String String := .named "footprint.A" s!"footprint.{f}"
private def side (binding f : String) : Place String String := .named s!"@{binding}" s!"footprint.{f}"
private def binary (name : String) (x y : Value) : Value := .call name (.pair x y)

private def isColor (name : String) : Value :=
  binary "==" (.read (own "Lamp.color")) (.input s!"footprint.Color.{name}")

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
        (.write (own "Log.level") (.read (own "Copy.follow")) .done) .done),
    ("Advance",
      .branch (isColor "Red") (.write (own "Lamp.color") (.input "footprint.Color.Green") .done)
        (.branch (isColor "Green") (.write (own "Lamp.level") (.read (own "Lamp.charge")) .done)
          (.branch (isColor "Blue") (.write (own "Lamp.level") (.input "0.0") .done) .done .done) .done) .done),
    ("Paint",
      .branch (.read (own "Marked")) (.write (own "Tint.value") (.read (own "Marked.power")) .done)
        (.branch (.read (own "Hot")) (.write (own "Tint.value") (.input "1.0") .done)
          (.branch (.input "true") (.write (own "Tint.value") (.input "0.0") .done) .done .done) .done) .done),
    ("Stamp", .branch (.read (own "Hot")) (.write (own "Badge.count") (.input "1") .done) .done .done),
    ("Swing", .write (own "Wave.height") (.call "std.math.sin" (.read (own "Wave.angle"))) .done),
    ("Roll",
      .write (own "Dice.roll")
        (binary "std.random.sample" (.read (own "Dice.seed")) (binary "std.random.uniform" (.input "0.0") (.input "1.0")))
        .done),
    ("Write",
      .write (own "Caption.text")
        (binary "std.text.format" (.input "\"{} left\"") (.read (own "Caption.amount"))) .done),
    ("Aim",
      guarded [.call "unary not" (.read (side "foe" "Foe.hidden")), .read (side "foe" "Foe.distance"), .input "1"] <|
      .write (side "tower" "Tower.aim") (.read (side "foe" "Foe.threat")) .done),
    ("Gather",
      guarded [binary "!=" (.input "@pot") (.input "@grain"), .read (side "grain" "Grain.weight"),
        .read (side "grain" "Grain.size"), .input "0.0"] <|
      .set 2 (binary "*" (.slot 0) (.input "0.5")) <|
      .write (side "pot" "Pot.fill") (.slot 2) <| .write (side "pot" "Pot.peak") (.slot 1) .done),
    ("Tend",
      guarded [binary "holds" (.read (.named "relation" "footprint.Owns")) (.pair (.input "@plot") (.input "@farmer")),
        .input "1"] <|
      .write (side "plot" "Plot.tint") (.read (side "farmer" "Farmer.shade")) .done),
    ("Trade",
      guarded [.input "1", .input "1"] <|
      .write (side "buyer" "Buyer.paid") (.read (side "seller" "Seller.price")) <|
      .write (side "seller" "Seller.sold") (.read (side "buyer" "Buyer.wish")) .done)]

private def reasons : List (String × String) :=
  [("Walk", "relation rows"), ("Scroll", "native call std.input.wheel_delta"),
    ("Look", "a match on the traits of another entity"),
    ("Turn", "a state match"), ("Enter", "native call std.input.set_cursor_captured"),
    ("Ambiguous", "one name for two traits")]

private def ordered : List String := ["CopyFromA", "Report"]

private def pairRules : List String := ["Aim", "Gather", "Tend", "Trade"]

private def damageOrder (h : Handler) (expected : RowOrder) : IO Unit := do
  unless rowOrder h == expected do fail s!"{h.name}: expected{expected.text}, found{(rowOrder h).text}"
  let flipped := rowOrder { h with order := if h.order == "free" then "creation" else "free" }
  let reason := if h.name == "footprint.Report" then "the pass writes footprint.Log.level of footprint.A"
    else "the pass writes footprint.Motion.velocity and reads it from footprint.A"
  unless flipped == (if expected == .free then .missed else .unjustified reason) do
    fail s!"{h.name}, other order: found{flipped.text}"
  IO.println s!"  other order{flipped.text}"

private def checkFixture (probe : String) : IO Unit := do
  let handlers := (← load probe "checks/footprint.cactus").filter (·.name.startsWith "footprint.")
  unless handlers.map (·.name) == (bodies.map (·.1) ++ reasons.map (·.1)).map ("footprint." ++ ·) do
    fail "The exported handlers differ from footprint.cactus"
  for h in handlers do
    report handlers h
    let name := (h.name.drop "footprint.".length).toString
    if let some reason := reasons.lookup name then
      unless judge h == .unsupported reason do fail s!"{h.name}: expected unsupported, {reason}"
    else
      unless bodies.lookup name == some h.body do fail s!"{h.name}: the exported body differs from the source"
      unless judge h == .covered do fail s!"{h.name}: expected covered"
      damageEach h
      if pairRules.contains name then
        unless rowOrder h == .none do fail s!"{h.name}: a pass over pairs has no row order"
      else damageOrder h (if ordered.contains name then .creation else .free)

private def torch (f : String) : Value := .read (.own s!"issues.Torch.{f}")

private def issueBodies : List (String × Code) :=
  let field := fun (f : String) => (.read (.own s!"issues.{f}") : Value)
  let me : Value := .input "self"
  let nothing : Value := .input "()"
  let door := "state issues.Door"
  let parent := "std.core.Parent"
  let data := fun (x : Value) => Expr.call "data" x
  let act := fun (kind : Kind) (target : String) (entities : List Value) (fields : List String) (x : Value) =>
    (⟨kind, target, fields, entities, [], x⟩ : Issue String String)
  let owns := ["issues.Plot", "issues.Farmer"]
  [("Strike",
      .branch (torch "angry") (.issue (act .emit "issues.Hit" [torch "victim"] [] (data (torch "heat"))) .done)
        (.issue (act .emit "issues.Cheer" [] [] nothing) .done) <|
      .issue (act .set "issues.Total" [.input "issues.Board"] ["sum"] (data (.input "1.0"))) .done),
    ("Ignite", .issue (act .add "issues.Burning" [torch "victim"] ["heat", "time"] (data (torch "heat"))) .done),
    ("Forge",
      .issue (act .spawn "issues.Spark" [] [] (data (field "Smith.skill"))) <| .set 0 (.input "spawned 0") <|
      .issue (act .add "issues.Lit" [.slot 0] [] nothing) <|
      .issue (act .spawn "issues.Spark" [] [] nothing) <| .set 1 (.input "spawned 1") <|
      .set 1 (field "Smith.other") <| .issue (act .remove "issues.Lit" [.slot 1] [] nothing) .done),
    ("Meet",
      guarded [binary "!=" (.input "@tower") (.input "@foe")] <|
      .issue (act .add "issues.Warm" [.input "@foe"] [] nothing) <|
      .issue (act .destroy "" [.input "@tower"] [] nothing) .done),
    ("Marry",
      .issue ⟨.add, "issues.Owns", ["years"], [me, field "Plot.friend"], owns, data (field "Plot.years")⟩ .done),
    ("Leave", .issue ⟨.remove, "issues.Owns", [], [me, .input "_"], owns, nothing⟩ .done),
    ("Shut", .issue (act .add "issues.Door.Closed" [me] [door] nothing) .done),
    ("Adopt", .issue (act .spawn "issues.Spark" [] [parent] (data me)) .done),
    ("Remove", .issue (act .destroy "" [me] [] nothing) .done),
    ("MarkPlain", .issue (act .remove "issues.Plain" [me] [] nothing) .done),
    ("MarkWatched", .issue (act .add "issues.Alarm" [me] [] nothing) .done),
    ("MarkMood", .issue (act .add "issues.Mood.Angry" [me] ["state issues.Mood"] nothing) .done),
    ("MarkSingle", .issue (act .add "issues.Chosen" [me] [] nothing) .done),
    ("MarkChild", .issue (act .add parent [me] ["parent"] (data (.input "issues.Board"))) .done),
    ("Ring", .issue (act .emit "issues.Hit" [] [] (data (field "Bell.volume"))) .done),
    ("Clear", .issue (act .destroy "" [me] [] nothing) .done)]

private def issueReasons : List (String × String) :=
  [("HearAlarm", "a lifecycle trigger"), ("HearMood", "a lifecycle trigger"), ("MaybeMake", "a spawn that may not run"),
    ("HiddenMake", "commands in a function"), ("Reload", "load, which no contract lists")]

-- What the check answers if the compiler calls the order free. The others are free.
private def seenOrders : List (String × String) :=
  [("Strike", "the pass has "), ("Ignite", "the pass has add issues.Burning"), ("Forge", "the pass has "),
    ("Marry", "the pass has add issues.Owns"), ("Leave", "the pass has remove issues.Owns"),
    ("Adopt", "the pass has spawn issues.Spark"), ("Remove", "the pass has destroy"),
    ("MarkWatched", "the order of add issues.Alarm can be seen"),
    ("MarkMood", "the order of add issues.Mood.Angry can be seen"),
    ("MarkSingle", "the order of add issues.Chosen can be seen"),
    ("MarkChild", "the order of add std.core.Parent can be seen"), ("Ring", "the pass has emit issues.Hit"),
    ("Clear", "the pass has destroy")]

private def targetText : Target String → String
  | .own => "the own row"
  | .named n => n
  | .fresh t => s!"a spawned {t}"

-- The answer to each damaged entry must name what is lost.
private def damageEntries (h : Handler) : IO Unit := do
  let d := h.declared
  let expect := fun (change : String) (entries : List (Entry String)) (reason : String) => do
    let found := judge { h with declared := { d with entries } }
    unless found == .rejected reason do
      fail s!"{h.name}, {change}: expected a rejection, {reason}, found {found.text}"
    IO.println s!"  {change} → rejected, {reason}"
  let swap := fun (e other : Entry String) => d.entries.map fun x => if x == e then other else x
  for e in d.entries do
    let what := nameOf e.kind e.target
    let sites := h.body.issues.filter e.names
    if sites.isEmpty then fail s!"{h.name}: no site of {what}"
    expect s!"lost {what}" (d.entries.filter (· != e)) s!"missing {what}"
    for f in e.fields do
      expect s!"lost {f} of {what}" (swap e { e with fields := e.fields.filter (· != f) }) s!"missing {f} of {what}"
    for t in [.own, .named "elsewhere", .fresh "elsewhere"] do
      unless e.targets.isEmpty || e.targets.contains (some t) do
        expect s!"{what} only on {targetText t}" (swap e { e with targets := [some t] })
          s!"{what} can act on another entity"
    for i in List.range e.sure.length do
      let sure := e.sure.set i true
      unless sites.all fun o => { e with sure }.sureOf d h.body o do
        expect s!"end {i} of {what} called sure" (swap e { e with sure }) s!"{what} has an end that is not sure"
    let vague := { e with targets := e.targets.map fun _ => none, sure := e.sure.map fun _ => false }
    unless judge { h with declared := { d with entries := swap e vague } } == .covered do
      fail s!"{h.name}: a vague entry for {what} was not accepted"

private def checkIssues (probe : String) : IO Unit := do
  let handlers := (← load probe "checks/issues.cactus").filter (·.name.startsWith "issues.")
  unless handlers.map (·.name) == (issueBodies.map (·.1) ++ issueReasons.map (·.1)).map ("issues." ++ ·) do
    fail "The exported handlers differ from issues.cactus"
  for h in handlers do
    report handlers h
    let name := (h.name.drop "issues.".length).toString
    if let some reason := issueReasons.lookup name then
      unless judge h == .unsupported reason do fail s!"{h.name}: expected unsupported, {reason}"
      continue
    unless issueBodies.lookup name == some h.body do
      fail s!"{h.name}: the exported body differs from the source, {repr h.body}"
    unless judge h == .covered do fail s!"{h.name}: expected covered"
    -- The contract of a state change also lists the whole state, which the body does not touch.
    unless ["Shut", "MarkMood"].contains name do damageEach h
    damageEntries h
    let flipped := rowOrder { h with order := if h.order == "free" then "creation" else "free" }
    match h.pairs, seenOrders.lookup name with
    | true, _ => unless rowOrder h == .none do fail s!"{h.name}: a pass over pairs has no row order"
    | _, none => unless rowOrder h == .free && flipped == .missed do fail s!"{h.name}: expected a free order"
    | _, some reason =>
      unless rowOrder h == .creation do fail s!"{h.name}: expected creation order, found{(rowOrder h).text}"
      let .unjustified found := flipped | fail s!"{h.name}: a free order has no reason to fail"
      unless found.startsWith reason do fail s!"{h.name}: expected {reason}, found {found}"
    -- Such a rule issues again whenever it runs, so no change may skip it.
    let unit : Followed := ⟨"full", [], [], h.contract.reads, [], none, 0⟩
    unless skipping { h with unit := some unit } == .notCovered "commands or events" do
      fail s!"{h.name}: a rule with commands or events may not skip rows"

private structure Visit where
  handler : String
  required : List Nat
  visit : List Nat
  start : List ((Nat × String) × Int)
  finish : List ((Nat × String) × Int)

private def parseValues (json : Lean.Json) (key : String) : Except String (List ((Nat × String) × Int)) := do
  let list ← json.getObjValAs? (List (Nat × String × Int)) key
  return list.map fun (row, field, value) => ((row, field), value)

private def parseVisit (json : Lean.Json) : Except String Visit := do
  return {
    handler := ← json.getObjValAs? String "handler"
    required := ← json.getObjValAs? (List Nat) "required", visit := ← json.getObjValAs? (List Nat) "visit"
    start := ← parseValues json "start", finish := ← parseValues json "end" }

-- An entity is its creation number. `self` gives the number that a row has for itself.
private structure Entities where
  named : List (String × Nat)
  self : Nat → Nat := id

private def Entities.number (e : Entities) (name : String) : Nat := (e.named.lookup name).getD 0

-- The integer operations of rows.cactus. Anything else has no value, so the comparison fails.
private def integers (e : Entities) (row : Nat) : Meaning (List Int) where
  input name := if name == "self" then [Int.ofNat (e.self row)]
    else (name.toInt? <|> (e.named.lookup name).map Int.ofNat).toList
  pair x y := x ++ y
  truth x := x != [0]
  call
    | "+", [x, y] => [x + y]
    | "*", [x, y] => [x * y]
    | ">=", [x, y] => [if x >= y then 1 else 0]
    | "==", [x, y] => [if x == y then 1 else 0]
    | _, _ => []

private def visitFault (h : Handler) (entities : Entities) (v : Visit) : Option String := Id.run do
  if let some row := v.visit.find? (v.visit.count · > 1) then return s!"row {row} is repeated"
  if let some row := v.required.find? (!v.visit.contains ·) then return s!"row {row} is not visited"
  if let some row := v.visit.find? (!v.required.contains ·) then return s!"row {row} is outside the domain"
  unless accepts v.required v.visit do return "the rows differ"
  if rowOrder h != .free && v.visit != v.required then return "the rows are not in creation order"
  let start : Store (Nat × String) (List Int) := fun k => (v.start.lookup k).toList
  for (name, rows) in [("visited", v.visit), ("creation", v.required)] do
    let finish := pass (integers entities) entities.number h.body (fun _ => []) rows start
    if let some (k, _) := v.finish.find? fun (k, x) => finish k != [x] then
      return s!"{k.2} of row {k.1} differs from the model in {name} order"
  return none

private def rejectVisit (h : Handler) (entities : Entities) (v : Visit) (change reason : String) : IO Unit := do
  let found := visitFault h entities v
  unless found == some reason do
    fail s!"{h.name}, {change}: expected a rejection, {reason}, found {found.getD "none"}"
  IO.println s!"  {change} → rejected, {reason}"

private abbrev Table := Std.HashMap (Nat × String) (List Int)

private abbrev PairRun := Run String Nat (List Int)

private def carriers (t : Table) (f : String) : List Nat := ((t.toList.filter (·.1.2 == f)).map (·.1.1)).mergeSort

private def pairRun (e : Entities) (sides : List (String × Nat)) (slots : List Int) : PairRun :=
  ⟨integers e 0, 0, fun n => (sides.lookup n).getD (e.number n), fun i => (slots[i]?).toList⟩

private def first (t : Table) (n : Nat) (f : String) : Int := (t.getD (n, f) []).getD 0 0

-- The runs of the pair rules of rows.cactus, written by hand from their clauses.
private def choices (e : Entities) (t : Table) : String → Option (List PairRun)
  | "rows.Watch" =>
    let guards := (carriers t "rows.Guard.reach").filter fun g => first t g "rows.Guard.reach" >= 2
    some <| (carriers t "rows.Post.watched").flatMap fun p =>
      (guards.take 1).map fun g => pairRun e [("@post", p), ("@guard", g)] []
  | "rows.Collect" =>
    let grams := (carriers t "rows.Apple.grams").map fun a => first t a "rows.Apple.grams"
    some <| (carriers t "rows.Basket.sum").map fun b => pairRun e [("@basket", b)] [grams.foldl (· + ·) 0]
  | "rows.Stain" =>
    some <| (carriers t "rows.Tint.value").flatMap fun slab =>
      let deep := (carriers t "rows.Spill.depth").filter fun spill =>
        first t slab "rows.Rise.height" >= first t spill "rows.Spill.depth"
      (deep.take 1).map fun spill => pairRun e [("@slab", slab), ("@spill", spill)] []
  | "rows.Print" => some <| byKey "slab" "roller" "rows.Slot.lane" "rows.Roller.lane" fun _ => true
  | "rows.Tune" => some <| byKey "cord" "fork" "rows.Cord.lane" "rows.Fork.lane" fun fork =>
      first t fork "rows.Fork.loud" == 1
  | "rows.Hear" => some <| byKey "needle" "track" "rows.Needle.track" "rows.Track.number" fun _ => true
  | _ => none
where
  -- limit: 1 per target
  byKey (target partner targetKey partnerKey : String) (test : Nat → Bool) : List PairRun :=
    (carriers t targetKey).flatMap fun x =>
      let found := (carriers t partnerKey).filter fun p => first t p partnerKey == first t x targetKey && test p
      (found.take 1).map fun p => pairRun e [("@" ++ target, x), ("@" ++ partner, p)] []

private structure Activation where
  step : String
  -- The name of a pass, its selection, the number of visits, and for some passes the rows that it wrote.
  passes : List (String × List Nat × Nat × List Nat)
  start : List ((Nat × String) × Int)
  finish : List ((Nat × String) × Int)

private def parseActivation (json : Lean.Json) : Except String Activation := do
  return {
    step := ← json.getObjValAs? String "step"
    passes := ← json.getObjValAs? (List (String × List Nat × Nat × List Nat)) "passes"
    start := ← parseValues json "start", finish := ← parseValues json "end" }

private def activations (rowsProbe mode : String) : IO (Entities × List Activation) := do
  let result ← IO.Process.output { cmd := rowsProbe, args := #[mode] }
  if result.exitCode != 0 then fail s!"Rows probe failed ({result.exitCode}) {result.stderr}"
  IO.ofExcept do
    let json ← Lean.Json.parse result.stdout
    let steps ← (← json.getObjValAs? (List Lean.Json) "steps").mapM parseActivation
    return ({ named := ← json.getObjValAs? _ "named" }, steps)

-- Full runs of the same rules, from the recorded world before them. A table after each run keeps lookups cheap.
private def fullRuns (handlers : List Handler) (entities : Entities) (a : Activation) : Except String Table := do
  let mut table : Table := Std.HashMap.ofList (a.start.map fun (k, x) => (k, [x]))
  for (name, rows, _) in a.passes do
    let some h := handlers.find? (·.name == name) | throw s!"{name} is not exported"
    let fields := h.pass.writes.map Place.field
    let written := (a.start.map (·.1)).filter fun k => fields.contains k.2
    let after := fun (table : Table) (run : Store (Nat × String) (List Int) → Store (Nat × String) (List Int)) =>
      let cells := run fun k => table.getD k []
      written.foldl (fun next k => next.insert k (cells k)) table
    if let some runs := choices entities table name then
      table := runs.foldl (fun table r => after table (execute h.constants (fun _ => []) h.body [r])) table
    else
      table := rows.foldl (fun table row =>
        after table (pass (integers entities) entities.number h.body (fun _ => []) [row])) table
  return table

private def inParallel {A B : Type} (f : A → B) (list : List A) : List (A × Task B) :=
  list.map fun a => (a, Task.spawn fun _ => f a)

private def activationFault (a : Activation) (model : Table) : Option String := Id.run do
  unless a.finish.map (·.1) == a.start.map (·.1) do return s!"{a.step}: the cells differ"
  let some (k, x) := a.finish.find? fun (k, x) => model.getD k [] != [x] | return none
  return s!"{a.step}: {k.2} of row {k.1} is {x}, a full run gives {model.getD k []}"

private def damageFollowed (h : Handler) : IO Unit := do
  let some u := h.unit | fail s!"{h.name} does not run by changes"
  for entry in needed h u do
    let found := skipping { h with unit := some { u with follows := u.follows.filter (· != entry) } }
    unless found == .missing entry do fail s!"{h.name}, {entry} not followed: found{found.text}"
    IO.println s!"  {entry} not followed → rejected"
  unless skipping { h with unit := some { u with follows := "rows.Unused" :: u.follows } } == .accepted do
    fail s!"{h.name}: an extra entry is rejected"
  let expect := fun (damaged : Handler) (reason : String) => do
    unless skipping damaged == .notCovered reason do fail s!"{h.name}: expected {reason}, found{(skipping damaged).text}"
    IO.println s!"  {reason} → not covered"
  unless h.pass.inputs.isEmpty do expect { h with constants := [] } "an input that varies"

-- `Limit.most` is what the body reads from Board, so one change there concerns every row.
private def damageNamed (h : Handler) : IO Unit := do
  let some u := h.unit | fail s!"{h.name} does not run by changes"
  let expect := fun (damaged : Followed) (answer : Skipping) => do
    let found := skipping { h with unit := some damaged }
    unless found == answer do fail s!"{h.name}: expected{answer.text}, found{found.text}"
    IO.println s!"  {answer.text.drop 2} → rejected"
  expect { u with level := "delta" } (.narrowed "incremental.Limit.most of incremental.Board")
  for entry in ["incremental.Limit", "incremental.Limit.most"] do
    expect { u with follows := u.follows.filter (· != entry) } (.missing entry)

-- `Moor` and the layer `Dig` find their pairs by a key. Each change here breaks one condition of a lookup.
private def damageLookup (all : List Handler) (h : Handler) : IO Unit := do
  let some u := h.unit | fail s!"{h.name} does not run by changes"
  let some target := (layerOf h).binding | fail s!"{h.name} writes no side"
  let some partner := h.bindings.find? (· != target) | fail s!"{h.name} has one side"
  let some (side, x, y) := h.keys.head? | fail s!"{h.name} has no key"
  let prefix_ := if u.fold.isSome then s!"layer {h.name} " else "a rule that "
  let expect := fun (change : String) (damaged : Handler) (answer : Skipping) => do
    let all := all.map fun other => if other.name == h.name then damaged else other
    unless skipping damaged all == answer do
      fail s!"{h.name}, {change}: expected{answer.text}, found{(skipping damaged all).text}"
    IO.println s!"  {change}{answer.text}"
  for entry in needed h u do
    let without := fun (list : List String) => list.filter (· != entry)
    let lost := { u with follows := without u.follows,
                         fold := u.fold.map fun g => { g with follows := without g.follows } }
    expect s!"{entry} not followed" { h with unit := some lost } (.missing entry)
  let absent := fun (x y : Value) =>
    let (x, y) := if side == target then (x, y) else (y, x)
    Skipping.notCovered s!"{prefix_}has the key {valueText x} and {valueText y}, which its where: does not demand"
  expect "a key that is no condition" { h with keys := [(side, x, .input "0")] } (absent x (.input "0"))
  expect "a key in one branch of an or"
    { h with conditions := h.conditions.map (binary "or" · (.input "true")) } (absent x y)
  let both := binary "+" x y
  expect "a key that reads both sides"
    { h with keys := [(side, both, y)], conditions := binary "==" both y :: h.conditions } (absent both y)
  expect "no key" { h with keys := [] } (.notCovered s!"{prefix_}has no key")
  expect "one row for each partner" { h with picks := partner }
    (.notCovered s!"{prefix_}does not take all or the first partner of each target")
  for (n, f) in [("incremental.Board", "incremental.Limit.most"), ("relation", "incremental.Holds")] do
    let reader := { h with
      pass := .branch (.read (.named n f)) .done .done h.pass, body := .branch (.read (.named n f)) .done .done h.body
      contract := { h.contract with
        reads := f :: h.contract.reads, namedReads := (n, f) :: h.contract.namedReads } }
    expect s!"a read of {placeText (.named n f)}" reader (.narrowed (placeText (.named n f)))

-- `Base` and `Mark` write one color. Each change here breaks one condition of a group.
private def damageGroup (all : List Handler) : IO Unit := do
  let named := fun (name : String) => match all.find? (·.name == name) with
    | some h => pure h
    | none => fail s!"{name} is not exported"
  let swap := fun (h : Handler) => all.map fun other => if other.name == h.name then h else other
  let follow := fun (h : Handler) (change : Followed → Fold → Followed) =>
    { h with unit := h.unit.map fun u => (u.fold.map (change u)).getD u }
  let expect := fun (change : String) (all : List Handler) (h : Handler) (answer : Skipping) => do
    unless skipping h all == answer do fail s!"{change}: expected{answer.text}, found{(skipping h all).text}"
    IO.println s!"  {change}{answer.text}"
  let base ← named "incremental.Base"
  let mark ← named "incremental.Mark"
  let hoist ← named "incremental.Hoist"
  for h in [base, mark, hoist] do
    let some u := h.unit | fail s!"{h.name} does not run by changes"
    for entry in needed h u do
      let lost := follow h fun u g => { u with
        follows := u.follows.filter (· != entry), fold := some { g with follows := g.follows.filter (· != entry) } }
      expect s!"{h.name} without {entry}" (swap lost) lost (.missing entry)
  let change := fun (h : Handler) (edit : Code → Code) (contract : Facts → Facts) =>
    { h with body := edit h.body, pass := edit h.pass, contract := contract h.contract }
  let color := "incremental.Paint.color"
  let reader := change mark (.branch (.read (.own color)) .done .done) id
  let writer := change mark (.write (.named "incremental.Board" color) (.input "9")) fun c =>
    { c with namedReads := [("incremental.Board", color)], namedWrites := [("incremental.Board", color)] }
  for (damaged, reason) in [(reader, s!"reads {color}, which the group writes"),
      (writer, "writes more than one entity"),
      ({ mark with constants := [] }, "has an input that varies")] do
    -- The other layer is refused too.
    expect s!"{mark.name} {reason}" (swap damaged) base (.notCovered s!"layer {mark.name} {reason}")
  let between := fun (touched : List String) (writes : List String) (hidden : List String) =>
    let other := { base with
      name := "incremental.Between", unit := none, hidden
      contract := ⟨touched, writes.map (·, Mode.assign), [], []⟩ }
    let insert := fun h => follow h fun u g =>
        { u with fold := some { g with order := [base.name, other.name, mark.name] } }
    (other :: (swap (insert base)).map fun h => if h.name == mark.name then insert mark else h, insert base)
  let input := "incremental.Source.value"
  for (what, touched, writes, hidden, answer) in [
      ("another field", ["incremental.Limit.most"], ["incremental.Limit.most"], [], Skipping.accepted),
      ("a read of the color", [color], [], [], .notCovered s!"incremental.Between touches {color} between the layers"),
      ("a write of the color", [], [color], [], .notCovered s!"incremental.Between touches {color} between the layers"),
      ("a read of an input", [input], [], [], .accepted),
      ("a write of an input", [], [input], [],
        .notCovered s!"incremental.Between between the layers writes {input}, which layer {mark.name} reads"),
      ("a projection", [], [], ["projections"],
          .notCovered "incremental.Between between the layers has projections")] do
    let (all, h) := between touched writes hidden
    expect s!"{what} between the layers" all h answer
  let prime ← named "incremental.Prime"
  let shared := follow prime fun u g => { u with fold := some { g with apart := [] } }
  expect "without the disjoint entities" (swap shared) shared
    (.notCovered "incremental.Dye touches incremental.Coat.color between the layers")

private def checkReasons (probe : String) : IO Unit := do
  let handlers := (← load probe "checks/incremental.cactus").filter (·.name.startsWith "incremental.")
  let expected : List (String × Skipping) :=
    [("Mirror", .none), ("Total", .notCovered "a fused projection"),
      ("Base", .accepted), ("Mark", .accepted),
      ("Light", .notCovered "a read of a field that it writes"),
      ("Show", .accepted), ("Own", .accepted), ("Weigh", .accepted), ("Follow", .accepted), ("Measure", .accepted),
      ("Shelter", .accepted), ("Swing", .accepted),
      ("Watch", .accepted), ("Explore", .accepted), ("Stack", .accepted), ("Collect", .accepted), ("Color", .accepted),
      ("Hoist", .accepted), ("Strike", .accepted),
      ("Lift", .accepted), ("Moor", .accepted), ("Dig", .accepted), ("Close", .accepted),
      ("Slate", .notCovered "layer incremental.Match is outside the body model"),
      ("Match", .notCovered "layer incremental.Match is outside the body model"),
      ("Prime", .acceptedApart "incremental.Dye"), ("Dye", .accepted),
      ("Varnish", .acceptedApart "incremental.Dye")]
  unless handlers.map (·.name) == expected.map ("incremental." ++ ·.1) do
    fail "The exported handlers differ from incremental.cactus"
  for (h, _, answer) in handlers.zip expected do
    report handlers h
    unless skipping h handlers == answer do
      fail s!"{h.name}: expected{answer.text}, found{(skipping h handlers).text}"
    if ["incremental.Show", "incremental.Measure"].contains h.name then damageNamed h
    if h.name == "incremental.Follow" then
      unless h.unit.any (·.level == "delta") do fail s!"{h.name}: the gate runs all rows"
    if h.name == "incremental.Weigh" then
      let some u := h.unit | fail s!"{h.name} does not run by changes"
      let lost := skipping { h with unit := some { u with follows := u.follows.filter (· != "incremental.Weight") } }
      unless lost == .missing "incremental.Weight" do fail s!"{h.name}: a lost trait of a let field, found{lost.text}"
      let changing := skipping { h with unit := some { u with lets := [] } }
      unless changing == .missing "incremental.Weight.grams" do fail s!"{h.name}: found{changing.text}"
      IO.println "  Weight not followed → rejected"
    let followed := ["Shelter", "Watch", "Explore", "Stack", "Collect", "Color"].map ("incremental." ++ ·)
    if followed.contains h.name then damageFollowed h
    if ["incremental.Moor", "incremental.Dig"].contains h.name then damageLookup handlers h
  damageGroup handlers

-- Equal end values do not show which rows ran, so compare the visits too.
private def checkNamedSteps (steps : List Activation) : IO Unit := do
  let visits := fun (step rule : String) => do
    let a ← steps.find? (·.step == step)
    let (_, rows, visited, _) ← a.passes.find? (·.1 == rule)
    return (visited, rows.length)
  let expect := fun (step rule : String) (test : Nat → Nat → Bool) => do
    let some (visited, rows) := visits step rule | fail s!"{step}: {rule} is not recorded"
    unless test visited rows do fail s!"{step}: {rule} visited {visited} of {rows} rows"
  expect "no change" "rows.Show" fun visited _ => visited == 0
  expect "the named field changes" "rows.Show" fun visited rows => visited == rows
  expect "a row changes behind a closed gate" "rows.Hold" fun visited _ => visited == 0
  expect "the gate opens" "rows.Hold" fun visited rows => 0 < visited && visited < rows
  expect "a tested trait leaves" "rows.Name" fun visited _ => visited == 1
  expect "the tested trait returns" "rows.Name" fun visited _ => visited == 1
  IO.println "  a named change runs every row, an opening gate only the changed ones, a lost trait only its row"

-- A pair pass runs in exactly the steps that change what it reads, writes or selects.
private def checkPairSteps (steps : List Activation) : IO Unit := do
  let partners := ["first run", "a partner is spawned", "a partner is removed"]
  for (rule, active) in [("rows.Watch", partners ++ ["a partner leaves the choice", "host edit of a pair result"]),
      ("rows.Collect", partners)] do
    let ran := steps.filter fun a => a.passes.any fun (name, _, visited, _) => name == rule && visited > 0
    unless (ran.map (·.step)).isPerm active do fail s!"{rule} ran in {ran.map (·.step)}"
  IO.println "  a pair pass runs only after a change of its inputs, its results or its partners"

-- Three layers write one field: only a changed slab runs, unless a change concerns every slab.
private def checkGroupSteps (steps : List Activation) : IO Unit := do
  let whole := ["first run", "an input of the pair layer changes", "a slab leaves the pair layer",
    "the gate of a layer closes", "the gate of a layer opens", "host edit of a group result",
    "every roller changes behind a closed inlet", "a roller moves behind the closed inlet", "the inlet opens"]
  let narrow := ["a slab leaves the middle layer", "an input of the base layer changes",
    "an input of the middle layer changes"]
  let pairs := ["a roller changes its lane", "a roller changes its lane twice", "a roller moves after the inlet opened"]
  for a in steps do
    let some (_, rows, visited, _) := a.passes.find? (·.1 == "rows.Plain")
      | fail s!"{a.step}: rows.Plain is not recorded"
    let expected := if whole.contains a.step then rows.length else if narrow.contains a.step then 1
      else if pairs.contains a.step then 2 else 0
    unless visited == expected do fail s!"{a.step}: rows.Plain visited {visited} of {rows.length} rows"
    let others := a.passes.any fun (name, _, visited, _) =>
      ["rows.Bold", "rows.Stain", "rows.Print"].contains name && visited > 0
    if expected == 0 && others then fail s!"{a.step}: a layer ran"
  IO.println "  four layers run for one changed slab, for all slabs after a shared change, and else not at all"

-- The keys of the targets that wrote in each step. A target without a partner writes nothing.
private def checkKeySteps (steps : List Activation) : IO Unit := do
  let expected : List (String × String × List (String × List Int)) := [
    ("rows.Tune", "rows.Cord.lane", [("first run", [1, 2, 3, 5]),
      ("a fork changes its lane", [1, 2]), ("a fork changes its lane twice", [2, 4]),
      ("the first of two forks falls silent", [5]), ("the first of two forks sounds again", [5]),
      ("the first of two forks is removed", [5]), ("a fork comes back as the younger one", [5]),
      ("a fork is replaced by one in another lane", [5, 6]),
      ("every fork changes", [7, 8, 9, 10, 11, 12]), ("one fork moves after a whole run", [7, 8, 9, 11, 12]),
      ("one fork moves after the keys are known again", [7, 12])]),
    ("rows.Hear", "rows.Needle.track", [("first run", [1, 1, 2, 3]), ("a needle changes its track", [2])]),
    ("rows.Plain", "rows.Slot.lane", [("a roller changes its lane", [9, 10]),
      ("a roller changes its lane twice", [10, 12]), ("a roller moves after the inlet opened", [7, 8])])]
  for (rule, key, wrote) in expected do
    for a in steps do
      let some (_, _, _, written) := a.passes.find? (·.1 == rule) | fail s!"{a.step}: {rule} is not recorded"
      let keys := (written.filterMap fun row => a.start.lookup (row, key)).mergeSort
      let some answer := wrote.lookup a.step <|> (if rule == "rows.Plain" then none else some []) | continue
      unless keys == answer do fail s!"{a.step}: {rule} wrote the targets with the keys {keys}, expected {answer}"
  IO.println "  a changed partner runs the targets of its old and its new key, and none of a key in between"

-- The same step without the change of the trait cell must not explain the end values.
private def checkTraitCell (handlers : List Handler) (entities : Entities) (steps : List Activation) : IO Unit := do
  let some (before, a) := (steps.zip (steps.drop 1)).find? (·.2.step == "a tested trait leaves")
    | fail "No step loses a tested trait"
  let marks := before.finish.filter (·.1.2 == "rows.Marked")
  let some (cell, _) := marks.find? fun (k, x) => a.start.lookup k != some x | fail s!"{a.step}: no trait cell changes"
  let kept := fun (cells : List ((Nat × String) × Int)) => cells.map fun (k, x) => (k, (marks.lookup k).getD x)
  let unchanged := { a with start := kept a.start, finish := kept a.finish }
  let fault := activationFault unchanged (← IO.ofExcept (fullRuns handlers entities unchanged))
  unless (fault.getD "").startsWith s!"{a.step}: rows.Label.value of row {cell.1} is" do
    fail s!"unchanged trait cell: found {fault.getD "none"}"
  IO.println s!"  the trait cell left unchanged → rejected, {fault.getD ""}"

private def checkSteps (probe rowsProbe : String) : IO Unit := do
  checkReasons probe
  let handlers ← load probe "checks/rows.cactus"
  for (name, expected) in [("ApplyRequest", Skipping.accepted), ("Reader", .accepted),
      ("Tell", .accepted), ("Show", .accepted), ("Hold", .accepted), ("Name", .accepted), ("Watch", .accepted),
      ("Collect", .accepted), ("Plain", .accepted), ("Bold", .accepted), ("Stain", .accepted), ("Print", .accepted),
      ("Tune", .accepted), ("Hear", .accepted), ("Count", .none),
      ("CopyFromA", .none)] do
    let some h := handlers.find? (·.name == s!"rows.{name}") | fail s!"{name} is not exported"
    report handlers h
    unless skipping h handlers == expected do fail s!"{h.name}: unexpected answer"
    if name == "ApplyRequest" then
      unless (needed h (← IO.ofExcept (h.unit.elim (.error "no unit") .ok))).length == 5 do
        fail "ApplyRequest depends on two fields and three traits"
      damageFollowed h
  let (entities, steps) ← activations rowsProbe "--steps"
  for (a, model) in inParallel (fullRuns handlers entities) steps do
    let model ← IO.ofExcept model.get
    if let some fault := activationFault a model then fail fault
    let runs := a.passes.map fun (name, rows, visited, _) =>
      if handlers.any fun h => h.name == name && h.pairs then s!"{name} {visited} pairs"
      else s!"{name} {visited} of {rows.length}"
    IO.println s!"  {a.step}: {", ".intercalate runs} rows, equal to full runs"
    for (k, x) in a.finish do
      let damaged := { a with start := [(k, x)], finish := [(k, x + 1)] }
      if (activationFault damaged model).isNone then fail s!"{a.step}: a changed value is accepted"
  IO.println "  every changed end value → rejected"
  let oneSelf := { entities with self := fun _ => entities.number "rows.A" }
  let first :: _ := steps | fail "No step is recorded"
  let fault := activationFault first (← IO.ofExcept (fullRuns handlers oneSelf first))
  unless (fault.getD "").startsWith "first run: rows.Sign.value of row" do fail s!"one self: found {fault.getD "none"}"
  IO.println s!"  the self of A in every row → rejected, {fault.getD ""}"
  checkNamedSteps steps
  checkTraitCell handlers entities steps
  checkPairSteps steps
  checkGroupSteps steps
  checkKeySteps steps
  for (mode, field) in [("--lost", "rows.Motion.velocity"), ("--lost-with-another", "rows.Motion.velocity"),
      ("--lost-named", "rows.Shown.most"), ("--lost-partner", "rows.Post.watched"),
      ("--lost-key", "rows.Cord.tone"),
      ("--lost-layer", "rows.Tint.value")] do
    let (entities, steps) ← activations rowsProbe mode
    let faults ← (inParallel (fullRuns handlers entities) steps).filterMapM fun (a, model) =>
      return activationFault a (← IO.ofExcept model.get)
    let [fault] := faults | fail s!"{mode}: expected one rejection, found {faults}"
    unless fault.startsWith s!"lost change: {field} of row" do fail s!"{mode}: found {fault}"
    IO.println s!"  {mode} → rejected, {fault}"

private def checkVisits (probe rowsProbe : String) : IO Unit := do
  let handlers ← load probe "checks/rows.cactus"
  let result ← IO.Process.output { cmd := rowsProbe }
  if result.exitCode != 0 then fail s!"Rows probe failed ({result.exitCode}) {result.stderr}"
  let json ← IO.ofExcept (Lean.Json.parse result.stdout)
  let entities : Entities := { named := ← IO.ofExcept (json.getObjValAs? _ "named") }
  let visits ← IO.ofExcept do (← json.getObjValAs? (List Lean.Json) "passes").mapM parseVisit
  let expected := [("rows.ApplyRequest", RowOrder.free), ("rows.Count", .free), ("rows.CopyFromA", .creation),
    ("rows.Tell", .free)]
  unless visits.map (·.handler) == expected.map (·.1) do fail "The recorded passes differ from the expected ones"
  for v in visits do
    let some h := handlers.find? (·.name == v.handler) | fail s!"{v.handler} is not exported"
    report handlers h
    unless expected.lookup h.name == some (rowOrder h) do fail s!"{h.name}: unexpected row order"
    if let some fault := visitFault h entities v then fail s!"{h.name}: {fault}"
    IO.println s!"  visited {v.visit}, creation order {v.required}: accepted"
    if rowOrder h == .free && v.visit == v.required then fail s!"{h.name}: the visit shows no other order"
    for row in v.required do
      rejectVisit h entities { v with visit := row :: v.visit } s!"repeated row {row}" s!"row {row} is repeated"
      rejectVisit h entities { v with visit := v.visit.erase row } s!"dropped row {row}" s!"row {row} is not visited"
    if h.name == "rows.Tell" then
      let a := entities.number "rows.A"
      let told := fun row => v.finish.lookup (row, "rows.Sign.value")
      unless v.required.all fun row => told row == some (if row == a then 1 else 2) do
        fail s!"{h.name}: A and the other rows do not differ"
      let some row := (v.finish.find? fun (k, _) => k.2 == "rows.Sign.value" && v.required.contains k.1 && k.1 != a)
        | fail s!"{h.name}: only A is visited"
      let oneSelf := visitFault h { entities with self := fun _ => a } v
      let reason := s!"rows.Sign.value of row {row.1.1} differs from the model in visited order"
      unless oneSelf == some reason do fail s!"{h.name}, one self: found {oneSelf.getD "none"}"
      IO.println s!"  the self of A in every row → rejected, {reason}"
    let outside := (v.start.map (·.1.1)).filter (!v.required.contains ·)
    let row :: _ := outside | fail "The world has no row outside the domain"
    rejectVisit h entities { v with visit := row :: v.visit } s!"added row {row}" s!"row {row} is outside the domain"
    let reversed := { v with visit := v.visit.reverse }
    if rowOrder h == .free then
      if let some fault := visitFault h entities reversed then fail s!"{h.name}, reversed: {fault}"
      IO.println "  reversed → accepted"
    else
      rejectVisit h entities reversed "reversed" "the rows are not in creation order"
      -- The order matters here: the model itself gives another world.
      let start : Store (Nat × String) (List Int) := fun k => (v.start.lookup k).toList
      let finish := pass (integers entities) entities.number h.body (fun _ => []) reversed.visit start
      if v.finish.all fun (k, x) => finish k == [x] then fail s!"{h.name}: the order does not show"

def main (args : List String) : IO Unit := do
  match args with
  | [probe] =>
    checkFixture probe
    checkIssues probe
  | [probe, "--rows", rowsProbe] => checkVisits probe rowsProbe
  | [probe, "--steps", rowsProbe] => checkSteps probe rowsProbe
  | probe :: program :: search =>
    let handlers ← load probe program search
    handlers.forM (report handlers)
    let count := fun (test : Verdict → Bool) => (handlers.filter (test ∘ judge)).length
    IO.println s!"{count (· == .covered)} of {handlers.length} handlers covered"
    let orders := fun (order : RowOrder) => (handlers.filter (rowOrder · == order)).length
    IO.println s!"{orders .free} free row orders, {orders .creation} creation orders, {orders .missed} not needed"
    let skips := (handlers.map (skipping · handlers)).filter (· != .none)
    let accepted := skips.filter fun answer => answer matches .accepted | .acceptedApart _
    IO.println s!"{accepted.length} of {skips.length} handlers that run by changes may skip rows"
    if handlers.any (skipping · handlers matches .missing _) then
        fail "A handler does not follow a change that it depends on"
    if handlers.any (skipping · handlers matches .narrowed _) then
        fail "A handler leaves out rows that read a changed named field"
    if handlers.any (rowOrder · matches .unjustified _) then fail "A free row order has no reason"
    if count (· matches .rejected _) > 0 then fail "A contract does not cover its handler"
  | [] => fail "Pass the path of the C++ footprint probe, then optionally a program and its module directories"
