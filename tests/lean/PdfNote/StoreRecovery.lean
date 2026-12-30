import PdfNote.StoreProtocol

namespace PdfNote.Store

variable {C : Type} [DecidableEq C]

/-- Migration reserves the pin, writes the version, fills the pin, renames
    it to the head, then refreshes the backup. Readers only test pin existence. -/
def migrate (n : Nat) (c : C) (d : Dir C) : Nat → Dir C
  | 0 => d
  | 1 => { d with pins := n :: d.pins }
  | 2 | 3 => { s1 n c d with pins := n :: d.pins }
  | 4 => { s1 n c d with head := some (n,c) }
  | _ => { s1 n c d with head := some (n,c), backup := some (none,(n,c)) }

/-- For identical read failures, even the fallback agreement test is unchanged. -/
theorem migration_before (L : Name → Bool) (n : Nat) (c : C) (d : Dir C)
    (hh : d.head = none) (hb : d.backup = none) (f : Fresh d n)
    (k : Nat) (hk : k < 4) : load L (migrate n c d k) = legacy L d := by
  have free : ∀ v ∈ d.versions, v.1 ≠ n := by
    rintro ⟨i,b⟩ hv e
    change i = n at e
    subst i
    exact f.version ⟨b,hv⟩
  have same : d.versions.filter (fun v => !(n :: d.pins).contains v.1) =
      d.versions.filter (fun v => !d.pins.contains v.1) := by
    apply List.filter_congr
    intro v hv
    simp [free v hv]
  rcases k with _|_|_|_|k
  all_goals try omega
  all_goals simp only [load,migrate,s1,candidateRecord,backupRecord,hh,hb]
  · simp only [legacy,legacy.fallback,same]
  · exact ignore_pin L d n c free
  · exact ignore_pin L d n c free

omit [DecidableEq C] in
theorem migration_after (n : Nat) (c : C) (d : Dir C) (hb : d.backup = none)
    (k : Nat) (hk : 4 ≤ k) : Committed (migrate n c d k) (n,c) := by
  rcases k with _|_|_|_|_|k
  all_goals try omega
  · exact ⟨rfl,⟨n,by simp [migrate,s1]⟩,Or.inl hb⟩
  · exact ⟨rfl,⟨n,by simp [migrate,s1]⟩,Or.inr (Or.inl rfl)⟩

/-- A fully readable legacy session stays recoverable across every interruption. -/
theorem migration_live (n : Nat) (c : C) (d : Dir C)
    (hh : d.head = none) (hb : d.backup = none) (f : Fresh d n)
    (old : legacy (fun _ => false) d = .ok c) (k : Nat) :
    load (fun _ => false) (migrate n c d k) = .ok c := by
  rcases Nat.lt_or_ge k 4 with hk | hk
  · exact (migration_before _ n c d hh hb f k hk).trans old
  apply load_live _ (n,c) (migration_after n c d hb k hk)
  have eq : (migrate n c d k).mirror = d.mirror := by
    rcases k with _|_|_|_|_|k <;> rfl
  cases hm : d.mirror with
  | none => exact Or.inl (eq.trans hm)
  | some b =>
    cases hp : d.pendings <;> simp [legacy,hp,hm] at old
    exact Or.inr (Or.inl (eq.trans (hm.trans (congrArg some old))))

/-- The catch block checks the attempted bytes and prior record before
    reloading. A failed atomic repair may or may not have reached disk. -/
def repair (L : Name → Bool) (d : Dir C) (r : Rec C) (b : C) (landed : Bool) : Dir C :=
  if L .mirror = false ∧ d.mirror = some b ∧ candidateRecord L d = .ok (some r) then
    match load L d with
    | .stop => d
    | .ok c => if landed then { d with mirror := some c } else d
  else d

theorem repair_outcome (L : Name → Bool) (d : Dir C) (r : Rec C) (b : C) (w : Bool) :
    repair L d r b w = d ∨ repair L d r b w = { d with mirror := some r.2 } := by
  unfold repair
  split
  · rename_i h
    simp only [load,h.2.2,findCommitted]
    split <;> cases w <;> simp
    rename_i _ _ heq
    split at heq <;> simp_all
  · exact Or.inl rfl

/-- Reopening may have a different lock pattern from exception handling. -/
theorem repair_safe (L reopen : Name → Bool) (d : Dir C) (r : Rec C) (b : C)
    (w : Bool) (h : Committed d r) :
    load reopen (repair L d r b w) = .stop ∨ load reopen (repair L d r b w) = .ok r.2 := by
  apply load_sound _ _ r
  rcases repair_outcome L d r b w with e|e <;> rw [e]
  · exact h
  · exact ⟨h.head,h.stored,h.backup⟩

theorem repair_live (L : Name → Bool) (d : Dir C) (r : Rec C) (b : C)
    (w : Bool) (h : Committed d r) (own : OwnMirror d r.2) :
    load (fun _ => false) (repair L d r b w) = .ok r.2 := by
  rcases repair_outcome L d r b w with e|e <;> rw [e]
  · exact load_live _ r h own
  · exact load_live _ r ⟨h.head,h.stored,h.backup⟩ (Or.inr (Or.inl rfl))

/-- After a failed rename, a successful repair actually restores the mirror,
    including when the guarded backup is the only remaining record. -/
theorem repair_restores (n : Nat) (b : C) (d : Dir C) (r : Rec C)
    (h : Committed d r) (f : Fresh d n) (lost : Bool) :
    let state := s4 n b r d
    let failed := if lost then { state with head := none } else state
    (repair (fun _ => false) failed r b true).mirror = some r.2 := by
  have prior : load (fun _ => false) (s4 n b r d) = .ok r.2 :=
    load_live _ r (before_commit n b d r h f 4 (by decide))
      (Or.inr (Or.inr ⟨n,b,rfl,by simp [s4,s3,s2,s1],by simp [s4,s3,s2]⟩))
  have missing := missing_head_before_commit n b d r h
  cases lost <;> simp only [Bool.false_eq_true,↓reduceIte,repair,prior,missing] <;>
    simp [candidateRecord,backupRecord,s4,s3,s2,s1,h.head]

/-- The counterexample with only a mirror can be saved again after
    EnsureStoredVersion copies its verified content to a sibling. -/
theorem stale_retry (L : Name → Bool) (n : Nat) (b : String)
    (f : Fresh (s1 8 "mid" stale) n) (k : Nat) (hk : k < 5) :
    let d := step n b (7,"mid") (s1 8 "mid" stale) k
    (load L d = .stop ∨ load L d = .ok "mid") ∧
      load (fun _ => false) d = .ok "mid" := by
  have h : Committed (s1 8 "mid" stale) (7,"mid") :=
    ⟨rfl,⟨8,by decide⟩,Or.inr (Or.inr (Or.inr ⟨7,(1,"old"),rfl,by decide⟩))⟩
  exact ⟨(crash_safe L n b _ _ h f k).1 hk,
    by simpa [hk] using crash_live n b _ _ h f k (Or.inr (Or.inl rfl))⟩

end PdfNote.Store
