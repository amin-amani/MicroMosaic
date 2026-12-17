# CLAUDE.md - rules for continuing this project

Project: `pcb-mosaic` (C++17, OpenCV 4, CMake). Stitches overlapping macro photos of one side of a PCB
into one high-detail image; a small overview photo ("map") is used only for localisation, orientation and ROI.
Read `DEVELOPMENT.md` (architecture, decisions, limitations, baseline results, roadmap) before changing anything.
Talk to the user in Persian; code, commit messages and these files stay in English (DEVELOPMENT.md is Persian).

## Environment (read this first)
- The sandbox is TEMPORARY. `/home/claude` is reset between tasks; only `/mnt/user-data/outputs` is delivered.
  The git bundle delivered at the end of each step is the only durable copy of the project.
- Claude has no GitHub account/credentials and no secure secret store. Never ask the user to paste tokens in chat.
  Never push anywhere unless the user explicitly asks and provides a safe way to do it.
- No Docker in the sandbox: `Dockerfile`/`compose.yaml` are untested there.

## Restore the project from the bundle (new session)
The user re-uploads the latest `pcb-mosaic.bundle` (under /mnt/user-data/uploads). Then:
```bash
git bundle verify /mnt/user-data/uploads/pcb-mosaic.bundle
git clone /mnt/user-data/uploads/pcb-mosaic.bundle /home/claude/pcb-mosaic
cd /home/claude/pcb-mosaic
git fetch origin '+refs/heads/*:refs/remotes/origin/*' --tags
git branch -a ; git tag                      # inspect all branches/tags
git checkout -b <name> origin/<name>         # recreate a local branch if needed
git config user.name "pcb-mosaic dev"; git config user.email "dev@localhost"   # if unset
sudo apt-get install -y libopencv-dev cmake g++ ninja-build pkg-config           # OpenCV 4.6 (needs SIFT, >= 4.4)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build && ctest --test-dir build --output-on-failure
```
Confirm 4/4 tests pass before any change. Do not guess missing history: if the bundle is absent, say so.

## Git rules (user-mandated, non-negotiable)
1. Git is the source of truth for versions.
2. NEVER delete or rewrite history: no `reset --hard` on committed work, `rebase`, `commit --amend`, `filter-*`,
   force-push, branch/tag deletion or tag moving. Fix mistakes with a new commit or `git revert`.
3. Every new capability gets its own feature branch created from `main` (`feature/<name>`; docs use `docs/<name>`).
4. One independent, meaningful change = one commit, English message (imperative, concise).
5. Run the tests BEFORE and AFTER each change and report both.
6. NEVER merge a branch into `main` without the user's explicit permission. Ask, then wait.
7. At the end of every step deliver a complete bundle: `git bundle create /mnt/user-data/outputs/pcb-mosaic.bundle --all`,
   then `git bundle verify` it, then present the file.
8. Never push to a remote unless explicitly asked.
9. Keep `DEVELOPMENT.md` up to date (architecture, decisions, limitations, baseline/results, test instructions, roadmap)
   in the same branch as the change that makes it stale.

## End-of-step report (always, in Persian)
branch name; commit hash(es); changed files; test results (before and after); comparison with baseline `v0.1.0`
(CTest results and, when relevant, real-photo statistics from DEVELOPMENT.md section 4); `git status`.

## Never commit
Real PCB photos or any images (`*.jpg *.png ...`), `input/`, `output/`, `build/`, binaries/objects/archives,
generated `report.json`/`manifest.json`, secrets (`.env`, keys, tokens). Check `git status` / `git ls-files` before each commit.
If a small reference image is ever needed, ask first and add it with an explicit exception.

## Core requirements of the product (do not break)
- Map pixels never enter the output; final rendering always reads the ORIGINAL macro files (never the downscaled copies).
- Macros are matched directly to each other (features + RANSAC, similarity first; affine/homography only with enough,
  well-spread data and a meaningful error drop; invalid transforms rejected). Inlier count alone never accepts a pair.
  Global adjustment over the overlap graph; the map only fixes position/orientation, never forces its own assembly errors.
- No dependence on file-name order. Separate/ambiguous groups are never glued together; unplaced images/groups are reported.
  If map registration is unreliable, `--roi` fails with a clear error instead of guessing a crop.
- Uncovered output is transparent (PNG with alpha). Default scale comes from macro resolution (not map resolution).
- `--output-mode auto|single|tiles` (default auto): memory is checked BEFORE allocating the canvas; `auto` falls back to tiles
  without lowering resolution and records the reason; `single` errors out before allocation. Tiles never build the full canvas,
  never hold all source files in memory, use a render margin that is cropped before saving, and write `manifest.json`.
  Full mosaic and ROI behave identically; tiles == single-file result within tolerance (currently exactly equal).
- Outputs: diagnostic map image (separate from the result) and `report.json` (accepted/rejected pairs with reasons, errors,
  groups, coverage, size, scale, chosen mode and reason).
- Deliverables stay buildable: sources, `CMakeLists.txt`, `Dockerfile`, `compose.yaml` (input read-only, output writable), `README.md`.
- CTest must run without real photos or downloads (synthetic data with known transforms).

## Technical invariants worth remembering
- Sampling uses `remap` with maps from ABSOLUTE canvas coordinates; `warpAffine` quantises relative to the block origin and
  breaks tile/ROI equality. Do not switch back.
- EXIF orientation is deliberately ignored (`IMREAD_IGNORE_ORIENTATION`) so analysis and render use the same pixels.
- `20261213_224006.jpg` in the user's photo set is an overview photo, not a macro; the map used was `complete_image.jpg`.

## Working style
Do not change algorithms unless the current step asks for it. Propose the next feature from the roadmap and wait for approval.
Be honest about results: report failures and untested parts as they are.
