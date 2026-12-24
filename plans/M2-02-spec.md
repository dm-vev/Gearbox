# M2-02 Design Specification — UI Kit Runtime & Compositor (320×240 RGB565)

## 1. Scope & Goal
Deliver the freestanding, deterministic, zero-heap C++20 UI Kit runtime and damage-tracked
compositor for the LilyGO T-Deck Plus (`320 × 240` RGB565) strictly aligned with
[`design/DESIGN_SYSTEM.md`](../design/DESIGN_SYSTEM.md).

## 2. Layer Ownership & Memory Budget
All runtime modules allocate **zero heap memory** and compile with
`-std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow`.

| Layer | Module | Primary Class | SRAM / Stack Footprint |
|---|---|---|---|
| L2 `Api/Graphics` | `Rgb565Canvas.{hpp,cpp}` | `Rgb565Canvas` | Non-owning span view (~40 B) |
| L2 `Api/Graphics` | `GlyphAtlas.{hpp,cpp}` | `GlyphAtlas` | Static Flash/XIP tables (~1.2 KB ROM, 0 B RAM) |
| L2 `Api/Input` | `InputNormalizer.{hpp,cpp}` | `InputNormalizer` | Fixed POD state (~64 B) |
| L2 `Api/UserInterface` | `ThemePalette.{hpp,cpp}` | `ThemePalette` | Constexpr token struct (~48 B) |
| L2 `Api/UserInterface` | `StatusBarRenderer.{hpp,cpp}` | `StatusBarRenderer` | Stateless renderer + POD state (~32 B) |
| L2 `Api/UserInterface` | `FocusListWidget.{hpp,cpp}` | `FocusListWidget` | 32-item fixed buffer (~2.9 KB) |
| L3 `Environment/DisplayCompositor` | `FrameCompositor.{hpp,cpp}` | `FrameCompositor` | 8 layer slots + 16 dirty spans (~350 B) |
| L3 `Environment/InputMethodService` | `ImeRouter.{hpp,cpp}` | `ImeRouter` | Fixed state (~16 B) |

Framebuffer memory lives in caller-managed PSRAM/static storage (`320 × 240 × 2 = 153,600` B per
buffer; `307,200` B double-buffered).

## 3. Contracts & Reuse
- Reuses `gbx::api::graphics::{ColorRgb565, Rectangle}` (no duplicate color/rect types).
- Reuses `gbx::api::input::{PhysicalKeyCode, KeyModifiers, KeyboardLayout, allows_key_repeat}`.
- Reuses `gbx::foundation::{Crc32, StaticString, Status, utf8::decode_one, utf8::encode_one}`.
- Zero `Kernel/`, `Hardware/`, or `Devices/` includes.
- Zero `<chrono>`, `<iostream>`, `<sstream>`, `<fstream>`, `<thread>`, `<mutex>`,
  `<condition_variable>` in embedded layers.

## 4. Exact Design System Alignment
- **Geometry (§2):** `320 × 240` half-open `[x, x + w) × [y, y + h)`.
  Status bar `0, 0, 320, 18`; title header `0, 18, 320, 26`; workspace `0, 44, 320, 174`;
  command bar `0, 218, 320, 22`; list row height `34 px`, padding `8 px`, meta right `x = 313`,
  scrollbar `3 px` wide (min thumb `8 px`).
- **Palette (§3):** Exact RGB565 words for Obsidian Night (`0x10A4`, `0xEF7D`, `0xAE1B`, `0x320B`,
  `0x2168`, `0x867F`, `0x66F3`, `0xFDEC`, `0x3BB9`, `0x11B0`) and Daylight High-Contrast
  (`0xF7BD`, `0x10C5`, `0x428D`, `0xB619`, `0xDF3D`, `0x0A51`, `0x0B27`, `0x9180`, `0x2316`,
  `0x11B0`). Shared: `0xFFFF` white, `0x0843` shadow, `0x867F` glint, `0xE149` unread red.
- **Typography (§4):** Crisp 1-bit `5 × 7` bitmap glyphs (`6 × 10` cell) with ASCII, full
  Cyrillic `А–Я`, `а–я`, `Ёё`, typographic `№ « » — … ↑ ✓`, and `□` replacement fallback.
- **Input (§5):** `20 ms` key debounce, `350 ms` repeat delay, `85 ms` repeat interval (movement,
  deletion, character keys only — never `Enter`/confirm). Trackball deadzone + detent scaling +
  `65 ms` false-click guard. `Sym + Space` toggles `EN ↔ RU` JCUKEN layout with `Sym + Q..U`
  Cyrillic overflow (`ё х ъ ж э б ю`).
- **Status Bar Slots (§6):** Fixed slots `x=0..59` LoRa, `60..83` Wi-Fi, `84..169` profile +
  unread pill, `170..205` locale badge, `206..246` clock/queue, `247..319` battery.
- **Compositor (§8):** Damage-tracked partial spans (`<= 16`), ascending Z-order composition, zero
  idle redraw when clean, and sensitive-layer redaction on lock.

## 5. Verification Plan
- Format all created `.hpp`/`.cpp` files with `clang-format -i -style=file`.
- Compile and run `Tests/TestUiKitRuntime.cpp` standalone with
  `-std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow -fsanitize=address,undefined`.
- Verify `python3 scripts/check_invariants.py --strict` exits `0`.
- Verify `python3 scripts/lint_embedded.py --strict` exits `0` with 0 issues.
