import Cactus.PlanCommands
import Lean.Data.Json

open Cactus.Schedule Cactus.Schedule.Fields Cactus.Schedule.Plans

private structure Command where
  kind : String
  target : String
  fields : List String
  only : Option String
  -- Why the model has no law for it, if so.
  outside : String
  deriving Lean.FromJson

private structure Facts where
  fields : List (String × Mode)
  deferred : List String
  entries : List Command
  emits : List String

private structure Handler where
  rule : String
  trigger : String
  unsupported : List String
  contract : Option Facts

private structure Group where
  trigger : String
  required : List String
  orders : List (String × String)
  disjoint : List (String × String)
  plan : Plan String

private structure Linked where
  handlers : List Handler
  templates : List (String × List String)
  native : List String
  groups : List Group
  -- The handlers that each handler starts directly.
  next : List ((String × String) × List (String × String)) := []

private def mode : String → Except String Mode
  | "read" => .ok .read
  | "Assign" => .ok .assign
  | "General" => .ok .general
  | "Accum" => .ok .accum
  | "Join max" => .ok .max
  | "Join min" => .ok .min
  | "Join or" => .ok .joinOr
  | "Join and" => .ok .joinAnd
  | kind => .error s!"Unknown access {kind}"

private def parseFacts (json : Lean.Json) : Except String Facts := do
  return {
    fields := ← (← json.getObjValAs? (List (String × String)) "fields").mapM fun (k, kind) =>
      return (k, ← mode kind)
    deferred := ← json.getObjValAs? (List String) "deferred"
    entries := ← json.getObjValAs? (List Command) "entries"
    emits := ← json.getObjValAs? (List String) "emits" }

private def parseHandler (json : Lean.Json) : Except String Handler := do
  let contract ← json.getObjVal? "contract"
  return {
    rule := ← json.getObjValAs? String "rule"
    trigger := ← json.getObjValAs? String "trigger"
    unsupported := ← json.getObjValAs? (List String) "unsupported"
    contract := ← if contract.isNull then .ok none else some <$> parseFacts contract }

private def parseGroup (json : Lean.Json) : Except String Group := do
  let get := fun (A : Type) [Lean.FromJson A] (key : String) => json.getObjValAs? A key
  let required ← get (List String) "required"
  let orders ← get (List (String × String)) "orders"
  for (a, b) in orders do
    unless required.contains a && required.contains b do throw s!"Unknown ordering {a} before {b}"
  return {
    trigger := ← get String "trigger", required, orders
    disjoint := ← get (List (String × String)) "disjoint"
    plan := ⟨← get (List String) "order", ← get (List (String × String)) "edges"⟩ }

-- A handler of the program. Handlers of one group differ only in the rule.
private abbrev Key := String × String

private def Linked.find (linked : Linked) (id : Key) : Option Handler :=
  linked.handlers.find? fun h => h.rule == id.1 && h.trigger == id.2

-- The triggers that a commit or a delivery of the handler can fire.
private def Linked.fires (linked : Linked) (h : Handler) : List String :=
  let facts := h.contract
  (facts.map (·.emits)).getD [] |>.map ("event " ++ ·) |>.append <|
    ((facts.map (·.entries)).getD []).flatMap fun e =>
      if e.kind == "add" || e.kind == "attach" then ["added " ++ e.target]
      else if e.kind == "remove" || e.kind == "detach" then ["removed " ++ e.target]
      else if e.kind.startsWith "spawn" then ((linked.templates.lookup e.target).getD []).map ("added " ++ ·)
      else []

private def Linked.link (linked : Linked) : Linked := { linked with
  next := linked.handlers.map fun h =>
    let fired := linked.fires h
    ((h.rule, h.trigger), linked.handlers.filterMap fun k =>
      if fired.contains k.trigger then some (k.rule, k.trigger) else none) }

private def parse (json : Lean.Json) : Except String Linked := do
  let linked : Linked := {
    handlers := ← (← (← json.getObjVal? "handlers").getArr?).toList.mapM parseHandler
    templates := ← json.getObjValAs? _ "templates"
    native := ← json.getObjValAs? _ "native"
    groups := ← (← (← json.getObjVal? "groups").getArr?).toList.mapM parseGroup }
  return linked.link

private def Linked.starts (linked : Linked) (id : Key) : List Key := (linked.next.lookup id).getD []

private partial def reach (next : Key → List Key) (seen todo : List Key) : List Key :=
  match todo with
  | [] => seen
  | id :: rest =>
    let new := (next id).filter fun a => !seen.contains a && !rest.contains a
    reach next (seen ++ new) (rest ++ new)

private def act (e : Command) : Act String :=
  if e.outside != "" then .other
  else match e.kind with
    | "spawn" => .spawn false
    | "spawn attached" => .spawn true
    | "destroy" => .destroy
    | "attach" => .attach
    | "detach" => .detach
    | "add" => .add e.target
    | "remove" => .remove e.target
    | "set" => .set e.target
    | _ => .other

-- The model has no pending sum, so a deferred one counts as any other write.
private def modeOf (facts : Facts) (field : String) : Mode :=
  match (facts.fields.lookup field).getD .idle with
  | .accum => if facts.deferred.contains field then .general else .accum
  | mode => mode

private def summary (fields : Array String) (assigned native : List String) (h : Option Handler) :
    Summary (Fin fields.size) String String (Fin assigned.length) String :=
  match h.bind fun h => h.contract.map (h, ·) with
  | none => ⟨fun _ => .idle, [], [], false⟩
  | some (h, facts) => {
    access := let modes := fields.map (modeOf facts); fun k => modes.getD k .idle
    entries := facts.entries.map fun e =>
      ⟨act e, e.fields.filterMap (assigned.finIdxOf? ·), e.only⟩
    native := facts.emits.filter native.contains
    known := h.unsupported.isEmpty }

private inductive Verdict where
  | accepted
  | rejected (reason : String)
  | unsupported (reason : String)
  deriving BEq

private def Verdict.text : Verdict → String
  | .accepted => "accepted"
  | .rejected reason => s!"rejected, {reason}"
  | .unsupported reason => s!"unsupported, {reason}"

private def coverageGap (required order : List String) : String :=
  let missing := required.filter (!order.contains ·)
  let unknown := order.filter (!required.contains ·)
  if let h :: _ := missing then s!"missing {h}"
  else if let h :: _ := unknown then s!"unknown {h}"
  else s!"repeated {", ".intercalate (order.filter fun h => order.count h > required.count h).eraseDups}"

private def pairsOf (xs : List String) : List (String × String) :=
  xs.flatMap fun a => xs.filterMap fun b => if a < b then some (a, b) else none

-- Two spawns, and a command outside the model, may still commute. `clash` alone does not tell.
private def certainClash {n k : Nat} (keys : List (Fin n))
    (a b : Summary (Fin n) String String (Fin k) String) : Bool :=
  a.clashBy (test := fun e f => e.clash f && e.act != .other && f.act != .other &&
    !(e.act matches .spawn _ && f.act matches .spawn _)) keys b

private def started (linked : Linked) (id : Key) : List Key :=
  let first := (linked.starts id).eraseDups
  reach linked.starts first first

private def judge (linked : Linked) (g : Group) : Verdict := Id.run do
  let here := fun rule => (rule, g.trigger)
  let member := fun rule => linked.find (here rule)
  let facts := fun rule => (member rule).bind (·.contract)
  let starts := g.required.map fun rule => (here rule, started linked (here rule))
  let relevant := (g.required.map here ++ starts.flatMap (·.2)).eraseDups
  let contracts := relevant.filterMap fun id => (linked.find id).bind (·.contract)
  -- `Fin` gives the finite, complete key lists that the theorem asks for.
  let fields := (contracts.flatMap fun c => c.fields.map (·.1)).eraseDups.toArray
  let assigned := (contracts.flatMap fun c => c.entries.flatMap (·.fields)).eraseDups
  let keys := List.finRange fields.size
  let summaries := relevant.map fun id => (id, summary fields assigned linked.native (linked.find id))
  let unknown := summary fields assigned linked.native none
  let program : Program Key (Fin fields.size) String String (Fin assigned.length) String := {
    summary := fun id => (summaries.lookup id).getD unknown
    next := linked.starts
    starts := fun id => (starts.lookup id).getD [] }
  let source : Source Key (Fin fields.size) := {
    required := g.required.map here
    orders := g.orders.map fun (a, b) => (here a, here b)
    contract := fun id => (program.summary id).access }
  let plan : Plan Key := ⟨g.plan.order.map here, g.plan.edges.map fun (a, b) => (here a, here b)⟩
  unless covers source plan do return .rejected (coverageGap g.required g.plan.order)
  if let some h := g.required.find? fun h => (facts h).isNone then
    return .unsupported s!"{h} has no contract"
  if let some h := (g.required.filterMap member).find? (!·.unsupported.isEmpty) then
    return .unsupported s!"{h.rule} uses {", ".intercalate h.unsupported}"
  let certain := fun a b => certainClash keys (program.summary a) (program.summary b)
  if program.accept keys source plan then return .accepted
  for (a, b) in g.orders do
    unless g.plan.edge a b do return .rejected s!"lost ordering {a} before {b}"
  for (a, b) in g.plan.edges do
    unless [a, b].isSublist g.plan.order do return .rejected s!"order against the edge {a} before {b}"
  -- One key per field, without domains and pending sums, sees conflicts here that may not exist.
  let excuse := fun (a b : String) => Id.run do
    if g.disjoint.contains (a, b) || g.disjoint.contains (b, a) then
      return if certain (here a) (here b) then some s!"{a} and {b} conflict on disjoint domains" else none
    let sums := fun rule => ((facts rule).map fun c =>
      c.fields.filterMap fun (k, m) => if m == .accum && c.deferred.contains k then some k else none).getD []
    return (sums a).find? (sums b).contains |>.map fun k => s!"{a} and {b} add to {k}, a deferred sum"
  let wanting := fun (need : Decision) (a b : String) => !need.respected (g.plan.edge a b) (g.plan.edge b a)
  let undecided := (pairsOf g.required).filter fun (a, b) =>
    wanting (program.decision keys source (here a) (here b)) a b
  for (a, b) in undecided do
    let need := match source.decision keys (here a) (here b) with
      | .free => decideConflict (certain (here a) (here b)) (source.direction (here a) (here b))
      | need => need
    if wanting need a b && (excuse a b).isNone then
      return .rejected <| match need with
        | .left => s!"lost conflict edge {a} before {b}"
        | .right => s!"lost conflict edge {b} before {a}"
        | _ => s!"unordered conflict of {a} and {b}"
  for (a, b) in undecided do
    if let some reason := excuse a b then return .unsupported reason
    let entries := fun rule => ((facts rule).map (·.entries)).getD []
    for (x, y) in [(a, b), (b, a)] do
      if let some e := (entries x).find? (·.outside != "") then
        unless (entries y).isEmpty do return .unsupported s!"{x} issues {e.outside} and {y} issues commands"
    if program.clash keys (here a) (here b) then
      return .unsupported s!"{a} and {b} both create entities"
    for x in program.starts (here a) do
      for y in program.starts (here b) do
        if program.clash keys x y then
          for z in [x, y] do
            if let some h := (linked.find z).filter (!·.unsupported.isEmpty) then
              return .unsupported s!"{a} and {b} start {z.1}, which uses {", ".intercalate h.unsupported}"
          return .unsupported s!"{a} and {b} start {x.1} and {y.1}, which are not known to commute"
  return .rejected "invalid order"

private def fail {A : Type} (text : String) : IO A := throw (IO.userError text)

private def load (probe program : String) (search : List String := []) : IO Linked := do
  -- Programs checked at the same time must not share compiled modules.
  let modules := ".lake/plans/" ++ program.map fun c => if c.isAlphanum then c else '_'
  let result ← IO.Process.output { cmd := probe, args := #[modules, program] ++ search.toArray }
  if result.exitCode != 0 then fail s!"Plan probe failed ({result.exitCode}) {result.stderr}"
  IO.ofExcept do parse (← Lean.Json.parse result.stdout)

private def report (linked : Linked) (g : Group) : IO Verdict := do
  let verdict := judge linked g
  IO.println s!"{g.trigger}: {verdict.text}"
  return verdict

private structure Case where
  linked : Linked
  group : Group

private def find (linked : Linked) (trigger : String) : IO Case := do
  let [g] := linked.groups.filter (·.trigger == trigger) | fail s!"Expected one group for {trigger}"
  discard <| report linked g
  return ⟨linked, g⟩

private def expect (name : String) (c : Case) (verdict : Verdict) : IO Unit := do
  let found := judge c.linked c.group
  unless found == verdict do fail s!"{name}: expected {verdict.text}, found {found.text}"

private def damageTo (c : Case) (name : String) (verdict : Verdict) (change : Case → Case) : IO Unit := do
  expect name (change c) verdict
  IO.println s!"  {name} → {verdict.text}"

private def damage (c : Case) (name reason : String) (change : Plan String → Plan String) : IO Unit :=
  damageTo c name (.rejected reason) fun c => { c with group.plan := change c.group.plan }

private def dropEdge (a b : String) (p : Plan String) : Plan String := { p with edges := p.edges.filter (· != (a, b)) }

private def drop (h : String) (p : Plan String) : Plan String :=
  ⟨p.order.filter (· != h), p.edges.filter fun (a, b) => a != h && b != h⟩

private def swap (a b h : String) : String := if h == a then b else if h == b then a else h

private def checkFixtures (probe : String) : IO Unit := do
  let linked ← load probe "checks/plan.cactus"
  let tick ← find linked "phase std.core.tick"
  let apply := "plan.ApplyRequest"
  let integrate := "plan.Integrate"
  let record := "plan.Record"
  let prepare := "plan.Prepare"
  let contracts := [
    (apply, [("plan.Motion.velocity", Mode.assign), ("plan.Request.velocity", .read)]),
    (integrate, [("plan.Motion.velocity", .read), ("plan.Place.x", .accum)]),
    (prepare, [("plan.Ready.set", .joinOr)]),
    (record, [("plan.Log.seen", .joinOr)])]
  let exported := tick.linked.handlers.filterMap fun h =>
    if h.trigger == tick.group.trigger then h.contract.map (h.rule, ·.fields) else none
  unless tick.group.required == [integrate, record, apply, prepare] &&
      tick.group.orders == [(integrate, record), (prepare, apply)] && exported == contracts do
    fail "The exported facts differ from plan.cactus"
  expect "linked plan" tick .accepted
  damage tick "missing handler" s!"missing {integrate}" (drop integrate)
  damage tick "repeated handler" s!"repeated {apply}" fun p => { p with order := apply :: p.order }
  damage tick "unknown handler" "unknown plan.Stranger" fun p =>
    { p with order := p.order ++ ["plan.Stranger"] }
  damage tick "reversed list" s!"order against the edge {apply} before {integrate}" fun p =>
    { p with order := p.order.map (swap apply integrate) }
  damage tick "reversed list and edge" s!"lost conflict edge {apply} before {integrate}" fun p =>
    ⟨p.order.map (swap apply integrate),
      p.edges.map fun e => if e == (apply, integrate) then (integrate, apply) else e⟩
  damage tick "lost conflict edge" s!"lost conflict edge {apply} before {integrate}" fun p =>
    dropEdge apply integrate p
  damage tick "lost after:" s!"lost ordering {integrate} before {record}" fun p =>
    dropEdge integrate record p
  damage tick "lost before:" s!"lost ordering {prepare} before {apply}" fun p =>
    dropEdge prepare apply p
  let unload ← find linked "event std.core.unload"
  let cleanup := "std.core.SceneCleanup"
  expect "unload" unload .accepted
  damage unload "missing handler with commands" s!"missing {cleanup}" (drop cleanup)
  let sums ← find (← load probe "checks/plan_sums.cactus") "phase std.core.tick"
  expect "deferred sums" sums
    (.unsupported "plan_sums.Drift and plan_sums.Wind add to plan_sums.Place.x, a deferred sum")
  let domains ← find (← load probe "checks/plan_domains.cactus") "phase std.core.tick"
  expect "disjoint domains" domains
    (.unsupported "plan_domains.MoveEnemy and plan_domains.MoveHero conflict on disjoint domains")
  let pair := ("plan_domains.MoveHero", "plan_domains.MoveEnemy")
  damageTo domains "disjoint domains with an order" .accepted fun c =>
    { c with group.orders := [pair], group.plan := ⟨[pair.1, pair.2], [pair]⟩ }
  let walk ← find (← load probe "checks/plan_walk.cactus") "phase std.core.tick"
  expect "tree walk" walk (.unsupported "plan_walk.Sum uses a tree walk, projections")

private def rule (name : String) : String := "plan_commands." ++ name

private def checkCommands (probe : String) : IO Unit := do
  let linked ← load probe "checks/plan_commands.cactus"
  let group := fun name => find linked s!"event plan_commands.{name}"
  -- Each accepted group with the pairs that need an order.
  let ordered := [
    ("Links", [("Attach", "Destroy")]), ("OneName", []), ("Traits", []), ("Patches", [("SetX", "SetAgain")]),
    ("Data", [("WriteX", "CopyX")]), ("TwoEvents", [("SendPing", "SendPong")]),
    ("OneEvent", [("PingOne", "PingTwo")]), ("Births", [("MakeTorch", "BirthPing")])]
  for (name, pairs) in ordered do
    let c ← group name
    expect name c .accepted
    for (x, y) in pairs do
      let (a, b) := (rule x, rule y)
      unless c.group.plan.edge a b do fail s!"{name} has no edge {x} before {y}"
      let lost := if c.group.orders.contains (a, b) then s!"lost ordering {a} before {b}"
        else s!"lost conflict edge {a} before {b}"
      damage c s!"{name} without its edge" lost (dropEdge a b)
      damage c s!"{name} with the pair reversed" lost fun p =>
        ⟨p.order.map (swap a b), p.edges.map fun e => if e == (a, b) then (b, a) else e⟩
      unless c.group.orders.contains (a, b) do continue
      -- Without the ordering in the source, only the conflict is left.
      let pair := if a < b then s!"{a} and {b}" else s!"{b} and {a}"
      let start := fun x y => .unsupported s!"{pair} start {rule x} and {rule y}, which are not known to commute"
      let verdict := match name with
        | "TwoEvents" => start "HearPing" "HearPong"
        | "OneEvent" => start "HearPing" "HearPing"
        | "Births" => start "HearPing" "SeeLit"
        | _ => .rejected s!"unordered conflict of {pair}"
      damageTo c s!"{name} without its order" verdict fun c =>
        { c with group.orders := c.group.orders.filter (· != (a, b)), group.plan := dropEdge a b c.group.plan }
  for (name, reason) in [
      ("Rows", s!"{rule "Own"} issues relation rows and {rule "RowLight"} issues commands"),
      ("Ranges", s!"{rule "Place"} issues a range check and {rule "RangeLight"} issues commands"),
      ("Singles", s!"{rule "Choose"} issues a single trait and {rule "SingleLight"} issues commands"),
      ("Spawners", s!"{rule "NewRock"} and {rule "NewTorch"} both create entities"),
      ("Unread", s!"{rule "SendBeep"} and {rule "SendKnock"} start {rule "HearKnock"}, which uses storage writes")] do
    expect name (← group name) (.unsupported reason)
  -- A contract that gains a command or an event can make a free pair clash.
  let traits ← group "Traits"
  let give := fun (name : String) (change : Facts → Facts) (c : Case) =>
    let handlers := c.linked.handlers.map fun h =>
      if h.rule == rule name then { h with contract := h.contract.map change } else h
    { c with linked := { c.linked with handlers }.link }
  damageTo traits "a new command" (.rejected s!"unordered conflict of {rule "Heat"} and {rule "Light"}") <|
    give "Heat" fun f => { f with entries := ⟨"remove", rule "Lit", [], none, ""⟩ :: f.entries }
  damageTo traits "new events" (.unsupported
      s!"{rule "Heat"} and {rule "Light"} start {rule "HearPing"} and {rule "SeeLit"}, \
        which are not known to commute") <|
    give "Heat" fun f => { f with emits := [rule "Ping"] }

def main (args : List String) : IO Unit := do
  match args with
  | [probe] =>
    checkFixtures probe
    checkCommands probe
  | probe :: program :: search =>
    let linked ← load probe program search
    let verdicts ← linked.groups.mapM (report linked)
    if verdicts.any (· matches .rejected _) then fail "The linked plan was rejected"
  | [] => fail "Pass the path of the C++ plan probe, then optionally a program and its module directories"
