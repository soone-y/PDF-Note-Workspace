import PdfNote.StoreProtocol

namespace PdfNote.Store

variable {C : Type} [DecidableEq C]

/-- An attempt starts with the mutex free or already held by this thread.
    Nested calls keep ownership. The caller releases after the last step.
    A rejected attempt performs no writes. -/
def attempt (owner : Option Nat) (tid : Nat) (L : Name → Bool)
    (expected : Rec C) (n : Nat) (b : C) (d : Dir C) (k : Nat) : Dir C :=
  if (owner = none ∨ owner = some tid) ∧ candidateRecord L d = .ok (some expected)
  then step n b expected d k else d

/-- No competing thread can change any intermediate state, even if it
    guessed the current record and the writer has only written the mirror. -/
theorem busy (a t : Nat) (ne : a ≠ t) (L : Name → Bool) (d : Dir C)
    (r : Rec C) (n : Nat) (b : C) (k : Nat) :
    attempt (some a) t L r n b d k = d := by
  simp [attempt,ne]

/-- A snapshot from before a completed publication cannot overwrite it.
    The second reader may see neither, either, or both record files. -/
theorem stale_blocked (L : Name → Bool) (d : Dir C) (r : Rec C) (n : Nat) (b : C)
    (f : Fresh d n) (changed : (n,b) ≠ r) (i : Nat) (hi : 5 ≤ i)
    (t m : Nat) (c : C) (k : Nat) :
    let published := step n b r d i
    attempt none t L r m c published k = published := by
  have h := after_commit n b d r f i hi
  rcases record_sound L _ _ h with e|e <;> simp [attempt,e,changed]

/-- External operations may replace or delete any content files. They may
    remove either or both selectors, but cannot substitute another one,
    or re-create a pending name that would revive an obsolete backup. -/
structure Disturbance (d e : Dir C) : Prop where
  head : e.head = d.head ∨ e.head = none
  backup : e.backup = d.backup ∨ e.backup = none
  guard : ∀ i r, e.backup = some (some i,r) → i ∈ e.pendings → i ∈ d.pendings

omit [DecidableEq C] in
theorem external_record (L : Name → Bool) (d e : Dir C) (r : Rec C)
    (h : Committed d r) (x : Disturbance d e) (remaining : e.head = none → e.backup ≠ none) :
    candidateRecord L e = .stop ∨ candidateRecord L e = .ok (some r) := by
  have safe : e.backup ≠ none →
      backupRecord L e = .stop ∨ backupRecord L e = .ok (some r) := by
    intro present
    have same := x.backup.resolve_right present
    rcases h.backup with hb|hb|⟨i,hb⟩|⟨i,q,hb,absent⟩
    · exact False.elim (present (same.trans hb))
    · cases l : L .backup <;> simp [backupRecord,same.trans hb,l]
    · by_cases p : i ∈ e.pendings <;> cases l : L .backup <;>
        simp [backupRecord,same.trans hb,l,p]
    · have missing : i ∉ e.pendings := fun p => absent (x.guard i q (same.trans hb) p)
      cases l : L .backup <;> simp [backupRecord,same.trans hb,missing,l]
  rcases x.head with hh|hh
  · rw [h.head] at hh
    cases l : L .head
    · simp [candidateRecord,hh,l]
    · by_cases hb : e.backup = none
      · simp [candidateRecord,hh,l,hb]
      · have present : e.backup.isSome = true := Option.isSome_iff_ne_none.mpr hb
        simpa [candidateRecord,hh,l,present] using safe hb
  · simpa [candidateRecord,hh] using safe (remaining hh)

/-- Presence of candidate.required prevents fallback to legacy when
    both selectors disappear. -/
def guardedLoad (L : Name → Bool) (d : Dir C) : R C :=
  if d.head = none ∧ d.backup = none then .stop else load L d

/-- External damage can make the latest content unavailable. It must not
    silently select another version, at any interruption point. -/
theorem external_crash (L : Name → Bool) (d e : Dir C) (r : Rec C)
    (h : Committed d r) (n : Nat) (b : C) (f : Fresh d n) (k : Nat)
    (x : Disturbance (step n b r d k) e) :
    guardedLoad L e = .stop ∨ guardedLoad L e = .ok (if k < 5 then r.2 else b) := by
  let target := if k < 5 then r else (n,b)
  have hc : Committed (step n b r d k) target := by
    unfold target
    split
    · exact before_commit n b d r h f k (by assumption)
    · exact after_commit n b d r f k (by omega)
  unfold guardedLoad
  split
  · exact Or.inl rfl
  rename_i keep
  rcases external_record L _ _ _ hc x (fun a b => keep ⟨a,b⟩) with hr|hr
  · simp [load,hr]
  · simp only [load,hr,findCommitted]
    split
    · right
      by_cases hk : k < 5 <;> simp [target,hk]
    · exact Or.inl rfl

/-- Even if external damage intervenes between releasing the mutex and
    reacquiring it, no stale editor can publish over a different record.
    Absence of both selectors also fails the expected-record check. -/
theorem damaged_stale_blocked (L : Name → Bool) (d e : Dir C) (r : Rec C)
    (n : Nat) (b : C) (f : Fresh d n) (changed : (n,b) ≠ r) (i : Nat) (hi : 5 ≤ i)
    (x : Disturbance (step n b r d i) e) (t m : Nat) (c : C) (k : Nat) :
    attempt none t L r m c e k = e := by
  by_cases lost : e.head = none ∧ e.backup = none
  · simp [attempt,candidateRecord,backupRecord,lost.1,lost.2]
  have h := after_commit n b d r f i hi
  rcases external_record L _ _ _ h x (fun a z => lost ⟨a,z⟩) with eq|eq <;>
    simp [attempt,eq,changed]

/-- One serialized operation, including rejection or interruption, preserves
    the invariant required by the next one. -/
theorem attempt_preserves (owner : Option Nat) (t : Nat) (L : Name → Bool)
    (expected r : Rec C) (n : Nat) (b : C) (d : Dir C) (k : Nat)
    (h : Committed d r) (f : Fresh d n) :
    let result := attempt owner t L expected n b d k
    Committed result r ∨ Committed result (n,b) := by
  simp only [attempt]
  split
  · rename_i allowed
    rcases record_sound L d r h with hr|hr
    · simp [hr] at allowed
    · have eq : r = expected := by simpa [hr] using allowed.2
      subst expected
      exact repeatable n b d r h f k
  · exact Or.inl h

/-- A schedule can insert competing attempts between any two disk writes.
    The owner advances by one step at a time. A contender presents its own
    snapshot, read failures, data and requested publication length. -/
inductive Event (C : Type) where
  | advance
  | compete (tid : Nat) (read : Name → Bool) (snapshot : Rec C)
      (number : Nat) (value : C) (length : Nat)

def separate (owner : Nat) : Event C → Prop
  | .advance => True
  | .compete tid _ _ _ _ _ => owner ≠ tid

def progress : List (Event C) → Nat
  | [] => 0
  | .advance :: rest => 1 + progress rest
  | .compete .. :: rest => progress rest

def schedule (owner n : Nat) (b : C) (r : Rec C) (start : Dir C)
    (i : Nat) (current : Dir C) : List (Event C) → Dir C
  | [] => current
  | .advance :: rest =>
      schedule owner n b r start (i+1) (step n b r start (i+1)) rest
  | .compete t read snapshot m c k :: rest =>
      schedule owner n b r start i (attempt (some owner) t read snapshot m c current k) rest

theorem interleaving (owner n : Nat) (b : C) (r : Rec C) (d : Dir C)
    (events : List (Event C)) (others : ∀ ev ∈ events, separate owner ev) (i : Nat) :
    schedule owner n b r d i (step n b r d i) events = step n b r d (i + progress events) := by
  induction events generalizing i with
  | nil => rfl
  | cons ev rest ih =>
    have tail : ∀ e ∈ rest, separate owner e :=
      fun e he => others e (List.mem_cons_of_mem _ he)
    cases ev with
    | advance => simp only [schedule,progress,ih tail,Nat.add_assoc]
    | compete t read snapshot m c k =>
      have ne : owner ≠ t := others (.compete t read snapshot m c k) (by simp)
      simp only [schedule,progress,busy owner t ne,ih tail]

/-- An arbitrary schedule followed by process death and external changes
    has the same safety bound as one interrupted writer. -/
theorem concurrent_external (owner n : Nat) (b : C) (r : Rec C) (d e : Dir C)
    (h : Committed d r) (f : Fresh d n)
    (events : List (Event C)) (others : ∀ ev ∈ events, separate owner ev)
    (x : Disturbance (schedule owner n b r d 0 d events) e) (L : Name → Bool) :
    guardedLoad L e = .stop ∨ guardedLoad L e = .ok (if progress events < 5 then r.2 else b) := by
  have eq : schedule owner n b r d 0 d events = step n b r d (progress events) := by
    have hz := interleaving owner n b r d events others 0
    rw [Nat.zero_add] at hz
    exact hz
  rw [eq] at x
  exact external_crash L d e r h n b f _ x

/-- Without snapshot checking a late writer can publish using a stale base. -/
example : load (fun _ => false)
    (step 3 "late" (1,"base") (step 2 "first" (1,"base")
      ⟨some (1,"base"),none,some "base",[(1,"base")],[],[]⟩ 6) 6) =
    .ok "late" := by decide

/-- Losing both selectors makes an uncommitted mirror indistinguishable
    from a legacy edit if the pending marker is removed as well. -/
example : load (fun _ => false)
    { s4 2 "draft" (1,"base") ⟨some (1,"base"),none,some "base",[(1,"base")],[],[]⟩
      with head := none, backup := none, pendings := [] } = .ok "draft" := by decide

/-- Restoring a removed pending marker can make a stale backup eligible
    again. This is why Disturbance.guard is needed even for a marked store. -/
example : guardedLoad (fun _ => false) { stale with head := none, pendings := [7] } =
    .ok "old" := by decide

end PdfNote.Store
