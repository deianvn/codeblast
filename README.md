# CodeBlast

AI-first Architecture & Code IDE built on **KitState**, **KitUI**, and **Kit2D**.

Designed for senior developers working with AI coding agents (Codex, Antigravity, Claude Code, Gemini CLI) in the integrated **AI Terminal** while reviewing higher-level architecture, dependency changes, and function health.

## Features

- **Architecture View (Primary Main View — 3-Level Semantic Zoom)**:
  - **Level 1 — System Graph**: Visualizes classes, structs, and modules with live dependency arrows, **Git Architectural Diff** overlays (`+NEW` / `~MOD` components and newly introduced dependency edges), cycle detection (`CYCLE!`), and `All` / `Git Diff` / `Hotspots` filters.
  - **Level 2 — Class / Component Zoom**: Click any component to inspect its functions as proportional health bars (exact line counts, branch count, max nesting depth, red `>= 100L SPLIT!` flags) alongside incoming and outgoing connections.
  - **Level 3 — Code Jump**: Click any function (or any Senior Dev Insight) to jump straight into **Code View** at that exact line, and switch back with one click.
- **AI Terminal (Centerpiece)**:
  - Live interactive POSIX PTY shell (`kitui::TerminalView`) focused by default for AI CLI agents (`codex`, `claude`, `agy`, etc.), with ANSI color support, scrollback, arrow history, and `Ctrl+C`/`Ctrl+D`/`Ctrl+L`.
- **Attachable Dock Panels (Left, Bottom, Right)**:
  - **Project Explorer** (Left), **AI Terminal** & **Build & Problems** (Bottom), **CMake** (Gradle-style lifecycle/targets/CTest) & **Outline** (Right) — every panel can be toggled from its edge rail or re-docked across Left / Bottom / Right at runtime.
- **Code View**:
  - Multi-tab editor with C++20/CMake/JSON/Markdown syntax highlighting, line numbers, diagnostics, Find bar, `kitstate::UndoStack` Undo/Redo, and live autocomplete (`Ctrl+Space`).

## Build & Run

```bash
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/codeblast /path/to/project
```
