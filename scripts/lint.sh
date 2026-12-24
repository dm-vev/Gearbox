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
  find Bootloader -type f \( -name '*.hpp' -o -name '*.cpp' \) \
    ! -name 'RecoveryAssets.hpp' \
    ! -name 'BootPartitionTable.hpp' | sort
  if [ -f "Tests/TestBootloaderRecovery.cpp" ]; then
    echo "Tests/TestBootloaderRecovery.cpp"
  fi
)

mapfile -t TIDY_FILES < <(
  find Bootloader/src -type f -name '*.cpp' | sort
  if [ -f "Tests/TestBootloaderRecovery.cpp" ]; then
    echo "Tests/TestBootloaderRecovery.cpp"
  fi
)

FAILED=0

echo "[1/5] Static architectural invariants (check_invariants.py --strict)..."
if ! python3 scripts/check_invariants.py --strict; then
  FAILED=1
fi

echo "[2/5] Embedded bare-metal style & safety linter (lint_embedded.py)..."
if [ "$STRICT" -eq 1 ]; then
  if ! python3 scripts/lint_embedded.py --strict; then
    FAILED=1
  fi
else
  python3 scripts/lint_embedded.py || true
fi

echo "[3/5] Formatting check (clang-format)..."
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

echo "[4/5] C++ static analysis (clang-tidy)..."
if command -v clang-tidy >/dev/null 2>&1; then
  if [ ! -f "build-host/compile_commands.json" ] && [ -f "CMakeLists.txt" ]; then
    cmake -S . -B build-host -G Ninja \
      -DGEARBOX_TARGET=host \
      -DGEARBOX_ENABLE_SANITIZERS=ON \
      -DCMAKE_BUILD_TYPE=Debug >/dev/null
  fi
  if [ -f "build-host/compile_commands.json" ]; then
    TIDY_ARGS=( -p build-host --quiet )
    if [ "$STRICT" -eq 1 ]; then
      TIDY_ARGS+=( --warnings-as-errors='*' )
    fi
    if ! clang-tidy "${TIDY_ARGS[@]}" "${TIDY_FILES[@]}"; then
      FAILED=1
    else
      echo "  clang-tidy: OK (${#TIDY_FILES[@]} files)"
    fi
  else
    echo "  (skipped: build-host/compile_commands.json missing)"
  fi
else
  echo "  (skipped: clang-tidy not installed)"
fi

echo "[5/5] Deep C++ analysis (cppcheck)..."
if command -v cppcheck >/dev/null 2>&1; then
  # RecoveryRenderer.cpp pulls in generated 14K-pixel RecoveryAssets.hpp which causes
  # cppcheck 2.13 AST expansion to hang; RecoveryRenderer.cpp is still checked by clang-tidy
  # and host ASan/UBSan -Werror builds.
  if ! cppcheck --std=c++20 --language=c++ \
      --enable=warning,performance,portability \
      --inline-suppr \
      --suppress=missingIncludeSystem \
      --suppress=missingInclude \
      --suppress=unusedFunction \
      --suppress=unmatchedSuppression \
      --error-exitcode=1 \
      --quiet \
      -iBootloader/src/RecoveryRenderer.cpp \
      -IBootloader/include \
      -IBootloader/esp32s3/include \
      -ILibraries/Foundation/include \
      Bootloader/src \
      Bootloader/esp32s3/src; then
    FAILED=1
  else
    echo "  cppcheck: OK"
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
