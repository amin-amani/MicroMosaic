# CLAUDE.md

Follow `AGENTS.md` (rules, Git policy, product requirements, invariants, bundle restore) and read `DEVELOPMENT.md`
(architecture, decisions, limitations, baseline, roadmap) before changing anything. This file holds only
Claude-specific instructions; do not copy rules from `AGENTS.md` here.

## Language
Talk to the user in Persian. Code, commit messages, `AGENTS.md` and `CLAUDE.md` stay in English; `DEVELOPMENT.md` and `README.md` are Persian.

## Sandbox environment
- `/home/claude` is TEMPORARY (reset between tasks). Only `/mnt/user-data/outputs` is delivered to the user, so the bundle
  delivered at the end of each step is the only durable copy of the project.
- Deliver the bundle as `/mnt/user-data/outputs/pcb-mosaic.bundle` (`git bundle create ... --all`, then `git bundle verify`)
  and show it with `present_files`. Also present changed documents separately when the user asks.
- Restore in a new session: the user re-uploads the bundle (it appears under `/mnt/user-data/uploads`); follow
  "Restore from a bundle" in `AGENTS.md`, then set the local identity if missing:
  `git config user.name "pcb-mosaic dev"; git config user.email "dev@localhost"`.
- Install the toolchain when needed: `apt-get install -y libopencv-dev cmake g++ ninja-build pkg-config`.
- This file is not auto-loaded in a new session: the user must ask to read `CLAUDE.md` first.

## Credentials and network
Claude has no GitHub account and no secure secret store. Never ask the user to paste tokens in chat; pushing is the user's
job (see the `git clone`/`git push` instructions already given: clone the bundle, set `origin`, push `main` and tags).
Docker is not available in the sandbox, so `Dockerfile`/`compose.yaml` remain untested there.

## Reporting
End each step with the report defined in `AGENTS.md` (Git policy, item 8), written in Persian.
