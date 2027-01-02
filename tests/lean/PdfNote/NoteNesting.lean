import PdfNote.NoteSyntax

namespace PdfNote.Nesting

-- Positions are UTF-16 offsets. The newest explicit style comes first.
structure Style where
  name : Char
  start : Nat

def selectStyle (name : Option Char) : List Style → Option Style × List Style
  | [] => (none, [])
  | s :: ss =>
    if name = none ∨ name = some s.name then (some s, ss)
    else
      let (hit, rest) := selectStyle name ss
      (hit, s :: rest)

theorem universal (s : Style) (ss : List Style) :
    selectStyle none (s :: ss) = (some s, ss) := by simp [selectStyle]

-- A named close can cross intervening styles, but cannot consume them.
theorem nearest (s : Style) (above below : List Style)
    (h : ∀ a ∈ above, a.name ≠ s.name) :
    selectStyle (some s.name) (above ++ s :: below) = (some s, above ++ below) := by
  induction above with
  | nil => simp [selectStyle]
  | cons a xs ih =>
    have ha := Ne.symm (h a (by simp))
    have step := ih (fun x hx => h x (by simp [hx]))
    simp [selectStyle, ha, step]

theorem unmatched (name : Char) (ss : List Style) (h : ∀ a ∈ ss, a.name ≠ name) :
    selectStyle (some name) ss = (none, ss) := by
  induction ss with
  | nil => rfl
  | cons a xs ih =>
    have ha := Ne.symm (h a (by simp))
    simp [selectStyle, ha, ih (fun x hx => h x (by simp [hx]))]

structure Fence where
  start : Nat
  width : Nat
  parent : Nat

-- Only a bare line with an active container reaches this decision.
def closeFence (n : Nat) (top : Fence) (rest : List Fence) : Option Fence × List Fence :=
  if top.width ≤ n then (some top, rest) else (none, top :: rest)

theorem short_stays (n : Nat) (f : Fence) (fs : List Fence) (h : n < f.width) :
    closeFence n f fs = (none, f :: fs) := by simp [closeFence, Nat.not_le.mpr h]

theorem closes_one (n : Nat) (f : Fence) (fs : List Fence) (h : f.width ≤ n) :
    closeFence n f fs = (some f, fs) := by simp [closeFence, h]

-- Candidates are maximal backtick runs, or eligible unescaped math
-- delimiters. A run of the wrong width is never split into shorter runs.
structure Candidate where
  pos : Nat
  width : Nat
  protectedText : Bool := false

def eligible (width : Nat) (c : Candidate) : Bool :=
  !c.protectedText && c.width == width

def firstClose (width : Nat) (cs : List Candidate) := cs.find? (eligible width)

-- Enumerate only the start of each maximal run after the opener.
def tickRuns (raw : List Nat) (start : Nat) : List Candidate :=
  (List.range raw.length).filterMap fun i =>
    if start ≤ i && raw[i]? == some 96 && (i == 0 || raw[i-1]? != some 96) then
      some ⟨i, ((raw.drop i).takeWhile (· == 96)).length, false⟩
    else none

-- For an already-open formula on one line without code, check every
-- possible two-unit closer, including overlapping candidates. Inside TeX
-- only the immediately preceding backslashes determine escape parity.
def mathClosers (raw stop : List Nat) : List Candidate :=
  (List.range raw.length).filterMap fun i =>
    if 2 ≤ i && (raw.drop i).take 2 == stop then
      let n := ((raw.take i).reverse.takeWhile (· == 92)).length
      some ⟨i, 2, n % 2 == 1⟩
    else none

theorem no_eligible (width : Nat) (cs : List Candidate)
    (skip : ∀ p ∈ cs, eligible width p = false) : firstClose width cs = none := by
  unfold firstClose
  induction cs with
  | nil => rfl
  | cons p ps ih =>
    simp [skip p (by simp), ih (fun a ha => skip a (by simp [ha]))]

theorem first_eligible (width : Nat) (prior rest : List Candidate) (c : Candidate)
    (skip : ∀ p ∈ prior, eligible width p = false) (ok : eligible width c = true) :
    firstClose width (prior ++ c :: rest) = some c := by
  unfold firstClose
  induction prior with
  | nil => simp [ok]
  | cons p ps ih =>
    simp [skip p (by simp), ih (fun a ha => skip a (by simp [ha]))]

-- A complete inner math pair invalidates the outer pair. Keep scanning
-- until depth returns to zero, leaving later siblings for the next scan.
inductive Tag where
  | openMath
  | closeMath
  deriving DecidableEq

def scanMath (depth : Nat) (nested : Bool) : List Tag → Option (Bool × List Tag)
  | [] => none
  | .openMath :: xs => scanMath (depth+1) true xs
  | .closeMath :: xs =>
    if depth = 1 then some (nested, xs) else scanMath (depth-1) nested xs

-- A forest of complete pairs, including arbitrary branching and depth.
inductive Balanced : List Tag → Prop where
  | empty : Balanced []
  | pair {inside next : List Tag} : Balanced inside → Balanced next →
      Balanced (.openMath :: (inside ++ .closeMath :: next))

theorem balanced_inside {tags : List Tag} (balanced : Balanced tags)
    (depth : Nat) (xs : List Tag) (h : 0 < depth) :
    scanMath depth true (tags ++ xs) = scanMath depth true xs := by
  induction balanced generalizing depth xs with
  | empty => rfl
  | pair hi hn inner next =>
    rw [List.cons_append, List.append_assoc, List.cons_append, scanMath,
        inner (depth+1) _ (by omega), scanMath, ite_eq_right (by omega)]
    exact next depth xs h

theorem reject_nested {inside next : List Tag} (hi : Balanced inside)
    (hn : Balanced next) (rest : List Tag) :
    scanMath 1 false (.openMath :: (inside ++ .closeMath :: (next ++ .closeMath :: rest))) =
      some (true, rest) := by
  rw [scanMath, balanced_inside hi 2 _ (by decide), scanMath, ite_eq_right (by decide),
      balanced_inside hn 1 _ (by decide)]
  rfl

end PdfNote.Nesting
