/- Integer model after page origin rounding. RECT uses half-open bounds.
   FrameSolidRect offsets the centerline by 2 and uses a 3-pixel pen. -/
namespace PdfNote.PagePaint

def contains (lo hi x : Int) : Prop := lo ≤ x ∧ x < hi

def touches (lo hi a b : Int) : Prop := lo < b ∧ a < hi

/-- Coordinates accepted by Make have space for all four margin pixels. -/
theorem safe_edges (origin size : Int) (low : -2147483648 + 4 ≤ origin)
    (pos : 0 < size) (high : origin + size ≤ 2147483647 - 4) (pad : Int)
    (hp : 0 ≤ pad ∧ pad ≤ 4) :
    -2147483648 ≤ origin - pad ∧ origin - pad < origin + size + pad ∧
    origin + size + pad ≤ 2147483647 := by omega

/-- Any dirty pixel in the conservative stroke envelope survives the cull.
    Apply to both axes, including negative (scrolled) page origins. -/
theorem frame_visible (l t r b x y a c u v : Int)
    (px : contains (l - 4) (r + 4) x) (py : contains (t - 4) (b + 4) y)
    (dx : contains a u x) (dy : contains c v y) :
    touches (l - 4) (r + 4) a u ∧ touches (t - 4) (b + 4) c v := by
  unfold contains at *
  unfold touches
  omega

example : contains (10 - 4) (30 + 4) 8 ∧ ¬ touches 10 30 8 9 := by
  unfold contains touches
  omega

/-- Exact coordinates in any fixed unit. Euclidean mod 4 is the result of
    the double remainder in page_rotation::Normalize, including negatives. -/
def rotate (w h x y turn : Int) : Int × Int :=
  if turn % 4 = 1 then (y,w-x)
  else if turn % 4 = 2 then (w-x,h-y)
  else if turn % 4 = 3 then (h-y,x)
  else (x,y)

theorem inverse_turn (turn : Int) :
    -3 ≤ -(turn % 4) ∧ -(turn % 4) ≤ 0 ∧ -(turn % 4) % 4 = (-turn) % 4 := by
  omega

theorem round_trip (w h x y turn : Int) :
    let p := rotate w h x y turn
    let odd := turn % 4 % 2 = 1
    rotate (if odd then h else w) (if odd then w else h) p.1 p.2 (-(turn % 4)) = (x,y) := by
  have cases4 : turn % 4 = 0 ∨ turn % 4 = 1 ∨ turn % 4 = 2 ∨ turn % 4 = 3 := by omega
  rcases cases4 with e|e|e|e <;> simp [rotate,e] <;> omega

end PdfNote.PagePaint
