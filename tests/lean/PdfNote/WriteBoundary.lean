/- workspace_write_boundary.h NoReparseBelowRoot. Paths are folder names from
   the drive root. File system state is fixed between the check and the write. -/
namespace PdfNote.WriteBoundary

abbrev Path := List String

inductive Entry where
  | plain
  | missing
  | unreadable
  | reparse (target : Path)

abbrev Disk := Path → Entry

def lexical : Path → Path → Path
  | done, [] => done
  | done, "." :: rest => lexical done rest
  | done, ".." :: rest => lexical done.dropLast rest
  | done, name :: rest => lexical (done ++ [name]) rest

def check (disk : Disk) : Path → Path → Bool
  | _, [] => true
  | cur, name :: rest => match disk (cur ++ [name]) with
    | .plain => check disk (cur ++ [name]) rest
    | .missing => true
    | _ => false

/-- The folder a write really reaches when each reparse point is followed. -/
def follow (disk : Disk) : Path → Path → Path
  | cur, [] => cur
  | cur, name :: rest => match disk (cur ++ [name]) with
    | .reparse target => follow disk target rest
    | _ => follow disk (cur ++ [name]) rest

/-- Nothing exists below something that does not exist. -/
def Sane (disk : Disk) : Prop :=
  ∀ p name, disk p = .missing → disk (p ++ [name]) = .missing

theorem follow_missing (disk : Disk) (sane : Sane disk) (rest cur : Path)
    (gone : disk cur = .missing) : follow disk cur rest = cur ++ rest := by
  induction rest generalizing cur with
  | nil => simp [follow]
  | cons name rest ih =>
    have next := sane cur name gone
    simp [follow, next, ih _ next]

/-- An accepted write lands at the written path, below the starting folder. -/
theorem accepted_inside (disk : Disk) (sane : Sane disk) (rest cur : Path)
    (ok : check disk cur rest = true) : follow disk cur rest = cur ++ rest := by
  induction rest generalizing cur with
  | nil => simp [follow]
  | cons name rest ih =>
    unfold check at ok
    unfold follow
    split at ok
    · rename_i h; simp [h, ih _ ok]
    · rename_i h; simp [h, follow_missing disk sane rest _ h]
    · cases ok

def below (root path : Path) : Option Path :=
  if root.isPrefixOf path && root.length < path.length then some (path.drop root.length) else none

/-- The whole C++ decision, after resolving "." and "..". -/
def allows (disk : Disk) (root target : Path) : Bool :=
  match below root (lexical [] target) with
  | none => true
  | some rest => check disk root rest

theorem allowed_write (disk : Disk) (sane : Sane disk) (root target rest : Path)
    (inside : below root (lexical [] target) = some rest)
    (ok : allows disk root target = true) :
    follow disk root rest = lexical [] target ∧ root <+: follow disk root rest := by
  simp only [allows, inside] at ok
  have place := accepted_inside disk sane rest root ok
  unfold below at inside
  split at inside
  · rename_i h
    simp only [Bool.and_eq_true, List.isPrefixOf_iff_prefix] at h
    obtain ⟨⟨tail, eq⟩, _⟩ := h
    cases inside
    rw [place]
    exact ⟨by rw [← eq]; simp, List.prefix_append _ _⟩
  · cases inside

/-- IsBelowChosenRoot: folders the app creates on its own. -/
def mayCreate (disk : Disk) (roots : List Path) (target : Path) : Bool :=
  roots.any fun root => match below root (lexical [] target) with
    | none => false
    | some rest => check disk root rest

/-- Whatever classesDir says, a created folder is inside a chosen root. -/
theorem created_inside (disk : Disk) (sane : Sane disk) (roots : List Path)
    (target : Path) (ok : mayCreate disk roots target = true) :
    ∃ root ∈ roots, ∃ rest, follow disk root rest = lexical [] target ∧
      root <+: follow disk root rest := by
  simp only [mayCreate, List.any_eq_true] at ok
  obtain ⟨root, mem, h⟩ := ok
  cases inside : below root (lexical [] target) with
  | none => simp [inside] at h
  | some rest =>
    simp only [inside] at h
    exact ⟨root, mem, rest, allowed_write disk sane root target rest inside
      (by simp only [allows, inside]; exact h)⟩

/- Skipping paths with ".." as "not comparable" let this one through. -/
def planted : Disk := fun p =>
  if p = ["ws", "link"] then .reparse ["outside"]
  else if p = ["ws"] ∨ p = ["ws", "a"] then .plain
  else .missing

example : follow planted ["ws"] ["link", "f"] = ["outside", "f"] := by decide
example : allows planted ["ws"] ["ws", "a", "..", "link", "f"] = false := by decide
example : allows planted ["ws"] ["ws", ".", "a", "f"] = true := by decide

example : mayCreate planted [["ws"], ["ext"]] ["ws", "..", "x", "new"] = false := by decide
example : mayCreate planted [["ws"], ["ext"]] ["ext", "new"] = true := by decide

end PdfNote.WriteBoundary
