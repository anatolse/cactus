import Cactus.Bodies

namespace Cactus.Schedule.Bodies

variable {N F E V : Type}

section Check

variable [DecidableEq N] [DecidableEq F]

-- Named reads of a field that the pass writes: another row may change what this row reads.
def Contract.exposed (c : Contract N F) : List (N × F) :=
  c.namedReads.filter fun (_, f) => (c.writes.map (·.1)).contains f

def Contract.free (c : Contract N F) : Bool := c.exposed.isEmpty

def accepts [DecidableEq E] (required visit : List E) : Bool := visit.isPerm required

end Check

-- Each row has its own inputs, as `self` differs between rows.
variable (I : E → Meaning V) (entity : N → E) [DecidableEq E] [DecidableEq F]

def pass (b : Body N F) (slots : Nat → V) (rows : List E) (s : Store (E × F) V) : Store (E × F) V :=
  rows.foldl (fun s row => (run (I row) row entity b ⟨slots, s, false⟩).cells) s

variable [DecidableEq N] {c : Contract N F} {b : Body N F}

omit [DecidableEq N] in
private theorem steady (free : c.free) (n : N) (f : F) (read : (n, f) ∈ c.namedReads) :
    f ∉ c.writes.map (·.1) := by
  simp only [Contract.free, Contract.exposed, List.isEmpty_iff, List.filter_eq_nil_iff] at free
  simpa using free (n, f) read

-- A covering contract lists each write as a read, so a free one writes no named entity.
theorem noNamedWrite (ok : covers c b) (free : c.free) (n : N) (f : F) : c.allowsWrite (.named n f) = false := by
  simp only [covers, Contract.readsWrites, Bool.and_eq_true, List.all_eq_true] at ok
  refine Bool.eq_false_iff.mpr fun written => ?_
  simp only [Contract.allowsWrite, Bool.and_eq_true, List.contains_iff_mem] at written
  exact steady free n f (by simpa using ok.2.2 _ written.2) written.1

omit [DecidableEq E] in
private theorem apart (ok : covers c b) (free : c.free) {r q : E} (ne : r ≠ q) (k : E × F)
    (w : (c.access r entity).writes k) : ¬ (c.access q entity).reads k := by
  obtain ⟨p, written, rfl⟩ := w
  rintro ⟨p', read, same⟩
  cases p with
  | named n f => simp [noNamedWrite ok free] at written
  | own f =>
    cases p' with
    | own g => exact ne (congrArg Prod.fst same).symm
    | named n g =>
      obtain rfl : g = f := congrArg Prod.snd same
      simp only [Contract.allowsRead, Bool.and_eq_true, List.contains_iff_mem] at read
      exact steady free n g read.2 (by simpa [Contract.allowsWrite] using written)

-- R1. Two rows of a free pass commute.
theorem rowsCommute (ok : covers c b) (free : c.free) (slots : Nat → V) {r q : E} (ne : r ≠ q)
    (s : Store (E × F) V) : pass I entity b slots [r, q] s = pass I entity b slots [q, r] s :=
  separateCommute (coverage (I r) r entity ok slots) (coverage (I q) q entity ok slots)
    ⟨fun k w v => apart entity ok free ne k w (writtenRead ok q entity k v),
      fun k read w => apart entity ok free ne.symm k w read,
      fun k read w => apart entity ok free ne k w read⟩ s

-- R2. Every order of the same rows gives the same world.
theorem anyOrder (ok : covers c b) (free : c.free) (slots : Nat → V) {xs ys : List E} (perm : xs.Perm ys)
    (s : Store (E × F) V) : pass I entity b slots xs s = pass I entity b slots ys s := by
  refine perm.foldl_eq' (fun r _ q _ z => ?_) s
  by_cases same : r = q
  · rw [same]
  · exact rowsCommute I entity ok free slots same z

-- R3. An accepted visit gives the result of the required rows in their own order.
theorem acceptedVisit (ok : covers c b) (free : c.free) (slots : Nat → V) {required visit : List E}
    (accepted : accepts required visit) (s : Store (E × F) V) :
    pass I entity b slots visit s = pass I entity b slots required s :=
  anyOrder I entity ok free slots (List.isPerm_iff.mp accepted) s

end Cactus.Schedule.Bodies
