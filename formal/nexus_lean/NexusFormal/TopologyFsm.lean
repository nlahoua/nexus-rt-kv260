-- SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
-- NEXUS-RT — Formal Proof Module 1: 8-State Dynamic Topology FSM & Zero OpenAMP Rebuilds
namespace NexusFormal.TopologyFsm

inductive TopoState where
  | bootInit
  | idleStandby
  | starHubSpoke
  | ring3Core
  | pipelineDaisy
  | meshBitmask
  | failoverBypass
  | saturationSweep
  deriving DecidableEq, Repr, BEq

def TopoState.toNat : TopoState → Nat
  | .bootInit        => 0
  | .idleStandby     => 1
  | .starHubSpoke    => 2
  | .ring3Core       => 3
  | .pipelineDaisy   => 4
  | .meshBitmask     => 5
  | .failoverBypass  => 6
  | .saturationSweep => 7

def TopoState.fromNat : Nat → Option TopoState
  | 0 => some .bootInit
  | 1 => some .idleStandby
  | 2 => some .starHubSpoke
  | 3 => some .ring3Core
  | 4 => some .pipelineDaisy
  | 5 => some .meshBitmask
  | 6 => some .failoverBypass
  | 7 => some .saturationSweep
  | _ => none

def transitionAllowed (fromS toS : TopoState) : Bool :=
  if fromS == toS then true
  else if toS == .failoverBypass then true
  else if fromS == .bootInit then toS == .idleStandby
  else if toS == .bootInit then false
  else true

structure ChannelSystem where
  state : TopoState
  epoch : Nat
  openampBuilds : Nat
  openampRebuilds : Nat
  deriving Repr, BEq

def applyTransition (sys : ChannelSystem) (next : TopoState) : ChannelSystem :=
  if transitionAllowed sys.state next then
    { sys with state := next, epoch := sys.epoch + 1 }
  else
    sys

theorem state_roundtrip (s : TopoState) : TopoState.fromNat s.toNat = some s := by
  cases s <;> rfl

theorem state_toNat_lt_8 (s : TopoState) : s.toNat < 8 := by
  cases s <;> decide

theorem transition_refl (s : TopoState) : transitionAllowed s s = true := by
  cases s <;> rfl

theorem failover_universal_reachability (s : TopoState) :
    transitionAllowed s .failoverBypass = true := by
  cases s <;> rfl

theorem bootInit_only_exits_to_idle_or_failover (t : TopoState) :
    transitionAllowed .bootInit t = true →
      t = .bootInit ∨ t = .idleStandby ∨ t = .failoverBypass := by
  cases t <;> decide

theorem no_reenter_bootInit (s : TopoState) (h : s ≠ .bootInit) :
    transitionAllowed s .bootInit = false := by
  cases s <;> first | exact absurd rfl h | decide

theorem hot_switch_preserves_openamp_rebuilds (sys : ChannelSystem) (next : TopoState) :
    (applyTransition sys next).openampRebuilds = sys.openampRebuilds := by
  unfold applyTransition
  split <;> rfl

theorem hot_switch_preserves_openamp_builds (sys : ChannelSystem) (next : TopoState) :
    (applyTransition sys next).openampBuilds = sys.openampBuilds := by
  unfold applyTransition
  split <;> rfl

theorem zero_rebuilds_invariant_after_step (sys : ChannelSystem) (next : TopoState)
    (h : sys.openampRebuilds = 0) :
    (applyTransition sys next).openampRebuilds = 0 := by
  rw [hot_switch_preserves_openamp_rebuilds, h]

theorem zero_rebuilds_invariant_trace (sys : ChannelSystem) (targets : List TopoState)
    (h : sys.openampRebuilds = 0) :
    (targets.foldl applyTransition sys).openampRebuilds = 0 := by
  induction targets generalizing sys with
  | nil => exact h
  | cons t ts ih =>
    apply ih
    exact zero_rebuilds_invariant_after_step sys t h

theorem allowed_transition_increments_epoch (sys : ChannelSystem) (next : TopoState)
    (h : transitionAllowed sys.state next = true) :
    (applyTransition sys next).epoch = sys.epoch + 1 := by
  simp [applyTransition, h]

-- Extended evaluation execution modes & dynamic FreeRTOS task-pool reconfigurations (2..19)
inductive ExecMode where
  | uniSimplex
  | biHalf
  | biFull
  | ocmStress
  | bulk4k
  deriving DecidableEq, Repr, BEq

structure RuntimeConfig where
  sys : ChannelSystem
  mode : ExecMode
  targetTasks : Nat
  deriving Repr, BEq

def validTaskTarget (n : Nat) : Bool := decide (2 ≤ n ∧ n ≤ 19)

def applyModeOrTaskReconfig (rc : RuntimeConfig) (nextMode : ExecMode) (nextTasks : Nat) : RuntimeConfig :=
  if validTaskTarget nextTasks then
    { rc with mode := nextMode, targetTasks := nextTasks }
  else
    { rc with mode := nextMode }

theorem mode_reconfig_preserves_zero_rebuilds (rc : RuntimeConfig) (nextMode : ExecMode) (nextTasks : Nat)
    (h : rc.sys.openampRebuilds = 0) :
    (applyModeOrTaskReconfig rc nextMode nextTasks).sys.openampRebuilds = 0 := by
  unfold applyModeOrTaskReconfig
  split <;> exact h

theorem mode_reconfig_preserves_task_bounds (rc : RuntimeConfig) (nextMode : ExecMode) (nextTasks : Nat)
    (h : 2 ≤ rc.targetTasks ∧ rc.targetTasks ≤ 19) :
    2 ≤ (applyModeOrTaskReconfig rc nextMode nextTasks).targetTasks ∧
      (applyModeOrTaskReconfig rc nextMode nextTasks).targetTasks ≤ 19 := by
  unfold applyModeOrTaskReconfig validTaskTarget
  by_cases hv : 2 ≤ nextTasks ∧ nextTasks ≤ 19
  · simp [hv]
  · simp [hv, h]

theorem mode_and_task_reconfig_preserves_zero_rebuilds (rc : RuntimeConfig)
    (ops : List (ExecMode × Nat)) (h : rc.sys.openampRebuilds = 0) :
    (ops.foldl (fun acc op => applyModeOrTaskReconfig acc op.1 op.2) rc).sys.openampRebuilds = 0 := by
  induction ops generalizing rc with
  | nil => exact h
  | cons op rest ih =>
    apply ih
    exact mode_reconfig_preserves_zero_rebuilds rc op.1 op.2 h

-- Full 5x4 = 20 directed operational topology transition matrix & live failover recovery
def isOperational : TopoState → Bool
  | .starHubSpoke   => true
  | .ring3Core      => true
  | .pipelineDaisy  => true
  | .meshBitmask    => true
  | .failoverBypass => true
  | _               => false

def operationalTopos : List TopoState :=
  [.starHubSpoke, .ring3Core, .pipelineDaisy, .meshBitmask, .failoverBypass]

def allOperationalPairs : List (TopoState × TopoState) :=
  operationalTopos.flatMap (fun f =>
    (operationalTopos.filter (fun t => t != f)).map (fun t => (f, t)))

theorem all_operational_pairs_count_20 : allOperationalPairs.length = 20 := by decide

theorem all_operational_pairs_allowed (f t : TopoState)
    (hf : isOperational f = true) (ht : isOperational t = true) :
    transitionAllowed f t = true := by
  cases f <;> cases t <;> simp [isOperational] at hf ht <;> rfl

theorem failover_recovery_to_any_operational (t : TopoState)
    (ht : isOperational t = true) :
    transitionAllowed .failoverBypass t = true := by
  cases t <;> simp [isOperational] at ht <;> rfl

def tour20 : List TopoState :=
  [ .ring3Core, .pipelineDaisy, .meshBitmask, .failoverBypass,
    .starHubSpoke, .pipelineDaisy, .ring3Core, .meshBitmask,
    .failoverBypass, .ring3Core, .starHubSpoke, .meshBitmask,
    .failoverBypass, .pipelineDaisy, .starHubSpoke, .failoverBypass,
    .meshBitmask, .ring3Core, .pipelineDaisy, .starHubSpoke ]

theorem tour20_length : tour20.length = 20 := by decide

theorem operational_trace_advances_epoch_and_zero_rebuilds (sys : ChannelSystem)
    (targets : List TopoState)
    (hs : isOperational sys.state = true)
    (ht : ∀ t ∈ targets, isOperational t = true)
    (hr : sys.openampRebuilds = 0) :
    let final := targets.foldl applyTransition sys
    final.openampRebuilds = 0 ∧ final.epoch = sys.epoch + targets.length := by
  induction targets generalizing sys with
  | nil => simp [hr]
  | cons t ts ih =>
    have ht_op : isOperational t = true := ht t (by simp)
    have hallow : transitionAllowed sys.state t = true :=
      all_operational_pairs_allowed sys.state t hs ht_op
    have hnext_s : isOperational (applyTransition sys t).state = true := by
      simp [applyTransition, hallow, ht_op]
    have hnext_r : (applyTransition sys t).openampRebuilds = 0 :=
      zero_rebuilds_invariant_after_step sys t hr
    have hnext_e : (applyTransition sys t).epoch = sys.epoch + 1 :=
      allowed_transition_increments_epoch sys t hallow
    have hrest : ∀ u ∈ ts, isOperational u = true := fun u hu => ht u (by simp [hu])
    have ⟨hfr, hfe⟩ := ih (applyTransition sys t) hnext_s hrest hnext_r
    refine ⟨hfr, ?_⟩
    simp [List.foldl_cons, hfe, hnext_e]
    omega

theorem tour20_preserves_zero_rebuilds_and_advances_epoch (sys : ChannelSystem)
    (hs : isOperational sys.state = true) (hr : sys.openampRebuilds = 0) :
    let final := tour20.foldl applyTransition sys
    final.openampRebuilds = 0 ∧ final.epoch = sys.epoch + 20 := by
  have ht : ∀ t ∈ tour20, isOperational t = true := by decide
  have h := operational_trace_advances_epoch_and_zero_rebuilds sys tour20 hs ht hr
  simpa [tour20_length] using h

end NexusFormal.TopologyFsm
