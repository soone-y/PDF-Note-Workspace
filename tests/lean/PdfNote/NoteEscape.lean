namespace PdfNote.NoteEscape

-- UTF-16 code units as naturals. The proof needs no well-formedness assumption.
abbrev Text := List Nat

-- IsMarkdownEscapableCharacter: ASCII punctuation, CR and LF.
def escapable (c : Nat) : Bool :=
  c == 13 || c == 10 || (33 ≤ c && c ≤ 47) || (58 ≤ c && c ≤ 64) ||
    (91 ≤ c && c ≤ 96) || (123 ≤ c && c ≤ 126)

-- DecodeMarkdownEscapes with CLRO disabled. 92 is backslash.
def markdown : Text → Text
  | [] => []
  | [c] => [c]
  | c :: d :: xs =>
    if c = 92 ∧ escapable d then d :: markdown xs
    else c :: markdown (d :: xs)

-- CLRO scan on ordinary text, before other Markdown constructs are parsed.
-- 33, 47 spell !/. An incomplete prefix stays visible.
-- After a backslash, a non-escapable unit cannot start either escape,
-- so it is safe to consume both units even in that case.
def visible : Text → Text
  | 33 :: 47 :: c :: xs =>
    if c = 13 ∨ c = 10 then 33 :: 47 :: c :: visible xs else c :: visible xs
  | 92 :: c :: xs =>
    if escapable c then c :: visible xs else 92 :: c :: visible xs
  | c :: xs => c :: visible xs
  | [] => []

-- Escape rewrite in note_parser.cpp, with no other edits.
def exportText : Text → Text
  | 33 :: 47 :: c :: xs =>
    if c = 13 ∨ c = 10 then 33 :: 47 :: c :: exportText xs
    else if escapable c then 92 :: c :: exportText xs else c :: exportText xs
  | 92 :: c :: xs => 92 :: c :: exportText xs
  | c :: xs => c :: exportText xs
  | [] => []

theorem ordinary (c : Nat) (xs : Text) (h : c ≠ 92) :
    markdown (c :: xs) = c :: markdown xs := by
  cases xs <;> simp [markdown, h]

theorem preserves_text (xs : Text) : markdown (exportText xs) = visible xs := by
  fun_induction exportText xs
  case case1 c xs h ih =>
    rcases h with rfl | rfl <;> simp [markdown, visible, ordinary, ih]
  case case2 c xs hn he ih =>
    rw [visible, ite_eq_right hn, markdown, ite_eq_left ⟨rfl, he⟩, ih]
  case case3 c xs hn he ih =>
    have hc : c ≠ 92 := by
      intro eq
      subst c
      exact he (by decide)
    rw [visible, ite_eq_right hn, ordinary c _ hc, ih]
  case case4 c xs ih =>
    rw [visible, markdown]
    by_cases he : escapable c = true
    · simp [he, ih]
    · have hc : c ≠ 92 := by
        intro eq
        subst c
        exact he (by decide)
      simp [he, ordinary c _ hc, ih]
  case case5 c xs h₁ h₂ ih =>
    rw [visible.eq_3 c xs h₁ h₂]
    by_cases hc : c = 92
    · cases xs with
      | nil => rfl
      | cons d ds => exact (h₂ d ds hc rfl).elim
    · rw [ordinary c _ hc, ih]
  case case6 => rfl

-- !/!/ renders as !/ and exports as \!/. A backslash can also protect !.
example : exportText [33, 47, 33, 47] = [92, 33, 47] := by decide
example : visible [92, 33, 47, 42] = [33, 47, 42] := by decide
example : visible [33, 47, 13, 10, 33, 47] = [33, 47, 13, 10, 33, 47] := by decide
example : visible [33, 47, 0xD83D, 0xDE00] = [0xD83D, 0xDE00] := by decide

end PdfNote.NoteEscape
