#!/usr/bin/env python3
"""
Deterministic bare-metal C++20 style & production safety linter for Gearbox6 Bootloader/.

Rules:
  [UB-BSS]          Direct pointer comparison on linker symbols (_bss_start/_bss_end/_init_array_*).
  [DUP-CRT0]        Duplicate ZeroBss()/RunConstructors() definitions across multiple .cpp files.
  [STACK-ROOT]      Large root app object allocated on the stack inside call_start_cpu0().
  [DISCARD-STATUS]  Discarded Status via (void) on Commit*/AppendEvent/EraseSector/Write.
  [NODISCARD]       Missing [[nodiscard]] on Status-returning method declarations in headers.
  [WDT-MISSING]     Entrypoint calls DisableWatchdogs() with a superloop but never configures/feeds WDT.
  [DEAD-READ]       Local initialized from a call and only suppressed via (void)var;.
  [HARDCODED-BOARD] Hardcoded T-Deck Plus board strings in Bootloader/esp32s3/src/*.cpp.
  [MIXED-STYLE]     snake_case method declarations inside classes in Bootloader headers.
"""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
BOOTLOADER_DIR = ROOT / "Bootloader"

EXCLUDED_FILES = {
    "Bootloader/include/gbx/Bootloader/RecoveryAssets.hpp",
}
FROZEN_ABI_FILES = {
    "Bootloader/include/gbx/Bootloader/BootPartitionTable.hpp",
    "Bootloader/esp32s3/include/gbx/Bootloader/Esp32S3/RomApi.hpp",
}
ENTRY_MAIN_FILES = {
    "Stage2Main.cpp",
    "RecoveryMain.cpp",
    "KernelStubMain.cpp",
}

RE_UB_BSS = re.compile(
    r"(&?_bss_start\s*<\s*&?_bss_end|&_init_array_start\s*<\s*&_init_array_end|"
    r"for\s*\(\s*auto\s+\w+\s*=\s*_init_array_start\s*;\s*\w+\s*<\s*_init_array_end|"
    r"for\s*\(\s*u32\s*\*\s*\w+\s*=\s*&_bss_start\s*;\s*\w+\s*<\s*&_bss_end)"
)
RE_ZERO_BSS_DEF = re.compile(r"\bvoid\s+ZeroBss\s*\(")
RE_RUN_CTORS_DEF = re.compile(r"\bvoid\s+RunConstructors\s*\(")
RE_CALL_START = re.compile(r"\bvoid\s+call_start_cpu0\s*\(\s*\)\s*\{([\s\S]*?)^\}", re.M)
RE_STACK_ROOT = re.compile(
    r"\b(?:gbx::bootloader::esp32s3::)?(RecoveryApp|Stage2Bootloader|KernelStubApp)\s+\w+\s*;"
)
RE_DISCARD_STATUS = re.compile(
    r"\(\s*void\s*\)\s*[\w.\->]+\.(CommitOta|CommitControlBlock|AppendEvent|EraseSector|BootFromRam)\s*\("
)
RE_STATUS_METHOD = re.compile(
    r"^(?P<indent>[ \t]*)(?:virtual\s+|static\s+)?Status\s+(?P<name>[A-Za-z_]\w*)\s*\("
)
RE_DEAD_LOCAL_DECL = re.compile(
    r"\bconst\s+[\w:<>&\s]+\s+(?P<var>[A-Za-z_]\w*)\s*=\s*[^;]+\([^;]*\)\s*;"
)
RE_HARDCODED_BOARD = re.compile(r'"(?:LilyGO\s+)?T-Deck Plus"')
RE_SNAKE_METHOD = re.compile(
    r"^[ \t]*(?:\[\[nodiscard\]\]\s+)?(?:virtual\s+|static\s+|constexpr\s+)*"
    r"[\w:<>*&\s]+\s+(?P<name>[a-z][a-z0-9]*_[a-z0-9_]+)\s*\([^;]*\)\s*"
    r"(?:const\s*)?(?:noexcept\s*)?(?:=\s*0|override)?\s*;",
)
RE_CLASS_START = re.compile(r"^\s*(?:class|struct)\s+(?:alignas\([^)]*\)\s+)?[A-Za-z_]\w*")
RE_NON_METHOD_HEAD = re.compile(r"^\s*(?:return|if|for|while|switch|typedef|using|static_assert)\b")


def strip_comments(text: str) -> str:
    return re.sub(r"//[^\n]*|/\*[\s\S]*?\*/", lambda m: "\n" * m.group(0).count("\n"), text)


def line_number(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def add_finding(findings: list[str], rule: str, rel: str, line: int, msg: str) -> None:
    findings.append(f"[{rule}] {rel}:{line}: {msg}")


def check_file(path: pathlib.Path, findings: list[str], zero_bss_defs: list[str], run_ctors_defs: list[str]) -> None:
    rel = path.relative_to(ROOT).as_posix()
    if rel in EXCLUDED_FILES:
        return

    raw = path.read_text(encoding="utf-8", errors="replace")
    clean = strip_comments(raw)
    lines = clean.splitlines()
    raw_lines = raw.splitlines()
    is_header = path.suffix in {".h", ".hpp"}
    is_frozen = rel in FROZEN_ABI_FILES
    is_esp_src = rel.startswith("Bootloader/esp32s3/src/")

    # 1. [UB-BSS]
    for m in RE_UB_BSS.finditer(clean):
        add_finding(
            findings,
            "UB-BSS",
            rel,
            line_number(clean, m.start()),
            "Linker symbol pointer comparison is UB; convert to uintptr_t via BootStartup.hpp",
        )

    # 2. [DUP-CRT0] collection
    if path.suffix == ".cpp":
        if RE_ZERO_BSS_DEF.search(clean):
            zero_bss_defs.append(rel)
        if RE_RUN_CTORS_DEF.search(clean):
            run_ctors_defs.append(rel)

    # 3. [STACK-ROOT]
    for m_fn in RE_CALL_START.finditer(clean):
        body = m_fn.group(1)
        body_offset = m_fn.start(1)
        for m_obj in RE_STACK_ROOT.finditer(body):
            add_finding(
                findings,
                "STACK-ROOT",
                rel,
                line_number(clean, body_offset + m_obj.start()),
                f"Root object '{m_obj.group(1)}' allocated on boot stack; use static .bss + placement new",
            )

    # 4. [DISCARD-STATUS]
    for m in RE_DISCARD_STATUS.finditer(clean):
        add_finding(
            findings,
            "DISCARD-STATUS",
            rel,
            line_number(clean, m.start()),
            f"Discarded Status from '{m.group(1)}()'; check and handle/log error explicitly",
        )

    # 5. [NODISCARD] (headers only, excluding frozen ABI)
    if is_header and not is_frozen:
        for idx, line in enumerate(lines, start=1):
            if "[[nodiscard]]" in line:
                continue
            prev_line = lines[idx - 2] if idx >= 2 else ""
            if "[[nodiscard]]" in prev_line:
                continue
            m = RE_STATUS_METHOD.match(line)
            if m and not line.strip().startswith("//"):
                # Skip free constexpr helper definitions or return statements
                if "return " in line or line.strip().endswith("{"):
                    continue
                add_finding(
                    findings,
                    "NODISCARD",
                    rel,
                    idx,
                    f"Status-returning method '{m.group('name')}()' should be marked [[nodiscard]]",
                )

    # 6. [WDT-MISSING]
    if path.name in ENTRY_MAIN_FILES:
        has_disable = "DisableWatchdogs(" in clean
        has_superloop = "for (;;)" in clean or "for(;;)" in clean
        has_wdt_active = "ConfigureWatchdog(" in clean and "FeedWatchdog(" in clean
        if has_disable and has_superloop and not has_wdt_active:
            add_finding(
                findings,
                "WDT-MISSING",
                rel,
                1,
                "Entrypoint calls DisableWatchdogs() with a superloop but never calls ConfigureWatchdog() and FeedWatchdog()",
            )

    # 7. [DEAD-READ]
    for idx, line in enumerate(lines, start=1):
        m = RE_DEAD_LOCAL_DECL.search(line)
        if not m:
            continue
        var = m.group("var")
        # Scan next 8 lines for `(void)var;`
        window = "\n".join(lines[idx : idx + 8])
        if re.search(rf"\(\s*void\s*\)\s*{re.escape(var)}\s*;", window):
            # Ensure it isn't referenced meaningfully elsewhere in the whole file
            occurrences = re.findall(rf"\b{re.escape(var)}\b", clean)
            if len(occurrences) <= 2:
                add_finding(
                    findings,
                    "DEAD-READ",
                    rel,
                    idx,
                    f"Dead local '{var}' initialized from call and suppressed with (void){var};",
                )

    # 8. [HARDCODED-BOARD]
    if is_esp_src:
        for idx, line in enumerate(raw_lines, start=1):
            # Ignore comments
            code_part = line.split("//", 1)[0]
            if RE_HARDCODED_BOARD.search(code_part):
                add_finding(
                    findings,
                    "HARDCODED-BOARD",
                    rel,
                    idx,
                    "Hardcoded board name string; move to BoardConfig.hpp",
                )

    # 9. [MIXED-STYLE] (snake_case methods inside classes in Bootloader headers, excluding frozen)
    if is_header and not is_frozen:
        in_type = False
        brace_depth = 0
        type_depth = 0
        for idx, line in enumerate(lines, start=1):
            stripped = line.strip()
            if not in_type and RE_CLASS_START.match(line):
                in_type = True
                type_depth = brace_depth + 1
            brace_depth += line.count("{") - line.count("}")
            if in_type and brace_depth < type_depth:
                in_type = False
                continue
            if not in_type or brace_depth != type_depth:
                continue
            if not stripped or stripped.startswith(("#", "using ", "friend ")):
                continue
            if RE_NON_METHOD_HEAD.match(stripped):
                continue
            m = RE_SNAKE_METHOD.match(line)
            if m:
                name = m.group("name")
                if name.startswith("operator"):
                    continue
                add_finding(
                    findings,
                    "MIXED-STYLE",
                    rel,
                    idx,
                    f"snake_case method '{name}()' in Bootloader class; use PascalCase",
                )


def main() -> int:
    strict = "--strict" in sys.argv[1:]
    findings: list[str] = []
    zero_bss_defs: list[str] = []
    run_ctors_defs: list[str] = []

    if not BOOTLOADER_DIR.exists():
        print("LINT_EMBEDDED OK (no Bootloader/ directory)")
        return 0

    for path in sorted(BOOTLOADER_DIR.rglob("*")):
        if not path.is_file() or path.suffix.lower() not in {".h", ".hpp", ".c", ".cpp"}:
            continue
        check_file(path, findings, zero_bss_defs, run_ctors_defs)

    if len(zero_bss_defs) > 1:
        add_finding(
            findings,
            "DUP-CRT0",
            ", ".join(zero_bss_defs),
            1,
            f"Duplicate ZeroBss() definitions across {len(zero_bss_defs)} files; share BootStartup.hpp",
        )
    if len(run_ctors_defs) > 1:
        add_finding(
            findings,
            "DUP-CRT0",
            ", ".join(run_ctors_defs),
            1,
            f"Duplicate RunConstructors() definitions across {len(run_ctors_defs)} files; share BootStartup.hpp",
        )

    if findings:
        print(f"LINT_EMBEDDED FOUND {len(findings)} issue(s) (strict={strict}):")
        for item in findings:
            print(f"  {item}")
        return 1 if strict else 0

    print(f"LINT_EMBEDDED OK (0 issues, strict={strict})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
