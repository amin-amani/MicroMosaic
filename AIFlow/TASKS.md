# Tasks

## MM-008 — Independent overlap verification
Status: Review
Scope: Analysis only. Explain why G0 and G2 were not placed; independently verify the G1/G4 candidates
6-14, 6-15, 7-14 and 7-15 with 9-10 as a suspected false match; recommend the safest next improvement.
Non-goals: Any change to matching, RANSAC, thresholds (spread stays 0.2), alignment or rendering; promoting
rejected pairs; geometric cycle analysis as product code; committing photos or diagnostic outputs.
Acceptance: Findings documented with measurements and limits; all decisions preserved; evidence kept outside Git.
Checks: Baseline CTest 8/8 and delivery tests on main 56c08bc; real-data rerun of main on 16 photos plus map;
offline loop-closure, bootstrap, map-chain, photometric and landmark checks. See DEVELOPMENT.md section 4-d.

## MM-007 — Analyze disconnected groups
Status: Done (PR #4, merge 56c08bc, merged 2026-12-20; CI run 50664306227 on main passed: build-test, aiflow-delivery)
Scope: Reconstruct groups and map support from archived MM-004 evidence only.
Acceptance: Separate internal from cross-group rejections, identify a test target and preserve all decisions.
Checks: Pair inventory, independent component reconstruction, map flags and delivery tests. See DEVELOPMENT.md section 4-c.

## MM-006 — Reconcile the MicroMosaic checkpoint
Status: Done (PR #3, 0d1bb56; CI 50661716464 passed)
Scope: Documentation only. Record the published MM-005 and restore product context.
Acceptance: Match main and CI evidence without changing tools or product code.
Checks: Verify run 50541925178, delivery tests and patch scope.

## MM-005 — Validate AI deliveries locally and in CI
Status: Done (published on main at 95a7c62; CI run 50541925178 passed)
Scope: Add MicroMosaic ZIP and patch preflight plus a separate CI job.
Acceptance: Reject invalid deliveries; check PR changes relative to the base;
preserve existing CLI commands, synthetic tests and product code.
Checks: Offline delivery fixtures, clean-base patch check and GitHub CI.

## MM-004 — Pair diagnostics
Status: Merged (PR #2, 2a20853; feature tip 259c6c0)
Scope: Pair diagnostics and output hardening.
Non-goals: Algorithm or threshold changes.
Acceptance criteria:
- Account for accepted, rejected and skipped pairs.
- Preserve default matching decisions and rendering.
- Verify output error handling and documentation accuracy.
Checks: Compare main and feature synthetic tests; verify JSON counts.
Prior hardened feature report: 8/8. Synthetic tests passed on main at 95a7c62.

## MM-003 — Repository architecture review
Status: Review
Scope: Review architecture, maintainability, testing,
data handling and AIFlow consistency.
Non-goals: Algorithm changes or implementation changes.
Acceptance criteria:
- Identify architectural strengths and weaknesses.
- Identify technical risks.
- Recommend prioritized improvements.
- Preserve baseline implementation.
Checks: Static review and Git baseline comparison.

## MM-002 — Add AIFlow bootstrap
Status: Done
Acceptance: Prepend the supplied bootstrap to AGENTS.md
without modifying the existing rules.

## MM-001 — English README
Status: Review
Acceptance: English prose; preserve CLI flags,
executable examples, links and behavior.
Note: English README not verified on main.

---

Add approved tasks with unique IDs using templates/task.md.
Keep one active task.
Roadmap: ../DEVELOPMENT.md.

