# CLAUDE.md

Follow `AGENTS.md` (rules, Git policy, product requirements, invariants) and read `DEVELOPMENT.md`
(architecture, decisions, limitations, baseline, roadmap) before changing anything. This file holds only
Claude-specific instructions; do not copy rules from `AGENTS.md` here.

## Language
Talk to the user in Persian. Code, commit messages, `AGENTS.md` and `CLAUDE.md` stay in English; `DEVELOPMENT.md` and `README.md` are Persian.

## Sandbox environment
- `/home/claude` is temporary. Put the single validated AIFlow delivery ZIP in `/mnt/user-data/outputs` and present it with `present_files`.
- Resume from an authorized checkout at the verified base SHA; ask for missing access rather than requesting a history archive.
- Install the toolchain when needed: `apt-get install -y libopencv-dev cmake g++ ninja-build pkg-config`.
- This file is not auto-loaded in a new session: the user must ask to read `CLAUDE.md` first.

## Credentials and network
Claude has no GitHub account and no secure secret store. Never ask the user to paste tokens in chat; pushing is the user's
job.
Docker is not available in the sandbox, so `Dockerfile`/`compose.yaml` remain untested there.

## Reporting
End each step with the report defined in `AGENTS.md` (Git policy, item 8), written in Persian.
