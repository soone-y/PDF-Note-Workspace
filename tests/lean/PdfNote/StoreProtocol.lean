/- Model of recovery_store in src/file_output/file_output_stage_recovery.cppinc:
   CandidateRecord, LoadCandidate and PublishCandidate(updateMirror = true).

   Assume each write in PublishCandidate is atomic (AtomicWriteVerified or a
   same-directory MoveFileExW), so a crash leaves the directory after some
   prefix of the steps. Any present file may be unreadable when recovery runs
   (lock, sharing violation, damage): `L` chooses which. A digest identifies
   its content (collision-free hash), so a record stores the content itself. -/
namespace PdfNote.Store

/-- `candidate_<id>.bin` and the digest of its bytes. -/
abbrev Rec (C : Type) := Nat × C

structure Dir (C : Type) where
  head : Option (Rec C)                     -- candidate.head
  backup : Option (Option Nat × Rec C)      -- candidate.confirmed: pending, record
  mirror : Option C                         -- candidate.bin
  versions : List (Nat × C)                 -- candidate_<id>.bin
  pendings : List Nat                       -- pending_<id>.tmp
  pins : List Nat                           -- pin_<id>.tmp

inductive Name
  | head | backup | mirror | version (id : Nat)

/-- A read result. `stop` is a thrown exception: automatic recovery stops. -/
inductive R (β : Type) where
  | stop
  | ok (value : β)
  deriving DecidableEq

variable {C : Type} [DecidableEq C]

/-- The guarded backup branch of CandidateRecord. -/
def backupRecord (L : Name → Bool) (d : Dir C) : R (Option (Rec C)) :=
  match d.backup with
  | none => .ok none
  | some (pending, r) =>
    if L .backup then .stop else
    match pending with
    | none => .ok (some r)
    | some m => if m ∈ d.pendings then .ok (some r) else .stop

def candidateRecord (L : Name → Bool) (d : Dir C) : R (Option (Rec C)) :=
  match d.head with
  | some r => if L .head then (if d.backup.isSome then backupRecord L d else .stop) else .ok (some r)
  | none => backupRecord L d

/-- RejectForeignMirror compares a readable mirror to readable versions.
    An unmatched mirror is ignored. A matching transaction explains a
    speculative mirror, even if other versions have the same content. -/
def mirrorOK (L : Name → Bool) (d : Dir C) (c : C) : Bool :=
  match d.mirror with
  | none => true
  | some m =>
    let copies := d.versions.filter fun v => v.2 == m && !L (.version v.1)
    L .mirror || m == c || copies.isEmpty ||
      copies.any (fun v => d.pendings.contains v.1 || d.pins.contains v.1)

/-- A mirror produced solely by this protocol matches the current record
    or a version whose transaction is still pending. -/
def OwnMirror (d : Dir C) (c : C) : Prop :=
  d.mirror = none ∨ d.mirror = some c ∨
  ∃ n m, d.mirror = some m ∧ (n,m) ∈ d.versions ∧ n ∈ d.pendings

theorem own_ok (d : Dir C) (c : C) (h : OwnMirror d c) :
    mirrorOK (fun _ => false) d c = true := by
  rcases h with e | e | ⟨n,m,e,v,p⟩
  · simp [mirrorOK, e]
  · simp [mirrorOK, e]
  · simp [mirrorOK, e]
    exact Or.inr ⟨n,m,v,rfl,Or.inl p⟩

/-- The head version, the mirror, then any sibling whose digest matches. -/
def findCommitted (L : Name → Bool) (d : Dir C) (r : Rec C) : R C :=
  if (d.versions.any (fun v => v.2 == r.2 && !L (.version v.1)) || (d.mirror == some r.2 && !L .mirror)) &&
      mirrorOK L d r.2
  then .ok r.2 else .stop

/-- Without any record, LoadCandidate refuses pending files and then reads
    the legacy mirror, or requires all non-pin versions to agree. -/
def legacy (L : Name → Bool) (d : Dir C) : R C :=
  if !d.pendings.isEmpty then .stop else
  match d.mirror with
  | some c => if L .mirror then fallback else .ok c
  | none => fallback
where
  fallback : R C :=
    let eligible := d.versions.filter fun v => !d.pins.contains v.1
    match eligible with
    | [] => .stop
    | v :: rest =>
      if eligible.any (fun w => L (.version w.1)) then .stop
      else if rest.all (fun w => w.2 == v.2) then .ok v.2 else .stop

/-- An interrupted migration leaves a pin. Its own version must not
    influence the agreement check, even if it is damaged or unreadable. -/
theorem ignore_pin (L : Name → Bool) (d : Dir C) (n : Nat) (b : C)
    (fresh : ∀ v ∈ d.versions, v.1 ≠ n) :
    legacy L { d with versions := (n,b) :: d.versions, pins := n :: d.pins } =
      legacy L d := by
  have same : ((n,b) :: d.versions).filter (fun v => !(n :: d.pins).contains v.1) =
      d.versions.filter (fun v => !d.pins.contains v.1) := by
    rw [List.filter_cons_of_neg (by simp)]
    apply List.filter_congr
    intro v hv
    simp [fresh v hv]
  simp only [legacy, legacy.fallback, same]

def load (L : Name → Bool) (d : Dir C) : R C :=
  match candidateRecord L d with
  | .stop => .stop
  | .ok (some r) => findCommitted L d r
  | .ok none => legacy L d

/-! ### PublishCandidate(updateMirror = true) with a fresh suffix `n` -/

/-- Atomic steps in program order. `r0` is the prior record that
    CandidateRecord returned before BackupHead (see `record_sound`). -/
def s1 (n : Nat) (b : C) (d : Dir C) : Dir C := { d with versions := (n, b) :: d.versions }  -- Write(version)
def s2 (n : Nat) (b : C) (d : Dir C) : Dir C := { s1 n b d with pendings := n :: d.pendings }  -- Write(pending)
def s3 (n : Nat) (b : C) (r0 : Rec C) (d : Dir C) : Dir C :=
  { s2 n b d with backup := some (some n, r0) }                                               -- BackupHead(prior, suffix)
def s4 (n : Nat) (b : C) (r0 : Rec C) (d : Dir C) : Dir C := { s3 n b r0 d with mirror := some b } -- Write(mirror)
def s5 (n : Nat) (b : C) (r0 : Rec C) (d : Dir C) : Dir C :=
  { s4 n b r0 d with head := some (n, b), pendings := d.pendings }                            -- MoveFileExW: commit
def s6 (n : Nat) (b : C) (r0 : Rec C) (d : Dir C) : Dir C :=
  { s5 n b r0 d with backup := some (none, (n, b)) }                                          -- BackupHead(record, {})

/-- The directory left by a crash after the first `k` steps. -/
def step (n : Nat) (b : C) (r0 : Rec C) (d : Dir C) : Nat → Dir C
  | 0 => d
  | 1 => s1 n b d
  | 2 => s2 n b d
  | 3 => s3 n b r0 d
  | 4 => s4 n b r0 d
  | 5 => s5 n b r0 d
  | _ => s6 n b r0 d

/-- A suffix whose version file exists. -/
def Named (d : Dir C) (m : Nat) : Prop := ∃ c, (m, c) ∈ d.versions

/-- What a committed directory looks like between operations. The mirror
    and other versions are arbitrary: a crash may leave uncommitted bytes. -/
structure Committed (d : Dir C) (r : Rec C) : Prop where
  head : d.head = some r
  stored : ∃ i, (i,r.2) ∈ d.versions
  backup : d.backup = none ∨ d.backup = some (none, r) ∨
    (∃ m, d.backup = some (some m, r)) ∨
    (∃ m r', d.backup = some (some m, r') ∧ m ∉ d.pendings)

omit [DecidableEq C] in
/-- Under `Committed`, any lock pattern yields the committed record or a stop:
    never an older record, and never "no record" (the legacy path). -/
theorem record_sound (L : Name → Bool) (d : Dir C) (r : Rec C) (h : Committed d r) :
    candidateRecord L d = .stop ∨ candidateRecord L d = .ok (some r) := by
  obtain ⟨hh, -, hb⟩ := h
  unfold candidateRecord backupRecord
  rw [hh]
  rcases hb with hb | hb | ⟨m, hb⟩ | ⟨m, r', hb, hm⟩ <;> simp only [hb] <;>
    by_cases lh : L .head <;> by_cases lb : L .backup <;> simp [lh, lb] <;>
    (try by_cases hp : m ∈ d.pendings) <;> simp_all

theorem load_sound (L : Name → Bool) (d : Dir C) (r : Rec C) (h : Committed d r) :
    load L d = .stop ∨ load L d = .ok r.2 := by
  rcases record_sound L d r h with e | e
  · left
    simp [load, e]
  · simp only [load, e, findCommitted]
    split
    · exact Or.inr rfl
    · exact Or.inl rfl

theorem load_live (d : Dir C) (r : Rec C) (h : Committed d r) (own : OwnMirror d r.2) :
    load (fun _ => false) d = .ok r.2 := by
  obtain ⟨i,hs⟩ := h.stored
  simp [load, candidateRecord, h.head, findCommitted, own_ok d r.2 own]
  intro hall
  exact absurd hs (hall i)

/-- CandidateNumberAvailable also excludes a guard whose version is gone. -/
structure Fresh (d : Dir C) (n : Nat) : Prop where
  pending : n ∉ d.pendings
  version : ¬ Named d n
  pin : n ∉ d.pins
  reserved : ∀ r, d.backup ≠ some (some n,r)

omit [DecidableEq C] in
theorem before_commit (n : Nat) (b : C) (d : Dir C) (r : Rec C)
    (h : Committed d r) (fresh : Fresh d n) (k : Nat) (hk : k < 5) :
    Committed (step n b r d k) r := by
  obtain ⟨hh, hs, hb⟩ := h
  have stored : ∃ i, (i,r.2) ∈ (s1 n b d).versions := by
    obtain ⟨i,v⟩ := hs
    exact ⟨i,List.mem_cons_of_mem _ v⟩
  rcases k with _ | _ | _ | _ | _ | k
  · exact ⟨hh, hs, hb⟩
  · exact ⟨hh, stored, hb⟩
  · refine ⟨hh, stored, ?_⟩
    rcases hb with hb | hb | ⟨m, hb⟩ | ⟨m, r', hb, hm⟩
    · exact Or.inl hb
    · exact Or.inr (Or.inl hb)
    · exact Or.inr (Or.inr (Or.inl ⟨m, hb⟩))
    · have ne : m ≠ n := by
        intro e
        subst m
        exact fresh.reserved r' hb
      exact Or.inr (Or.inr (Or.inr ⟨m, r', hb, by simp [step, s2, ne, hm]⟩))
  · exact ⟨hh, stored, Or.inr (Or.inr (Or.inl ⟨n, rfl⟩))⟩
  · exact ⟨hh, stored, Or.inr (Or.inr (Or.inl ⟨n, rfl⟩))⟩
  · omega

omit [DecidableEq C] in
theorem after_commit (n : Nat) (b : C) (d : Dir C) (r : Rec C)
    (fresh : Fresh d n) (k : Nat) (hk : 5 ≤ k) :
    Committed (step n b r d k) (n, b) := by
  have stored : (n, b) ∈ (s1 n b d).versions := by simp [s1]
  rcases k with _ | _ | _ | _ | _ | _ | k
  all_goals try omega
  · exact ⟨rfl, ⟨n,stored⟩, Or.inr (Or.inr (Or.inr ⟨n, r, rfl, fresh.pending⟩))⟩
  · exact ⟨rfl, ⟨n,stored⟩, Or.inr (Or.inl rfl)⟩

/-- Main result: whatever step the process dies after and whichever files
    are unreadable on reopen, recovery returns the prior content before the
    commit point, the new content after it, or stops. -/
theorem crash_safe (L : Name → Bool) (n : Nat) (b : C) (d : Dir C) (r : Rec C)
    (h : Committed d r) (fresh : Fresh d n) (k : Nat) :
    (k < 5 → (load L (step n b r d k) = .stop ∨ load L (step n b r d k) = .ok r.2)) ∧
    (5 ≤ k → (load L (step n b r d k) = .stop ∨ load L (step n b r d k) = .ok b)) :=
  ⟨fun hk => load_sound L _ r (before_commit n b d r h fresh k hk),
   fun hk => load_sound L _ (n, b) (after_commit n b d r fresh k hk)⟩

omit [DecidableEq C] in
theorem own_step (n : Nat) (b : C) (d : Dir C) (r : Rec C)
    (own : OwnMirror d r.2) (k : Nat) :
    OwnMirror (step n b r d k) (if k < 5 then r.2 else b) := by
  have extended : OwnMirror (s2 n b d) r.2 := by
    rcases own with e | e | ⟨i,m,e,v,p⟩
    · exact Or.inl e
    · exact Or.inr (Or.inl e)
    · exact Or.inr (Or.inr ⟨i,m,e,List.mem_cons_of_mem _ v,List.mem_cons_of_mem _ p⟩)
  rcases k with _ | _ | _ | _ | _ | _ | k
  · exact own
  · rcases own with e | e | ⟨i,m,e,v,p⟩
    · exact Or.inl e
    · exact Or.inr (Or.inl e)
    · exact Or.inr (Or.inr ⟨i,m,e,List.mem_cons_of_mem _ v,p⟩)
  · exact extended
  · exact extended
  · exact Or.inr (Or.inr ⟨n,b,rfl,by simp [step,s4,s3,s2,s1],by simp [step,s4,s3,s2]⟩)
  · exact Or.inr (Or.inl rfl)
  · exact Or.inr (Or.inl rfl)

/-- With every file readable, recovery is not just safe but exact. -/
theorem crash_live (n : Nat) (b : C) (d : Dir C) (r : Rec C)
    (h : Committed d r) (fresh : Fresh d n) (k : Nat) :
    OwnMirror d r.2 →
    load (fun _ => false) (step n b r d k) = if k < 5 then .ok r.2 else .ok b := by
  intro own
  have ho := own_step n b d r own k
  split <;> rename_i hk
  · simp only [hk, ↓reduceIte] at ho
    exact load_live _ r (before_commit n b d r h fresh k hk) ho
  · simp only [hk, ↓reduceIte] at ho
    exact load_live _ (n, b) (after_commit n b d r fresh k (by omega)) ho

omit [DecidableEq C] in
/-- `Committed` is re-established, so the result holds for any number of
    saves, each of which may crash. -/
theorem repeatable (n : Nat) (b : C) (d : Dir C) (r : Rec C)
    (h : Committed d r) (fresh : Fresh d n) (k : Nat) :
    Committed (step n b r d k) r ∨ Committed (step n b r d k) (n, b) := by
  rcases Nat.lt_or_ge k 5 with hk | hk
  · exact Or.inl (before_commit n b d r h fresh k hk)
  · exact Or.inr (after_commit n b d r fresh k hk)

/-- If the head disappears after writing the mirror but before publication,
    the guarded backup and pending file still authorize the prior version. -/
theorem missing_head_before_commit (n : Nat) (b : C) (d : Dir C) (r : Rec C)
    (h : Committed d r) :
    load (fun _ => false) { s4 n b r d with head := none } = .ok r.2 := by
  let lost := { s4 n b r d with head := none }
  have own : OwnMirror lost r.2 :=
    Or.inr (Or.inr ⟨n,b,rfl,by simp [lost,s4,s3,s2,s1],by simp [lost,s4,s3,s2]⟩)
  have record : candidateRecord (fun _ => false) lost = .ok (some r) := by
    simp [candidateRecord,backupRecord,lost,s4,s3,s2]
  obtain ⟨i,v⟩ := h.stored
  have stored : (i,r.2) ∈ lost.versions := List.mem_cons_of_mem _ v
  change load _ lost = _
  simp [load,record,findCommitted,own_ok lost r.2 own]
  intro hall
  exact absurd stored (hall i)

/-- A verified sibling suffices even when both preferred files are unavailable,
    provided no foreign edit is detected. -/
theorem recover_matching_copy (d : Dir C) (r : Rec C) (L : Name → Bool) (i : Nat)
    (record : candidateRecord L d = .ok (some r))
    (copy : (i, r.2) ∈ d.versions) (readable : L (.version i) = false)
    (safe : mirrorOK L d r.2 = true) : load L d = .ok r.2 := by
  have found : d.versions.any (fun v => v.2 == r.2 && !L (.version v.1)) = true :=
    List.any_eq_true.mpr ⟨(i,r.2),copy,by simp [readable]⟩
  simp only [load,record,findCommitted,found,safe,Bool.true_or,Bool.and_true,↓reduceIte]

/-- A readable version from an older writer without a live transaction
    makes the differing mirror ambiguous. -/
example : load (fun _ => false)
    ⟨some (1,"old"), none, some "edit", [(2,"edit"),(1,"old")], [], []⟩ = .stop := by decide

/-! ### The pending guard is necessary

Without the `m ∈ d.pendings` check, a crash after the commit but before the
final BackupHead, plus a locked head, silently restores the prior content. -/

def unguarded (L : Name → Bool) (d : Dir C) : R (Option (Rec C)) :=
  match d.head with
  | some r => if L .head then (match d.backup with | some (_, r') => .ok (some r') | none => .stop)
              else .ok (some r)
  | none => .stop

example : unguarded (fun x => match x with | .head => true | _ => false)
    (step 7 "new" (1, "old") ⟨some (1, "old"), none, none, [(1, "old")], [], []⟩ 5)
    = .ok (some (1, "old")) := by decide

/-! ### A stale guard reserves its number

The former check saw only version and pending files. Suppose save 7 committed "mid" but its
final BackupHead failed, so the backup still names suffix 7 and the record
before it ("old"). If `candidate_7.bin` were later deleted, a new save could
reuse suffix 7; its `pending_7.tmp` then revives the stale backup, and a
locked head restores "old" although "mid" was committed. -/

def stale : Dir String :=
  ⟨some (7, "mid"), some (some 7, (1, "old")), some "mid", [(1, "old")], [], []⟩

/-- Before the reuse, a locked head safely stops. -/
example : load (fun x => match x with | .head => true | _ => false) stale = .stop := by decide

/-- After writing `pending_7.tmp` for the reused suffix, the same lock restores "old". -/
example : load (fun x => match x with | .head => true | _ => false) (step 7 "new" (7, "mid") stale 2)
    = .ok "old" := by decide

example : ¬ Fresh stale 7 := fun h => h.reserved (1,"old") rfl

end PdfNote.Store
