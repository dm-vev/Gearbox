#!/usr/bin/env python3
"""
Deterministic architectural & harness invariant checker for Gearbox6 OS.

Enforces the strict 4-Layer Operating System Isolation Model:
  1. Kernel (+ Kernel/Abi, Hardware, Devices, Libraries):
       - Knows NOTHING about the OS, Environment, or Applications.
       - Zero references to apps/OS features (Telegram, Mail, RSS, AI, MeshCore, Meshtastic,
         Nokia, TOTP, KeePass, Launcher, TaskSwitcher, Theme, Locale, Clipboard, Decoy, etc.).
  2. Api (Working C++20 Platform Libraries .gbdl / .gbsl):
       - Public headers (Api/*/include/**) NEVER expose or include Kernel/, Hardware/, Devices/,
         or Environment/.
  3. Environment (OS System Daemons & Servers):
       - Knows NOTHING about Kernel/, Hardware/, Devices/, or Applications/.
       - Built strictly on top of Api/ and Libraries/.
  4. Applications:
       - Know ONLY Api/ (and base freestanding Libraries/Foundation, Libraries/Coroutines).
       - Zero includes from Kernel/, Hardware/, Devices/, or Environment/.

Also enforces:
  - Single-concept filenames: ZERO `*And*` filenames or directories anywhere (e.g. `FooAndBar.hpp`).
  - Hardware-Independent vs Hardware-Dependent boundaries inside Kernel/ and Hardware/.
  - Bare-metal C++20 subset (-fno-exceptions -fno-rtti, no FreeRTOS/ESP-IDF/Zephyr/NuttX/esp_elf).
"""
from __future__ import annotations

import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

FORBIDDEN_AND_NAME_RX = re.compile(r'[a-z0-9]And[A-Z]')

FORBIDDEN_INCLUDES = [
    (re.compile(r'^\s*#\s*include\s*[<"](freertos|FreeRTOS)/', re.M), "FreeRTOS is forbidden"),
    (re.compile(r'^\s*#\s*include\s*[<"](esp_system\.h|esp_wifi\.h|driver/)', re.M), "ESP-IDF OS runtime headers are forbidden"),
    (re.compile(r'^\s*#\s*include\s*[<"]esp_elf', re.M), "esp_elf is forbidden; use custom ImageLoader"),
    (re.compile(r'^\s*#\s*include\s*[<"]zephyr/', re.M), "Zephyr is forbidden"),
    (re.compile(r'^\s*#\s*include\s*[<"]nuttx/', re.M), "NuttX is forbidden"),
]

FORBIDDEN_CPP_FEATURES = [
    (re.compile(r'\btry\s*\{'), "C++ exceptions (try) are forbidden (-fno-exceptions)"),
    (re.compile(r'\bcatch\s*\('), "C++ exceptions (catch) are forbidden (-fno-exceptions)"),
    (re.compile(r'\bthrow\b'), "C++ exceptions (throw) are forbidden (-fno-exceptions)"),
    (re.compile(r'\bdynamic_cast\s*<'), "C++ RTTI (dynamic_cast) is forbidden (-fno-rtti)"),
    (re.compile(r'\btypeid\s*\('), "C++ RTTI (typeid) is forbidden (-fno-rtti)"),
    (re.compile(r'\bstd::vector\s*<'), "Unbounded std::vector is forbidden; use gbx::foundation::FixedVector or arena buffers"),
    (re.compile(r'\bstd::string\b(?!_view)'), "Unbounded std::string is forbidden; use std::string_view or gbx::foundation::StaticString"),
    (re.compile(r'\bstd::shared_ptr\s*<'), "std::shared_ptr is forbidden; use gbx::foundation::ReferencePointer"),
    (re.compile(r'\bstd::(unordered_)?map\s*<'), "Unbounded std::map/unordered_map is forbidden; use gbx::foundation::FixedHashMap"),
    (re.compile(r'\bstd::function\s*<'), "Heap-allocating std::function is forbidden; use gbx::foundation::Function"),
]

# Rule 1: Kernel, Hardware, Devices, Libraries know NOTHING about OS, Api, Environment, Applications.
KERNEL_LAYER_FORBIDDEN_INCLUDES = [
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Api/', re.M), "Kernel/Hardware/Libraries cannot include Api/"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Environment/', re.M), "Kernel/Hardware/Libraries cannot include Environment/"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Applications/', re.M), "Kernel/Hardware/Libraries cannot include Applications/"),
]

KERNEL_FORBIDDEN_OS_CONCEPTS = re.compile(
    r'\b(telegram|meshtastic|meshcore|nokia|totp|keepass|task_switcher|TaskSwitcher|'
    r'Launcher|MeshService|SyncService|'
    r'shortcut_key|display_title|DecoyUser|DECOY_USER|decoy_mode|CLIPBOARD|Clipboard|'
    r'THEME_CHANGED|LOCALE_CHANGED|POWER_PROFILE_CHANGED|CompanionBridge|gameboy|chip8)\b',
    re.I,
)

# Rule 2: Public Api headers hide Kernel, Hardware, Devices, Environment, Applications.
API_PUBLIC_FORBIDDEN_INCLUDES = [
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Kernel/', re.M), "Public Api/ header cannot leak Kernel/ headers"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Hardware/', re.M), "Public Api/ header cannot include Hardware/"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Devices/', re.M), "Public Api/ header cannot include Devices/"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Environment/', re.M), "Public Api/ header cannot include Environment/"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Applications/', re.M), "Public Api/ header cannot include Applications/"),
    (re.compile(r'^\s*#\s*include\s*[<"]soc/', re.M), "Public Api/ header cannot include soc/ registers"),
]

# Rule 3: Environment knows NOTHING about Kernel, Hardware, Devices, Applications.
ENVIRONMENT_FORBIDDEN_INCLUDES = [
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Kernel/', re.M), "Environment cannot include Kernel/ (Environment knows no Kernel)"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Hardware/', re.M), "Environment cannot include Hardware/"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Devices/', re.M), "Environment cannot include Devices/"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Applications/', re.M), "Environment cannot include Applications/"),
    (re.compile(r'^\s*#\s*include\s*[<"]soc/', re.M), "Environment cannot access hardware soc/ headers"),
]

# Rule 4: Applications know ONLY Api (+ Foundation/Coroutines).
APPLICATIONS_FORBIDDEN_INCLUDES = [
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Kernel/', re.M), "Application cannot include Kernel/ (Applications know only Api)"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Hardware/', re.M), "Application cannot include Hardware/"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Devices/', re.M), "Application cannot include Devices/"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Environment/', re.M), "Application cannot include Environment/"),
    (re.compile(r'^\s*#\s*include\s*[<"]soc/', re.M), "Application cannot include soc/ headers"),
]

# Internal Kernel & Hardware two-tree boundaries:
PORTABLE_KERNEL_FORBIDDEN = [
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Kernel/Architecture/(Isa|Realizations)/', re.M),
     "Portable Kernel code cannot include concrete Architecture/Isa or Realizations"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Kernel/Abi/Architecture/', re.M),
     "Portable Kernel code cannot include target-specific Kernel/Abi/Architecture/"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Hardware/(Controllers|Realizations)/', re.M),
     "Portable Kernel code cannot include Hardware/Controllers or Realizations"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Devices/(Lilygo|HostSimulator)', re.M),
     "Portable Kernel code cannot include concrete DeviceVariant headers"),
]

ISA_FORBIDDEN = [
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Kernel/Architecture/Realizations/', re.M),
     "ISA layer cannot depend on SoC Architecture Realizations"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Kernel/Abi/Architecture/Espressif', re.M),
     "ISA layer cannot depend on SoC-specific ABI headers"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/(Hardware|Devices)/', re.M),
     "ISA layer cannot depend on Hardware or Devices"),
]

HW_ABSTRACT_FORBIDDEN = [
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Hardware/(Controllers|Realizations)/', re.M),
     "Hardware/Abstract cannot include Controllers or Realizations"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Devices/', re.M),
     "Hardware/Abstract cannot include Devices"),
]

HW_CONTROLLERS_FORBIDDEN = [
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Hardware/Realizations/', re.M),
     "Hardware/Controllers cannot include concrete Realizations"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Devices/', re.M),
     "Hardware/Controllers cannot include Devices"),
]

PROCESS_FORBIDDEN_LOADER = [
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Kernel/ImageLoader/', re.M),
     "ProcessManagement cannot depend on ImageLoader"),
    (re.compile(r'^\s*#\s*include\s*[<"]gbx/Kernel/Abi/BinaryFormat/', re.M),
     "ProcessManagement cannot depend on BinaryFormat"),
]

CPP_DIRS = [
    "Libraries",
    "Hardware",
    "Devices",
    "Bootloader",
    "Kernel",
    "Api",
    "Environment",
    "Applications",
    "Simulator",
    "SystemImage",
    "Tests",
]
KERNEL_LAYER_DIRS = {"Libraries", "Hardware", "Devices", "Bootloader", "Kernel"}
CPP_EXTS = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx"}


def strip_comments_and_strings(src: str) -> str:
    pattern = re.compile(
        r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
        re.M,
    )
    return pattern.sub(" ", src)


def check_agents_md_size(errors: list[str]) -> None:
    agents_md = ROOT / "AGENTS.md"
    if not agents_md.exists():
        errors.append("Missing root AGENTS.md")
        return
    size = agents_md.stat().st_size
    if size > 20000:
        errors.append(f"AGENTS.md is {size} bytes (keep under 20,000 bytes)")


def check_no_legacy_contracts_dir(errors: list[str]) -> None:
    if (ROOT / "Contracts").exists():
        errors.append("Top-level Contracts/ directory is deprecated; pure kernel ABI belongs in Kernel/Abi/ and OS APIs belong in Api/")


def check_feature_list(errors: list[str], strict: bool) -> None:
    fl_path = ROOT / "state" / "feature_list.json"
    if not fl_path.exists():
        errors.append("Missing state/feature_list.json")
        return
    try:
        data = json.loads(fl_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        errors.append(f"Invalid JSON in state/feature_list.json: {exc}")
        return

    features = data.get("features")
    if not isinstance(features, list) or not features:
        errors.append("state/feature_list.json must contain a non-empty 'features' list")
        return

    ids = set()
    valid_statuses = {"pending", "in_progress", "implemented", "verified", "blocked"}
    for idx, f in enumerate(features):
        fid = f.get("id")
        if not fid or not isinstance(fid, str):
            errors.append(f"Feature #{idx} missing string 'id'")
            continue
        if fid in ids:
            errors.append(f"Duplicate feature id: {fid}")
        ids.add(fid)
        if f.get("status") not in valid_statuses:
            errors.append(f"{fid}: invalid status '{f.get('status')}'")
        if not isinstance(f.get("passes"), bool):
            errors.append(f"{fid}: 'passes' must be boolean")
        if f.get("passes") is True:
            vb = f.get("verified_by")
            if not isinstance(vb, str) or not vb.strip():
                errors.append(f"{fid}: passes=true requires non-empty 'verified_by'")
            if f.get("status") != "verified":
                errors.append(f"{fid}: passes=true requires status='verified'")
            if strict and not (ROOT / f.get("spec_path", "")).exists():
                errors.append(f"{fid}: passes=true but spec missing: {f.get('spec_path')}")

    for f in features:
        for dep in f.get("depends_on", []):
            if dep not in ids:
                errors.append(f"{f.get('id')}: unknown dependency '{dep}'")


def check_cpp_sources(errors: list[str]) -> int:
    scanned = 0
    for dirname in CPP_DIRS:
        base = ROOT / dirname
        if not base.exists():
            continue
        for item in sorted(base.rglob("*")):
            rel = item.relative_to(ROOT)
            if FORBIDDEN_AND_NAME_RX.search(item.name):
                errors.append(f"{rel}: '*And*' compound naming is forbidden; split each concept into its own file/directory")
            if not item.is_file() or item.suffix.lower() not in CPP_EXTS:
                continue

            scanned += 1
            raw = item.read_text(encoding="utf-8", errors="replace")
            rel_str = rel.as_posix()

            for rx, msg in FORBIDDEN_INCLUDES:
                if rx.search(raw):
                    errors.append(f"{rel}: {msg}")

            stripped = strip_comments_and_strings(raw)
            m_and = FORBIDDEN_AND_NAME_RX.search(stripped)
            if m_and:
                errors.append(f"{rel}: '*And*' compound identifier ('{m_and.group(0)}') is forbidden in C/C++ code")
            for rx, msg in FORBIDDEN_CPP_FEATURES:
                if rx.search(stripped):
                    errors.append(f"{rel}: {msg}")

            if dirname in KERNEL_LAYER_DIRS:
                for rx, msg in KERNEL_LAYER_FORBIDDEN_INCLUDES:
                    if rx.search(raw):
                        errors.append(f"{rel}: {msg}")
                m = KERNEL_FORBIDDEN_OS_CONCEPTS.search(raw)
                if m:
                    errors.append(
                        f"{rel}: OS/Application concept '{m.group(0)}' leaked into {dirname}/ (Kernel knows nothing about OS/Apps)"
                    )

            if dirname == "Api" and "/include/" in rel_str:
                for rx, msg in API_PUBLIC_FORBIDDEN_INCLUDES:
                    if rx.search(raw):
                        errors.append(f"{rel}: {msg}")

            if dirname == "Environment":
                for rx, msg in ENVIRONMENT_FORBIDDEN_INCLUDES:
                    if rx.search(raw):
                        errors.append(f"{rel}: {msg}")

            if dirname == "Applications":
                for rx, msg in APPLICATIONS_FORBIDDEN_INCLUDES:
                    if rx.search(raw):
                        errors.append(f"{rel}: {msg}")

            is_concrete_layer = (
                rel_str.startswith("Kernel/Architecture/Isa/")
                or rel_str.startswith("Kernel/Architecture/Realizations/")
                or rel_str.startswith("Kernel/Abi/Architecture/")
                or rel_str.startswith("Hardware/Controllers/")
                or rel_str.startswith("Hardware/Realizations/")
                or (rel_str.startswith("Devices/") and not rel_str.startswith("Devices/Interfaces/"))
            )
            if dirname in KERNEL_LAYER_DIRS and not is_concrete_layer:
                for rx, msg in PORTABLE_KERNEL_FORBIDDEN:
                    if rx.search(raw):
                        errors.append(f"{rel}: {msg}")

            if rel_str.startswith("Kernel/Architecture/Isa/"):
                for rx, msg in ISA_FORBIDDEN:
                    if rx.search(raw):
                        errors.append(f"{rel}: {msg}")

            if rel_str.startswith("Hardware/Abstract/"):
                for rx, msg in HW_ABSTRACT_FORBIDDEN:
                    if rx.search(raw):
                        errors.append(f"{rel}: {msg}")

            if rel_str.startswith("Hardware/Controllers/"):
                for rx, msg in HW_CONTROLLERS_FORBIDDEN:
                    if rx.search(raw):
                        errors.append(f"{rel}: {msg}")

            if rel_str.startswith("Kernel/ProcessManagement/") or rel_str.startswith("Kernel/Abi/ProcessManagement/"):
                for rx, msg in PROCESS_FORBIDDEN_LOADER:
                    if rx.search(raw):
                        errors.append(f"{rel}: {msg}")

    return scanned


def check_skills_and_hooks(errors: list[str]) -> None:
    hooks_file = ROOT / ".agents" / "hooks.json"
    if hooks_file.exists():
        try:
            json.loads(hooks_file.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            errors.append(f"Invalid JSON in .agents/hooks.json: {exc}")

    skills_dir = ROOT / ".agents" / "skills"
    if skills_dir.exists():
        for skill in sorted(skills_dir.iterdir()):
            if not skill.is_dir():
                continue
            skill_md = skill / "SKILL.md"
            if not skill_md.exists():
                errors.append(f"Skill directory {skill.name} missing SKILL.md")
                continue
            head = skill_md.read_text(encoding="utf-8")[:600]
            if not head.startswith("---\n") or "name:" not in head or "description:" not in head:
                errors.append(f".agents/skills/{skill.name}/SKILL.md missing valid YAML frontmatter")


def check_api_depth(errors: list[str], strict: bool) -> None:
    api_root = ROOT / "Api"
    if not strict or not api_root.exists():
        return
    kits = [d for d in sorted(api_root.iterdir()) if d.is_dir()]
    if not kits:
        return
    for kit in kits:
        hdrs = list((kit / "include").rglob("*.hpp")) if (kit / "include").exists() else []
        if len(hdrs) < 8:
            errors.append(
                f"Api/{kit.name}: shallow/toy library ({len(hdrs)} headers < minimum 8 single-concept C++20 headers)"
            )


def main() -> int:
    strict = "--strict" in sys.argv[1:]
    errors: list[str] = []

    check_agents_md_size(errors)
    check_no_legacy_contracts_dir(errors)
    check_feature_list(errors, strict=strict)
    check_skills_and_hooks(errors)
    scanned = check_cpp_sources(errors)
    check_api_depth(errors, strict=strict)

    if errors:
        print(f"INVARIANTS FAILED ({len(errors)} issue(s), {scanned} C/C++ files scanned):", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print(f"INVARIANTS OK ({scanned} C/C++ files scanned, strict={strict})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
