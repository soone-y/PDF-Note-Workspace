/- PDF worker publication for a single document page and plane.
   Every new job has a fresh positive ticket. Deduplicating the same job
   issues no ticket. Results are immutable and keep their issuing ticket,
   even if delivered out of order or via the emergency failure slot.
   The bitmap and text planes have independent pending slots. -/
namespace PdfNote.AsyncRender

structure Cache where
  generation : Nat
  rotation : Nat
  issued : Nat
  pending : Nat                     -- zero means revoked or consumed
  pixels : Option Nat               -- identity of visible pixels
  failure : Option Nat              -- request owning the failure state
  deriving DecidableEq

structure Result where
  generation : Nat
  rotation : Nat
  ticket : Nat
  ok : Bool                         -- includes successful primary fallback

def issue (s : Cache) : Cache :=
  { s with issued := s.issued + 1, pending := s.issued + 1 }

def revoke (s : Cache) : Cache := { s with pending := 0 }
def evict (s : Cache) : Cache := { revoke s with pixels := none, failure := none }

/-- Generation changes may keep a preview on screen. An old generation
    must not publish new pixels or alter retry accounting. -/
def complete (s : Cache) (r : Result) (text : Bool) : Cache :=
  if r.generation ≠ s.generation ∨ r.ticket = 0 ∨ r.ticket ≠ s.pending then s
  else if r.rotation ≠ s.rotation then revoke s
  else if r.ok then { revoke s with pixels := some r.ticket, failure := none }
  else { revoke s with pixels := if text then none else s.pixels, failure := some r.ticket }

inductive Event
  | request
  | hit
  | discard
  | switchDoc (generation rotation : Nat)
  | finish (r : Result)

def applyEvent (text : Bool) (s : Cache) : Event → Cache
  | .request => issue s
  | .hit => revoke s
  | .discard => evict s
  | .switchDoc g rot => { evict s with generation := g, rotation := rot }
  | .finish r => complete s r text

def run (text : Bool) (s : Cache) (events : List Event) :=
  events.foldl (applyEvent text) s

/-- All earlier tickets are retired after replacement or eviction.
    The strict inequality on pending also allows zero as a sentinel. -/
def Retired (s : Cache) (id : Nat) : Prop :=
  id ≤ s.issued ∧ (s.pending = 0 ∨ id < s.pending)

theorem retired_step (s : Cache) (id : Nat) (h : Retired s id) (text : Bool) (e : Event) :
    Retired (applyEvent text s e) id := by
  cases e with
  | request => exact ⟨Nat.le.step h.1, Or.inr (Nat.lt_succ_of_le h.1)⟩
  | hit | discard | switchDoc => exact ⟨h.1, Or.inl rfl⟩
  | finish r =>
    simp only [applyEvent, complete]
    split
    · exact h
    · split
      · exact ⟨h.1, Or.inl rfl⟩
      · split <;> exact ⟨h.1, Or.inl rfl⟩

/-- Once retired, no interleaving of later requests, duplicate completions,
    evictions or document changes can make an old result eligible again. -/
theorem no_revival (s : Cache) (r : Result) (text : Bool) (events : List Event)
    (h : Retired s r.ticket) :
    complete (run text s events) r text = run text s events := by
  induction events generalizing s with
  | nil =>
    by_cases z : r.ticket = 0
    · simp [run,complete,z]
    · have ne : r.ticket ≠ s.pending := by
        rcases h.2 with hz|lt
        · exact hz.symm ▸ z
        · exact Nat.ne_of_lt lt
      simp [run,complete,ne]
  | cons e es ih => exact ih (applyEvent text s e) (retired_step s _ h text e)

theorem superseded (s : Cache) (r : Result) (text : Bool) (events : List Event)
    (old : r.ticket ≤ s.issued) :
    complete (run text (issue s) events) r text = run text (issue s) events :=
  no_revival _ _ _ _ ⟨Nat.le.step old,Or.inr (Nat.lt_succ_of_le old)⟩

theorem evicted (s : Cache) (r : Result) (text : Bool) (events : List Event)
    (old : r.ticket ≤ s.issued) :
    complete (run text (evict s) events) r text = run text (evict s) events :=
  no_revival _ _ _ _ ⟨old,Or.inl rfl⟩

theorem cache_hit (s : Cache) (r : Result) (text : Bool) :
    complete (revoke s) r text = revoke s := by
  by_cases h : r.ticket = 0 <;> simp [complete,revoke,h]

theorem old_generation (s : Cache) (r : Result) (text : Bool) (h : r.generation ≠ s.generation) :
    complete s r text = s := by simp [complete,h]

theorem wrong_rotation (s : Cache) (r : Result) (text : Bool) (h : r.rotation ≠ s.rotation) :
    (complete s r text).pixels = s.pixels ∧ (complete s r text).failure = s.failure := by
  unfold complete
  split
  · exact ⟨rfl,rfl⟩
  · simp [revoke]

/-- A current result is accepted exactly once. A bitmap failure retains
    the old preview. Neither success nor failure can be replayed. -/
theorem current (s : Cache) (ok text : Bool) :
    let r : Result := ⟨s.generation,s.rotation,s.issued+1,ok⟩
    let a := complete (issue s) r text
    a.pixels = (if ok then some r.ticket else if text then none else s.pixels) ∧
    a.failure = (if ok then none else some r.ticket) ∧
    a.pending = 0 ∧ complete a r text = a := by
  cases ok <;> simp [complete,issue,revoke]

/-- The old generation-only policy resurrected a discarded bitmap. -/
def oldApply (s : Cache) (r : Result) : Cache :=
  if s.generation = r.generation ∧ r.ok then { s with pixels := some r.ticket } else s

example : (oldApply (evict ⟨1,0,7,7,some 6,none⟩) ⟨1,0,7,true⟩).pixels = some 7 := by decide

end PdfNote.AsyncRender
