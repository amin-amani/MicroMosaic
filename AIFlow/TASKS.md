# Tasks

## MM-005 — Validate AI deliveries locally and in CI
Status: Review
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
Prior hardened feature report: 8/8. Merged-tree CTest not reconfirmed here.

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

