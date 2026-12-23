# MicroMosaic | Project Checkpoint

Task / status: MM-014 — Review, experimental cross-group bridging (opt-in); real-data evaluation unverified.
Base branch / SHA: main at 4872d53adf539dd04bedff11fc117c3c75a2b232.
Actual checkout branch or detached HEAD: main (agent's fresh clone, no commit or push).
Recommended branch (proposal only): feature/mm-014-experimental-group-bridging.
Applied vs proposed changes: MM-009 is Done (PR #9, merge 4872d53, main CI run 51297194379 success; individual job results not read). All MM-014 changes are proposed in changes.patch: src/group_bridging.cpp, flag, report section, portable bit count and 31-candidate mask bound in group_consensus.cpp, three tests, README, DEVELOPMENT.md 4-f, ledger.
Pending files / patch: MM-014.zip outside Git (changes.patch, REPORT.md, COMMIT_MESSAGE.txt, manifest.json).
Decisions / blockers: Supporters need four different photos, no second model and held-out content; reliable map vetoes, weak map is report-only. Constants are untuned. The 16 photos and map were not available. Windows/MSVC not built.
Tests before / after / baseline: CTest 12/12 before, 15/15 after; delivery 5/5 and tool checks OK both times. Default run and both diagnostics byte-identical to the base build on synthetic data. v0.1.0 untouched.
Open context: MM-001 and MM-003 remain in Review.
Next action: Run the real-data before/after commands in REPORT.md, inspect new seams, then decide on the PR.
