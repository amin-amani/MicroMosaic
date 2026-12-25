# MicroMosaic | Project Checkpoint

Task / status: MM-019 — Review, report comparator, local regression runner and reference evaluator. Do not start MM-020.
Base branch / SHA: main at 26c9412e20cf56644bc436e2f1ed7f7041d64044 (PR #15). MM-018 (PR #14) and MM-019-P0 (PR #15) are merged. The public fixture registry docs/fixtures/sources.json and its links are unchanged.
Actual checkout branch or detached HEAD: main (fresh clone of the owner's complete bundle; no commit, push, PR or merge).
Recommended branch (proposal only): feature/mm-019-local-regression.
Applied vs proposed changes: all proposed in changes.patch: scripts/pcb_regression.py, tests/test_pcb_regression.py, .github/workflows/ci.yml, DEVELOPMENT.md, AIFlow/TASKS.md, AIFlow/HANDOFF.md.
Pending files / patch: MM-019.zip and a history bundle of the clean base, both outside Git. The bundle does not contain the uncommitted work.
Decisions / blockers: standard library only; typed settings allowlist; run record is run.json; reference metrics are N/A when the frame is ambiguous. No blocker.
Limitations: proxies only, no text continuity or absolute accuracy. Compare mode cannot verify data identity or reference orientation. The runner test needs POSIX.
Tests before / after / baseline: CTest 18 passed + 1 skipped of 19 (ocr_models, OCR off) before and after; delivery, AIFlow tool and checker (12) tests pass before and after; new tests 21/21. Native synthetic runs: v0.1.0 vs base gave identical metrics on one generated 6-image case. Private datasets not run (pending owner). OCR build and remote Actions not run.
Compared with v0.1.0: scope is tooling and docs only; runtime on real data is unmeasured.
Next action: review and apply the patch on feature/mm-019-local-regression, then follow DEVELOPMENT.md "Owner procedure": same-binary sanity check, then v0.1.0 vs new for the small and large datasets separately.
