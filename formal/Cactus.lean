import Cactus.TreeWalkExamples
import Cactus.PrefixFoldExamples
import Cactus.PlanCommandExamples
import Cactus.IssueExamples
import Cactus.LookupExamples
import Cactus.FoldExamples
import Cactus.PassExamples
import Cactus.IncrementalExamples
import Cactus.RowExamples
import Cactus.BodyExamples
import Cactus.PlanExamples
import Cactus.ConflictScheduleExamples
import Cactus.ConflictLawExamples
import Cactus.SpawnKeepExamples
import Cactus.SpawnExamples
import Cactus.SureEnds
import Cactus.DeterminismExamples
import Cactus.ContractExamples
import Cactus.EffectExamples
import Cactus.OccurrenceExamples
import Cactus.HierarchyExamples
import Cactus.FieldExamples
import Cactus.ScheduleExamples
import Cactus.ActivationExamples
import Cactus.StateExamples
import Cactus.KeepExamples
import Lean.Util.CollectAxioms
import Lean.Elab.Command

open Lean

run_cmd do
  let header := (← getEnv).header
  for mod in header.moduleNames, data in header.moduleData do
    unless (`Cactus).isPrefixOf mod do continue
    for decl in data.constNames do
      for ax in ← collectAxioms decl do
        unless [``propext, ``Quot.sound, ``Classical.choice].contains ax do
          logError m!"{decl} depends on forbidden axiom {ax}"
