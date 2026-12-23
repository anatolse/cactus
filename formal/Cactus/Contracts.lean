import Cactus.Effects

namespace Cactus.Schedule.Contracts

open Effects

inductive Fact where
  | read (field : String)
  | write (field kind : String)
  | emit (event : String)
  | command (entry : String)
  | effect (domain : String) (acts : Bool)
  deriving DecidableEq, Repr

abbrev Contract := List Fact

def permits (c : Contract) (f : Fact) : Bool :=
  c.contains f || match f with
    | .write k _ => c.contains (.write k "General")
    | _ => false

def missing (c actual : Contract) : Contract :=
  actual.filter fun f => !(permits c f)

def Covers (c actual : Contract) := ∀ f ∈ actual, permits c f = true

theorem checked {c actual : Contract} : missing c actual = [] ↔ Covers c actual := by
  simp [missing, Covers, List.filter_eq_nil_iff]

theorem permuted {c d actual : Contract} (order : c.Perm d) :
    Covers c actual ↔ Covers d actual := by
  have same (f : Fact) : permits c f = permits d f := by
    cases f <;> simp [permits, order.mem_iff]
  simp only [Covers, same]

theorem compose {c summary actual : Contract} (caller : Covers c summary)
    (native : Covers summary actual) : Covers c actual := by
  intro f hf
  have ok := native f hf
  unfold permits at ok
  rcases Bool.or_eq_true_iff.mp ok with direct | general
  · exact caller f (by simpa using direct)
  cases f <;> try contradiction
  rename_i k kind
  have wider := caller (.write k "General") (by simpa using general)
  simp [permits] at wider
  simp [permits, wider]

theorem combined {c a b : Contract} : Covers c (a ++ b) ↔ Covers c a ∧ Covers c b := by
  simp [Covers, or_imp, forall_and]

inductive Key where
  | field (name : String)
  | host (domain : String)
  | outbox
  deriving DecidableEq

def use : Fact → Use Key
  | .read k => ⟨.field k, false⟩
  | .write k _ => ⟨.field k, true⟩
  | .effect d act => ⟨.host d, act⟩
  | .emit _ | .command _ => ⟨.outbox, true⟩

private theorem listed {c : Contract} {f : Fact} (ok : permits c f) : use f ∈ c.map use := by
  unfold permits at ok
  rcases Bool.or_eq_true_iff.mp ok with direct | general
  · exact List.mem_map_of_mem (by simpa using direct : f ∈ c)
  cases f <;> try contradiction
  rename_i k kind
  exact List.mem_map.mpr ⟨.write k "General", by simpa using general, rfl⟩

variable {V H : Type}

-- Each step sees one cell. Later operations may depend on the value it returned.
inductive Program (V : Type) where
  | stop
  | step (op : Fact) (update : V → V) (next : V → Program V)

abbrev State (V : Type) := Store Key V
abbrev Output (V : Type) := Result Key V (Fact × V × V)

def put (u : Use Key) (update : V → V) (s : State V) : State V :=
  fun k => if u.acts && k == u.domain then update (s k) else s k

def execute : Program V → State V → Contract × Output V
  | .stop, s => ([], ⟨s, fun _ => []⟩)
  | .step op update next, s =>
    let u := use op
    let t := put u update s
    let rest := execute (next (s u.domain)) t
    let record : Record (Fact × V × V) := ⟨u.acts, op, s u.domain, t u.domain⟩
    (op :: rest.1, ⟨rest.2.host, fun k =>
      if k = u.domain then record :: rest.2.trace k else rest.2.trace k⟩)

def run (p : Program V) (s : State V) := (execute p s).2

def Complete (c : Contract) (p : Program V) :=
  ∀ s, Covers c (execute p s).1

def requirements (values : List V) : Program V → Contract
  | .stop => []
  | .step op _ next => op :: values.flatMap (fun x => requirements values (next x))

theorem certified {c : Contract} {p : Program V} {values : List V}
    (all : ∀ x, x ∈ values) (ok : missing c (requirements values p) = []) :
    Complete c p := by
  replace ok := checked.mp ok
  induction p with
  | stop => simp [Complete, Covers, execute]
  | step op update next ih =>
    intro s
    simp only [execute, Covers, List.forall_mem_cons]
    refine ⟨ok op (by simp [requirements]), ih _ ?_ _⟩
    intro f hf
    apply ok
    rw [requirements]
    exact List.mem_cons_of_mem _ (List.mem_flatMap.mpr ⟨_, all _, hf⟩)

private theorem permissions {c : Contract} {op : Fact} (ok : permits c op) :
    (access (c.map use)).reads (use op).domain ∧
    ((use op).acts = true → (access (c.map use)).writes (use op).domain) := by
  have mem := listed ok
  cases h : use op with
  | mk d act =>
    rw [h] at mem
    cases act
    · exact ⟨.inl mem, by simp⟩
    exact ⟨.inr mem, fun _ => mem⟩

private def Agree (c : Contract) (s t : State V) :=
  ∀ k, (access (c.map use)).reads k → s k = t k

private theorem lockstep {c : Contract} (p : Program V) (s t : State V)
    (ok : Covers c (execute p s).1) (agree : Agree c s t) :
    (run p s).trace = (run p t).trace ∧ Agree c (run p s).host (run p t).host := by
  induction p generalizing s t with
  | stop => exact ⟨rfl, agree⟩
  | step op update next ih =>
    simp only [execute, Covers, List.forall_mem_cons] at ok
    have read := (permissions ok.1).1
    have same := agree _ read
    have after : Agree c (put (use op) update s) (put (use op) update t) := by
      intro k hk
      simp only [put, agree k hk]
    obtain ⟨traces, states⟩ := ih (s (use op).domain) _ _ ok.2 after
    unfold run at traces states ⊢
    simp only [execute, ← same, traces, after _ read]
    exact ⟨trivial, states⟩

private theorem frame {c : Contract} (p : Program V) (s : State V)
    (ok : Covers c (execute p s).1) (k : Key) (idle : ¬ (access (c.map use)).writes k) :
    (run p s).host k = s k := by
  induction p generalizing s with
  | stop => rfl
  | step op update next ih =>
    simp only [execute, Covers, List.forall_mem_cons] at ok
    refine (ih _ _ ok.2).trans ?_
    unfold put
    split
    · rename_i h
      obtain ⟨act, eq⟩ := Bool.and_eq_true _ _ |>.mp h
      exact False.elim (idle (by rw [eq_of_beq eq]; exact (permissions ok.1).2 act))
    rfl

private theorem reported {c : Contract} (p : Program V) (s : State V)
    (ok : Covers c (execute p s).1) (k : Key) (r : Record (Fact × V × V))
    (mem : r ∈ (run p s).trace k) :
    (access (c.map use)).reads k ∧ (r.acts = true → (access (c.map use)).writes k) := by
  induction p generalizing s with
  | stop => simp [run, execute] at mem
  | step op update next ih =>
    simp only [execute, Covers, List.forall_mem_cons] at ok
    simp only [run, execute] at mem
    split at mem
    · rename_i eq
      rcases List.mem_cons.mp mem with rfl | tail
      · rw [eq]
        exact permissions ok.1
      exact ih _ _ ok.2 tail
    exact ih _ _ ok.2 mem

theorem sound {c : Contract} {p : Program V} (ok : Complete c p) :
    Sound (c.map use) (run p) := by
  refine ⟨⟨fun s => frame p s (ok s), ?_⟩, ?_, fun s => reported p s (ok s)⟩
  · intro s t agree k write
    exact (lockstep p s t (ok s) agree).2 k (.inr write)
  exact fun s t agree => (lockstep p s t (ok s) agree).1

theorem checkedSchedules [DecidableEq H] (members : List H) (contract : H → Contract)
    (priority : H → H → Option Bool) (edge : H → H → Bool) (body : H → Program V)
    (start : Output V) (complete : ∀ h ∈ members, Complete (contract h) (body h))
    (order : checkOrder members (fun a b =>
      decideBlocks conflict ((contract a).map use) ((contract b).map use) (priority a b)) edge) :
    Independent ⟨members, fun a b => edge a b⟩ Same
      (fun xs => xs.foldl (fun w h => pass (run (body h)) w) start) :=
  Effects.checkedSchedules members (fun h => (contract h).map use) priority edge
    (fun h => run (body h)) start (fun h mem => sound (complete h mem)) order

end Cactus.Schedule.Contracts
