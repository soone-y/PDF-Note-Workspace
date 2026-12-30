/- atomic_write.h AtomicReplaceFile: the temporary file is complete and flushed
   before this starts. Each list of steps is also a possible crash point. -/
namespace PdfNote.AtomicReplace

variable {α : Type}

structure State (α : Type) where
  dest : Option α
  temp : Option α
  seen : Bool

/-- What one attempt, or another program between attempts, may do.
    `lost` is ReplaceFileW failing after the destination is already gone. -/
inductive Step (α : Type) where
  | published
  | refused
  | lost
  | appeared (other : α)

/-- `seen` is refreshed at the start of an attempt, before the file calls. -/
def step (s : State α) : Step α → State α
  | .appeared other => { s with dest := some other }
  | .published => match s.temp with
    | some new => ⟨some new, none, true⟩
    | none => s
  | .refused => { s with seen := s.seen || s.dest.isSome }
  | .lost => { s with dest := none, seen := s.seen || s.dest.isSome }

def run (s : State α) (steps : List (Step α)) : State α := steps.foldl step s

/-- Clean-up after giving up: `moved` says whether the quarantine move worked. -/
structure Final (α : Type) where
  dest : Option α
  kept : Option α

def retire (s : State α) (moved : Bool) : Final α :=
  if moved || (s.seen && s.dest.isNone) then ⟨s.dest, s.temp⟩ else ⟨s.dest, none⟩

def oldRetire (s : State α) (moved : Bool) : Final α :=
  if moved then ⟨s.dest, s.temp⟩ else ⟨s.dest, none⟩

/-- The new content is still complete, or already published. -/
def Good (new : α) (s : State α) : Prop :=
  s.temp = some new ∨ (s.temp = none ∧ s.dest.isSome)

/-- `lost` after publication cannot happen: the loop returns on success. -/
def Ends : List (Step α) → Prop
  | [] => True
  | .published :: rest => rest = []
  | _ :: rest => Ends rest

theorem run_good (new : α) (steps : List (Step α)) (s : State α)
    (ends : Ends steps) (temp : s.temp = some new) : Good new (run s steps) := by
  induction steps generalizing s with
  | nil => exact Or.inl temp
  | cons x xs ih =>
    cases x with
    | published =>
      cases (show xs = [] from ends)
      right
      simp [run, step, temp]
    | refused => exact ih _ ends temp
    | lost => exact ih _ ends temp
    | appeared other => exact ih _ ends temp

/-- At every crash point the old, new or another complete file exists. -/
theorem crash_keeps_copy (new old : α) (steps : List (Step α)) (ends : Ends steps) :
    let s := run ⟨some old, some new, false⟩ steps
    s.dest.isSome ∨ s.temp = some new := by
  intro s
  rcases run_good new steps ⟨some old, some new, false⟩ ends rfl with h | h
  · exact Or.inr h
  · exact Or.inl h.2

/-- A destination that vanished was observed first. -/
theorem vanished_seen (steps : List (Step α)) (s : State α)
    (start : s.dest = none → s.seen = true) :
    (run s steps).dest = none → (run s steps).seen = true := by
  induction steps generalizing s with
  | nil => exact start
  | cons x xs ih =>
    apply ih
    cases x with
    | published => cases h : s.temp <;> simp_all [step]
    | refused => intro h; simp [step, start h]
    | lost =>
      intro _
      cases h : s.dest with
      | none => simp [step, start h]
      | some _ => simp [step, h]
    | appeared other => simp [step]

/-- If there was a file, failing never ends with neither file, whether or not
    the quarantine folder works. -/
theorem failure_keeps_copy (new old : α) (steps : List (Step α)) (ends : Ends steps)
    (moved : Bool) :
    let f := retire (run ⟨some old, some new, false⟩ steps) moved
    f.dest.isSome ∨ f.kept = some new := by
  intro f
  have copy := crash_keeps_copy new old steps ends
  have seen := vanished_seen steps ⟨some old, some new, false⟩ (by simp)
  simp only [f, retire]
  cases h : (run ⟨some old, some new, false⟩ steps).dest with
  | some _ => left; split <;> simp
  | none => simp [h, seen h] at copy ⊢; exact copy

/-- Refusals alone leave the original content untouched. -/
theorem refused_unchanged (new old : α) (n : Nat) :
    (run ⟨some old, some new, false⟩ (List.replicate n .refused)).dest = some old := by
  have general : ∀ (n : Nat) (s : State α),
      (run s (List.replicate n .refused)).dest = s.dest := by
    intro n
    induction n with
    | zero => intro s; rfl
    | succ n ih => intro s; exact ih _
  exact general n _

/-- Before the fix, one such failure without a working quarantine lost both. -/
example : oldRetire (run ⟨some 1, some 2, false⟩ [.lost]) false = ⟨none, none⟩ := rfl
example : retire (run ⟨some 1, some 2, false⟩ [.lost]) false = ⟨none, some 2⟩ := rfl
/-- A new file that was never placed still leaves no stray temporary file. -/
example : retire (run ⟨none, some 2, false⟩ [.refused]) false = ⟨none, none⟩ := rfl

end PdfNote.AtomicReplace
