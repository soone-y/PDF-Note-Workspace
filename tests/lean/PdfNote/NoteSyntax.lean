import PdfNote.NoteEscape

namespace PdfNote.NoteEscape

-- Each entry consumes that many source units for one visible unit.
def widths : Text → List Nat
  | 33 :: 47 :: c :: xs =>
    if c = 13 ∨ c = 10 then 1 :: 1 :: 1 :: widths xs else 3 :: widths xs
  | 92 :: c :: xs =>
    if escapable c then 2 :: widths xs else 1 :: 1 :: widths xs
  | _ :: xs => 1 :: widths xs
  | [] => []

theorem partition (xs : Text) :
    (widths xs).sum = xs.length ∧ (widths xs).length = (visible xs).length ∧
    0 ∉ widths xs := by
  fun_induction widths xs
  case case5 c xs h₁ h₂ ih =>
    rw [visible.eq_3 c xs h₁ h₂]
    simp [ih.1, ih.2.1, ih.2.2, Nat.add_comm]
  all_goals simp_all [visible, Nat.add_comm, Nat.add_left_comm]

def before : List Nat → Nat → Nat
  | [], _ => 0
  | w :: ws, pos => if pos < w then 0 else 1 + before ws (pos - w)

def offset (ws : List Nat) (n : Nat) := (ws.take n).sum

theorem roundtrip (ws : List Nat) (n : Nat) (positive : 0 ∉ ws) :
    before ws (offset ws n) = min n ws.length := by
  induction ws generalizing n with
  | nil => simp [before]
  | cons w ws ih =>
    simp only [List.mem_cons, not_or] at positive
    cases n with
    | zero => simp [offset, before, Nat.pos_of_ne_zero (Ne.symm positive.1)]
    | succ n =>
      have step : offset (w :: ws) (n+1) = w + offset ws n := by simp [offset]
      rw [step, before, ite_eq_right (by omega), Nat.add_sub_cancel_left, ih n positive.2]
      simp only [List.length_cons]
      omega

theorem visible_roundtrip (xs : Text) (n : Nat) :
    before (widths xs) (offset (widths xs) n) = min n (visible xs).length := by
  rw [roundtrip _ _ (partition xs).2.2, (partition xs).2.1]

-- A caret inside an escape stays before the displayed unit. Thus no
-- interior source position can count that unit a second time.
theorem inside_unit (prior tail : List Nat) (w k : Nat) (h : k < w) :
    before (prior ++ w :: tail) (prior.sum + k) = prior.length := by
  induction prior with
  | nil => simp [before, h]
  | cons d ds ih =>
    rw [List.cons_append, List.sum_cons, Nat.add_assoc, before,
        ite_eq_right (by omega), Nat.add_sub_cancel_left, ih, List.length_cons]
    omega

-- A rendered [label](destination) has no visible destination. The first
-- caret stops before '[', later stops include the opening bracket.
def linkBefore (label : Text) (pos : Nat) :=
  before (widths label) (min (pos - 1) label.length)

def linkOffset (label : Text) (n : Nat) :=
  if n = 0 then 0 else 1 + offset (widths label) n

theorem link_roundtrip (label : Text) (n : Nat) :
    linkBefore label (linkOffset label n) = min n (visible label).length := by
  have bound : offset (widths label) n ≤ label.length := by
    have total := (partition label).1
    have parts := List.take_append_drop n (widths label)
    have sums := congrArg List.sum parts
    rw [List.sum_append] at sums
    unfold offset
    omega
  have cancel : linkOffset label n - 1 = offset (widths label) n := by
    by_cases h : n = 0
    · subst n
      rfl
    · rw [linkOffset, ite_eq_right h, Nat.add_sub_cancel_left]
  rw [linkBefore, cancel, Nat.min_eq_left bound, visible_roundtrip]

theorem destination_hidden (label : Text) (k : Nat) :
    linkBefore label (1 + label.length + k) = (visible label).length := by
  have last := visible_roundtrip label (widths label).length
  rw [offset, List.take_length, (partition label).1, (partition label).2.1, Nat.min_self] at last
  unfold linkBefore
  rw [Nat.min_eq_right (by omega), last]

-- A single unescaped closing delimiter, without nesting or escaped closes.
-- Used for the bodies of simple code spans, formulas and destinations.
def splitClose (stop : Nat) : Text → Option (Text × Text)
  | [] => none
  | c :: xs =>
    if c = stop then some ([], xs)
    else (splitClose stop xs).map fun (body, rest) => (c :: body, rest)

theorem protected_body (stop : Nat) (body rest : Text) (h : stop ∉ body) :
    splitClose stop (body ++ stop :: rest) = some (body, rest) := by
  induction body with
  | nil => simp [splitClose]
  | cons c xs ih =>
    simp only [List.mem_cons, not_or] at h
    simp [splitClose, Ne.symm h.1, ih h.2]

-- HTML text and attribute entities for single-line fragments.
def units (s : String) : Text := s.toList.map Char.toNat

def entity : Nat → Text
  | 38 => units "&amp;"
  | 60 => units "&lt;"
  | 62 => units "&gt;"
  | 34 => units "&quot;"
  | 39 => units "&#39;"
  | c => [c]

def htmlText (xs : Text) := xs.flatMap entity

theorem html_no_tags (xs : Text) : 60 ∉ htmlText xs ∧ 62 ∉ htmlText xs := by
  have safe (c : Nat) : 60 ∉ entity c ∧ 62 ∉ entity c := by
    unfold entity
    split
    all_goals first | decide | (simp; grind)
  induction xs with
  | nil => simp [htmlText]
  | cons c xs ih =>
    change 60 ∉ entity c ++ htmlText xs ∧ 62 ∉ entity c ++ htmlText xs
    simp [ih.1, ih.2, (safe c).1, (safe c).2]

end PdfNote.NoteEscape
