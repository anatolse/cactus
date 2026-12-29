import Cactus.Incremental

namespace Cactus.Schedule.Bodies

variable {N F E V M : Type}

-- The expressions of the clauses stand in front of the body, so their reads count.
def guarded (clauses : List (Expr N F)) (b : Body N F) : Body N F :=
  clauses.foldr (fun c next => .branch c .done .done next) b

def quiet [DecidableEq N] [DecidableEq F] (fixed : List String) (c : Contract N F) (b : Body N F) : Bool :=
  covers c b && (reread c b).isEmpty && (varying fixed b).isEmpty

-- One run of the body. For a pair, `entity` also maps the names of the two bindings.
structure Run (N E V : Type) where
  meaning : Meaning V
  row : E
  entity : N → E
  slots : Nat → V

-- `outside` is what a pass depends on besides the cells: the entities with their traits, in creation order.
structure Scene (M E F V : Type) where
  outside : M
  cells : Store (E × F) V

-- A choice of runs is any function of the scene, such as a limit, an order or a sum.
abbrev Choice (M N E F V : Type) := Scene M E F V → List (Run N E V)

def Choice.sees (choose : Choice M N E F V) (b : Body N F) : Prop :=
  ∀ m s t, (∀ e, ∀ p ∈ b.reads, s (e, p.field) = t (e, p.field)) → choose ⟨m, s⟩ = choose ⟨m, t⟩

inductive Event (M E F V : Type) where
  | activate (gate : Scene M E F V → Bool) (input : String → V)
  | change (next : Scene M E F V → Scene M E F V) (recorded : Scene M E F V → Bool)

-- The contract lists a written field as a read.
def Event.complete (c : Contract N F) : Event M E F V → Prop
  | .activate _ _ => True
  | .change next recorded => ∀ w, recorded w = false →
      (next w).outside = w.outside ∧ ∀ e, ∀ f ∈ c.reads, (next w).cells (e, f) = w.cells (e, f)

variable [DecidableEq E] [DecidableEq F]

-- An input outside `fixed` has a new value in each activation.
def execute (fixed : List String) (input : String → V) (b : Body N F) (runs : List (Run N E V))
    (s : Store (E × F) V) : Store (E × F) V :=
  runs.foldl (fun s r => (run { r.meaning with input := fun n => if n ∈ fixed then r.meaning.input n else input n }
    r.row r.entity b ⟨r.slots, s, false⟩).cells) s

def perform (fixed : List String) (choose : Choice M N E F V) (b : Body N F) (input : String → V)
    (w : Scene M E F V) : Scene M E F V :=
  { w with cells := execute fixed input b (choose w) w.cells }

def always (fixed : List String) (choose : Choice M N E F V) (b : Body N F) :
    List (Event M E F V) → Scene M E F V → Scene M E F V
  | [], w => w
  | .activate gate input :: rest, w => always fixed choose b rest (if gate w then perform fixed choose b input w else w)
  | .change next _ :: rest, w => always fixed choose b rest (next w)

-- The pass runs only when a change is recorded.
def whenChanged (fixed : List String) (choose : Choice M N E F V) (b : Body N F) :
    List (Event M E F V) → Scene M E F V × Bool → Scene M E F V × Bool
  | [], t => t
  | .activate gate input :: rest, (w, changed) =>
    whenChanged fixed choose b rest
      (if gate w && changed then (perform fixed choose b input w, false) else (w, changed))
  | .change next recorded :: rest, (w, changed) =>
    whenChanged fixed choose b rest (next w, changed || recorded w)

-- Q1. The clauses add reads and change nothing else.
theorem guardedRun (I : Meaning V) (row : E) (entity : N → E) (clauses : List (Expr N F)) (b : Body N F)
    (slots : Nat → V) (s : Store (E × F) V) :
    run I row entity (guarded clauses b) ⟨slots, s, false⟩ = run I row entity b ⟨slots, s, false⟩ := by
  induction clauses with
  | nil => rfl
  | cons c rest ih => simpa [guarded, run] using ih

variable [DecidableEq N] {c : Contract N F} {b : Body N F} {fixed : List String}

omit [DecidableEq E] in
private theorem parts (ok : quiet fixed c b) :
    covers c b ∧ (∀ p ∈ b.reads, p.field ∉ c.writes.map (·.1)) ∧ varying fixed b = [] := by
  simp only [quiet, Bool.and_eq_true, List.isEmpty_iff] at ok
  refine ⟨ok.1.1, fun p read => ?_, ok.2⟩
  simpa using List.filter_eq_nil_iff.mp ok.1.2 p read

private theorem unwritten (ok : covers c b) (input : String → V) (runs : List (Run N E V)) (s : Store (E × F) V)
    {k : E × F} (outside : k.2 ∉ c.writes.map (·.1)) : execute fixed input b runs s k = s k := by
  induction runs generalizing s with
  | nil => rfl
  | cons r rest ih =>
    refine (ih _).trans ((coverage _ r.row r.entity ok r.slots).unchanged s k ?_)
    rintro ⟨p, written, rfl⟩
    cases p <;> simp_all [Contract.allowsWrite, cell]

-- Q2. Two passes that read the same values give a cell the same value, or both leave it alone.
theorem samePasses (ok : quiet fixed c b) (input : String → V) (runs : List (Run N E V)) {s t : Store (E × F) V}
    (agree : ∀ e, ∀ p ∈ b.reads, s (e, p.field) = t (e, p.field)) (k : E × F) :
    execute fixed input b runs s k = execute fixed input b runs t k ∨
      execute fixed input b runs s k = s k ∧ execute fixed input b runs t k = t k := by
  obtain ⟨covered, apart, -⟩ := parts ok
  suffices ∀ x y, (s k = t k ∨ s k = x ∧ t k = y) →
      execute fixed input b runs s k = execute fixed input b runs t k ∨
        execute fixed input b runs s k = x ∧ execute fixed input b runs t k = y from this _ _ (.inr ⟨rfl, rfl⟩)
  intro x y start
  induction runs generalizing s t with
  | nil => exact start
  | cons r rest ih =>
    refine ih (fun e p read => ?_) (sameEffect _ r.row r.entity b r.slots (fun p read => ?_) k start)
    · have still := fun s => unwritten (fixed := fixed) covered input [r] s (k := (e, p.field)) (apart p read)
      exact (still s).trans ((agree e p read).trans (still t).symm)
    · cases p <;> exact agree _ _ read

omit [DecidableEq E] in
private theorem listed (ok : covers c b) :
    (∀ p ∈ b.reads, p.field ∈ c.reads) ∧ ∀ f ∈ c.writes.map (·.1), f ∈ c.reads := by
  simp only [covers, Contract.readsWrites, Bool.and_eq_true, List.isEmpty_iff, List.all_eq_true] at ok
  constructor
  · intro p read
    have := List.filter_eq_nil_iff.mp ok.1.1.1 p (List.mem_append_left _ read)
    cases p <;> simp_all [Contract.allowsRead, Place.field]
  · intro f mem
    obtain ⟨x, entry, rfl⟩ := List.mem_map.mp mem
    simpa using ok.2.1 x entry

-- Q4. A pass changes nothing while its inputs and its results stay as they are.
theorem quietPass (ok : quiet fixed c b) (input : String → V) {choose : Choice M N E F V} (sees : choose.sees b)
    {w v : Scene M E F V} (outside : v.outside = w.outside)
    (same : ∀ e, ∀ f ∈ c.reads, v.cells (e, f) = (perform fixed choose b input w).cells (e, f)) :
    perform fixed choose b input v = v := by
  obtain ⟨covered, apart, -⟩ := parts ok
  have lists := listed covered
  have agree : ∀ e, ∀ p ∈ b.reads, w.cells (e, p.field) = v.cells (e, p.field) := fun e p read =>
    ((same e _ (lists.1 p read)).trans (unwritten covered input _ _ (apart p read))).symm
  have runs : choose v = choose w := by
    obtain ⟨_, _⟩ := v
    obtain ⟨_, _⟩ := w
    subst outside
    exact (sees _ _ _ agree).symm
  suffices execute fixed input b (choose v) v.cells = v.cells by simp only [perform, this]
  funext k
  by_cases written : k.2 ∈ c.writes.map (·.1)
  · rw [runs]
    rcases samePasses ok input (choose w) agree k with equal | ⟨_, kept⟩
    · exact equal.symm.trans (same k.1 k.2 (lists.2 _ written)).symm
    · exact kept
  · exact unwritten covered input _ _ written

-- Q3. A second pass changes nothing.
theorem passTwice (ok : quiet fixed c b) (input : String → V) {choose : Choice M N E F V} (sees : choose.sees b)
    (w : Scene M E F V) :
    perform fixed choose b input (perform fixed choose b input w) = perform fixed choose b input w :=
  quietPass (w := w) (v := perform fixed choose b input w) ok input sees rfl fun _ _ _ => rfl

omit [DecidableEq N] in
private theorem sameInputs (still : varying fixed b = []) (choose : Choice M N E F V) (one two : String → V) :
    perform fixed choose b one = perform fixed choose b two := by
  funext w
  have each := fun (s : Store (E × F) V) (r : Run N E V) =>
    sameRun r.entity { r.meaning with input := fun n => if n ∈ fixed then r.meaning.input n else two n }
      (fun n => if n ∈ fixed then r.meaning.input n else one n) r.row b ⟨r.slots, s, false⟩ fun name mem => by
        have : name ∈ fixed := by simpa using List.filter_eq_nil_iff.mp still name mem
        simp [this]
  simp only [perform, execute, each]

private theorem tracks (ok : quiet fixed c b) {choose : Choice M N E F V} (sees : choose.sees b)
    (events : List (Event M E F V)) (complete : ∀ e ∈ events, e.complete c) (w : Scene M E F V) (changed : Bool)
    (rest : changed = false → ∀ input, ∃ v : Scene M E F V, w.outside = v.outside ∧
      ∀ e, ∀ f ∈ c.reads, w.cells (e, f) = (perform fixed choose b input v).cells (e, f)) :
    (whenChanged fixed choose b events (w, changed)).1 = always fixed choose b events w := by
  induction events generalizing w changed with
  | nil => rfl
  | cons event events ih =>
    have later := fun e mem => complete e (List.mem_cons_of_mem _ mem)
    cases event with
    | activate gate input =>
      simp only [whenChanged, always]
      cases opened : gate w with
      | false => simpa using ih later w changed rest
      | true =>
        cases changed with
        | false =>
          obtain ⟨v, outside, same⟩ := rest rfl input
          simpa [quietPass ok input sees outside same] using ih later w false rest
        | true =>
          simpa using ih later (perform fixed choose b input w) false fun _ other =>
            ⟨w, rfl, fun _ _ _ => by rw [sameInputs (parts ok).2.2 choose input other]⟩
    | change next recorded =>
      refine ih later _ _ fun quiet input => ?_
      simp only [Bool.or_eq_false_iff] at quiet
      obtain ⟨v, outside, same⟩ := rest quiet.1 input
      obtain ⟨kept, cells⟩ := complete (.change next recorded) (by simp) w quiet.2
      exact ⟨v, kept.trans outside, fun e f mem => (cells e f mem).trans (same e f mem)⟩

-- Q5. With complete records, running all or nothing gives the world of a run in every activation.
theorem allOrNothing (ok : quiet fixed c b) {choose : Choice M N E F V} (sees : choose.sees b)
    (events : List (Event M E F V)) (complete : ∀ e ∈ events, e.complete c) (w : Scene M E F V) :
    (whenChanged fixed choose b events (w, true)).1 = always fixed choose b events w :=
  tracks ok sees events complete w true fun no => nomatch no

end Cactus.Schedule.Bodies
