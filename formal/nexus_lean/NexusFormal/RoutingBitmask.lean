-- SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
-- NEXUS-RT — Formal Proof Module 2: 64-Bit Domain Partition, TTL Loop Freedom & Bypass Soundness
namespace NexusFormal.RoutingBitmask

inductive Domain where
  | a53
  | r5f0
  | r5f1
  deriving DecidableEq, Repr

def domainOf (nodeId : Nat) : Domain :=
  if nodeId < 32 then .a53
  else if nodeId < 48 then .r5f0
  else .r5f1

def maskA53  : Nat := 0x00000000FFFFFFFF
def maskR5F0 : Nat := 0x0000FFFF00000000
def maskR5F1 : Nat := 0xFFFF000000000000
def maskAll64 : Nat := 0xFFFFFFFFFFFFFFFF

theorem domain_masks_disjoint_a53_r5f0 : Nat.land maskA53 maskR5F0 = 0 := by decide
theorem domain_masks_disjoint_a53_r5f1 : Nat.land maskA53 maskR5F1 = 0 := by decide
theorem domain_masks_disjoint_r5f0_r5f1 : Nat.land maskR5F0 maskR5F1 = 0 := by decide
theorem domain_masks_cover_all_64 : Nat.lor (Nat.lor maskA53 maskR5F0) maskR5F1 = maskAll64 := by decide

theorem domain_a53_range (n : Nat) (h : n < 32) : domainOf n = .a53 := by
  simp [domainOf, h]

theorem domain_r5f0_range (n : Nat) (h1 : 32 ≤ n) (h2 : n < 48) : domainOf n = .r5f0 := by
  have hnot : ¬ (n < 32) := Nat.not_lt.mpr h1
  simp [domainOf, hnot, h2]

theorem domain_r5f1_range (n : Nat) (h : 48 ≤ n) : domainOf n = .r5f1 := by
  have h1 : ¬ (n < 32) := Nat.not_lt.mpr (Nat.le_trans (by decide : 32 ≤ 48) h)
  have h2 : ¬ (n < 48) := Nat.not_lt.mpr h
  simp [domainOf, h1, h2]

structure Packet where
  ttl : Nat
  hops : Nat
  deriving Repr, DecidableEq

def forwardHop (p : Packet) : Option Packet :=
  match p.ttl with
  | 0 => none
  | t + 1 => some { ttl := t, hops := p.hops + 1 }

theorem ttl_zero_drops (hops : Nat) : forwardHop { ttl := 0, hops := hops } = none := rfl

theorem ttl_strictly_decreases (p p' : Packet) (h : forwardHop p = some p') :
    p'.ttl < p.ttl := by
  cases p with
  | mk ttl hops =>
    cases ttl with
    | zero => simp [forwardHop] at h
    | succ t =>
      simp [forwardHop] at h
      subst h
      exact Nat.lt_succ_self t

theorem hop_plus_ttl_conserved (p p' : Packet) (h : forwardHop p = some p') :
    p'.ttl + p'.hops = p.ttl + p.hops := by
  cases p with
  | mk ttl hops =>
    cases ttl with
    | zero => simp [forwardHop] at h
    | succ t =>
      simp [forwardHop] at h
      subst h
      simp only []
      omega

def selectNext (primary backup : Nat) (isFaulted : Nat → Bool) : Nat :=
  if isFaulted primary then backup else primary

theorem bypass_avoids_faulted_primary (primary backup : Nat) (f : Nat → Bool)
    (hp : f primary = true) :
    selectNext primary backup f = backup := by
  simp [selectNext, hp]

theorem nominal_uses_primary (primary backup : Nat) (f : Nat → Bool)
    (hp : f primary = false) :
    selectNext primary backup f = primary := by
  simp [selectNext, hp]

theorem effective_mask_excludes_fault (dst active fault : Nat) :
    ((((dst &&& active) &&& maskAll64) &&& (maskAll64 ^^^ fault)) &&& fault) = 0 := by
  apply Nat.eq_of_testBit_eq
  intro i
  rw [Nat.testBit_and, Nat.testBit_and, Nat.testBit_and, Nat.testBit_xor, Nat.zero_testBit]
  cases hf : fault.testBit i <;> cases hm : maskAll64.testBit i <;> simp

-- Safe 2-level next-hop selection with A53 sink (0) fallback on dual-R5F fault
def selectNextOrSink (primary backup : Nat) (isFaulted : Nat → Bool) : Nat :=
  if isFaulted primary then
    if isFaulted backup then 0 else backup
  else primary

def faultMaskPred (fmask nodeId : Nat) : Bool :=
  (fmask &&& (1 <<< nodeId)) != 0

theorem r5f0_fault_excludes_all_r5f0_nodes :
    (maskAll64 &&& (maskAll64 ^^^ maskR5F0)) &&& maskR5F0 = 0 := by decide

theorem r5f1_fault_excludes_all_r5f1_nodes :
    (maskAll64 &&& (maskAll64 ^^^ maskR5F1)) &&& maskR5F1 = 0 := by decide

theorem dual_r5_fault_falls_back_to_a53_sink :
    selectNextOrSink 32 48 (faultMaskPred (maskR5F0 ||| maskR5F1)) = 0 := by decide

theorem r5f0_fault_reroutes_to_r5f1 :
    selectNextOrSink 32 48 (faultMaskPred maskR5F0) = 48 := by decide

theorem r5f1_fault_keeps_r5f0 :
    selectNextOrSink 32 48 (faultMaskPred maskR5F1) = 32 := by decide

theorem pipeline_node34_bypass_to_35 :
    selectNextOrSink 34 35 (faultMaskPred (1 <<< 34)) = 35 := by decide

-- Asymmetric dual-domain bitmask partitions cover the full 64-node space cleanly
theorem asymmetric_domain_masks_partition :
    ((maskA53 ||| maskR5F0) &&& maskR5F1 = 0) ∧
    ((maskA53 ||| maskR5F1) &&& maskR5F0 = 0) ∧
    ((maskR5F0 ||| maskR5F1) &&& maskA53 = 0) ∧
    ((maskA53 ||| maskR5F0) ||| maskR5F1 = maskAll64) ∧
    ((maskA53 ||| maskR5F1) ||| maskR5F0 = maskAll64) ∧
    ((maskR5F0 ||| maskR5F1) ||| maskA53 = maskAll64) := by decide

end NexusFormal.RoutingBitmask
