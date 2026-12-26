import Lake
open Lake DSL

package «nexus_lean» where
  leanOptions := #[
    ⟨`autoImplicit, false⟩
  ]

@[default_target]
lean_lib «NexusFormal» where
  roots := #[`NexusFormal]

@[default_target]
lean_exe «nexus_formal_check» where
  root := `Main
