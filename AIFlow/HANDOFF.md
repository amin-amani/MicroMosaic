# MicroMosaic | Project Checkpoint

Task / status: MM-017 — Review, optional real-fixture OCR smoke test.
Base branch / SHA: main at 5c60451a1004536511f47486242ea3fa8e9375ab.
Actual checkout branch or detached HEAD: feature/mm-017-real-fixture-ocr (isolated clone; no commit).
Recommended branch (proposal only): feature/mm-017-real-fixture-ocr.
Applied vs proposed changes: MM-016 merged in PR #12 (CI not independently verified). MM-017 is uncommitted and proposed in changes.patch; default CI and product code are unchanged.
Pending files / patch: MM-017.zip; separate verified base-history bundle, which does not include uncommitted edits.
Decisions / blockers: Use Altium TopOverlay designator text only; no coordinate comparison. Real fixture download was incomplete; local CMake is unavailable.
Tests before / after / baseline: AIFlow delivery and tool suites passed before and after; synthetic checker positive and negative cases passed. CTest and real OCR not run. v0.1.0 unchanged; no runtime comparison.
Next action: Run the documented smoke test on macro-sample2 and use the measured result to select a minimum before enabling CI.
