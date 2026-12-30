/- Which path spellings may reach a server: path_safety.h IsUncPathString.
   `dev` stands for "is a drive or a volume GUID"; it is the same test on both
   sides, so nothing here depends on how those names are spelled. -/
namespace PdfNote.NetworkPath

abbrev Part := List Char

def sep (c : Char) : Bool := c == '\\' || c == '/'

def split : List Char → List Part
  | [] => [[]]
  | c :: cs =>
    if sep c then [] :: split cs
    else match split cs with
      | [] => [[c]]
      | p :: ps => (c :: p) :: ps

/-- Only dots and spaces, and not empty. Covers ".", ".." and look-alikes. -/
def dotted (p : Part) : Bool := !p.isEmpty && p.all fun c => c == '.' || c == ' '

/-- What follows a prefix that leaves the plain drive namespace.
    `none`: no such prefix. `some none`: a server name follows.
    `some (some rest)`: a device namespace such as \\?\ , \\.\ or \??\ . -/
def prefixed : List Char → Option (Option (List Char))
  | a :: b :: c :: d :: rest =>
    if sep a && sep b then
      if (c == '?' || c == '.') && sep d then some (some rest) else some none
    else if sep a && b == '?' && c == '?' && sep d then some (some rest)
    else none
  | a :: b :: _ => if sep a && sep b then some none else none
  | _ => none

/-- C++: true means "treat as network". -/
def judge (dev : Part → Bool) (path : List Char) : Bool :=
  match prefixed path with
  | none => false
  | some none => true
  | some (some rest) => !dev ((split rest).headD []) || (split rest).any dotted

/-- Windows removes empty and "." parts, and ".." removes the part before it,
    even the drive of a device path. The stack holds the last part first. -/
def normalize : List Part → List Part → List Part
  | stack, [] => stack
  | stack, p :: ps =>
    if p = [] ∨ p = ['.'] then normalize stack ps
    else if p = ['.', '.'] then normalize stack.tail ps
    else normalize (p :: stack) ps

def rootOf (stack : List Part) : Part := stack.getLast?.getD []

/-- Local under both readings: taken literally, as \\?\ is by the kernel, and
    normalized, as \\.\ and //?/ are. -/
def staysLocal (dev : Part → Bool) (path : List Char) : Prop :=
  match prefixed path with
  | none => True
  | some none => False
  | some (some rest) =>
    dev ((split rest).headD []) = true ∧ dev (rootOf (normalize [] (split rest))) = true

theorem root_kept (ps stack : List Part) (nonempty : stack ≠ [])
    (clean : ps.any dotted = false) : rootOf (normalize stack ps) = rootOf stack := by
  induction ps generalizing stack with
  | nil => rfl
  | cons p ps ih =>
    simp only [List.any_cons, Bool.or_eq_false_iff] at clean
    unfold normalize
    split
    · exact ih stack nonempty clean.2
    · split
      · rename_i up
        exact absurd clean.1 (by simp [up, dotted])
      · rw [ih _ (by simp) clean.2]
        cases stack with
        | nil => exact absurd rfl nonempty
        | cons s ss => simp [rootOf, List.getLast?_cons_cons]

/-- Every path the C++ check lets through stays on this machine. -/
theorem accepted_local (dev : Part → Bool) (path : List Char)
    (devEmpty : dev [] = false) (ok : judge dev path = false) : staysLocal dev path := by
  unfold judge at ok
  unfold staysLocal
  split at ok
  · trivial
  · cases ok
  · rename_i rest e
    simp only [Bool.or_eq_false_iff, Bool.not_eq_false'] at ok
    refine ⟨ok.1, ?_⟩
    cases h : split rest with
    | nil => simp [h, devEmpty] at ok
    | cons p ps =>
      rw [h] at ok
      simp only [List.headD_cons, List.any_cons, Bool.or_eq_false_iff] at ok
      have pne : p ≠ [] := by intro z; simp [z, devEmpty] at ok
      have p1 : p ≠ ['.'] := by intro z; simp [z, dotted] at ok
      have p2 : p ≠ ['.', '.'] := by intro z; simp [z, dotted] at ok
      have step : normalize [] (p :: ps) = normalize [p] ps := by
        simp [normalize, pne, p1, p2]
      rw [step, root_kept ps [p] (by simp) ok.2.2]
      simpa [rootOf] using ok.1

/-- Either kind of separator, in any mix, is refused before a server name. -/
theorem server_refused (dev : Part → Bool) (a b c : Char) (rest : List Char)
    (ha : sep a) (hb : sep b) (hc : c ≠ '?' ∧ c ≠ '.') :
    judge dev (a :: b :: c :: rest) = true := by
  cases rest <;> simp [judge, prefixed, ha, hb, hc.1, hc.2]

/- The earlier check compared fixed backslash prefixes. -/
def oldJudge (path : List Char) : Bool :=
  "\\\\".toList.isPrefixOf path &&
    ("\\\\?\\UNC\\".toList.isPrefixOf path || "\\\\?\\unc\\".toList.isPrefixOf path ||
      !("\\\\?\\".toList.isPrefixOf path || "\\\\.\\".toList.isPrefixOf path))

def drive (p : Part) : Bool := match p with
  | [c, ':'] => c.isAlpha
  | _ => false

def missed (s : String) : Bool := !oldJudge s.toList && judge drive s.toList

example : missed "//server/share" := by decide
example : missed "\\/server\\share" := by decide
example : missed "\\\\?\\Unc\\server\\share" := by decide
example : missed "\\\\.\\UNC\\server\\share" := by decide
example : missed "\\\\.\\C:\\..\\UNC\\server\\share" := by decide
example : rootOf (normalize [] (split "C:\\..\\UNC\\server".toList)) = "UNC".toList := by decide
example : judge drive "\\\\?\\C:\\notes\\a.pdf".toList = false := by decide
example : judge drive "C:/notes/a.pdf".toList = false := by decide

/- Joining first hides the server: MinGW std::filesystem keeps the drive of the
   base folder and appends a path that starts with a separator. -/
def joined (base : List Char) (path : List Char) : List Char := base.take 2 ++ path

theorem join_hides (dev : Part → Bool) (c a : Char) (base rest : List Char)
    (letter : sep c = false) : judge dev (joined (c :: ':' :: base) (a :: rest)) = false := by
  cases rest <;> simp [judge, joined, prefixed, letter]

example : judge drive "//server/share".toList = true ∧
    judge drive (joined "D:\\app".toList "//server/share".toList) = false := by decide

end PdfNote.NetworkPath
