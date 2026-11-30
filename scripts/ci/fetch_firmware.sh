#!/usr/bin/env bash
# Populate $FW_DIR/amdgpu with every firmware file listed in
# CONFIG_EXTRA_FIRMWARE of the 6.18 defconfig.
#
# Sources, in order:
#   1. $FW_SRC/amdgpu (default /lib/firmware), including .zst/.xz variants
#   2. pinned linux-firmware mirrors (reproducible builds)
#
# Environment:
#   FW_DIR   output directory          (default: ./firmware)
#   FW_SRC   local firmware root       (default: /lib/firmware)
#   JOBS     parallel downloads        (default: 8)
#
# Usage: scripts/ci/fetch_firmware.sh [defconfig]
set -euo pipefail

REPO_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
DEFCONFIG="${1:-$REPO_DIR/defconfig/charlotte_6.18_defconfig}"
FW_DIR="${FW_DIR:-$PWD/firmware}"
FW_SRC="${FW_SRC:-/lib/firmware}"
JOBS="${JOBS:-8}"
GPU_DIR="$FW_DIR/amdgpu"
MIN_SIZE=256

# Pinned commits keep CI builds reproducible.  The kernel.org URL is the
# upstream repository and is used as a last resort.
MIRRORS="
https://raw.githubusercontent.com/pop-os/linux-firmware/1683282d549746d7fcc8b63e3e107eff4680c444/amdgpu
https://raw.githubusercontent.com/endlessm/linux-firmware/15fadb6da305801f74233d07602d174e58c4a611/amdgpu
https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/amdgpu
"

if [ ! -f "$DEFCONFIG" ]; then
  echo "ERROR: defconfig not found: $DEFCONFIG" >&2
  exit 1
fi

names=()
while IFS= read -r name; do
  [ -n "$name" ] && names+=("$name")
done < <(sed -n 's/^CONFIG_EXTRA_FIRMWARE="\(.*\)"$/\1/p' "$DEFCONFIG" \
         | tr ' ' '\n' | sed -n 's|^amdgpu/||p')

if [ "${#names[@]}" -eq 0 ]; then
  echo "ERROR: no amdgpu firmware listed in $DEFCONFIG" >&2
  exit 1
fi

mkdir -p "$GPU_DIR"

try_local() {
  local name="$1" dest="$2" src
  for src in "$FW_SRC/amdgpu/$name" "$FW_SRC/amdgpu/$name.zst" "$FW_SRC/amdgpu/$name.xz"; do
    [ -e "$src" ] || continue
    case "$src" in
      *.zst)
        command -v zstd >/dev/null 2>&1 || continue
        zstd -dc "$src" >"$dest" 2>/dev/null && return 0
        ;;
      *.xz)
        command -v xz >/dev/null 2>&1 || continue
        xz -dc "$src" >"$dest" 2>/dev/null && return 0
        ;;
      *)
        cp -Lf "$src" "$dest" 2>/dev/null && return 0
        ;;
    esac
  done
  rm -f "$dest"
  return 1
}

fetch_one() {
  local name="$1" dest="$GPU_DIR/$1" base size
  if [ -s "$dest" ]; then
    return 0
  fi
  if try_local "$name" "$dest"; then
    return 0
  fi
  while IFS= read -r base; do
    [ -n "$base" ] || continue
    rm -f "$dest.part"
    if curl -fsSL --retry 3 --retry-delay 2 \
         --connect-timeout 20 --max-time 180 \
         -o "$dest.part" "$base/$name"; then
      size=$(wc -c <"$dest.part" | tr -d ' ')
      if [ "$size" -ge "$MIN_SIZE" ]; then
        mv -f "$dest.part" "$dest"
        return 0
      fi
    fi
  done <<<"$MIRRORS"
  rm -f "$dest.part"
  echo "ERROR: could not fetch amdgpu/$name" >&2
  return 1
}

echo "==> fetching ${#names[@]} firmware files into $GPU_DIR"

fail=0
pids=()
for name in "${names[@]}"; do
  fetch_one "$name" &
  pids+=("$!")
  if [ "${#pids[@]}" -ge "$JOBS" ]; then
    wait "${pids[0]}" || fail=1
    pids=("${pids[@]:1}")
  fi
done
for pid in "${pids[@]}"; do
  wait "$pid" || fail=1
done

missing=()
for name in "${names[@]}"; do
  [ -s "$GPU_DIR/$name" ] || missing+=("$name")
done

if [ "${#missing[@]}" -ne 0 ]; then
  echo "ERROR: missing firmware files:" >&2
  printf '  amdgpu/%s\n' "${missing[@]}" >&2
  exit 1
fi
if [ "$fail" -ne 0 ]; then
  echo "ERROR: at least one download failed" >&2
  exit 1
fi

echo "==> firmware ready: ${#names[@]} files, $(du -sh "$GPU_DIR" | cut -f1) in $GPU_DIR"
