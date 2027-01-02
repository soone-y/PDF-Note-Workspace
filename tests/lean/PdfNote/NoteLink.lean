import PdfNote.NoteSyntax

namespace PdfNote.NoteLink
open PdfNote.NoteEscape

-- Native selections can cross either side of the insertion boundary.
-- Removing precisely the added units must recover even repeated characters.
def insertAt (text extra : Text) (p : Nat) := text.take p ++ extra ++ text.drop p

def removeAt (text : Text) (p n : Nat) := text.take p ++ text.drop (p + n)

theorem recover (text extra : Text) (p : Nat) (valid : p ≤ text.length) :
    removeAt (insertAt text extra p) p extra.length = text := by
  have undo (l r : Text) :
      removeAt (l ++ extra ++ r) l.length extra.length = l ++ r := by
    unfold removeAt
    rw [List.append_assoc, List.take_left, ← List.drop_drop, List.drop_left, List.drop_left]
  have len : (text.take p).length = p := by simp [Nat.min_eq_left valid]
  simpa only [insertAt, len, List.take_append_drop] using undo (text.take p) (text.drop p)

theorem selection_recovered (l s r extra : Text) (p : Nat)
    (valid : p ≤ (l ++ s ++ r).length) :
    ((removeAt (insertAt (l ++ s ++ r) extra p) p extra.length).drop l.length).take s.length = s := by
  rw [recover _ _ _ valid, List.append_assoc, List.drop_left, List.take_left]

-- A parser supplies ordered attributes, including repeated keys. Link keys
-- are classified independently of their spelling or the value's quoting.
inductive Attribute where
  | style (key value : Text)
  | link (id : Text)
  deriving DecidableEq

def approve (old candidate : List Attribute) (id : Text) : Bool :=
  !(old.any fun a => match a with | .link _ => true | _ => false) &&
    decide (candidate = old ++ [.link id])

theorem approved_preserves (old candidate : List Attribute) (id : Text)
    (ok : approve old candidate id = true) :
    candidate.take old.length = old ∧ candidate.drop old.length = [.link id] := by
  simp only [approve, Bool.and_eq_true, decide_eq_true_eq] at ok
  rw [ok.2, List.take_left, List.drop_left]
  exact ⟨rfl, rfl⟩

theorem existing_link_blocks (xs ys candidate : List Attribute) (old id : Text) :
    approve (xs ++ .link old :: ys) candidate id = false := by
  simp [approve]

-- The original spelling, separators, quotation marks and trailing whitespace
-- are never reconstructed from the parsed attributes.
def addition (core id : Text) : Text :=
  (if core.getLast? == some 44 || core.getLast? == some 0xff0c then [32] else [44,32]) ++
    units "l=" ++ id

def attach (left core trailing right id : Text) (allowed : Bool) : Text :=
  if allowed then insertAt (left ++ core ++ trailing ++ right) (addition core id) (left ++ core).length
  else left ++ core ++ trailing ++ right

theorem exact_append (l core spaces r id : Text) :
    attach l core spaces r id true = l ++ core ++ addition core id ++ spaces ++ r := by
  simp only [attach, ite_true, insertAt]
  rw [List.append_assoc (l ++ core) spaces, List.take_left, List.drop_left, ← List.append_assoc]

-- A surrounding style may begin before the tag and end after it.
-- Check both endpoints separately, including the exact insertion boundary.
structure Applied where
  attr : Attribute
  first : Nat
  last : Nat
  deriving DecidableEq

def shift (pos n x : Nat) := if x > pos then x + n else x
def unshift (pos n x : Nat) := if x > pos then x - n else x

def move (f : Nat → Nat) (s : Applied) : Applied :=
  {s with first := f s.first, last := f s.last}

theorem undo_shift (pos n x : Nat) : unshift pos n (shift pos n x) = x := by
  unfold unshift shift
  split
  · split <;> omega
  · rfl

-- Compare the candidate spans remaining after skipping the one new link.
theorem scopes_recovered (pos n : Nat) (old remaining : List Applied)
    (checked : remaining = old.map (move (shift pos n))) :
    remaining.map (move (unshift pos n)) = old := by
  subst remaining
  induction old with
  | nil => rfl
  | cons x xs ih =>
    rw [List.map_cons, List.map_cons, ih]
    simp [move, undo_shift]

end PdfNote.NoteLink
