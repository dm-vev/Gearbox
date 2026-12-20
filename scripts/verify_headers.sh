#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

SEARCH_ROOTS=()
for d in Libraries Hardware Devices Bootloader Kernel Api Environment Applications Simulator; do
  if [ -d "$d" ]; then
    SEARCH_ROOTS+=("$d")
  fi
done

INCLUDES=()
while IFS= read -r inc_dir; do
  INCLUDES+=("-I$inc_dir")
done < <(find "${SEARCH_ROOTS[@]}" -type d -name include | sort)

CPP_COUNT=0
while IFS= read -r hdr; do
  printf '#include "%s"\n' "$hdr" | \
    g++ -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wpedantic -Wshadow \
      "${INCLUDES[@]}" -x c++ -fsyntax-only -
  CPP_COUNT=$((CPP_COUNT + 1))
done < <(find "${SEARCH_ROOTS[@]}" -type f \( -name '*.hpp' -o -name '*.h' \) | sort)

C_COUNT=0
if [ -d "Kernel/Abi" ]; then
  while IFS= read -r hdr; do
    printf '#include "%s"\n' "$hdr" | \
      gcc -std=c2x -Wall -Wextra -Werror -Wpedantic \
        "${INCLUDES[@]}" -x c -fsyntax-only -
    C_COUNT=$((C_COUNT + 1))
  done < <(find Kernel/Abi -type f -name '*.h' | sort)
fi

echo "HEADER_COMPILE_OK: cpp_headers=$CPP_COUNT c_abi_headers=$C_COUNT"
python3 scripts/check_invariants.py --strict
