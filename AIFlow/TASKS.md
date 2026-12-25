# Tasks

## MM-020 — Localization benchmark and failure analysis
Status: Blocked
Base branch / SHA: main at d339f9f6f2f1346cd17c950ef94a7c03939460c2 (PR #16)
Actual checkout branch: main (fresh clone of the owner's bundle; changes uncommitted; no branch created)
Recommended branch: feature/mm-020-localization-benchmark
Scope: tools/localization_diag (opt-in executable), scripts/pcb_localization.py, tests, CI step, DEVELOPMENT.md.
Non-goals: production algorithms, thresholds, defaults, report schema, recovery, OCR/CAD, stitching, MM-021.
Blocker: the fixture photos are not in the input and Google Drive was unreachable, so no real experiment ran.
Done: tool and synthetic tests; parity with analyzeMacro() and a product report on synthetic data; analysis of historical reports.
Next: owner supplies the verified archive or runs the DEVELOPMENT.md commands on both cases, Sample 2 first.

## MM-019 — Report comparator, local regression runner and reference evaluator
Status: Done (PR #16, merge d339f9f)
Base branch / SHA: main at 26c9412e20cf56644bc436e2f1ed7f7041d64044
Actual checkout branch: main (fresh clone of the owner's bundle; changes uncommitted; no branch created)
Recommended branch: feature/mm-019-local-regression
Scope: scripts/pcb_regression.py (compare, run, optional human reference), tests/test_pcb_regression.py, CI job regression-tool-test, DEVELOPMENT.md.
Non-goals: src/, CMake, report schema, algorithms, thresholds, OCR/CAD, AIFlow tooling, private data.
Acceptance criteria: offline comparison and two-build run with deterministic JSON; exit 0/1/2; lost-placement gate; optional reference diagnostics; synthetic tests in CI.
Checks: CTest before and after 18 passed, 1 skipped of 19; new tests 21/21; native synthetic runs (v0.1.0 vs base) done. Private dataset validation pending owner run. Remote CI not run.

Earlier phase P0 (PCB fixture links): Done (PR #15, merge 26c9412); docs/fixtures/sources.json unchanged.
Base branch / SHA: main at bf59da73f8bd5e8de90e8b2bc4e4b6858cee9ea3
Actual checkout branch: main (extracted owner ZIP; changes uncommitted; no branch created)
Recommended branch: docs/mm-019-fixture-links
Scope (P0, in review): public fixture link registry docs/fixtures/sources.json and DEVELOPMENT.md download notes. The owner authorized publishing both links; this supersedes the private registry brief.
Pending: MM-019 regression implementation (not started).
Non-goals: product code, CI, vendored datasets, network tests in CI, full archive validation.
Acceptance criteria: registry matches the brief verbatim; DEVELOPMENT.md links the registry and both view pages; layout marked evaluation only.
Checks: JSON valid. Link and hash recheck SKIPPED (no network access to Drive); owner reports earlier external verification. CTest 18 passed, 1 skipped of 19 before and after.

## MM-018 — CI and test infrastructure hardening
Status: Done (PR #14, merge bf59da7; CI result not verified)
Base branch / SHA: main at 92a5005ef39f03931c33abeefa5a9deecf3e0c73
Actual checkout branch: feature/mm-018-ci-test-hardening (local, in the agent's fresh clone; not pushed)
Recommended branch: feature/mm-018-ci-test-hardening
Scope: OCR-enabled CI job with a strict inference check, CI job and CLI tests for the MM-017 checker, predictable exit 2 for its invalid inputs, explicit PCB_WITH_OCR=OFF in the core job.
Non-goals: src/, CMake, model, schema or threshold changes; real-data runner; Windows matrix; AIFlow tooling changes.
Acceptance criteria: Existing gates preserved; missing, skipped or failing real-model test cannot pass; checker behaviour covered; DEVELOPMENT.md section 5.
Checks: CTest before and after: 18 passed, 1 skipped (default); 19/19 (OCR). Checker tests 12/12. actionlint passes. Workflow steps simulated locally; remote Actions not run.

## MM-017 — Validate real-fixture OCR against the Altium export
Status: Done (PR #13, merge 92a5005; main CI run 51583541839 concluded success; that run did not execute real OCR)
Base branch / SHA: main at 5c60451a1004536511f47486242ea3fa8e9375ab
Actual checkout branch: feature/mm-017-real-fixture-ocr (isolated clone)
Recommended branch: feature/mm-017-real-fixture-ocr
Scope: Add an opt-in OCR smoke checker for an external XLSX and MicroMosaic ocr.json.
Non-goals: Default CI changes, PCB data in Git, geometry validation, OCR precision or recall.
Acceptance criteria: Count unique exact designator matches after case and whitespace normalization; ignore comments; fail below the configured minimum.
Checks: Synthetic XLSX/JSON positive and negative cases verified. Real fixtures and CTest not evaluated locally; see REPORT.md.

## MM-016 — OCR text extraction and orientation detection
Status: Done (PR #12, merge 5c60451; CI result not independently verified)
Base branch / SHA: main at 6b04ced7159c128a27cf593a9228a6c6b901e6c9
Actual checkout branch: feature/mm-016-ocr-text-extraction (local, in the agent's fresh clone; not pushed)
Recommended branch: feature/mm-016-ocr-text-extraction
Scope: Opt-in `--ocr` writes ocr.json with text, confidence, angle, source and mosaic polygons; optional ONNX Runtime build.
Non-goals: Changes to matching, alignment, bridging or rendering; OCR-based placement; text correction; model training.
Acceptance criteria: See DEVELOPMENT.md section 4-g; default outputs unchanged; coordinates use the report transform.
Checks: CTest 15/15 before; after: 19 tests, 18 passed and 1 skipped without OCR, 19/19 with OCR; delivery and tool tests pass. Docker image not built (no Docker); real photos not evaluated.

## MM-015 — Reconcile documentation after MM-014 merge
Status: Done (PR #11, merge 6b04ced; main CI run 51336410131 concluded success)
Base branch / SHA: main at 0dc99a10fe907972cdba97ccf3e9bcbe80fe5b92
Actual checkout branch: Not verified; this package was prepared from GitHub remote evidence.
Recommended branch (proposal only): docs/mm-015-post-mm014-reconciliation
Scope: Reconcile AIFlow task and checkpoint records with the verified MM-014 merge and CI evidence.
Non-goals: Product/source changes, README rewrite, real-data evaluation, branch deletion, commit or merge.
Acceptance criteria: MM-014 is recorded Done with PR #10, merge SHA and CI evidence; HANDOFF describes the current main state; historical task details and open tasks are preserved.
Checks: Remote Git history and PR #10 verified; main CI run 51326149274 passed build-test and aiflow-delivery. Local AIFlow preflight has not been run.

## MM-014 — Experimental cross-group bridging
Status: Done (PR #10, merge 0dc99a1; main CI run 51326149274 passed build-test and aiflow-delivery)
Base branch / SHA: main at 4872d53adf539dd04bedff11fc117c3c75a2b232
Actual checkout branch: Not independently verified; PR #10 head was feature/mm-014-experimental-group-bridging.
Recommended branch: feature/mm-014-experimental-group-bridging
Scope: Opt-in `--experimental-group-bridging` places disconnected groups after conservative validation; portable bit count in group_consensus.cpp.
Non-goals: Default behaviour, matching or threshold changes, dataset-specific rules, diagnostics-only deliverable.
Acceptance criteria: Unchanged without the flag; valid bridges add images to the render; contradictory, repetitive or insufficient evidence falls back; positive and negative tests.
Checks: Agent-reported CTest 12/12 before and 15/15 after; delivery 5/5 and tool tests before and after. Real-data evaluation NOT run (photos unavailable). Main CI run 51326149274 passed build-test and aiflow-delivery. See DEVELOPMENT.md section 4-f.

## MM-009 — Cross-group consensus diagnostics
Status: Done (PR #9, merge 4872d53; main CI run 51297194379 concluded success)
Base branch / SHA: main at 7502ff5d71ae2b8345c58f55634a4cdac8958e94
Actual checkout branch: feature/mm-009-group-consensus-diagnostics (agent worktree created from origin/main; not pushed)
Recommended branch: feature/mm-009-group-consensus-diagnostics
Scope: Opt-in `--group-consensus-diagnostics` writes group_consensus.json: do rejected pairs between different alignment groups independently support the same relative placement (agreement, independence, contradictions, repetition indicators, map check).
Non-goals: Accepting pairs, connecting or merging groups, any threshold, matching, alignment or rendering change, recovery, MM-008 candidates promoted.
Acceptance criteria: No change without the flag; analysis only; deterministic JSON; checked output errors; synthetic tests for every status; real-data outputs identical to baseline.
Checks: CTest 8/8 before, 12/12 after; delivery and tool tests; real photos: normal run and --pair-diagnostics outputs identical to baseline. See DEVELOPMENT.md section 4-e and REPORT.md.

## MM-013 — Guided ZIP delivery to origin
Status: Done (PR #8, merge 7502ff5, merged 2026-12-21T20:24:19Z; main CI run 50891127473 passed build-test and aiflow-delivery)
Base branch / SHA: main at f26126fad9d4752164ca12395508527386579165
Recommended branch: feature/mm-013-guided-delivery
Scope: Add a Bash helper for reviewed packages. No product or CI changes.
Acceptance criteria: Check clean checkout, main, ZIP and branch; require confirmation before creating, applying, committing and pushing a new branch. No test runner or merge.
Checks: Bash syntax and clean-base patch/ZIP preflight. See REPORT.md.

## MM-012 — Sync the MicroMosaic profile with AIFlow-Starter T-014
Status: Done (PR #7 merged into main at f26126f)
Base branch / SHA: main at b65647174551f9a193a4a29ac2b6eca8c0982b41
Actual checkout branch: main (isolated clone)
Recommended branch (proposal only): feature/mm-012-aiflow-sync
Scope: Adopt target-branch acceptance, version and opt-in release checks from c162012.
Non-goals: Generic updater, project memory reset, product changes or MM-009.
Acceptance criteria: Preserve MM preflight, exports and CTest command; offline version and read-only release checks; document merge-based status.
Checks: Delivery and tool suites, clean-base patch and ZIP preflight. See REPORT.md.

## MM-011 — Track task branches in AIFlow deliveries
Status: Done (PR #6, merge b656471; main CI 50873372635 passed build-test and aiflow-delivery)
Base branch / SHA: main at 52081f9443731ba09b33acff3a512e99bee61b53
Actual checkout branch: main (isolated clone)
Recommended branch (proposal only): feature/mm-011-branch-conventions
Scope: Combine MM-010 with branch guidance, templates and optional ZIP checks.
Non-goals: Product changes, starting MM-009 or performing Git publication.
Acceptance criteria: Accept legacy ZIPs; reject malformed or mismatched branch suggestions without switching branches.
Checks: Offline delivery tests and clean-base preflight; see MM-011 REPORT.md.

## MM-010 — Clarify handoff ownership and reconciliation
Status: Done (included in MM-011, PR #6, merge b656471; main CI 50873372635 passed)
Delivery: Folded into MM-011; do not apply the standalone patch.
Scope: Document same-patch ownership and reconcile MM-008 with main.
Non-goals: Product, validator or CI changes; starting MM-009.
Acceptance criteria: Require a delivery checkpoint and defer verified status updates to the next approved patch.
Checks: Inspect PR #5 and main CI; run delivery tests before and after; validate patch and ZIP.

## MM-008 — Independent overlap verification
Status: Done (PR #5, merge 52081f9; main CI run 50669662449 passed: build-test, aiflow-delivery)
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

