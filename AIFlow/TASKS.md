# Tasks

## MM-004 — Pair diagnostics
Status: Review
Scope: Review the published feature/pair-diagnostics branch (073e8ea).
Non-goals: Algorithm or threshold changes, merge into main.
Acceptance criteria:
- Account for accepted, rejected and skipped pairs.
- Preserve default matching decisions and rendering.
- Verify output error handling and documentation accuracy.
Checks: Compare main and feature synthetic tests; verify JSON counts.
Feature 5/5 previously reported; independent rerun pending.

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

