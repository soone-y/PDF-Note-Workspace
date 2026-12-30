/- Arithmetic of src/readonly_viewer/file_range.h after input clamping.
   Products in the specification use unbounded naturals. The implementation
   splits the product before multiplication to fit in uintmax_t. -/
namespace PdfNote.FileRange

def offsetAt (size part : Nat) : Nat :=
  size / 1000 * part + size % 1000 * part / 1000

def threshold (size part : Nat) : Nat :=
  offsetAt size part + if size % 1000 * part % 1000 = 0 then 0 else 1

private theorem splitProduct (size part : Nat) :
    size * part = 1000 * (size / 1000 * part) + size % 1000 * part := by
  rw [← Nat.mul_assoc, ← Nat.add_mul, Nat.div_add_mod]

theorem offset_exact (size part : Nat) : offsetAt size part = size * part / 1000 := by
  rw [splitProduct size part, Nat.mul_add_div (by decide : 1000 > 0)]
  rfl

private theorem threshold_le (size part pos : Nat) :
    threshold size part ≤ pos ↔ size * part ≤ pos * 1000 := by
  have rem : size * part % 1000 = size % 1000 * part % 1000 := by
    rw [splitProduct size part, Nat.mul_add_mod]
  unfold threshold
  rw [offset_exact, ← rem]
  split <;> omega

/-- The products and sums used for offsets and thresholds fit in 64 bits. -/
theorem no_overflow (size part : Nat) (hs : size < 2^64) (hp : part ≤ 1000) :
    size / 1000 * part < 2^64 ∧ size % 1000 * part < 2^64 ∧
    offsetAt size part ≤ size ∧ threshold size part ≤ size := by
  have t := (threshold_le size part size).mpr (Nat.mul_le_mul_left size hp)
  have r := Nat.mul_le_mul (show size % 1000 ≤ 999 by omega) hp
  unfold threshold offsetAt at *
  omega

/-- One iteration per unit of fuel. The width invariant below shows that
    the zero-fuel case is reached only with a singleton search interval. -/
def search (size pos : Nat) : Nat → Nat → Nat → Nat
  | 0, lo, _ => lo
  | fuel + 1, lo, hi =>
    if lo < hi then
      let mid := (lo + hi + 1) / 2
      if threshold size mid ≤ pos then search size pos fuel mid hi
      else search size pos fuel lo (mid - 1)
    else lo

private theorem search_exact (size pos : Nat) (positive : 0 < size)
    (fuel lo hi : Nat) (width : hi - lo < 2^fuel)
    (lower : lo ≤ pos * 1000 / size) (upper : pos * 1000 / size ≤ hi) :
    search size pos fuel lo hi = pos * 1000 / size := by
  induction fuel generalizing lo hi with
  | zero =>
    simp only [search, Nat.pow_zero] at *
    omega
  | succ fuel ih =>
    rw [Nat.pow_succ] at width
    simp only [search]
    split
    · have cut : threshold size ((lo + hi + 1) / 2) ≤ pos ↔
          (lo + hi + 1) / 2 ≤ pos * 1000 / size := by
        rw [threshold_le, Nat.mul_comm size, Nat.le_div_iff_mul_le positive]
      split <;> apply ih <;> omega
    · omega

def positionOf (size offset : Nat) : Nat :=
  if size = 0 then 0 else search size (min offset size) 10 0 1000

theorem position_exact (size offset : Nat) :
    positionOf size offset = min offset size * 1000 / size := by
  unfold positionOf
  split
  · subst size
    simp
  · apply search_exact
    · omega
    · decide
    · exact Nat.zero_le _
    · exact Nat.div_le_of_le_mul (Nat.mul_le_mul_right 1000 (Nat.min_le_right offset size))

end PdfNote.FileRange
