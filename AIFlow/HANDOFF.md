# MicroMosaic | Project Checkpoint

Task / status: MM-026 — Blocked (live real-data benchmark not run).
Status: Blocked
Base branch / SHA: main / `47a1b59ce8f286e1e3d4517ffdd59c56281fb203` (PR #23 merged; MM-021 Done; hosted CI not verified).
Actual checkout branch or detached HEAD: main in a fresh public clone (no commit, push, PR or merge).
Recommended branch (proposal only): `feature/mm-026-live-staged-benchmark`.
Applied vs proposed changes: AIFlow/TASKS.md and AIFlow/HANDOFF.md only, in changes.patch.
Pending files / patch: MM-026.zip and private results, outside Git.
Decisions / blockers: replay is not accepted as a substitute for live execution. Fixture images are unavailable here. MM-027 is on hold until a verified live run exists.
Tests before / after / baseline: delivery 6, staged recovery 12 and localization 17 pass with the built diagnostic, before and after. CTest and remote CI not run. No comparison with v0.1.0: no product change.
Next action: obtain the verified fixtures and run `scripts/pcb_staged_recovery.py live` (DEVELOPMENT.md), Sample 2 first. Do not start MM-027.

## Previous checkpoints

Task / status: MM-021 — Review (replay and tooling complete; live real-data measurement not run).
Base branch / SHA: main / `1a6f8dc181fa4e591349bfd023607f24dabb5cef` (PR #22 merged; MM-025 Done).
Actual checkout branch or detached HEAD: main in a fresh public clone (no commit, push, PR or merge).
Recommended branch (proposal only): `feature/mm-021-localization-recovery`.
Applied vs proposed changes: all proposed in changes.patch: scripts/pcb_staged_recovery.py, tools/localization_diag/localize_diag.cpp (`--route`), tests/test_pcb_staged_recovery.py, CI step, DEVELOPMENT.md, ledger and handoff.
Pending files / patch: MM-021.zip and private reports, outside Git.
Decisions / blockers: replay and live results are kept separate; decisions are fixed before reference centers are read. Live real-data run needs the verified fixture archive.
Tests before / after / baseline: before, on the clean base: CTest 19/19 (OCR model test skips), delivery 6, AIFlow tools, regression 21, localization 17, driver 8 and checker 12 pass. After: the same pass; staged recovery 12/12 with the built tool. No comparison with v0.1.0: no product change.
Next action: review, then run `live` on Sample 2 and Sample 1. Do not start another task.

## Previous checkpoints

Task: MM-025 — Align AIFlow delivery docs and reconcile merged tasks.
Status: Review
Base branch / SHA: main / `8a17507ebef0abee9defceed4fa7a01a93ea7fd6`.
Actual checkout branch: main in an isolated clone.
Recommended branch (proposal only): `docs/mm-025-delivery-contract`.
Scope: four AIFlow documents only; no tool, test, CI or product changes.
Checks: verified first-parent merge evidence and CLI help; see REPORT.md for local tests and final clean-base ZIP checks. Hosted CI and Windows artifacts were not verified.
Next: owner reviews this documentation patch. Private benchmark acceptance and MM-021 remain separate owner decisions.

Verified prior merges on main:
- MM-024: PR #21, `8a17507ebef0abee9defceed4fa7a01a93ea7fd6`; original patch base was `304ddd269b0cf90be3eb03c749f0468446cf140d`.
- MM-023: PR #20, `304ddd269b0cf90be3eb03c749f0468446cf140d`.
- MM-022: PR #19, `33b3404a6d6793d7a97f0c818f62baa838b96b59`.
- MM-020 phase B: PR #18, `9d0de4043affeaabce5d0a7da948aa53eb563e6a`.

## Historical handoffs (not active instructions)

The recorded pre-merge statuses and publish instructions below are retained for history and superseded by the verified merges above.

Task: MM-024 — Strict ZIP preflight. Status: Review.
Base: main at 304ddd269b0cf90be3eb03c749f0468446cf140d.
Branch: feature/mm-024-delivery-preflight.
Next: review the offline preflight tests and publish only with approval.

## Previous checkpoint

Task: MM-023 — Package AIFlow executables for Windows. Status: Review.
Base: main at 33b3404a6d6793d7a97f0c818f62baa838b96b59 (PR #19 merged).
Actual checkout: main in a disposable clone. Proposed branch: feature/mm-023-windows-executables.
Next: review the ZIP and check the build-only Windows artifact in hosted Actions. Ubuntu CI and the guided delivery wrapper are unchanged.

## Previous delivery

Task: MM-022 — ZIP-only AIFlow delivery. Status: Review.
Base: main at 9d0de4043affeaabce5d0a7da948aa53eb563e6a (PR #18 merged).
Actual checkout: main in a disposable local clone. Proposed branch: docs/mm-022-zip-only-delivery.
Change: align agent rules and workflow on a single ZIP and retire full-history export.
Next: review the ZIP and publish only after approval. Benchmark follow-up MM-021 is not part of this change.

## Previous checkpoint (historical)

Task / status: MM-020 (phase B) — Review (real benchmark executed and decision-eligible on both cases; merge only with owner authorization). Do not start MM-021.
Base branch / SHA: main at 5c367620be5fd9b8cfb215705c49661e43e9c9ed (PR #17 merged; verified against a fresh clone of the public repo on 2026-12-25).
Actual checkout branch or detached HEAD: feature/mm-020b-real-benchmark (fresh local clone; no commit, push, PR or merge performed).
Recommended branch (proposal only): feature/mm-020-real-benchmark.
Applied vs proposed changes: scripts/pcb_real_benchmark.py (offline batch driver), scripts/pcb_real_benchmark.ps1 (Windows wrapper), tests/test_pcb_real_benchmark.py (8 synthetic tests), CI step for the driver tests, docs/fixtures/windows-benchmark-fa.md (Persian local-run guide), docs/fixtures/sources.json (full archive SHA-256 recorded), DEVELOPMENT.md driver note, AIFlow ledger and this handoff.
Pending files / patch: MM-020-B delivery ZIP (changes.patch, REPORT.md, COMMIT_MESSAGE.txt, manifest.json) outside Git; private run results (mm020b-real.zip with summary.md, results.json, raw/*.json, matrix.csv, index.json) delivered separately to the owner.
Decisions / blockers: fixture and reference identity fully verified locally (reference 2f681b85…, archive 22fe9dd7…, map plus all 55 images and both name sets match the reference cases; no mismatches). Real run: OpenCV 4.10.0 local build, one thread, main run plus seeds 1 and 2 per variant, native + 9 variants x 3 launches per case; both cases decision_eligible=true (traced baseline equals native). The reference is not independent ground truth (centers approximate, derived earlier); distance numbers are diagnostic aids. Native product report.json was not supplied, so report-level parity was not checked. Remote CI not observed.
Findings (counts only; per-image detail is in the private results): macro-sample2 baseline 6/16 direct (median center error 3.0 map px, max 28.0); best variants map_sift_unlimited 11/16 (5 gains, 4 stable) and ratio_075 10/16 (4 gains, 4 stable); clahe_clip4 loses 5. macro-sample1 baseline 16/39 direct; map_sift_unlimited 32/39 (16 gains, 11 stable), ratio_075 29/39 (13 gains, 8 stable), affine_full 27/39 (11 gains, 6 stable, experimental); macro_sift_unlimited loses 10. Remaining failures: 7 (sample1) and 5 (sample2) images direct-locate under the best variant; EMPTY evidence and single-run gains must not be read as production recommendations.
Tests before / after / baseline: before edits, on clean base: pcb_localization 17/17 with a real built diag binary (0 skipped), pcb_regression 21/21, driver draft tests 2/2; delivery and AIFlow tool tests pass. After edits: driver tests 8/8, same suites unchanged and passing, git diff --check clean, ci.yml YAML-valid. Local diag build from tools/localization_diag succeeded (OpenCV 4.10). Remote Actions, OCR build, Docker and Windows builds not run.
Next action: owner reviews the delivery ZIP and the private results; only after that decide whether to file MM-021 (evidence-based variant selection) or extend the run.
