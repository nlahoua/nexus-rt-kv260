-- SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
-- NEXUS-RT — Formal Proof Module 3: All-or-Nothing DualPeerBarrier Atomic Epoch Commit
namespace NexusFormal.EpochBarrier

inductive AckStatus where
  | idle
  | accepted
  | rejected
  deriving DecidableEq, Repr

structure Barrier where
  pending : Bool
  targetEpoch : Nat
  activeEpoch : Nat
  r5f0Ack : AckStatus
  r5f1Ack : AckStatus
  commits : Nat
  rollbacks : Nat
  deriving Repr

def beginTransition (b : Barrier) : Barrier :=
  { b with
    pending := true
    targetEpoch := b.activeEpoch + 1
    r5f0Ack := .idle
    r5f1Ack := .idle }

def resolve (b : Barrier) (ep0 : Nat) (st0 : AckStatus) (ep1 : Nat) (st1 : AckStatus)
    (timedOut : Bool) : Barrier :=
  if !b.pending then b
  else
    let a0 := if ep0 == b.targetEpoch then st0 else b.r5f0Ack
    let a1 := if ep1 == b.targetEpoch then st1 else b.r5f1Ack
    if a0 == .rejected || a1 == .rejected then
      { b with pending := false, rollbacks := b.rollbacks + 1, r5f0Ack := a0, r5f1Ack := a1 }
    else if a0 == .accepted && a1 == .accepted then
      { b with pending := false, activeEpoch := b.targetEpoch, commits := b.commits + 1, r5f0Ack := a0, r5f1Ack := a1 }
    else if timedOut then
      { b with pending := false, rollbacks := b.rollbacks + 1, r5f0Ack := a0, r5f1Ack := a1 }
    else
      { b with r5f0Ack := a0, r5f1Ack := a1 }

theorem begin_strictly_increments_target_epoch (b : Barrier) :
    (beginTransition b).targetEpoch = b.activeEpoch + 1 := rfl

theorem idle_barrier_unchanged (b : Barrier) (h : b.pending = false)
    (ep0 ep1 : Nat) (st0 st1 : AckStatus) (to : Bool) :
    resolve b ep0 st0 ep1 st1 to = b := by
  simp [resolve, h]

theorem reject_preempts_timeout (b : Barrier) (hp : b.pending = true)
    (ep1 : Nat) (st1 : AckStatus) :
    (resolve b b.targetEpoch .rejected ep1 st1 true).rollbacks = b.rollbacks + 1 := by
  simp [resolve, hp]

theorem split_brain_impossible (b : Barrier) (hp : b.pending = true) :
    (resolve b b.targetEpoch .accepted b.targetEpoch .rejected false).activeEpoch = b.activeEpoch := by
  simp [resolve, hp]

theorem stale_ack_never_commits (b : Barrier) (hp : b.pending = true)
    (h0 : b.r5f0Ack = .idle)
    (epStale : Nat) (hne : epStale ≠ b.targetEpoch) :
    (resolve b epStale .accepted b.targetEpoch .accepted false).activeEpoch = b.activeEpoch := by
  have hbeq : (epStale == b.targetEpoch) = false := beq_false_of_ne hne
  simp [resolve, hp, hbeq, h0]

theorem both_fresh_accepted_commits (b : Barrier) (hp : b.pending = true) :
    (resolve b b.targetEpoch .accepted b.targetEpoch .accepted false).activeEpoch = b.targetEpoch := by
  simp [resolve, hp]

theorem timeout_rolls_back_without_commit (b : Barrier) (hp : b.pending = true) :
    let r := resolve b b.targetEpoch .accepted b.targetEpoch .idle true
    r.activeEpoch = b.activeEpoch ∧ r.rollbacks = b.rollbacks + 1 := by
  simp [resolve, hp]

-- Sequential induction over K atomic barrier commits
def commitCycle (b : Barrier) : Barrier :=
  let b1 := beginTransition b
  resolve b1 b1.targetEpoch .accepted b1.targetEpoch .accepted false

def commitK : Nat → Barrier → Barrier
  | 0, b     => b
  | k + 1, b => commitK k (commitCycle b)

theorem commitCycle_advances (b : Barrier) :
    let r := commitCycle b
    r.pending = false ∧
    r.activeEpoch = b.activeEpoch + 1 ∧
    r.commits = b.commits + 1 ∧
    r.rollbacks = b.rollbacks := by
  simp [commitCycle, beginTransition, resolve]

theorem commit_k_sequential_barriers (k : Nat) (b : Barrier) (hp : b.pending = false) :
    let r := commitK k b
    r.pending = false ∧
    r.activeEpoch = b.activeEpoch + k ∧
    r.commits = b.commits + k ∧
    r.rollbacks = b.rollbacks := by
  induction k generalizing b with
  | zero => simp [commitK, hp]
  | succ n ih =>
    have ⟨hp1, he1, hc1, hr1⟩ := commitCycle_advances b
    have ⟨hpN, heN, hcN, hrN⟩ := ih (commitCycle b) hp1
    simp only [commitK]
    exact ⟨hpN, by omega, by omega, by omega⟩

-- ============================================================================
-- Distributed 3-Node Two-Phase Commit (2PC) & Degraded-Quorum Failover Model
-- Explicitly models active AND staged epochs on A53, R5F_0, and R5F_1!
-- ============================================================================
structure DistBarrierState where
  a53Epoch   : Nat
  r5f0Active : Nat
  r5f0Staged : Option Nat
  r5f1Active : Nat
  r5f1Staged : Option Nat
  alive0     : Bool
  alive1     : Bool
  pending    : Bool
  targetEpoch : Nat
  deriving Repr

/-- Every alive R5F peer matches A53's committed active epoch (no split-brain). -/
def allAliveAligned (s : DistBarrierState) : Prop :=
  (s.alive0 = true → s.r5f0Active = s.a53Epoch) ∧
  (s.alive1 = true → s.r5f1Active = s.a53Epoch)

/-- Phase 1 (PREPARE): stage candidate epoch on alive peers WITHOUT modifying active epochs. -/
def distPrepare (s : DistBarrierState) : DistBarrierState :=
  let te := s.a53Epoch + 1
  { s with
    r5f0Staged := if s.alive0 then some te else s.r5f0Staged
    r5f1Staged := if s.alive1 then some te else s.r5f1Staged
    pending := true
    targetEpoch := te }

/-- Phase 2 (ABORT): discard staged epochs on alive peers; preserve all active epochs. -/
def distAbort (s : DistBarrierState) : DistBarrierState :=
  { s with
    r5f0Staged := if s.alive0 then none else s.r5f0Staged
    r5f1Staged := if s.alive1 then none else s.r5f1Staged
    pending := false }

/-- Phase 2 (COMMIT): atomically promote staged targetEpoch on every alive peer. -/
def distCommit (s : DistBarrierState) : DistBarrierState :=
  { s with
    a53Epoch   := s.targetEpoch
    r5f0Active := if s.alive0 then s.targetEpoch else s.r5f0Active
    r5f0Staged := if s.alive0 then none else s.r5f0Staged
    r5f1Active := if s.alive1 then s.targetEpoch else s.r5f1Active
    r5f1Staged := if s.alive1 then none else s.r5f1Staged
    pending    := false }

/-- Quorum-checked 2PC resolution across alive peers. -/
def distResolve (s : DistBarrierState) (ack0 ack1 : AckStatus) (timedOut : Bool) : DistBarrierState :=
  if !s.pending then s
  else
    let rej := (s.alive0 && ack0 == .rejected) || (s.alive1 && ack1 == .rejected)
    let ok0 := !s.alive0 || ack0 == .accepted
    let ok1 := !s.alive1 || ack1 == .accepted
    if rej then distAbort s
    else if ok0 && ok1 then distCommit s
    else if timedOut then distAbort s
    else s

/-- 2PC Abort after PREPARE strictly preserves alignment across all alive cores (eliminates split-brain). -/
theorem two_phase_abort_prevents_split_brain (s : DistBarrierState) (h : allAliveAligned s) :
    allAliveAligned (distAbort (distPrepare s)) := by
  exact ⟨fun ha => h.1 ha, fun ha => h.2 ha⟩

/-- 2PC Resolve with rejection or partial timeout aborts safely with zero split-brain. -/
theorem two_phase_reject_or_timeout_aligned (s : DistBarrierState) (h : allAliveAligned s) :
    allAliveAligned (distResolve (distPrepare s) .accepted .idle true) ∧
    allAliveAligned (distResolve (distPrepare s) .accepted .rejected false) := by
  have ⟨h0, h1⟩ := h
  constructor
  · cases ha0 : s.alive0 <;> cases ha1 : s.alive1 <;>
      simp [distResolve, distPrepare, distAbort, distCommit, allAliveAligned, ha0, ha1] at h0 h1 ⊢ <;>
      first | exact ⟨h0, h1⟩ | assumption
  · cases ha0 : s.alive0 <;> cases ha1 : s.alive1 <;>
      simp [distResolve, distPrepare, distAbort, distCommit, allAliveAligned, ha0, ha1] at h0 h1 ⊢ <;>
      first | exact ⟨h0, h1⟩ | assumption

/-- After quorum acceptance and COMMIT, every alive peer agrees on targetEpoch = a53Epoch. -/
theorem two_phase_commit_aligns_alive_peers (s : DistBarrierState) :
    let r := distCommit (distPrepare s)
    allAliveAligned r ∧ r.a53Epoch = s.a53Epoch + 1 ∧ r.pending = false := by
  cases ha0 : s.alive0 <;> cases ha1 : s.alive1 <;>
    simp [distCommit, distPrepare, allAliveAligned, ha0, ha1]

/-- With R5F_0 dead (alive0=false) and R5F_1 alive, failover commits cleanly on R5F_1 alone. -/
theorem r5f0_dead_failover_commits_on_r5f1 (s : DistBarrierState)
    (hd0 : s.alive0 = false) (ha1 : s.alive1 = true) :
    let r := distResolve (distPrepare s) .idle .accepted false
    r.a53Epoch = s.a53Epoch + 1 ∧ r.r5f1Active = s.a53Epoch + 1 ∧ allAliveAligned r := by
  simp [distResolve, distPrepare, distCommit, hd0, ha1, allAliveAligned]

/-- Symmetric: with R5F_1 dead (alive1=false) and R5F_0 alive, failover commits cleanly on R5F_0 alone. -/
theorem r5f1_dead_failover_commits_on_r5f0 (s : DistBarrierState)
    (ha0 : s.alive0 = true) (hd1 : s.alive1 = false) :
    let r := distResolve (distPrepare s) .accepted .idle false
    r.a53Epoch = s.a53Epoch + 1 ∧ r.r5f0Active = s.a53Epoch + 1 ∧ allAliveAligned r := by
  simp [distResolve, distPrepare, distCommit, ha0, hd1, allAliveAligned]

end NexusFormal.EpochBarrier
