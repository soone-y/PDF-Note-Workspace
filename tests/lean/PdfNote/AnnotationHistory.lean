/- Model of src/recovery/annotation_history.h. Stack heads are vector backs.
   Batches already have their final IDs. Assume allocation and validation succeed. -/
namespace PdfNote.History

structure State (α : Type) where
  visible : List α
  counts : List Nat
  pending : List (List α)
  deriving Repr, DecidableEq

variable {α : Type}

def append (s : State α) (batch : List α) (saved : Bool) : State α :=
  if batch.isEmpty then s else
  let proposed := s.visible ++ batch
  if saved then ⟨proposed, batch.length :: s.counts, []⟩
  else { s with visible := proposed.take s.visible.length }

def undo (s : State α) (saved : Bool) : State α :=
  match s.counts with
  | [] => s
  | n :: rest =>
    if n > s.visible.length then s else
    let cut := s.visible.length - n
    let front := s.visible.take cut
    let batch := s.visible.drop cut
    if saved then ⟨front, rest, batch :: s.pending⟩
    else { s with visible := front ++ batch }

def redo (s : State α) (saved : Bool) : State α :=
  match s.pending with
  | [] => s
  | batch :: rest =>
    let proposed := s.visible ++ batch
    if saved then ⟨proposed, batch.length :: s.counts, rest⟩
    else ⟨proposed.take s.visible.length, s.counts, proposed.drop s.visible.length :: rest⟩

theorem append_failed (s : State α) (batch : List α) : append s batch false = s := by
  simp [append]

theorem undo_failed (s : State α) : undo s false = s := by
  unfold undo
  split <;> simp

theorem redo_failed (s : State α) : redo s false = s := by
  cases s with
  | mk xs ns rs => cases rs <;> simp [redo]

theorem redo_after_undo (xs : List α) (n : Nat) (ns : List Nat) (rs : List (List α))
    (fits : n ≤ xs.length) :
    redo (undo ⟨xs, n :: ns, rs⟩ true) true = ⟨xs, n :: ns, rs⟩ := by
  simp [undo, redo, show ¬ n > xs.length by omega]
  omega

theorem undo_after_redo (xs batch : List α) (ns : List Nat) (rs : List (List α)) :
    undo (redo ⟨xs, ns, batch :: rs⟩ true) true = ⟨xs, ns, batch :: rs⟩ := by
  simp [redo, undo]

theorem append_clears_pending (s : State α) (x : α) (xs : List α) :
    (append s (x :: xs) true).pending = [] := by
  rfl

end PdfNote.History
