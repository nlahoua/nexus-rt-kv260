-- SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
-- NEXUS-RT — Formal Proof Module 4: Bounded Ring Queue, 0->1 Wakeup Coalescing & SeqLock
namespace NexusFormal.QueuePrimitives

structure BoundedQ where
  cap : Nat
  size : Nat
  drops : Nat
  deriving Repr

def qPush (q : BoundedQ) : BoundedQ :=
  if q.size < q.cap then { q with size := q.size + 1 }
  else { q with drops := q.drops + 1 }

def qPop (q : BoundedQ) : BoundedQ :=
  if q.size > 0 then { q with size := q.size - 1 }
  else q

theorem qPush_preserves_bound (q : BoundedQ) (h : q.size ≤ q.cap) :
    (qPush q).size ≤ q.cap := by
  unfold qPush
  split <;> dsimp only <;> omega

theorem qPush_full_rejects_and_counts_drop (q : BoundedQ) (h : q.size = q.cap) :
    (qPush q).size = q.cap ∧ (qPush q).drops = q.drops + 1 := by
  simp [qPush, h]

theorem qPop_preserves_bound (q : BoundedQ) (h : q.size ≤ q.cap) :
    (qPop q).size ≤ q.cap := by
  unfold qPop
  split
  · dsimp only; omega
  · exact h

structure WakeState where
  mask : Nat
  osWakes : Nat
  coalesced : Nat
  deriving Repr

def wakeNotify (w : WakeState) (bit : Nat) : WakeState :=
  if bit == 0 then w
  else if w.mask == 0 then { mask := bit, osWakes := w.osWakes + 1, coalesced := w.coalesced }
  else { mask := w.mask ||| bit, osWakes := w.osWakes, coalesced := w.coalesced + 1 }

theorem wakeNotify_zero_no_spurious_wake (w : WakeState) :
    wakeNotify w 0 = w := rfl

theorem wakeNotify_nonzero_preserves_nonzero (w : WakeState) (bit : Nat) (h : bit ≠ 0) :
    (wakeNotify w bit).mask ≠ 0 := by
  unfold wakeNotify
  have hbit : (bit == 0) = false := beq_false_of_ne h
  simp [hbit]
  by_cases hm : w.mask = 0
  · simp [hm, h]
  · simp [hm]
    intro hz
    have hzero : w.mask = 0 := by
      apply Nat.eq_of_testBit_eq
      intro i
      have hi := congrArg (fun x => x.testBit i) hz
      dsimp only at hi
      rw [Nat.testBit_or, Nat.zero_testBit] at hi
      cases hb : w.mask.testBit i with
      | false => simp
      | true => rw [hb] at hi; simp at hi
    exact hm hzero

theorem wakeNotify_already_pending_coalesces (w : WakeState) (bit : Nat)
    (hb : bit ≠ 0) (hm : w.mask ≠ 0) :
    (wakeNotify w bit).osWakes = w.osWakes ∧ (wakeNotify w bit).coalesced = w.coalesced + 1 := by
  have hbit : (bit == 0) = false := beq_false_of_ne hb
  have hmask : (w.mask == 0) = false := beq_false_of_ne hm
  simp [wakeNotify, hbit, hmask]

def seqlockBegin (seq : Nat) : Nat := seq + 1
def seqlockCommit (seq : Nat) : Nat := seq + 2

theorem seqlock_begin_is_odd (k : Nat) : seqlockBegin (2 * k) % 2 = 1 := by
  unfold seqlockBegin; omega

theorem seqlock_commit_is_even (k : Nat) : seqlockCommit (2 * k) % 2 = 0 := by
  unfold seqlockCommit; omega

-- VirtIO 32-slot vring backpressure invariants for OCM_STRESS & R5_TX_GEN (BI-FULL)
def vringCap         : Nat := 32
def ocmInFlightCap   : Nat := 24
def txGenInFlightCap : Nat := 20

theorem ocm_stress_prevents_vring_overflow (q : BoundedQ)
    (hcap : q.cap = vringCap) (hsize : q.size < ocmInFlightCap) :
    (qPush q).size < vringCap ∧ (qPush q).drops = q.drops := by
  unfold qPush vringCap ocmInFlightCap at *
  have hlt : q.size < q.cap := by omega
  simp [hlt]
  omega

theorem r5_tx_gen_reserves_echo_headroom (q : BoundedQ)
    (hcap : q.cap = vringCap) (hsize : q.size < txGenInFlightCap) :
    txGenInFlightCap + 12 = vringCap ∧ (qPush q).size < vringCap ∧ (qPush q).drops = q.drops := by
  unfold qPush vringCap txGenInFlightCap at *
  have hlt : q.size < q.cap := by omega
  simp [hlt]
  omega

end NexusFormal.QueuePrimitives
