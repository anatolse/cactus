import Cactus.Plans
import Lean.Data.Json

open Cactus.Schedule Cactus.Schedule.Fields Cactus.Schedule.Plans

private structure Group where
  trigger : String
  required : List String
  orders : List (String × String)
  contracts : List (String × List (String × Mode))
  deferred : List String
  unsupported : List (String × List String)
  disjoint : List (String × String)
  plan : Plan String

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

private def parse (json : Lean.Json) : Except String Group := do
  let get := fun (A : Type) [Lean.FromJson A] (key : String) => json.getObjValAs? A key
  let contracts ← (← get (List (String × List (String × String))) "contracts").mapM fun (h, fields) =>
    return (h, ← fields.mapM fun (k, kind) => return (k, ← mode kind))
  let required ← get (List String) "required"
  let orders ← get (List (String × String)) "orders"
  for (a, b) in orders do
    unless required.contains a && required.contains b do throw s!"Unknown ordering {a} before {b}"
  return {
    trigger := ← get String "trigger", required, orders, contracts
    deferred := ← get (List String) "deferred"
    unsupported := ← get (List (String × List String)) "unsupported"
    disjoint := ← get (List (String × String)) "disjoint"
    plan := ⟨← get (List String) "order", ← get (List (String × String)) "edges"⟩ }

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

private def judge (g : Group) : Verdict := Id.run do
  -- `Fin` gives the finite, complete key list that the theorem asks for.
  let fields := (g.contracts.flatMap fun (_, access) => access.map (·.1)).eraseDups.toArray
  let keys := List.finRange fields.size
  let source : Source String (Fin fields.size) := {
    required := g.required
    orders := g.orders
    contract := fun h k => (((g.contracts.lookup h).getD []).lookup fields[k]).getD .idle }
  unless covers source g.plan do return .rejected (coverageGap g.required g.plan.order)
  if let some h := g.required.find? fun h => (g.contracts.lookup h).isNone then
    return .unsupported s!"{h} has no contract"
  if let (h, reasons) :: _ := g.unsupported then
    return .unsupported s!"{h} uses {", ".intercalate reasons}"
  for (a, b) in g.disjoint do
    if decidePair keys (source.contract a) (source.contract b) none != .free then
      return .unsupported s!"{a} and {b} conflict on disjoint domains"
  for (a, b) in pairsOf g.required do
    for k in keys do
      if source.contract a k == .accum && source.contract b k == .accum && g.deferred.contains fields[k] then
        return .unsupported s!"{a} and {b} add to {fields[k]}, a deferred sum"
  if accept keys source g.plan then return .accepted
  for (a, b) in g.orders do
    unless g.plan.edge a b do return .rejected s!"lost ordering {a} before {b}"
  for (a, b) in g.plan.edges do
    unless [a, b].isSublist g.plan.order do return .rejected s!"order against the edge {a} before {b}"
  for (a, b) in pairsOf g.required do
    let need := source.decision keys a b
    unless need.respected (g.plan.edge a b) (g.plan.edge b a) do
      return .rejected <| match need with
        | .left => s!"lost conflict edge {a} before {b}"
        | .right => s!"lost conflict edge {b} before {a}"
        | _ => s!"unordered conflict of {a} and {b}"
  return .rejected "invalid order"

private def fail {A : Type} (text : String) : IO A := throw (IO.userError text)

private def load (probe program : String) (search : List String := []) : IO (List Group) := do
  -- Programs checked at the same time must not share compiled modules.
  let modules := ".lake/plans/" ++ program.map fun c => if c.isAlphanum then c else '_'
  let result ← IO.Process.output { cmd := probe, args := #[modules, program] ++ search.toArray }
  if result.exitCode != 0 then fail s!"Plan probe failed ({result.exitCode}) {result.stderr}"
  IO.ofExcept do (← (← Lean.Json.parse result.stdout).getArr?).toList.mapM parse

private def report (g : Group) : IO Unit := IO.println s!"{g.trigger}: {(judge g).text}"

private def find (groups : List Group) (trigger : String) : IO Group := do
  let [g] := groups.filter (·.trigger == trigger) | fail s!"Expected one group for {trigger}"
  report g
  return g

private def expect (name : String) (g : Group) (verdict : Verdict) : IO Unit := do
  let found := judge g
  unless found == verdict do fail s!"{name}: expected {verdict.text}, found {found.text}"

private def damage (g : Group) (name reason : String) (change : Plan String → Plan String) : IO Unit := do
  expect name { g with plan := change g.plan } (.rejected reason)
  IO.println s!"  {name} → rejected, {reason}"

private def drop (h : String) (p : Plan String) : Plan String :=
  ⟨p.order.filter (· != h), p.edges.filter fun (a, b) => a != h && b != h⟩

private def swap (a b h : String) : String := if h == a then b else if h == b then a else h

private def checkFixtures (probe : String) : IO Unit := do
  let groups ← load probe "checks/plan.cactus"
  let tick ← find groups "phase std.core.tick"
  let apply := "plan.ApplyRequest"
  let integrate := "plan.Integrate"
  let record := "plan.Record"
  let prepare := "plan.Prepare"
  let contracts := [
    (apply, [("plan.Motion.velocity", Mode.assign), ("plan.Request.velocity", .read)]),
    (integrate, [("plan.Motion.velocity", .read), ("plan.Place.x", .accum)]),
    (prepare, [("plan.Ready.set", .joinOr)]),
    (record, [("plan.Log.seen", .joinOr)])]
  unless tick.required == [integrate, record, apply, prepare] &&
      tick.orders == [(integrate, record), (prepare, apply)] &&
      tick.contracts == contracts do fail "The exported facts differ from plan.cactus"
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
    { p with edges := p.edges.filter (· != (apply, integrate)) }
  damage tick "lost after:" s!"lost ordering {integrate} before {record}" fun p =>
    { p with edges := p.edges.filter (· != (integrate, record)) }
  damage tick "lost before:" s!"lost ordering {prepare} before {apply}" fun p =>
    { p with edges := p.edges.filter (· != (prepare, apply)) }
  let unload ← find groups "event std.core.unload"
  let cleanup := "std.core.SceneCleanup"
  expect "unload" unload (.unsupported s!"{cleanup} uses commands")
  damage unload "missing unsupported handler" s!"missing {cleanup}" (drop cleanup)
  let sums ← find (← load probe "checks/plan_sums.cactus") "phase std.core.tick"
  expect "deferred sums" sums
    (.unsupported "plan_sums.Drift and plan_sums.Wind add to plan_sums.Place.x, a deferred sum")
  let domains ← find (← load probe "checks/plan_domains.cactus") "phase std.core.tick"
  expect "disjoint domains" domains
    (.unsupported "plan_domains.MoveHero and plan_domains.MoveEnemy conflict on disjoint domains")

def main (args : List String) : IO Unit := do
  match args with
  | [probe] => checkFixtures probe
  | probe :: program :: search =>
    let groups ← load probe program search
    groups.forM report
    if groups.any fun g => judge g matches .rejected _ then fail "The linked plan was rejected"
  | [] => fail "Pass the path of the C++ plan probe, then optionally a program and its module directories"
