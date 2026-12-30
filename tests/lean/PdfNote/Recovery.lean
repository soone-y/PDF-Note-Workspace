import PdfNote.AnnotationHistory
import PdfNote.StoreProtocol

namespace PdfNote.Recovery

open History Store

variable {α : Type} [DecidableEq α]

/-- The disk protocol persists the visible list. Undo and redo stacks only
    live in the UI process. Before the rename, the list matches the result
    of rolling back the edit. After the rename it matches the successful edit. -/
theorem consistent (s : State α) (op : State α → Bool → State α)
    (rollback : op s false = s) (d : Dir (List α)) (old n k : Nat)
    (h : Committed d (old, s.visible)) (fresh : Fresh d n) (own : OwnMirror d s.visible) :
    load (fun _ => false) (step n (op s true).visible (old, s.visible) d k) =
      .ok (op s (decide (5 ≤ k))).visible := by
  rw [crash_live n _ d _ h fresh k own]
  by_cases hk : k < 5
  · simp [hk, show ¬ 5 ≤ k by omega, rollback]
  · simp [hk, show 5 ≤ k by omega]

theorem edits_consistent (s : State α) (batch : List α)
    (d : Dir (List α)) (old n k : Nat)
    (h : Committed d (old, s.visible)) (fresh : Fresh d n) (own : OwnMirror d s.visible) :
    let reopen := fun proposed => load (fun _ => false) (step n proposed (old, s.visible) d k)
    let saved := decide (5 ≤ k)
    reopen (append s batch true).visible = .ok (append s batch saved).visible ∧
    reopen (undo s true).visible = .ok (undo s saved).visible ∧
    reopen (redo s true).visible = .ok (redo s saved).visible :=
  ⟨consistent s (fun x => append x batch) (append_failed s batch) d old n k h fresh own,
   consistent s undo (undo_failed s) d old n k h fresh own,
   consistent s redo (redo_failed s) d old n k h fresh own⟩

theorem interrupted_undo (s : State α) (d : Dir (List α)) (old n : Nat)
    (h : Committed d (old, s.visible)) :
    load (fun _ => false) { s4 n (undo s true).visible (old, s.visible) d with head := none } =
      .ok (undo s false).visible := by
  rw [undo_failed]
  exact missing_head_before_commit n _ d _ h

/-- Target identities include the normalized PDF path, sidecar and PDF hash.
    A Save As intent can identify both the source and the published output. -/
def eligible (current source output : Nat) (contentMatches : Bool) : Bool :=
  (current == source || current == output) && contentMatches

theorem unrelated_target (current source output : Nat) (contentMatches : Bool)
    (hs : current ≠ source) (ho : current ≠ output) :
    eligible current source output contentMatches = false := by
  simp [eligible, hs, ho]

end PdfNote.Recovery
