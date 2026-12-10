# blackfin

The scope is defined in `OBJECTIVE.md` and `doc/architecture.md`. Keep firmware,
boot containers and device behavior in the consumer. Keep manufacturer files and
raw disassembly under `doc/local/` or `build/local/`. Use C++23, LLVM 19,
CMake/Ninja, clang-format and clang-tidy. Build as a regular user.

## GitHub issue and branch workflow

- Each host or agent may own and work on one active branch with one associated
  open GitHub issue at a time. Name the branch `{hostname}/{issueid}_{issuename}`.
  Use the hostname, the issue number without `#`, and a branch-safe issue title.
- The branch owner opens its pull request with `gh pr create` and merges it with
  `gh pr merge` into `main` after the required checks and approvals pass.
