/- file_ops_move_rename.cppinc: moves of a transaction and their recovery, with
   document_source_protection.h Rename. Contents stand for verified fingerprints.
   Another program may create, change or remove files between any two steps. -/
namespace PdfNote.MoveRecovery

variable {P C : Type} [DecidableEq P]

abbrev Files (P C : Type) := P → Option C

def put (fs : Files P C) (p : P) (c : Option C) : Files P C :=
  fun q => if q = p then c else fs q

/-- MoveFileExW without MOVEFILE_REPLACE_EXISTING. -/
def move (fs : Files P C) (a b : P) : Files P C :=
  match fs a, fs b with
  | some c, none => put (put fs a none) b (some c)
  | _, _ => fs

/-- std::filesystem::rename, used before: the destination is replaced. -/
def replacingMove (fs : Files P C) (a b : P) : Files P C :=
  match fs a with
  | some c => put (put fs a none) b (some c)
  | none => fs

/-- Every content that exists somewhere still exists after a move, whatever
    another program did after the caller looked. -/
theorem move_keeps (fs : Files P C) (a b p : P) (c : C) (h : fs p = some c) :
    ∃ q, move fs a b q = some c := by
  cases ha : fs a with
  | none => exact ⟨p, by simp [move, ha, h]⟩
  | some d =>
    cases hb : fs b with
    | some e => exact ⟨p, by simp [move, ha, hb, h]⟩
    | none =>
      by_cases hp : p = a
      · subst hp
        rw [ha] at h
        exact ⟨b, by simp [move, ha, hb, put, h]⟩
      · have hpb : p ≠ b := by
          intro e
          subst e
          rw [hb] at h
          cases h
        exact ⟨p, by simp [move, ha, hb, put, hp, hpb, h]⟩

def moves (fs : Files P C) (steps : List (P × P)) : Files P C :=
  steps.foldl (fun s m => move s m.1 m.2) fs

/-- The same for a whole operation, an operation cut off at any point, and the
    recovery that follows: each is a list of moves. -/
theorem moves_keep (steps : List (P × P)) (fs : Files P C) (p : P) (c : C)
    (h : fs p = some c) : ∃ q, moves fs steps q = some c := by
  induction steps generalizing fs p with
  | nil => exact ⟨p, h⟩
  | cons m rest ih =>
    obtain ⟨q, hq⟩ := move_keeps fs m.1 m.2 p c h
    exact ih (move fs m.1 m.2) q hq

/-- Undoing a completed move restores every path. -/
theorem undo_restores (fs : Files P C) (a b : P) (c : C)
    (ha : fs a = some c) (hb : fs b = none) : move (move fs a b) b a = fs := by
  have hab : a ≠ b := by
    intro e
    subst e
    rw [ha] at hb
    cases hb
  have first : move fs a b = put (put fs a none) b (some c) := by simp [move, ha, hb]
  rw [first]
  funext q
  by_cases hqa : q = a
  · subst hqa
    simp [move, put, hab, ha]
  · by_cases hqb : q = b
    · subst hqb
      simp [move, put, hab, hqa, hb]
    · simp [move, put, hab, hqa, hqb]

/-- What recovery does with one move: exactly one side exists and matches. -/
inductive Plan where
  | keep
  | reverse
  | refuse
  deriving DecidableEq

def plan [DecidableEq C] (fs : Files P C) (a b : P) (expected : C) : Plan :=
  match fs a, fs b with
  | some x, none => if x = expected then .keep else .refuse
  | none, some y => if y = expected then .reverse else .refuse
  | _, _ => .refuse

/-- Wherever a crash fell, an undisturbed move is recognised and undone. -/
theorem crash_recovers [DecidableEq C] (fs : Files P C) (a b : P) (c : C)
    (ha : fs a = some c) (hb : fs b = none) :
    plan fs a b c = .keep ∧
    plan (move fs a b) a b c = .reverse ∧ move (move fs a b) b a = fs := by
  have hab : a ≠ b := by
    intro e
    subst e
    rw [ha] at hb
    cases hb
  refine ⟨by simp [plan, ha, hb], ?_, undo_restores fs a b c ha hb⟩
  simp [plan, move, ha, hb, put, hab]

omit [DecidableEq P] in
/-- Recovery moves a file back only when it is the operation's own content. -/
theorem reverse_is_own [DecidableEq C] (fs : Files P C) (a b : P) (c : C)
    (h : plan fs a b c = .reverse) : fs b = some c ∧ fs a = none := by
  unfold plan at h
  split at h
  · split at h <;> cases h
  next y ha hb =>
    split at h
    next e => exact ⟨by rw [hb, e], ha⟩
    next => cases h
  · cases h

/-- The previous call: "theirs" appears after the check and is lost. -/
example :
    let fs : Files Bool String := fun p => some (if p then "theirs" else "ours")
    let after := replacingMove fs false true
    after false = none ∧ after true = some "ours" := by decide

example :
    let fs : Files Bool String := fun p => some (if p then "theirs" else "ours")
    let after := move fs false true
    after false = some "ours" ∧ after true = some "theirs" := by decide

end PdfNote.MoveRecovery
