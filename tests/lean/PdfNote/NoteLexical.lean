namespace PdfNote.Lexical

-- The input alphabet in these fixtures is BMP, one UTF-16 unit per Char.
abbrev Input := List Char

def space (c : Char) := c == ' ' || c == '\t'
def eol (c : Char) := c == '\r' || c == '\n'
def quote (c : Char) := c == '"' || c == '\''
def lower (xs : Input) := String.ofList (xs.map Char.toLower)

def cut (p : Char → Bool) (xs : Input) := (xs.takeWhile p, xs.dropWhile p)

theorem split_token (p : Char → Bool) (xs : Input) :
    (cut p xs).1 ++ (cut p xs).2 = xs := List.takeWhile_append_dropWhile

-- Inside a quoted field, separators and '>' are ordinary characters.
def quoted (q : Char) (xs : Input) := cut (fun c => c != q && !eol c) xs

theorem quoted_end (q : Char) (body rest : Input)
    (ok : ∀ c ∈ body, c ≠ q ∧ eol c = false) :
    quoted q (body ++ q :: rest) = (body, q :: rest) := by
  unfold quoted cut
  induction body with
  | nil => simp
  | cons c xs ih =>
    obtain ⟨hne, he⟩ := ok c (by simp)
    have h := ih (fun x hx => ok x (by simp [hx]))
    simp only [Prod.mk.injEq] at h
    simp [hne, he, h.1, h.2]

structure Attrs where
  display : Char := 'A'
  seen : Bool := false
  valid : Bool := true
  unknown : Bool := false

def accept (a : Attrs) (key value : Input) (wellFormed : Bool) : Attrs :=
  if lower key == "display" then
    let v := lower value
    let mode := if v == "inline" then 'I' else if v == "block" then 'B' else a.display
    { a with display := mode, seen := true,
             valid := a.valid && wellFormed && !a.seen && (v == "inline" || v == "block") }
  else { a with unknown := true, valid := a.valid && wellFormed }

theorem duplicate (a : Attrs) (k v : Input) (h : lower k = "display") (seen : a.seen = true)
    (good : Bool) : (accept a k v good).valid = false := by simp [accept, h, seen]

theorem invalid_stays (a : Attrs) (k v : Input) (bad : a.valid = false) (good : Bool) :
    (accept a k v good).valid = false := by unfold accept; split <;> simp [bad]

theorem unknown_keeps_mode (a : Attrs) (k v : Input) (h : lower k ≠ "display") :
    accept a k v true = { a with unknown := true } := by simp [accept, h]

structure Header where
  rest : Input
  attrs : Attrs
  complete : Bool := false
  selfClosing : Bool := false

def nameChar (c : Char) := c.isAlphanum || ['_', '-', ':', '.'].contains c

def bareValue : Input → Input × Input
  | [] => ([], [])
  | '/' :: '>' :: xs => ([], '/' :: '>' :: xs)
  | c :: xs =>
    if space c || eol c || c == '<' || c == '>' then ([], c :: xs)
    else let (body, rest) := bareValue xs; (c :: body, rest)

-- The budget is the suffix length. Every continuing branch has consumed
-- a nonempty name or exactly one invalid character.
def scan : Nat → Input → Attrs → Header
  | 0, xs, a => ⟨xs, a, false, false⟩
  | n+1, xs, a =>
    let (gap, token) := cut space xs
    match token with
    | [] => ⟨[], a, false, false⟩
    | '>' :: tail => ⟨tail, a, true, false⟩
    | '/' :: '>' :: tail => ⟨tail, a, true, true⟩
    | c :: tail =>
      if eol c || c == '<' then ⟨token, a, false, false⟩ else
      let (key, afterKey) := cut nameChar token
      if key.isEmpty then scan n tail { a with valid := false } else
      let state := { a with valid := a.valid && !gap.isEmpty }
      match afterKey.dropWhile space with
      | '=' :: rest =>
        let value := rest.dropWhile space
        match value with
        | q :: more =>
          if quote q then
            let (body, suffix) := quoted q more
            if suffix.head? == some q then scan n suffix.tail (accept state key body true)
            else ⟨suffix, state, false, false⟩
          else
            let (body, suffix) := bareValue value
            let ok := !body.isEmpty && !body.any (fun x => quote x || x == '=' || x.toNat == 96)
            scan n suffix (accept state key body ok)
        | [] => ⟨[], accept state key [] false, false, false⟩
      | _ => scan n afterKey (accept state key [] true)

def opener (xs : Input) : Option (Nat × Header) :=
  let tail := xs.drop 5
  let boundary := tail.head?.elim true (fun c => space c || eol c || c == '/' || c == '>')
  if xs.length ≥ 5 ∧ lower (xs.take 5) = "<math" ∧ boundary then
    let tag := scan tail.length tail {}
    some (5 + (tail.length - tag.rest.length), tag)
  else none

theorem advances (xs : Input) (n : Nat) (tag : Header) (h : opener xs = some (n, tag)) :
    5 ≤ n ∧ n ≤ xs.length := by
  simp only [opener] at h
  split at h
  · simp only [Option.some.injEq, Prod.mk.injEq, List.length_drop] at h
    omega
  · contradiction

-- Complete opening followed by a matching close, without nested tags.
def placement (a : Attrs) (standalone multiline : Bool) : Char :=
  let block := a.display == 'B' || (a.display == 'A' && standalone)
  if !a.valid || (block && !standalone) || (!block && multiline) then 'E'
  else if block then 'B' else 'I'

theorem reject_invalid (a : Attrs) (h : a.valid = false) (s m : Bool) :
    placement a s m = 'E' := by simp [placement, h]

theorem inline_one_line (a : Attrs) (h : a.display = 'I') (s : Bool) :
    placement a s true = 'E' := by simp [placement, h]

theorem block_standalone (a : Attrs) (h : a.display = 'B') (m : Bool) :
    placement a false m = 'E' := by simp [placement, h]

-- Parsing keeps the raw span. Only the TeX payload normalizes CR/LF.
def normalize : Input → Input
  | [] => []
  | '\r' :: '\n' :: xs => '\n' :: normalize xs
  | '\r' :: xs => '\n' :: normalize xs
  | c :: xs => c :: normalize xs

theorem normalized_no_cr (xs : Input) : '\r' ∉ normalize xs := by
  fun_induction normalize xs <;> simp_all <;> grind

theorem preserves_lf_text (xs : Input) (h : '\r' ∉ xs) : normalize xs = xs := by
  induction xs with
  | nil => rfl
  | cons c xs ih =>
    simp only [List.mem_cons, not_or] at h
    rw [normalize.eq_4 c xs (fun _ he _ => h.1 he.symm) (Ne.symm h.1), ih h.2]

theorem normalize_twice (xs : Input) : normalize (normalize xs) = normalize xs :=
  preserves_lf_text _ (normalized_no_cr xs)

-- Style names use different separators and a different '=' rule than math.
def sep (c : Char) := space c || c == ','
def trim (xs : Input) := ((xs.dropWhile space).reverse.dropWhile space).reverse

def flagName (key : String) : Option Char :=
  if ["b","bold","strong"].contains key then some 'b'
  else if ["i","italic","em"].contains key then some 'i'
  else if ["x","s","strike","del"].contains key then some 'x'
  else if ["la","linkaccent"].contains key then some 'A'
  else if ["lu","linkunderline"].contains key then some 'U'
  else if key == "u" then some 'u' else none

abbrev Spec := Char × Input

def style (key : String) (value : Option Input) : Option Spec :=
  match value with
  | none => (flagName key).map (fun k => (k, ['1']))
  | some raw =>
    let v := trim raw
    if v.isEmpty then none
    else if key == "s" then some ('s', v)
    else if key == "font" || key == "f" then some ('f', v)
    else if key == "link" || key == "l" then some ('l', v)
    else if ["1","true","on","yes"].contains (lower v) then
      (flagName key).map (fun k => (k, ['1']))
    else none

theorem size_or_strike (v : Input) (h : (trim v).isEmpty = false) :
    style "s" none = some ('x', ['1']) ∧ style "s" (some v) = some ('s', trim v) := by
  exact ⟨rfl, by simp [style, h]⟩

theorem disabled_flag (key : String) (v : Input)
    (flag : key ∉ ["s","font","f","link","l"])
    (off : lower (trim v) ∉ ["1","true","on","yes"]) : style key (some v) = none := by
  simp at flag off
  simp [style, flag, off]

def styleTokens : Nat → Input → List Spec
  | 0, _ => []
  | n+1, xs =>
    let (key, tail) := cut (fun c => !sep c && c != '=') (xs.dropWhile sep)
    if key.isEmpty then
      if tail.isEmpty then [] else styleTokens n tail.tail
    else
      let (value, rest) := match tail with
        | '=' :: vs =>
          let v := vs.dropWhile space
          if v.head?.any quote then
            let (body, suffix) := quoted (v.headD ' ') v.tail
            (some body, suffix.tail)
          else
            let (body, suffix) := cut (fun c => !sep c) v
            (some body, suffix)
        | _ => (none, tail)
      (style (lower key) value).toList ++ styleTokens n rest

-- The delimiter helper for code is also used by incremental checkpoints.
-- Whether the line is standalone for title purposes is a separate check.
def standaloneIndent (indent : Input) := indent.length ≤ 3 && !indent.contains '\t'

def containerRun (indent : Input) (marker : Char) (width : Nat) (rest : Input) :=
  standaloneIndent indent && marker == ':' && width ≥ 3 && rest.head?.elim true space

def codeRun (marker : Char) (width : Nat) (closing : Bool) (rest : Input) :=
  (marker.toNat == 96 || marker == '~') && width ≥ 3 && (!closing || (trim rest).isEmpty)

theorem container_separator (indent : Input) (width : Nat) (c : Char) (xs : Input)
    (h : space c = false) : containerRun indent ':' width (c :: xs) = false := by
  simp [containerRun, h]

theorem no_info_on_close (marker : Char) (width : Nat) (rest : Input)
    (h : (trim rest).isEmpty = false) : codeRun marker width true rest = false := by
  simp [codeRun, h]

theorem close_is_run (marker : Char) (width : Nat) (rest : Input)
    (h : codeRun marker width true rest = true) : codeRun marker width false rest = true := by
  simp [codeRun] at h ⊢
  exact h.1

-- Explicit titles suppress the default container title, even when empty.
abbrev Bounds := Nat × Nat

def titleChoice (fallback : Bounds) : List Bounds → Bounds
  | [] => fallback
  | [one] => one
  | _ => (0, 0)

theorem duplicate_title (fallback a b : Bounds) (rest : List Bounds) :
    titleChoice fallback (a :: b :: rest) = (0, 0) := rfl

def titles (endPos : Nat) : Nat → Input → Option (List Bounds)
  | 0, _ => some []
  | n+1, xs => do
    let t := xs.dropWhile space
    if t.isEmpty then return []
    let attr := "title=".toList.isPrefixOf t
    let v := if attr then t.drop 6 else t
    let quotedValue := v.head?.any quote
    let (body, suffix) := if quotedValue then quoted (v.headD ' ') v.tail
                          else cut (fun c => !space c) v
    let rest := if quotedValue then suffix.tail else suffix
    if quotedValue && (suffix.isEmpty || rest.head?.any (fun c => !space c)) then none
    else
      let others ← titles endPos n rest
      let start := endPos - v.length + quotedValue.toNat
      return if attr then (start, start + body.length) :: others else others

end PdfNote.Lexical
