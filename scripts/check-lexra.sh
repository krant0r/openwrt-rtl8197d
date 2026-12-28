#!/usr/bin/env bash
# Fail if a built MIPS ELF contains lwl, lwr, swl or swr, or if the kernel has
# jumps that the CPU can execute wrongly, or misses functions in the I-MEM.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OPENWRT_DIR="${1:-${OPENWRT_DIR:-$ROOT/openwrt}}"

OD="$(find "$OPENWRT_DIR/staging_dir" -type f -name 'mips-openwrt-linux-musl-objdump' | head -n 1 || true)"
if [[ -z "$OD" ]]; then
  echo "objdump not found under $OPENWRT_DIR/staging_dir" >&2
  exit 1
fi

mapfile -t FILES < <(
  find "$OPENWRT_DIR/build_dir" "$OPENWRT_DIR/staging_dir" \
    -type f \( -name '*.ko' -o -name '*.so' -o -name '*.so.*' \) 2>/dev/null || true
)

if [[ ${#FILES[@]} -eq 0 ]]; then
  echo "No kernel modules or shared libraries found. Build the target first." >&2
  exit 1
fi

bad_total=0
checked=0
for f in "${FILES[@]}"; do
  if ! "$OD" -d "$f" >/dev/null 2>&1; then
    continue
  fi
  checked=$((checked + 1))
  bad="$("$OD" -d "$f" 2>/dev/null | awk '
    $0 ~ /^[[:space:]]*[0-9a-f]+:/ {
      for (i = 1; i <= NF; i++) {
        if ($i == "lwl" || $i == "lwr" || $i == "swl" || $i == "swr") c++
      }
    }
    END { print c+0 }
  ')"
  if [[ "$bad" -gt 0 ]]; then
    echo "FORBIDDEN $bad  $f"
    bad_total=$((bad_total + bad))
  fi
done

echo "Checked $checked ELF files, forbidden instructions: $bad_total"
if [[ "$bad_total" -ne 0 ]]; then
  exit 1
fi

# Jumps to the last two words of a page, see the script for details
VMLINUX="$(find "$OPENWRT_DIR"/build_dir/target-*/linux-rtl8197d_*/linux-*/ -maxdepth 1 -type f -name vmlinux | head -n 1)"
if [[ -z "$VMLINUX" ]]; then
  echo "vmlinux not found under $OPENWRT_DIR/build_dir" >&2
  exit 1
fi
# Out-of-tree modules (mac80211, the switch driver) are built next to the kernel
mapfile -t MODULES < <(
  find "$(dirname "$(dirname "$VMLINUX")")" \
    \( -name 'ipkg-*' -o -name .pkgdir \) -prune -o -type f -name '*.ko' -print
)
python3 "$ROOT/scripts/check-page-end.py" "$VMLINUX" "${MODULES[@]}"

# Functions that should be in the on-chip instruction memory
python3 "$ROOT/scripts/check-imem.py" "$VMLINUX" \
  "$ROOT/target/linux/rtl8197d/files-6.18/arch/mips/realtek/imem-rtl8197d.lds.h"
python3 "$ROOT/scripts/check-imem.py" --modules "$VMLINUX" \
  "$ROOT/target/linux/rtl8197d/files-6.18/arch/mips/include/asm/module.lds.h" "${MODULES[@]}"
