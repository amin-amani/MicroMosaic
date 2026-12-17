## AIFlow Bootstrap

This repository is the persistent memory of the project.

All AI agents must initialize their working context
from the repository before performing any task.

### Required reading order

1. AGENTS.md
2. AIFlow/WORKFLOW.md
3. AIFlow/HANDOFF.md
4. AIFlow/TASKS.md
5. Relevant sections of DEVELOPMENT.md

### Repository access

- The repository URL is sufficient when repository
  access is available.
- Use the requested branch or the default branch.
- Verify the current commit and working tree.
- Do not assume previous conversation history.
- Do not rely on model-specific memory.
- Do not request a context archive unless necessary.
- If access is unavailable, report the limitation
  and request the minimum required files.

### Delivery

- Update task status and project handoff.
- Provide a reviewable Git patch.
- Generate a commit message using commit_template.txt.
- Report actual test results.
- Never commit, push, or merge without authorization.

# AGENTS.md - model-independent rules for working on this project

Project: `pcb-mosaic` (C++17, OpenCV 4, CMake). Stitches overlapping macro photos of one side of a PCB into one
high-detail image. A small overview photo (the "map") is used only for localisation, orientation and ROI selection.

Single sources of truth (do not duplicate their content elsewhere, link to them):
- Architecture, technical decisions, known limitations, baseline results, how to run tests, roadmap: `DEVELOPMENT.md`
- User-facing usage (CLI options, Docker, CMake build): `README.md`
- Rules for every agent/developer (this file). Tool-specific notes live in the tool's own file (e.g. `CLAUDE.md`).

## Git policy (mandatory)
1. Git is the source of truth for versions.
2. NEVER delete or rewrite history: no `rebase`, `commit --amend`, `reset --hard` on committed work, `filter-*`,
   force-push, branch/tag deletion or tag moving. Fix mistakes with a new commit or `git revert`.
3. Every new capability gets its own feature branch created from `main` (`feature/<name>`; docs: `docs/<name>`).
4. One independent, meaningful change = one commit, with an English imperative message.
5. Run the tests BEFORE and AFTER each change and report both.
6. NEVER merge into `main` without the owner's explicit permission. Merges are `git merge --no-ff` (merge commit).
7. Never push to a remote unless the owner explicitly asks and provides a safe way to authenticate.
8. At the end of every step hand over a complete bundle (`git bundle create <file> --all`), check it with
   `git bundle verify <file>`, and report: branch, commit hash(es), changed files, test results (before/after),
   comparison with baseline `v0.1.0`, and `git status`.
9. Keep `DEVELOPMENT.md` current in the same branch as the change that makes it stale.
10. Do not change algorithms unless the current step asks for it; propose the next roadmap item and wait for approval.

## Never commit
Real PCB photos or any images (`*.jpg *.png ...`), `input/`, `output/`, `build/`, binaries/objects/archives,
generated `report.json`/`manifest.json`, secrets (`.env`, keys, tokens). Check `git status` and `git ls-files`
before each commit. If a small reference image is ever needed, ask first and add it with an explicit exception.

## Restore from a bundle
```bash
git bundle verify <bundle>
git clone <bundle> pcb-mosaic && cd pcb-mosaic
git fetch origin '+refs/heads/*:refs/remotes/origin/*' --tags
git branch -a; git tag                          # inspect everything
git checkout -b <name> origin/<name>            # recreate a local branch when needed
# build + tests (OpenCV >= 4.4 with SIFT; 4.6 used so far)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build && ctest --test-dir build --output-on-failure
```
Confirm all tests pass before changing anything. If the bundle is missing, say so; never reconstruct history from memory.

## Product requirements (do not break)
- Map pixels never enter the output. Final rendering always reads the ORIGINAL macro files, never downscaled copies.
- Macros are matched directly to each other (features + RANSAC). Similarity first; affine/homography only with enough,
  well-spread data and a meaningful error drop; invalid transforms are rejected. Inlier count alone never accepts a pair.
  The overlap graph is adjusted globally; the map fixes only position/orientation and never imposes its assembly errors.
- No dependence on file-name order. Separate or ambiguous groups are never glued together; unplaced images/groups are
  reported. If map registration is unreliable, `--roi` fails with a clear error instead of guessing a crop.
- Uncovered output is transparent (PNG with alpha). Default scale comes from macro resolution, not map resolution.
- `--output-mode auto|single|tiles` (default `auto`). Memory is estimated BEFORE allocating the canvas; `auto` falls back
  to tiles without lowering resolution and records the reason; `single` errors before allocation. Tiles never build the
  full canvas, never hold all source files in memory, render a margin that is cropped before saving, and write
  `manifest.json`. Full mosaic and ROI behave identically; tiles equal the single-file result within tolerance.
- Outputs: a diagnostic map image (separate from the result) and `report.json` (accepted/rejected pairs with reasons,
  errors, groups, coverage, size, scale, chosen mode and reason).
- Deliverables stay buildable: sources, `CMakeLists.txt`, `Dockerfile`, `compose.yaml` (input read-only, output writable),
  `README.md`. CTest runs without real photos or downloads (synthetic data with known transforms).

## Technical invariants
- Sampling uses `remap` with maps built from ABSOLUTE canvas coordinates. `warpAffine` quantises relative to the block
  origin and breaks tile/ROI equality; do not switch back.
- EXIF orientation is deliberately ignored (`IMREAD_IGNORE_ORIENTATION`) so analysis and rendering use the same pixels.
- In the owner's photo set `20261213_224006.jpg` is an overview photo, not a macro; the map used was `complete_image.jpg`.

## Honesty
Report failures and untested parts as they are (e.g. Docker files have not been run in the sandbox used so far).
