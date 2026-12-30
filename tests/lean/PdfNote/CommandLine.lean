/- windows_command_line.h QuoteWindowsCommandLineArg against the documented
   CommandLineToArgvW rules for a quoted argument. -/
namespace PdfNote.CommandLine

def slashes (n : Nat) : List Char := List.replicate n '\\'

/-- C++ loop, with the count of backslashes not yet written. -/
def body : Nat → List Char → List Char
  | n, [] => slashes (n * 2) ++ ['"']
  | n, c :: cs =>
    if c = '\\' then body (n + 1) cs
    else if c = '"' then slashes (n * 2 + 1) ++ '"' :: body 0 cs
    else slashes n ++ c :: body 0 cs

/-- Reads after the opening quote. Returns the argument and what follows it. -/
def scan (n : Nat) (acc : List Char) : List Char → List Char × List Char
  | [] => (acc ++ slashes n, [])
  | c :: cs =>
    if c = '\\' then scan (n + 1) acc cs
    else if c = '"' then
      if n % 2 = 1 then scan 0 (acc ++ slashes (n / 2) ++ ['"']) cs
      else match cs with
        | '"' :: ds => scan 0 (acc ++ slashes (n / 2) ++ ['"']) ds
        | _ => (acc ++ slashes (n / 2), cs)
    else scan 0 (acc ++ slashes n ++ [c]) cs

theorem scan_slashes (m n : Nat) (acc cs : List Char) :
    scan n acc (slashes m ++ cs) = scan (n + m) acc cs := by
  induction m generalizing n with
  | zero => simp [slashes]
  | succ m ih =>
    have : slashes (m + 1) ++ cs = '\\' :: (slashes m ++ cs) := by simp [slashes, List.replicate_succ]
    rw [this, scan.eq_def]
    simp only [↓reduceIte]
    rw [ih, Nat.add_right_comm, Nat.add_assoc]

/-- The argument comes back unchanged and the rest is not consumed. -/
theorem round_trip (arg : List Char) (n : Nat) (acc rest : List Char)
    (next : rest.head? ≠ some '"') :
    scan 0 acc (body n arg ++ rest) = (acc ++ slashes n ++ arg, rest) := by
  induction arg generalizing n acc with
  | nil =>
    simp only [body, List.append_assoc]
    rw [scan_slashes]
    cases rest with
    | nil => simp [scan]
    | cons c cs =>
      have : c ≠ '"' := by simpa using next
      simp [scan, this]
  | cons c cs ih =>
    unfold body
    split
    · rename_i h
      rw [ih]
      simp [slashes, List.replicate_succ', h]
    · split
      · rename_i h
        have odd : (0 + (n * 2 + 1)) % 2 = 1 := by omega
        have half : (0 + (n * 2 + 1)) / 2 = n := by omega
        rw [List.append_assoc, scan_slashes, List.cons_append, scan.eq_def]
        simp only [odd, half, ↓reduceIte, show ('"' : Char) ≠ '\\' by decide]
        rw [ih]
        simp [slashes, h]
      · rename_i h1 h2
        rw [List.append_assoc, scan_slashes, List.cons_append, scan.eq_def]
        simp only [h1, h2, ↓reduceIte]
        rw [ih]
        simp [slashes]

def line : List (List Char) → List Char
  | [] => []
  | [a] => '"' :: body 0 a
  | a :: b :: more => '"' :: (body 0 a ++ ' ' :: line (b :: more))

/-- How a line of quoted arguments is divided. -/
inductive Reads : List Char → List (List Char) → Prop where
  | none : Reads [] []
  | last {cs a} : scan 0 [] cs = (a, []) → Reads ('"' :: cs) [a]
  | more {cs a rest others} : scan 0 [] cs = (a, ' ' :: rest) → Reads rest others →
      Reads ('"' :: cs) (a :: others)

/-- No value can end its argument early or add another option. -/
theorem no_injection (args : List (List Char)) : Reads (line args) args := by
  match args with
  | [] => exact .none
  | [a] =>
    apply Reads.last
    simpa [slashes] using round_trip a 0 [] [] (by simp)
  | a :: b :: more =>
    apply Reads.more (rest := line (b :: more))
    · simpa [slashes] using round_trip a 0 [] (' ' :: line (b :: more)) (by simp)
    · exact no_injection (b :: more)

/- Plain quotes break on a value that ends with a backslash. -/
example : scan 0 [] "C:\\\" --other".toList ≠ ("C:\\".toList, " --other".toList) := by decide

end PdfNote.CommandLine
