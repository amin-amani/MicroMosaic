# MicroMosaic | Project Checkpoint

Task / status: MM-009 — Review, cross-group consensus diagnostics (observational, opt-in).
Base branch / SHA: main at 7502ff5d71ae2b8345c58f55634a4cdac8958e94.
Actual checkout branch: feature/mm-009-group-consensus-diagnostics (agent worktree from origin/main, no commit or push by agent). Recommended branch: the same.
Applied vs proposed changes: MM-013 is Done (PR #8, merge 7502ff5, CI run 50891127473 passed). All MM-009 changes are proposed in changes.patch: src/group_consensus.cpp, API in pipeline.hpp, flag in main.cpp, CMake, four tests, README, DEVELOPMENT.md 4-e and the ledger.
Pending files / patch: ZIP outside Git with changes.patch, REPORT.md, COMMIT_MESSAGE.txt, manifest.json. Photos and generated outputs stay outside Git.
Decisions / blockers: Diagnostics only; no pair accepted, no group connected, spread 0.2 and all gates untouched. Agreement bins (3% / 10% of the median long side) and the 8-inlier floor are labelling conventions, not tuned. Independence is keypoint-level (re-runs matchPair); unavailable evidence never counts as independent. The task text received was cut off after section 5, so sections 5 onward (and any extra deliverables) were not seen.
Tests before / after / baseline: CTest 8/8 before, 12/12 after; delivery 5/5 and tools OK both times. Real photos: normal report.json, mosaic.png, diagnostic_map.png and all --pair-diagnostics files identical to baseline; group_consensus.json deterministic. v0.1.0 intact.
Open context: MM-001 and MM-003 remain in Review. On the 16-photo set G1-G4 is consensus_independent (7-14 and 6-15 independent, 16 px apart), G0-G1 and G1-G3 contradictory; one dataset only.
Next action: Review and apply the patch on the task branch, open a PR and verify CI. Any promotion of candidates is a separate opt-in task (not started).
