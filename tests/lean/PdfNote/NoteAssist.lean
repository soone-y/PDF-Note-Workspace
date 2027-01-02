import PdfNote.NoteSyntax

namespace PdfNote.NoteAssist
open PdfNote.NoteEscape

-- UTF-16 lines include their original terminator (CR, LF, CRLF or none).
abbrev Line := Text × Text
def raw (ls : List Line) := ls.flatMap fun (x, e) => x ++ e

def splitLines : Text → List Line
  | [] => []
  | 13 :: 10 :: xs => ([], [13,10]) :: splitLines xs
  | 13 :: xs => ([], [13]) :: splitLines xs
  | 10 :: xs => ([], [10]) :: splitLines xs
  | x :: xs =>
    match splitLines xs with
    | [] => [([x], [])]
    | (ys, e) :: rest => (x :: ys, e) :: rest

theorem split_preserves (x : Text) : raw (splitLines x) = x := by
  fun_induction splitLines x <;> simp_all [raw]

inductive Action where
  | applyFormat (heading opening closing : Text)
  | bullet | quote | escape (literal : Text) | page (literal : Text)

def space (c : Nat) := c == 32 || c == 9 || c == 0x3000

def decorate (h o c x : Text) : Text :=
  let tail := x.dropWhile space
  if tail.isEmpty then x else
    h ++ (x.takeWhile space ++ (o ++ ((tail.reverse.dropWhile space).reverse ++
      (c ++ (tail.reverse.takeWhile space).reverse))))

private theorem splitEnd (x : Text) :
    (x.reverse.dropWhile space).reverse ++ (x.reverse.takeWhile space).reverse = x := by
  rw [← List.reverse_append, List.takeWhile_append_dropWhile, List.reverse_reverse]

private theorem prepend (x y : Text) : x.Sublist (y ++ x) := List.sublist_append_right ..

theorem decorate_preserves (h o c x : Text) : x.Sublist (decorate h o c x) := by
  unfold decorate
  dsimp
  split
  · exact List.Sublist.refl _
  · have tail := (List.Sublist.refl (((x.dropWhile space).reverse.dropWhile space).reverse)).append
      (prepend (((x.dropWhile space).reverse.takeWhile space).reverse) c)
    rw [splitEnd] at tail
    have body := (List.Sublist.refl (x.takeWhile space)).append (tail.trans (prepend _ o))
    rw [List.takeWhile_append_dropWhile] at body
    exact body.trans (prepend _ h)

def mark (a : Action) (x : Text) : Text :=
  match a with
  | .applyFormat h o c => decorate h o c x
  | .bullet => units "- " ++ x
  | .quote => units "> " ++ x
  | _ => x

def lines (a : Action) (ls : List Line) : Text :=
  ls.flatMap fun (x, e) => mark a x ++ e

theorem lines_preserve (a : Action) (ls : List Line) : (raw ls).Sublist (lines a ls) := by
  induction ls with
  | nil => exact List.Sublist.refl []
  | cons l ls ih =>
    have hm : l.1.Sublist (mark a l.1) := by
      cases a with
      | applyFormat h o c => exact decorate_preserves h o c _
      | bullet | quote => exact prepend _ _
      | escape _ | page _ => exact List.Sublist.refl _
    simp only [raw, lines, List.flatMap_cons]
    exact (hm.append (List.Sublist.refl l.2)).append ih

def boundary (c : Option Nat) := c.isNone || c == some 13 || c == some 10

def frame (left body right : Text) : Text :=
  (if boundary left.getLast? then [] else [13,10]) ++ body ++
    (if boundary right.head? || boundary body.getLast? then [] else [13,10])

def snippet (a : Action) (left : Text) (ls : List Line) (right : Text) : Text :=
  let body := if ls.isEmpty then mark a [] else lines a ls
  match a with
  | .applyFormat h _ _ => if h.isEmpty || body.isEmpty then body else frame left body right
  | _ => frame left body right

private theorem iteInduction (p : Prop) [Decidable p] {x y z : Text}
    (hy : x.Sublist y) (hz : x.Sublist z) : x.Sublist (if p then y else z) := by
  split <;> assumption

theorem snippet_preserves (a : Action) (l r : Text) (ls : List Line) :
    (raw ls).Sublist (snippet a l ls r) := by
  have hb : (raw ls).Sublist (if ls.isEmpty then mark a [] else lines a ls) := by
    cases ls with
    | nil => exact List.nil_sublist _
    | cons x xs => exact lines_preserve a (x :: xs)
  have hf : (raw ls).Sublist (frame l (if ls.isEmpty then mark a [] else lines a ls) r) :=
    hb.trans ((prepend _ _).trans (List.sublist_append_left ..))
  cases a with
  | applyFormat h o c => simp only [snippet]; exact iteInduction _ hb hf
  | _ => exact hf

-- l, s and r are the document split at the ordered native selection endpoints.
def edit (a : Action) (l : Text) (s : List Line) (r : Text) (draft : List Line) : Text :=
  match a with
  | .escape x => l ++ (x ++ raw s) ++ r
  | .page x => l ++ (raw s ++ x) ++ r
  | _ => if (raw draft).isEmpty then l ++ snippet a l s r ++ r
         else l ++ (raw s ++ snippet a (l ++ raw s) draft r) ++ r

-- No original unit can be "matched" in the surrounding text by mistake:
-- the unmodified left and right parts delimit a witness for the selection.
theorem selection_preserved (a : Action) (l r : Text) (s d : List Line) :
    ∃ mid, edit a l s r d = l ++ mid ++ r ∧ (raw s).Sublist mid := by
  cases a with
  | escape x => exact ⟨x ++ raw s, rfl, prepend _ _⟩
  | page x => exact ⟨raw s ++ x, rfl, List.sublist_append_left ..⟩
  | applyFormat _ _ _ | bullet | quote =>
    simp only [edit]
    split
    · exact ⟨_, rfl, snippet_preserves ..⟩
    · exact ⟨_, rfl, List.sublist_append_left ..⟩

theorem note_preserved (a : Action) (l r : Text) (s d : List Line) :
    (l ++ raw s ++ r).Sublist (edit a l s r d) := by
  obtain ⟨mid, eq, kept⟩ := selection_preserved a l r s d
  rw [eq]
  exact ((List.Sublist.refl l).append kept).append (List.Sublist.refl r)

theorem text_preserved (a : Action) (l s r d : Text) :
    (l ++ s ++ r).Sublist (edit a l (splitLines s) r (splitLines d)) := by
  simpa only [split_preserves] using note_preserved a l r (splitLines s) (splitLines d)

-- On a body command a nonempty draft is added after the intact selection.
theorem draft_inserted (a : Action) (l r : Text) (s d : List Line)
    (bodyCommand : match a with | .escape _ | .page _ => False | _ => True)
    (typed : (raw d).isEmpty = false) :
    (l ++ (raw s ++ raw d) ++ r).Sublist (edit a l s r d) := by
  cases a with
  | escape _ | page _ => contradiction
  | applyFormat _ _ _ | bullet | quote =>
    simp only [edit, typed, Bool.false_eq_true, ↓reduceIte]
    exact ((List.Sublist.refl l).append
      ((List.Sublist.refl (raw s)).append (snippet_preserves ..))).append (List.Sublist.refl r)

end PdfNote.NoteAssist
