# MicroMosaic | Project Checkpoint

Task / status: MM-016 — Review, optional OCR (`--ocr`).
Base branch / SHA: main at 6b04ced7159c128a27cf593a9228a6c6b901e6c9.
Actual checkout branch or detached HEAD: feature/mm-016-ocr-text-extraction (local in the agent's clone; no commit or push).
Recommended branch (proposal only): feature/mm-016-ocr-text-extraction.
Applied vs proposed changes: MM-015 is Done (PR #11, merge 6b04ced, main CI run 51336410131 success). All MM-016 changes are proposed in changes.patch: src/ocr*, CLI flags, CMake option PCB_WITH_OCR, scripts/fetch-ocr-deps.sh, Dockerfile build-arg WITH_OCR, four tests, README, DEVELOPMENT.md 4-g, ledger.
Pending files / patch: MM-016.zip outside Git (changes.patch, REPORT.md, COMMIT_MESSAGE.txt, manifest.json).
Decisions / blockers: PP-OCRv4 on ONNX Runtime 1.17.3, opt-in at build time; OpenCV 4.6 cannot load the models. Docker not built here; CI does not cover the OCR backend; real-photo accuracy unknown.
Tests before / after / baseline: CTest 15/15 before; after 18 passed + 1 skipped (default), 19/19 (OCR build). Delivery 5/5 and tool tests pass. Outputs without --ocr byte-identical to the base build on a synthetic set. v0.1.0 untouched.
Open context: MM-014 real-data evaluation still unverified; MM-001 and MM-003 remain in Review.
Next action: Build the image with WITH_OCR=1, run --ocr on real macros, review ocr.json, then decide on the PR.
