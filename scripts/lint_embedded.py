#!/usr/bin/env python3
"""
Repo-wide deterministic bare-metal C++20 style, modularity & production safety linter
for Gearbox6 OS.

Legacy files snapshotted in scripts/lint_legacy_baseline.json (from commit e5ddad2)
must never grow past their baseline line count; Bootloader/ and every newly added or
decomposed file (not in the legacy baseline) must pass 100% of strict rules:

  [UB-BSS]              Direct pointer comparison on linker symbols (_bss_start/_bss_end/_init_array_*).
  [DUP-CRT0]            Duplicate ZeroBss()/RunConstructors() definitions across multiple .cpp files.
  [STACK-ROOT]          Large root app object allocated on the stack inside call_start_cpu0().
  [DISCARD-STATUS]      Discarded Status via (void) on Commit*/Append*/Erase*/Write*/Save*/BootFromRam.
  [NODISCARD]           Missing [[nodiscard]] on Status/Expected-returning method declarations.
  [WDT-MISSING]         Entrypoint calls DisableWatchdogs() with a superloop but never configures/feeds WDT.
  [DEAD-READ]           Local initialized from a call and only suppressed via (void)var;.
  [HARDCODED-BOARD]     Hardcoded T-Deck Plus board strings in Bootloader/esp32s3/src/*.cpp.
  [MIXED-STYLE]         snake_case method declarations inside classes (exempt: override, operator*).
  [TRAILING-UNDERSCORE] trailing_underscore_ class members; enforce m_camelCase.
  [EMBEDDED-STD]        Host-only C++ std headers (<chrono>, <iostream>, <thread>, etc.) in embedded layers.
  [GOD-FILE]            New files > 350 lines (Tests/*.cpp > 450 lines), or legacy files growing.
  [GOD-FUNC]            Function/method body > 80 lines in non-legacy files.
"""
from __future__ import annotations

import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
BASELINE_PATH = ROOT / "scripts" / "lint_legacy_baseline.json"

SCAN_DIRS = (
    "Libraries",
    "Bootloader",
    "Hardware",
    "Devices",
    "Kernel",
    "Api",
    "Environment",
    "Applications",
    "Simulator",
    "SystemImage",
    "Tests",
)
EMBEDDED_DIRS = (
    "Libraries",
    "Bootloader",
    "Hardware",
    "Devices",
    "Kernel",
    "Api",
    "Environment",
    "Applications",
)

EXCLUDED_FILES = {
    "Bootloader/include/gbx/Bootloader/RecoveryAssets.hpp",
}
FROZEN_ABI_FILES = {
    "Bootloader/include/gbx/Bootloader/BootPartitionTable.hpp",
    "Bootloader/include/gbx/Bootloader/RecoveryAssets.hpp",
    "Bootloader/esp32s3/include/gbx/Bootloader/Esp32S3/RomApi.hpp",
    "Api/Graphics/include/gbx/Api/Graphics/E72FontsData.hpp",
    "Api/Graphics/include/gbx/Api/Graphics/E72IconsData.hpp",
    "Api/Graphics/include/gbx/Api/Graphics/E72ThemesData.hpp",
    "Api/Graphics/include/gbx/Api/Graphics/E72OsmSampleData.hpp",
}
ENTRY_MAIN_FILES = {
    "Stage2Main.cpp",
    "RecoveryMain.cpp",
    "KernelStubMain.cpp",
}

MAX_IMPL_LINES = 350
MAX_TEST_LINES = 450
MAX_FUNC_LINES = 80

RE_UB_BSS = re.compile(
    r"(&?_bss_start\s*<\s*&?_bss_end|&_init_array_start\s*<\s*_init_array_end|"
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
    r"\(\s*void\s*\)\s*[\w.\->]+\."
    r"(Commit\w*|AppendEvent|EraseSector|EraseBlocks|WriteBlocks|SaveState|BootFromRam)\s*\("
)
RE_STATUS_METHOD = re.compile(
    r"^(?P<indent>[ \t]*)(?:virtual\s+|static\s+|inline\s+|constexpr\s+)*"
    r"(?:(?:gbx::)?foundation::)?(?P<ret>Status|Expected\s*<[^;]*>)\s+"
    r"(?P<name>[A-Za-z_]\w*)\s*\("
)
RE_DEAD_LOCAL_DECL = re.compile(
    r"\bconst\s+[\w:<>&\s]+\s+(?P<var>[A-Za-z_]\w*)\s*=\s*[^;]+\([^;]*\)\s*;"
)
RE_HARDCODED_BOARD = re.compile(r'"(?:LilyGO\s+)?T-Deck Plus"')
RE_SNAKE_METHOD = re.compile(
    r"^[ \t]*(?:\[\[nodiscard\]\]\s+)?(?:virtual\s+|static\s+|constexpr\s+|inline\s+)*"
    r"[\w:<>*&\s]+\s+(?P<name>[a-z][a-z0-9]*_[a-z0-9_]+)\s*\([^;]*\)\s*"
    r"(?:const\s*)?(?:noexcept\s*)?(?:=\s*0|override)?\s*;",
)
RE_TRAILING_MEMBER = re.compile(
    r"^[ \t]*(?:mutable\s+)?(?:const\s+)?[\w:<>*&,\s]+\s+"
    r"(?P<name>[a-z][a-z0-9_]*_)\s*(?:\{[^;]*\}|=\s*[^;]+|\[[^\]]*\])?\s*;"
)
RE_EMBEDDED_STD = re.compile(
    r"^\s*#\s*include\s*<(chrono|iostream|sstream|fstream|thread|mutex|condition_variable)>",
    re.M,
)
RE_CLASS_START = re.compile(r"^\s*(?:class|struct)\s+(?:alignas\([^)]*\)\s+)?[A-Za-z_]\w*")
RE_NON_METHOD_HEAD = re.compile(
    r"^\s*(?:return|if|for|while|switch|typedef|using|static_assert|co_return|co_await)\b"
)
RE_CONTROL_HEAD = re.compile(r"\b(?:if|for|while|switch|catch|else|do)\s*(?:\(|$)")


def strip_comments_and_strings(text: str) -> str:
    """Replace comments and string/char literals with spaces while preserving newlines."""
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if ch == "/" and nxt == "/":
            end = text.find("\n", i)
            if end == -1:
                break
            out.append("\n")
            i = end + 1
        elif ch == "/" and nxt == "*":
            end = text.find("*/", i + 2)
            if end == -1:
                out.append("\n" * text.count("\n", i))
                break
            out.append("\n" * text.count("\n", i, end + 2))
            i = end + 2
        elif ch in ('"', "'"):
            quote = ch
            out.append(" ")
            i += 1
            while i < n:
                c = text[i]
                if c == "\\" and i + 1 < n:
                    if text[i + 1] == "\n":
                        out.append("\n")
                    i += 2
                    continue
                if c == "\n":
                    out.append("\n")
                if c == quote:
                    out.append(" ")
                    i += 1
                    break
                i += 1
        else:
            out.append(ch)
            i += 1
    return "".join(out)


def strip_comments(text: str) -> str:
    return re.sub(r"//[^\n]*|/\*[\s\S]*?\*/", lambda m: "\n" * m.group(0).count("\n"), text)


def line_number(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def add_finding(findings: list[str], rule: str, rel: str, line: int, msg: str) -> None:
    findings.append(f"[{rule}] {rel}:{line}: {msg}")


def load_baseline() -> dict[str, int]:
    if not BASELINE_PATH.is_file():
        return {}
    return json.loads(BASELINE_PATH.read_text(encoding="utf-8"))


def check_function_lengths(clean_code: str, rel: str, findings: list[str]) -> None:
    """Flag any function/method body exceeding MAX_FUNC_LINES lines."""
    # Track brace scopes; identify function definitions by inspecting text before '{'.
    stack: list[tuple[str, int, str]] = []
    i = 0
    n = len(clean_code)
    line = 1
    last_sep = 0

    while i < n:
        ch = clean_code[i]
        if ch == "\n":
            line += 1
            i += 1
            continue
        if ch == ";":
            last_sep = i + 1
            i += 1
            continue
        if ch == "{":
            header = clean_code[last_sep:i].strip()
            header_flat = " ".join(header.split())
            kind = "other"
            fn_name = ""
            if re.search(r"\b(?:namespace|class|struct|union|enum)\b", header_flat) and not (
                "(" in header_flat and ")" in header_flat and not re.search(r"\balignas\s*\(", header_flat)
            ):
                kind = "type"
            elif "=" in header_flat and not re.search(r"\boperator\s*=", header_flat):
                kind = "init"
            elif ")" in header_flat and not RE_CONTROL_HEAD.match(header_flat):
                # Likely a function/method/constructor definition.
                paren_pos = header_flat.find("(")
                prefix = header_flat[:paren_pos].strip()
                m_name = re.search(r"([~A-Za-z_][\w:]*)$", prefix)
                if m_name and not RE_CONTROL_HEAD.search(prefix):
                    kind = "func"
                    fn_name = m_name.group(1)
            stack.append((kind, line, fn_name))
            last_sep = i + 1
            i += 1
            continue
        if ch == "}":
            if stack:
                kind, start_line, fn_name = stack.pop()
                if kind == "func":
                    length = line - start_line + 1
                    if length > MAX_FUNC_LINES:
                        add_finding(
                            findings,
                            "GOD-FUNC",
                            rel,
                            start_line,
                            f"Function '{fn_name}()' is {length} lines (max {MAX_FUNC_LINES}); split it",
                        )
            last_sep = i + 1
            i += 1
            continue
        i += 1


def check_header_style(
    clean: str,
    rel: str,
    is_bootloader: bool,
    is_legacy: bool,
    is_frozen: bool,
    findings: list[str],
) -> None:
    if is_frozen or rel.startswith("Kernel/Abi/"):
        return
    if is_legacy and not is_bootloader:
        return

    lines = clean.splitlines()

    # [NODISCARD]
    for idx, line in enumerate(lines, start=1):
        if "[[nodiscard]]" in line:
            continue
        prev_line = lines[idx - 2] if idx >= 2 else ""
        if "[[nodiscard]]" in prev_line:
            continue
        m = RE_STATUS_METHOD.match(line)
        if m and not line.strip().startswith("//"):
            if "return " in line or line.strip().endswith("{"):
                continue
            add_finding(
                findings,
                "NODISCARD",
                rel,
                idx,
                f"{m.group('ret')}-returning method '{m.group('name')}()' should be marked [[nodiscard]]",
            )

    # [MIXED-STYLE] & [TRAILING-UNDERSCORE]
    in_type = False
    brace_depth = 0
    type_depth = 0
    in_access = "private"  # safe default for class; updated on struct/public/private/protected
    for idx, line in enumerate(lines, start=1):
        stripped = line.strip()
        if not in_type:
            m_cls = RE_CLASS_START.match(line)
            if m_cls:
                in_type = True
                type_depth = brace_depth + 1
                in_access = "public" if stripped.startswith("struct ") else "private"
        brace_depth += line.count("{") - line.count("}")
        if in_type and brace_depth < type_depth:
            in_type = False
            continue
        if not in_type or brace_depth != type_depth:
            continue
        if stripped in {"public:", "protected:", "private:"}:
            in_access = stripped[:-1]
            continue
        if not stripped or stripped.startswith(("#", "using ", "friend ", "typedef ")):
            continue
        if RE_NON_METHOD_HEAD.match(stripped):
            continue

        # [MIXED-STYLE]: exempt override and operator*
        if " override" not in line and not stripped.endswith("override;"):
            m_method = RE_SNAKE_METHOD.match(line)
            if m_method:
                name = m_method.group("name")
                if not name.startswith("operator"):
                    add_finding(
                        findings,
                        "MIXED-STYLE",
                        rel,
                        idx,
                        f"snake_case method '{name}()' in class; use PascalCase",
                    )

        # [TRAILING-UNDERSCORE]: check private/protected data members in non-legacy headers
        if not is_legacy and in_access in {"private", "protected"}:
            if "(" not in stripped or stripped.find("{") != -1 and stripped.find("(") > stripped.find("{"):
                m_mem = RE_TRAILING_MEMBER.match(line)
                if m_mem:
                    name = m_mem.group("name")
                    if not name.startswith("s_") and not name.startswith("k_"):
                        add_finding(
                            findings,
                            "TRAILING-UNDERSCORE",
                            rel,
                            idx,
                            f"Member '{name}' uses trailing underscore; use m_camelCase",
                        )


def check_file(
    path: pathlib.Path,
    baseline: dict[str, int],
    findings: list[str],
    zero_bss_defs: list[str],
    run_ctors_defs: list[str],
) -> None:
    rel = path.relative_to(ROOT).as_posix()
    if rel in EXCLUDED_FILES:
        return

    raw = path.read_text(encoding="utf-8", errors="replace")
    clean = strip_comments(raw)
    raw_lines = raw.splitlines()
    line_count = len(raw_lines)
    is_header = path.suffix.lower() in {".h", ".hpp"}
    is_bootloader = rel.startswith("Bootloader/") or rel == "Tests/TestBootloaderRecovery.cpp"
    is_legacy = rel in baseline
    is_frozen = rel in FROZEN_ABI_FILES
    is_esp_src = rel.startswith("Bootloader/esp32s3/src/")
    is_embedded = any(rel.startswith(d + "/") for d in EMBEDDED_DIRS)
    is_test = rel.startswith("Tests/")

    # [GOD-FILE]
    if is_legacy:
        cap = MAX_TEST_LINES if is_test else MAX_IMPL_LINES
        base_limit = baseline[rel]
        if line_count > cap:
            allowed_total = base_limit + 32
            code_lines = sum(1 for ln in clean.splitlines() if ln.strip())
            if line_count > allowed_total:
                add_finding(
                    findings,
                    "GOD-FILE",
                    rel,
                    line_count,
                    f"Legacy file grew from {base_limit} to {line_count} lines (max {allowed_total} incl. +32 header/doc allowance); extract new code into focused modules",
                )
            elif code_lines > base_limit:
                add_finding(
                    findings,
                    "GOD-FILE",
                    rel,
                    line_count,
                    f"Legacy file has {code_lines} non-comment code lines (exceeds baseline {base_limit}); extract new code into focused modules",
                )
    elif not is_frozen:
        limit = MAX_TEST_LINES if is_test else MAX_IMPL_LINES
        if line_count > limit:
            add_finding(
                findings,
                "GOD-FILE",
                rel,
                line_count,
                f"File has {line_count} lines (max {limit}); decompose into smaller single-responsibility files",
            )

    # [EMBEDDED-STD]
    if is_embedded:
        for m in RE_EMBEDDED_STD.finditer(clean):
            add_finding(
                findings,
                "EMBEDDED-STD",
                rel,
                line_number(clean, m.start()),
                f"Host-only header <{m.group(1)}> is forbidden in embedded layers; use Foundation/Time or hardware HAL",
            )

    # [DISCARD-STATUS] (repo-wide)
    for m in RE_DISCARD_STATUS.finditer(clean):
        add_finding(
            findings,
            "DISCARD-STATUS",
            rel,
            line_number(clean, m.start()),
            f"Discarded Status from '{m.group(1)}()'; check and handle/log error explicitly",
        )

    # [GOD-FUNC] (all non-legacy, non-frozen files including Bootloader/)
    if not is_legacy and not is_frozen and path.suffix.lower() in {".cpp", ".hpp"}:
        pp_stripped = re.sub(
            r"^[ \t]*#(?:[^\n\\]|\\\n)*",
            lambda m: "\n" * m.group(0).count("\n"),
            strip_comments_and_strings(raw),
            flags=re.M,
        )
        check_function_lengths(pp_stripped, rel, findings)

    # Bootloader-specific bare-metal rules
    if is_bootloader:
        for m in RE_UB_BSS.finditer(clean):
            add_finding(
                findings,
                "UB-BSS",
                rel,
                line_number(clean, m.start()),
                "Linker symbol pointer comparison is UB; convert to uintptr_t via BootStartup.hpp",
            )
        if path.suffix == ".cpp":
            if RE_ZERO_BSS_DEF.search(clean):
                zero_bss_defs.append(rel)
            if RE_RUN_CTORS_DEF.search(clean):
                run_ctors_defs.append(rel)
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
        clean_lines = clean.splitlines()
        for idx, line in enumerate(clean_lines, start=1):
            m = RE_DEAD_LOCAL_DECL.search(line)
            if not m:
                continue
            var = m.group("var")
            window = "\n".join(clean_lines[idx : idx + 8])
            if re.search(rf"\(\s*void\s*\)\s*{re.escape(var)}\s*;", window):
                occurrences = re.findall(rf"\b{re.escape(var)}\b", clean)
                if len(occurrences) <= 2:
                    add_finding(
                        findings,
                        "DEAD-READ",
                        rel,
                        idx,
                        f"Dead local '{var}' initialized from call and suppressed with (void){var};",
                    )
        if is_esp_src:
            for idx, line in enumerate(raw_lines, start=1):
                code_part = line.split("//", 1)[0]
                if RE_HARDCODED_BOARD.search(code_part):
                    add_finding(
                        findings,
                        "HARDCODED-BOARD",
                        rel,
                        idx,
                        "Hardcoded board name string; move to BoardConfig.hpp",
                    )

    if is_header:
        check_header_style(clean, rel, is_bootloader, is_legacy, is_frozen, findings)


def main() -> int:
    strict = "--strict" in sys.argv[1:]
    baseline = load_baseline()
    findings: list[str] = []
    zero_bss_defs: list[str] = []
    run_ctors_defs: list[str] = []
    scanned = 0

    for d in SCAN_DIRS:
        root_dir = ROOT / d
        if not root_dir.exists():
            continue
        for path in sorted(root_dir.rglob("*")):
            if not path.is_file() or path.suffix.lower() not in {".h", ".hpp", ".c", ".cpp"}:
                continue
            scanned += 1
            check_file(path, baseline, findings, zero_bss_defs, run_ctors_defs)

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
        print(f"LINT_EMBEDDED FOUND {len(findings)} issue(s) across {scanned} files (strict={strict}):")
        for item in findings:
            print(f"  {item}")
        return 1 if strict else 0

    print(f"LINT_EMBEDDED OK (0 issues across {scanned} files, strict={strict})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
