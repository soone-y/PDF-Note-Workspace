/- src/slide_editor: one open document. Coordinates share an arbitrary
   integer subdivision of a PDF point. The numeric model is exact, not IEEE 754.
   The selected frame is factored out of the ordered list of other frames.
   Each frame carries the size of its own sheet and its unapplied edit. -/
namespace PdfNote.SlideEditor

structure Edges where
  l : Int
  t : Int
  r : Int
  b : Int
  deriving DecidableEq

def zero : Edges := ⟨0, 0, 0, 0⟩

def shift (a d : Edges) : Edges := ⟨a.l + d.l, a.t + d.t, a.r + d.r, a.b + d.b⟩

structure Frame where
  w : Int
  h : Int
  box : Edges
  pending : Edges

def valid (f : Frame) : Bool :=
  decide (0 < f.w ∧ 0 < f.h ∧ 0 ≤ f.box.l ∧ 0 ≤ f.box.t ∧ f.box.r ≤ f.w ∧ f.box.b ≤ f.h ∧
    f.w ≤ 100 * (f.box.r - f.box.l) ∧ f.h ≤ 100 * (f.box.b - f.box.t))

theorem inside {f : Frame} (ok : valid f = true) :
    0 ≤ f.box.l ∧ f.box.l < f.box.r ∧ f.box.r ≤ f.w ∧
    0 ≤ f.box.t ∧ f.box.t < f.box.b ∧ f.box.b ≤ f.h := by
  simp only [valid, decide_eq_true_eq] at ok
  omega

def move (d : Edges) (f : Frame) : Frame := { f with box := shift f.box d }

structure Layout where
  focus : Frame
  others : List Frame

def checked (p : Layout) : Bool := valid p.focus && p.others.all valid

def candidate (p : Layout) : Layout :=
  ⟨{ p.focus with pending := zero }, p.others.map (move p.focus.pending)⟩

-- Apply consumes only the source's pending change. The source is not moved again.
theorem exact_offsets (p : Layout) :
    (candidate p).focus.box = p.focus.box ∧ (candidate p).focus.pending = zero ∧
    (candidate p).others.length = p.others.length ∧
    ∀ (i : Nat) (f : Frame), p.others[i]? = some f →
      (candidate p).others[i]? = some { f with box := shift f.box p.focus.pending } := by
  refine ⟨rfl, rfl, List.length_map _, ?_⟩
  intro i f atIndex
  simp [candidate, List.getElem?_map, atIndex, move]

theorem consumed (p : Layout) : candidate (candidate p) = candidate p := by
  have identity : move zero = id := by
    funext f
    simp [move, shift, zero]
  simp [candidate, identity]

-- A generated PDF is represented by the layout from which it was rendered.
-- The newest entry in the bounded undo stack comes first.
structure State where
  current : Layout
  history : List Layout
  output : Option Layout

def safe (s : State) : Prop :=
  checked s.current = true ∧ (∀ p ∈ s.history, checked p = true) ∧
  (∀ p, s.output = some p → p = s.current)

theorem opened {p : Layout} (ok : checked p = true) : safe ⟨p, [], none⟩ :=
  ⟨ok, by simp, by simp⟩

def commit (s : State) (p : Layout) : State :=
  if checked p then ⟨p, s.current :: s.history.take 79, none⟩ else s

def applyAll (s : State) : State :=
  if s.current.focus.pending = zero then s else commit s (candidate s.current)

def undo (s : State) : State :=
  match s.history with
  | [] => s
  | p :: ps => ⟨p, ps, none⟩

theorem edit_result (s : State) (p : Layout) :
    (checked p = false → commit s p = s) ∧
    (checked p = true → (commit s p).output = none ∧ (undo (commit s p)).current = s.current) := by
  constructor <;> intro h <;> simp [commit, h, undo]

theorem failure_atomic (s : State) {f : Frame} (mem : f ∈ s.current.others)
    (bad : valid (move s.current.focus.pending f) = false) : applyAll s = s := by
  have reject : checked (candidate s.current) = false := by
    apply Bool.eq_false_iff.mpr
    intro ok
    have all := (Bool.and_eq_true _ _ |>.mp ok).2
    have h := List.all_eq_true.mp all _ (List.mem_map_of_mem mem)
    simp [bad] at h
  simp [applyAll, commit, reject]

theorem success (s : State) (change : s.current.focus.pending ≠ zero)
    (ok : checked (candidate s.current) = true) :
    (applyAll s).current = candidate s.current ∧ (applyAll s).output = none ∧
    (undo (applyAll s)).current = s.current ∧ (undo (applyAll s)).output = none ∧
    applyAll (applyAll s) = applyAll s := by
  have applied : applyAll s = ⟨candidate s.current, s.current :: s.history.take 79, none⟩ := by
    simp [applyAll, change, commit, ok]
  simp only [applied]
  simp [applyAll, undo, candidate]

inductive Action where
  | edit (p : Layout)
  | batch
  | revert
  | generate
  | inspect

def step (s : State) : Action → State
  | .edit p => commit s p
  | .batch => applyAll s
  | .revert => undo s
  | .generate => { s with output := some s.current }
  | .inspect => s

theorem commit_safe {s : State} (inv : safe s) (p : Layout) : safe (commit s p) := by
  unfold commit
  split
  · rename_i ok
    refine ⟨ok, ?_, by simp⟩
    intro q mem
    rcases List.mem_cons.mp mem with rfl | prev
    · exact inv.1
    · exact inv.2.1 q (List.mem_of_mem_take prev)
  · exact inv

theorem step_safe {s : State} (inv : safe s) (action : Action) : safe (step s action) := by
  cases action with
  | edit p => exact commit_safe inv p
  | batch =>
    change safe (applyAll s)
    unfold applyAll
    split
    · exact inv
    · exact commit_safe inv _
  | revert =>
    cases h : s.history with
    | nil => simpa [step, undo, h] using inv
    | cons p ps =>
      have prev := inv.2.1
      rw [h] at prev
      simp only [List.forall_mem_cons] at prev
      simp [step, undo, h, safe, prev.1]
      exact prev.2
  | generate => exact ⟨inv.1, inv.2.1, by simp [step]⟩
  | inspect => exact inv

theorem run_safe (actions : List Action) {s : State} (inv : safe s) :
    safe (actions.foldl step s) := by
  induction actions generalizing s with
  | nil => exact inv
  | cons a rest ih => exact ih (step_safe inv a)

-- saveNew / saveBundle: verified includes successful no-replace publication.
-- Existing destinations include a competing writer that won the rename race.
def save (s : State) (dest : Option Layout) (verified : Bool) : Option Layout :=
  match dest with
  | some _ => dest
  | none => if verified then s.output else none

theorem no_overwrite (s : State) (old : Layout) (verified : Bool) :
    save s (some old) verified = some old := rfl

theorem failed_save (s : State) (dest : Option Layout) : save s dest false = dest := by
  cases dest <;> rfl

theorem only_current (actions : List Action) {s : State} (inv : safe s) {p : Layout}
    (saved : save (actions.foldl step s) none true = some p) :
    p = (actions.foldl step s).current ∧ checked p = true := by
  have final := run_safe actions inv
  have fresh := final.2.2 p saved
  exact ⟨fresh, fresh.symm ▸ final.1⟩

-- Every saved frame, including recipients on different sheets, lies on its own paper.
theorem saved_inside (actions : List Action) {initial p : Layout} (ok : checked initial = true)
    (saved : save (actions.foldl step ⟨initial, [], none⟩) none true = some p)
    {f : Frame} (member : f ∈ p.focus :: p.others) :
    0 ≤ f.box.l ∧ f.box.l < f.box.r ∧ f.box.r ≤ f.w ∧
    0 ≤ f.box.t ∧ f.box.t < f.box.b ∧ f.box.b ≤ f.h := by
  have all := (only_current actions (opened ok) saved).2
  exact inside (List.all_eq_true.mp (show (p.focus :: p.others).all valid = true from all) f member)

-- Tenths of a point: a +0.5 pt inset on different widths, then a late failure.
private def sample : Layout :=
  ⟨⟨6000, 8000, ⟨105, 0, 900, 800⟩, ⟨5, 0, 0, 0⟩⟩,
   [⟨5400, 9600, ⟨300, 100, 600, 900⟩, zero⟩]⟩

example : checked sample = true ∧ checked (candidate sample) = true ∧
    (candidate sample).focus.box.l = 105 ∧
    (candidate sample).others.map (fun f => f.box.l) = [305] := by decide

example : checked (candidate { sample with others := sample.others ++
    [⟨5400, 9600, ⟨300, 100, 354, 900⟩, zero⟩] }) = false := by decide

end PdfNote.SlideEditor
