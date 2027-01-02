namespace PdfNote.Style

-- Independent RGB vocabulary from the writing guide, in RRGGBB order.
def palette : List (Nat × String) := [
  (0x000000,"black|黒|黒色"), (0xffffff,"white|白|白色"),
  (0x808080,"gray|grey|灰|灰色"), (0xd3d3d3,"lightgray|lightgrey|薄灰|薄灰色"),
  (0xff0000,"red|赤|赤色"), (0xffa500,"orange|オレンジ|オレンジ色|橙|橙色"),
  (0xffff00,"yellow|黄|黄色"), (0x008000,"green|緑|緑色"),
  (0x00ff00,"lime|ライム|明るい緑|明るい緑色"), (0x0000ff,"blue|青|青色"),
  (0x000080,"navy|紺|紺色"), (0x00ffff,"cyan|シアン|水色"),
  (0x800080,"purple|紫|紫色"), (0xff00ff,"magenta|マゼンタ|赤紫|赤紫色"),
  (0xffc0cb,"pink|ピンク|ピンク色|桃色"), (0xa52a2a,"brown|茶|茶色"),
  (0xffe4e4,"lightred|薄赤|薄赤色"), (0xfff0db,"lightorange|薄橙|薄橙色|薄オレンジ"),
  (0xfff9c4,"lightyellow|薄黄|薄黄色"), (0xe5f3e5,"lightgreen|薄緑|薄緑色"),
  (0xe3f0ff,"lightblue|薄青|薄青色"), (0xf0e6fa,"lightpurple|薄紫|薄紫色"),
  (0xfce4ec,"lightpink|薄桃|薄桃色|薄ピンク")]

inductive Colour where
  | inheritColour
  | contrast
  | rgb (value : Nat)
  deriving DecidableEq, Repr

def digit (c : Char) : Option Nat :=
  if 48 ≤ c.toNat ∧ c.toNat ≤ 57 then some (c.toNat - 48)
  else if 97 ≤ c.toNat ∧ c.toNat ≤ 102 then some (c.toNat - 87) else none

def accumulate (n : Nat) (c : Char) : Option Nat := do return n*16 + (← digit c)

def hex (s : String) : Option Nat := do
  let xs := ((s.dropPrefix "0x").dropPrefix "#").toString.toList
  guard (xs.length == 6)
  xs.foldlM accumulate 0

theorem hex_limit (xs : List Char) (start result : Nat)
    (h : xs.foldlM accumulate start = some result) :
    result < (start + 1) * 16 ^ xs.length := by
  induction xs generalizing start with
  | nil => simp at h; simp [h]
  | cons c cs ih =>
    cases hd : digit c with
    | none => simp [List.foldlM, accumulate, hd] at h
    | some d =>
      have bound : d < 16 := by
        unfold digit at hd
        grind
      simp [List.foldlM, accumulate, hd] at h
      rw [List.length_cons, Nat.pow_succ', ← Nat.mul_assoc]
      exact Nat.lt_of_lt_of_le (ih _ h) (Nat.mul_le_mul_right _ (by omega))

theorem six_digits_fit_rgb (xs : List Char) (result : Nat) (size : xs.length = 6)
    (h : xs.foldlM accumulate 0 = some result) : result < 0x1000000 := by
  have bound := hex_limit xs 0 result h
  rw [size] at bound
  exact bound

def resolve (raw : String) : Colour :=
  let s := raw.trimAscii.toString.toLower
  if s.isEmpty || s.length > 32 then .inheritColour
  else if ["hicont","hi-contrast","highcontrast","high-contrast","高コントラスト"].contains s then .contrast
  else if let some x := hex s then .rgb x
  else match palette.find? (fun p => (p.2.splitOn "|").contains s) with
    | some (x, _) => .rgb x
    | none => .inheritColour

def channels (n : Nat) := [n / 65536, n / 256 % 256, n % 256]

theorem channels_roundtrip (n : Nat) :
    n / 65536 * 65536 + n / 256 % 256 * 256 + n % 256 = n := by omega

def contrastText (n : Nat) :=
  if n / 65536 * 299 + n / 256 % 256 * 587 + n % 256 * 114 ≥ 128000 then 0 else 0xffffff

theorem contrast_extreme (n : Nat) : contrastText n = 0 ∨ contrastText n = 0xffffff := by
  unfold contrastText
  split <;> simp

-- Explicit sizes use half-pixel inputs to exercise ties exactly. Apply each
-- correction immediately; two relative requests cannot be merged across a clamp.
inductive Size where
  | absolute (half : Nat)
  | relative (half : Int)
  | invalid (source : String)
  deriving Repr

structure Height where
  px : Nat
  specified : Bool := false
  absolute : Bool := false
  deriving Repr

def corrected (half : Int) : Nat := min 256 (max 6 ((half + 1).toNat / 2))

def applySize (h : Height) : Size → Height
  | .invalid _ | .absolute 0 => h
  | .absolute (n+1) => ⟨corrected (n+1 : Nat), true, true⟩
  | .relative d => ⟨corrected (2 * (h.px : Int) + d), true, h.absolute⟩

theorem corrected_bounds (half : Int) : 6 ≤ corrected half ∧ corrected half ≤ 256 := by
  unfold corrected
  omega

theorem explicit_bounds (h : Height) (xs : List Size)
    (ok : h.specified = true → 6 ≤ h.px ∧ h.px ≤ 256) :
    let r := xs.foldl applySize h
    r.specified = true → 6 ≤ r.px ∧ r.px ≤ 256 := by
  induction xs generalizing h with
  | nil => exact ok
  | cons x xs ih =>
    apply ih
    cases x with
    | invalid => exact ok
    | relative => exact fun _ => corrected_bounds _
    | absolute n =>
      cases n with
      | zero => exact ok
      | succ => exact fun _ => corrected_bounds _

def headingScale : Nat → Nat
  | 1 => 160 | 2 => 145 | 3 => 130 | 4 => 120 | 5 => 110 | _ => 100

def finish (h : Height) (level : Nat) :=
  if h.specified then h.px else h.px * headingScale level / 100

theorem explicit_beats_heading (h : Height) (level : Nat) (given : h.specified = true) :
    finish h level = h.px := by simp [finish, given]

-- A syntax projection is indexed by UTF-16 code unit. Name folding and
-- punctuation folding are independent. No operation is applied to data.
def alnum (c : Nat) : Bool :=
  (48 ≤ c && c ≤ 57) || (65 ≤ c && c ≤ 90) || (97 ≤ c && c ≤ 122)

def punctuation (c : Nat) :=
  if c = 0x3000 then 32
  else if 0xff01 ≤ c ∧ c ≤ 0xff5e ∧ !alnum (c-0xfee0) ∧ c-0xfee0 ≠ 36 then c-0xfee0 else c

def nameUnit (c : Nat) :=
  if 0xff01 ≤ c ∧ c ≤ 0xff5e ∧ alnum (c-0xfee0) then c-0xfee0 else c

inductive Role where | syntaxPart | name | data

def project : Role → List Nat → List Nat
  | .syntaxPart, xs => xs.map punctuation
  | .name, xs => xs.map (fun c => nameUnit (punctuation c))
  | .data, xs => xs

theorem offsets_preserved (role : Role) (xs : List Nat) :
    (project role xs).length = xs.length := by cases role <;> simp [project]

theorem value_preserved (left value right : List Nat) :
    ((project .name left ++ project .data value ++ project .syntaxPart right).drop left.length).take
      value.length = value := by
  rw [← offsets_preserved .name left, List.append_assoc, List.drop_left]
  exact List.take_left

theorem dollar_literal : punctuation 0xff04 = 0xff04 := by decide

theorem punctuation_stable (c : Nat) : punctuation (punctuation c) = punctuation c := by
  by_cases h : punctuation c = c
  · rw [h, h]
  have small : punctuation c < 128 := by
    unfold punctuation at *
    grind
  generalize punctuation c = d at small ⊢
  unfold punctuation
  grind

theorem name_stable (c : Nat) :
    nameUnit (punctuation (nameUnit (punctuation c))) = nameUnit (punctuation c) := by
  by_cases h : nameUnit (punctuation c) = punctuation c
  · rw [h, punctuation_stable, h]
  have small : nameUnit (punctuation c) < 128 := by
    generalize punctuation c = d at h ⊢
    unfold nameUnit at *
    grind
  generalize nameUnit (punctuation c) = d at small ⊢
  have p : punctuation d = d := by unfold punctuation; grind
  rw [p]
  unfold nameUnit
  grind

theorem project_twice (role : Role) (xs : List Nat) :
    project role (project role xs) = project role xs := by
  cases role with
  | data => rfl
  | syntaxPart => simp [project, List.map_map, Function.comp_def, punctuation_stable]
  | name => simp [project, List.map_map, Function.comp_def, name_stable]

-- A missing or unrecognized value leaves the current colour untouched.
-- The painter, reader and HTML renderer share this decision before applying
-- theme-specific colours or emitting CSS.
def overlay (outer : Colour) : Option String → Colour
  | none => outer
  | some value =>
    let c := resolve value
    if c = .inheritColour then outer else c

theorem known_overrides (outer : Colour) (s : String)
    (known : resolve s ≠ .inheritColour) : overlay outer (some s) = resolve s := by
  simp [overlay, known]

theorem unknown_inherits (outer : Colour) (s : String) (unknown : resolve s = .inheritColour) :
    overlay outer (some s) = outer := by simp [overlay, unknown]

theorem ignore_unknown_anywhere (outer : Colour) (before after : List (Option String))
    (s : String) (unknown : resolve s = .inheritColour) :
    (before ++ some s :: after).foldl overlay outer = (before ++ after).foldl overlay outer := by
  simp [List.foldl_append, unknown_inherits _ s unknown]

structure Layer where
  fg : Option String := none
  bg : Option String := none
  sizes : List Size := []
  link : Option String := none
  bold : Bool := false
  italic : Bool := false
  accent : Bool := false

structure Effective where
  fg : Colour := .inheritColour
  bg : Colour := .inheritColour
  height : Height := { px := 16 }
  link : String := ""
  bold : Bool := false
  italic : Bool := false
  accent : Bool := false

def enter (s : Effective) (p : Layer) : Effective :=
  { fg := overlay s.fg p.fg, bg := overlay s.bg p.bg
    height := p.sizes.foldl applySize s.height, link := p.link.getD s.link
    bold := s.bold || p.bold, italic := s.italic || p.italic, accent := s.accent || p.accent }

theorem flags_persist (s : Effective) (p : Layer) :
    (s.bold → (enter s p).bold) ∧ (s.italic → (enter s p).italic) := by simp [enter]; grind

theorem inner_link (s : Effective) (p : Layer) (id : String) :
    (enter s { p with link := some id }).link = id := rfl

theorem ordered_sizes (s : Effective) (first second : Layer) :
    (enter (enter s first) second).height =
      (first.sizes ++ second.sizes).foldl applySize s.height := by
  simp [enter, List.foldl_append]

theorem inherited (s : Effective) : enter s {} = s := by
  simp [enter, overlay]

-- Fixed test theme. System-selected highlight pairs are outside this model.
def pixels (s : Effective) : Nat × Nat :=
  let bg := match s.bg with
    | .rgb n => n
    | .contrast => contrastText (match s.fg with | .rgb n => n | _ => 0xffffff)
    | _ => 0xffffff
  let fg := match s.fg with
    | .rgb n => n
    | .contrast => contrastText bg
    | _ => if s.bg = .contrast then contrastText bg else 0x1e1e1e
  (if s.accent then 0x0053ad else fg, bg)

theorem accent_wins (s : Effective) (h : s.accent = true) : (pixels s).1 = 0x0053ad := by
  simp [pixels, h]

end PdfNote.Style
