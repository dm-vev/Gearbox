---
name: gearbox-codex-ui-handoff
description: >-
  Cross-model handoff procedure for delegating UX architecture, visual design
  system updates, and 320x240 UI mockups to Codex (gpt-6.3-astra) while keeping
  Gearbox6 kernel/display/input contracts strictly aligned.
---

# Gearbox6 Codex UI Handoff

Visual design system and UX architecture (`design/DESIGN_SYSTEM.md`, `design/mockups.html`) are owned by **Codex (`gpt-6.3-astra`)**. Engineering agents implement the C++20 `ui/` runtime strictly against Codex's design spec and `abi/display.hpp` + `abi/input.hpp`.

## When to Use

- Updating or adding screens/widgets in `design/DESIGN_SYSTEM.md` or `design/mockups.html`.
- Resolving visual/typographic ambiguities found while implementing `M2-02` (`ui/`).

## Procedure

1. Never hand-edit UX/UI visual specs yourself; instead formulate a concrete functional brief referencing `PRODUCT_VISION.md`, `ARCHITECTURE.md`, and the exact `abi/` display/input constraints (`320x240 RGB565`, `fb_commit(rect)`, `KeyEvent/TrackballEvent/TouchEvent`).
2. Invoke Codex CLI non-interactively with workspace-write sandbox:
   ```bash
   export PATH="$HOME/.nvm/versions/node/v22.20.0/bin:$PATH"
   codex exec \
     -m gpt-6.3-astra \
     -s workspace-write \
     -C /home/tikhon/Документы/Gearbox6 \
     --skip-git-repo-check \
     -o design/CODEX_REPORT.md \
     "<focused UI brief>"
   ```
3. Verify that Codex only touched files under `design/` (`git status --short`), did not alter `AGENTS.md`, `ARCHITECTURE.md`, or C++ code, and record the update in `state/progress.log`.
