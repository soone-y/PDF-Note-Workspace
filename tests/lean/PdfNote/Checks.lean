namespace PdfNote.Checks

structure Worker where
  expected : String
  reported : String
  status : String
  exitCode : Int
  interrupted : Bool
  error : String

def accepted (w : Worker) : Bool :=
  w.expected == w.reported && w.status == "PASS" && w.exitCode == 0 &&
  !w.interrupted && w.error == ""

def complete (rows : List Worker) (partialRun runError : Bool) : Bool :=
  !rows.isEmpty && rows.all accepted && !partialRun && !runError

theorem complete_sound {ws : List Worker} {p e : Bool} (ok : complete ws p e = true)
    {w : Worker} (mem : w ∈ ws) :
    ws ≠ [] ∧ p = false ∧ e = false ∧ w.expected = w.reported ∧ w.status = "PASS" ∧
    w.exitCode = 0 ∧ w.interrupted = false ∧ w.error = "" := by
  simp [complete] at ok
  have h := ok.1.1.2 w mem
  simp [accepted] at h
  exact ⟨ok.1.1.1, ok.1.2, ok.2, h.1.1.1.1, h.1.1.1.2, h.1.1.2, h.1.2, h.2⟩

-- Atomic CreateNew on a single path. A collision cannot grant ownership.
def reserve (occupied : Bool) : Bool × Bool := (true, !occupied)

theorem existing_preserved : (reserve true) = (true, false) := by rfl

theorem no_second_owner (occupied : Bool) :
    (reserve (reserve occupied).1).2 = false := by rfl

def covered (need actual : List String) : Bool :=
  !need.isEmpty && need.all fun x => actual.count x == 1

theorem exactly_once {need actual : List String} (ok : covered need actual = true)
    {x : String} (mem : x ∈ need) : actual.count x = 1 := by
  simp [covered] at ok
  exact ok.2 x mem

-- The former Python checks only required membership. The new predicate
-- implies every one of those checks for the same extracted inventories.
theorem preserves_membership {need actual : List String} (ok : covered need actual = true)
    {x : String} (mem : x ∈ need) : x ∈ actual := by
  apply List.count_pos_iff.mp
  rw [exactly_once ok mem]
  decide

def sameInventory (a b : List String) : Bool := covered a b && covered b a

example : sameInventory ["a", "a"] ["a"] = false := by decide
example : covered ["NOTICE"] [] = false := by decide
example : complete [] false false = false := by decide
example : accepted ⟨"A", "A", "PASS", 7, false, ""⟩ = false := by decide

end PdfNote.Checks
