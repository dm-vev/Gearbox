#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

STRICT=0
FIX=0
for arg in "$@"; do
  case "$arg" in
    --strict) STRICT=1 ;;
    --fix) FIX=1 ;;
    *) echo "Unknown flag: $arg" >&2; exit 2 ;;
  esac
done

echo "=== Gearbox6 Auto-Linter Suite (strict=$STRICT, fix=$FIX) ==="

mapfile -t FORMAT_FILES < <(
  python3 - <<'PY'
import json, pathlib

root = pathlib.Path(".")
baseline_path = root / "scripts" / "lint_legacy_baseline.json"
baseline = set(json.loads(baseline_path.read_text(encoding="utf-8")).keys()) if baseline_path.is_file() else set()
excluded = {
    "Bootloader/include/gbx/Bootloader/RecoveryAssets.hpp",
    "Bootloader/include/gbx/Bootloader/BootPartitionTable.hpp",
    "Api/Graphics/include/gbx/Api/Graphics/E72FontsData.hpp",
    "Api/Graphics/include/gbx/Api/Graphics/E72IconsData.hpp",
    "Api/Graphics/include/gbx/Api/Graphics/E72ThemesData.hpp",
}
dirs = ("Bootloader", "Libraries", "Hardware", "Devices", "Kernel", "Api", "Environment", "Applications", "Simulator", "SystemImage", "Tests")
files = []
for d in dirs:
    p = root / d
    if not p.exists():
        continue
    for f in sorted(p.rglob("*")):
        if not f.is_file() or f.suffix not in {".hpp", ".cpp"}:
            continue
        rel = f.as_posix()
        if rel in excluded:
            continue
        if rel.startswith("Bootloader/") or rel == "Tests/TestBootloaderRecovery.cpp" or rel not in baseline:
            files.append(rel)
for rel in sorted(set(files)):
    print(rel)
PY
)

mapfile -t TIDY_FILES < <(
  python3 - <<'PY'
import json, pathlib

root = pathlib.Path(".")
baseline_path = root / "scripts" / "lint_legacy_baseline.json"
baseline = set(json.loads(baseline_path.read_text(encoding="utf-8")).keys()) if baseline_path.is_file() else set()
cc_path = root / "build-host" / "compile_commands.json"
cc_files = set()
if cc_path.is_file():
    for entry in json.loads(cc_path.read_text(encoding="utf-8")):
        p = pathlib.Path(entry["file"])
        try:
            cc_files.add(p.resolve().relative_to(root.resolve()).as_posix())
        except ValueError:
            pass

files = []
for f in sorted((root / "Bootloader" / "src").glob("*.cpp")):
    rel = f.as_posix()
    if rel in cc_files:
        files.append(rel)
if (root / "Tests" / "TestBootloaderRecovery.cpp").is_file():
    if "Tests/TestBootloaderRecovery.cpp" in cc_files:
        files.append("Tests/TestBootloaderRecovery.cpp")

dirs = ("Libraries", "Hardware", "Devices", "Kernel", "Api", "Environment", "Applications", "Simulator", "Tests")
for d in dirs:
    p = root / d
    if not p.exists():
        continue
    for f in sorted(p.rglob("*.cpp")):
        rel = f.as_posix()
        if rel not in baseline and rel in cc_files:
            files.append(rel)

for rel in sorted(set(files)):
    print(rel)
PY
)

mapfile -t CPPCHECK_FILES < <(
  python3 - <<'PY'
import json, pathlib

root = pathlib.Path(".")
baseline_path = root / "scripts" / "lint_legacy_baseline.json"
baseline = set(json.loads(baseline_path.read_text(encoding="utf-8")).keys()) if baseline_path.is_file() else set()

files = []
for base in ("Bootloader/src", "Bootloader/esp32s3/src"):
    p = root / base
    if p.exists():
        for f in sorted(p.glob("*.cpp")):
            rel = f.as_posix()
            if rel not in {"Bootloader/src/RecoveryRenderer.cpp", "Bootloader/src/RecoveryRendererFont.cpp"}:
                files.append(rel)

dirs = ("Libraries", "Hardware", "Devices", "Kernel", "Api", "Environment", "Applications", "Simulator", "SystemImage")
for d in dirs:
    p = root / d
    if not p.exists():
        continue
    for f in sorted(p.rglob("*.cpp")):
        rel = f.as_posix()
        if rel not in baseline:
            files.append(rel)

for rel in sorted(set(files)):
    print(rel)
PY
)

mapfile -t INCLUDE_ARGS < <(
  python3 - <<'PY'
import pathlib

root = pathlib.Path(".")
dirs = ("Bootloader", "Libraries", "Hardware", "Devices", "Kernel", "Api", "Environment", "Applications", "Simulator")
incs = []
for d in dirs:
    p = root / d
    if not p.exists():
        continue
    for inc in sorted(p.rglob("include")):
        if inc.is_dir():
            incs.append(f"-I{inc.as_posix()}")
for item in incs:
    print(item)
PY
)

FAILED=0

echo "[1/5] Static architectural invariants (check_invariants.py --strict)..."
if ! python3 scripts/check_invariants.py --strict; then
  FAILED=1
fi

echo "[2/5] Embedded bare-metal style, modularity & safety linter (lint_embedded.py)..."
if [ "$STRICT" -eq 1 ]; then
  if ! python3 scripts/lint_embedded.py --strict; then
    FAILED=1
  fi
else
  python3 scripts/lint_embedded.py || true
fi

echo "[3/5] Formatting check (clang-format, ${#FORMAT_FILES[@]} files)..."
if command -v clang-format >/dev/null 2>&1; then
  if [ "$FIX" -eq 1 ]; then
    clang-format -i -style=file "${FORMAT_FILES[@]}"
    echo "  clang-format: formatted ${#FORMAT_FILES[@]} files in place."
  else
    if ! clang-format --dry-run --Werror -style=file "${FORMAT_FILES[@]}"; then
      echo "  clang-format: formatting differences detected (run ./scripts/lint.sh --fix)." >&2
      FAILED=1
    else
      echo "  clang-format: OK (${#FORMAT_FILES[@]} files)"
    fi
  fi
else
  echo "  (skipped: clang-format not installed)"
fi

echo "[4/5] C++ static analysis (clang-tidy, ${#TIDY_FILES[@]} files)..."
if command -v clang-tidy >/dev/null 2>&1 && [ "${#TIDY_FILES[@]}" -gt 0 ]; then
  if [ ! -f "build-host/compile_commands.json" ] && [ -f "CMakeLists.txt" ]; then
    cmake -S . -B build-host -G Ninja \
      -DGEARBOX_TARGET=host \
      -DGEARBOX_ENABLE_SANITIZERS=ON \
      -DCMAKE_BUILD_TYPE=Debug >/dev/null
  fi
  if [ -f "build-host/compile_commands.json" ]; then
    if ! python3 - "$STRICT" -- "${TIDY_FILES[@]}" <<'PY'
import concurrent.futures, json, os, pathlib, re, subprocess, sys

strict = sys.argv[1] == "1"
sep = sys.argv.index("--")
files = sys.argv[sep + 1:]

root = pathlib.Path(".").resolve()
baseline_path = root / "scripts" / "lint_legacy_baseline.json"
baseline = set(json.loads(baseline_path.read_text(encoding="utf-8")).keys()) if baseline_path.is_file() else set()

jobs = max(1, min(len(files), int(os.environ.get("GBX_LINT_JOBS", os.cpu_count() or 1))))
rx = re.compile(r"^(/[^:]+):\d+:\d+: (warning|error): ")

def run_one(path: str) -> str:
    proc = subprocess.run(
        ["clang-tidy", "-p", "build-host", "--quiet", path],
        capture_output=True,
        text=True,
    )
    return proc.stdout + "\n" + proc.stderr

with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
    outputs = list(pool.map(run_one, files))

new_diags = []
legacy_diags = 0
for combined in outputs:
    keep_block = False
    for line in combined.splitlines():
        m = rx.match(line)
        if m:
            p = pathlib.Path(m.group(1)).resolve()
            try:
                rel = p.relative_to(root).as_posix()
            except ValueError:
                rel = m.group(1)
            if rel in baseline:
                legacy_diags += 1
                keep_block = False
            else:
                new_diags.append(line)
                keep_block = True
        elif keep_block and not re.match(r"^\d+ warnings? generated\.$", line.strip()):
            new_diags.append(line)

if new_diags:
    for item in new_diags:
        print(item, file=sys.stderr)
    print(f"  clang-tidy: FAILED ({len(new_diags)} diagnostic line(s) in non-legacy files, {legacy_diags} legacy ignored)", file=sys.stderr)
    if strict:
        sys.exit(1)
else:
    print(f"  clang-tidy: OK ({len(files)} files, {jobs} jobs, {legacy_diags} legacy header warning(s) ignored)")
PY
    then
      FAILED=1
    fi
  else
    echo "  (skipped: build-host/compile_commands.json missing)"
  fi
else
  echo "  (skipped: no matching files in build-host/compile_commands.json or clang-tidy missing)"
fi

echo "[5/5] Deep C++ analysis (cppcheck, ${#CPPCHECK_FILES[@]} files)..."
if command -v cppcheck >/dev/null 2>&1; then
  # RecoveryRenderer.cpp pulls in generated 14K-pixel RecoveryAssets.hpp which causes
  # cppcheck 2.13 AST expansion to hang; RecoveryRenderer.cpp is still checked by clang-tidy
  # and host ASan/UBSan -Werror builds.
  # Filter findings against scripts/lint_legacy_baseline.json so legacy 3cec4d0 headers
  # pulled in transitively never block strict checks on newly added / decomposed files.
  if ! python3 - "${INCLUDE_ARGS[@]}" -- "${CPPCHECK_FILES[@]}" <<'PY'
import json, os, pathlib, re, subprocess, sys

root = pathlib.Path(".")
baseline_path = root / "scripts" / "lint_legacy_baseline.json"
baseline = set(json.loads(baseline_path.read_text(encoding="utf-8")).keys()) if baseline_path.is_file() else set()

argv = sys.argv[1:]
sep = argv.index("--")
inc_args = argv[:sep]
files = argv[sep + 1:]

jobs = max(1, min(len(files) or 1, int(os.environ.get("GBX_LINT_JOBS", os.cpu_count() or 1))))
cmd = [
    "cppcheck",
    f"-j{jobs}",
    "--std=c++20",
    "--language=c++",
    "--enable=warning,performance,portability",
    "--inline-suppr",
    "--suppress=missingIncludeSystem",
    "--suppress=missingInclude",
    "--suppress=unusedFunction",
    "--suppress=unmatchedSuppression",
    "--template={file}:{line}: [{id}] ({severity}) {message}",
    "--quiet",
    *inc_args,
    *files,
]
proc = subprocess.run(cmd, capture_output=True, text=True)
rx = re.compile(r"^([^:]+):\d+: \[")
new_issues = []
legacy_count = 0
for line in (proc.stderr + "\n" + proc.stdout).splitlines():
    m = rx.match(line)
    if not m:
        continue
    rel = pathlib.Path(m.group(1)).as_posix()
    if rel in baseline:
        legacy_count += 1
    else:
        new_issues.append(line)

if new_issues:
    for item in new_issues:
        print(item, file=sys.stderr)
    print(f"  cppcheck: FAILED ({len(new_issues)} issue(s) in non-legacy files, {legacy_count} legacy ignored)", file=sys.stderr)
    sys.exit(1)

print(f"  cppcheck: OK ({len(files)} files, {jobs} jobs, {legacy_count} legacy header warning(s) ignored)")
PY
  then
    FAILED=1
  fi
else
  echo "  (skipped: cppcheck not installed)"
fi

if [ "$FAILED" -ne 0 ] && [ "$STRICT" -eq 1 ]; then
  echo "=== LINT FAILED (strict=1) ===" >&2
  exit 1
fi

if [ "$FAILED" -ne 0 ]; then
  echo "=== LINT REPORTED ISSUES (advisory mode) ==="
  exit 0
fi

echo "=== LINT PASSED ==="
