#!/usr/bin/env bash
# DMA bandwidth-vs-depth-and-latency sweep (block level, no SoC).
#
# Requires decode_kv_top to expose DMA_MAX_OUTSTANDING as a parameter (default
# 32, behaviour unchanged). Each depth is a separate Verilator build (~6 s);
# latency is a runtime argument to the harness.
#
# Usage: ./run_bw_sweep.sh [RTL_DIR]
set -uo pipefail
RTL="${1:-/home/palontologist/Downloads/dev/tiny-gpu/src}"
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${WORK:-$HOME/.tmp/opencode/dkv_bw}"
DEPTHS=(1 2 4 8 16 32)
LATS=(6 20 40 75 150)
BEATS="${BEATS:-2048}"

mkdir -p "$WORK"
cp "$HERE/tb_bw.cpp" "$WORK/"
cp "$RTL"/*.sv "$WORK/" 2>/dev/null
cd "$WORK"

if ! grep -q 'DMA_MAX_OUTSTANDING' decode_kv_top.sv; then
  echo "ERROR: $RTL/decode_kv_top.sv does not expose DMA_MAX_OUTSTANDING." >&2
  echo "Add 'parameter DMA_MAX_OUTSTANDING = 32' and pass it to the dma_engine" >&2
  echo "instance (.MAX_OUTSTANDING(DMA_MAX_OUTSTANDING)); default keeps behaviour." >&2
  exit 1
fi

echo "== building one model per depth =="
for D in "${DEPTHS[@]}"; do
  verilator -Wno-WIDTHEXPAND -cc --exe --build -j 2 -O3 --top-module decode_kv_top \
    -GDMA_MAX_OUTSTANDING="$D" -Mdir "obj$D" \
    decode_kv_top.sv dma_engine.sv scratchpad.sv gemm_tile_int4.sv kv_pager.sv \
    attention_decode.sv tb_bw.cpp -o tb_bw > /dev/null 2>&1 || {
      echo "build failed for depth=$D" >&2; exit 1; }
  printf 'obj%s ' "$D"
done
echo

echo
echo "cyc per 16-byte beat (rows = outstanding depth, cols = response latency cycles)"
printf '%6s' depth
for L in "${LATS[@]}"; do printf '%9s' "lat=$L"; done
printf '%11s\n' "B/cyc@32l"
for D in "${DEPTHS[@]}"; do
  printf '%6d' "$D"
  for L in "${LATS[@]}"; do
    out="./obj$D/tb_bw $L $BEATS"
    v="$(eval "$out" | grep -o 'cyc_per_beat=[0-9.]*' | cut -d= -f2)"
    printf '%9s' "$v"
  done
  b="$(./obj$D/tb_bw 32 "$BEATS" | grep -o 'bytes_per_cycle=[0-9.]*' | cut -d= -f2)"
  printf '%11s\n' "$b"
done

echo
echo "Model: cyc/beat ~= latency/depth, saturating at 1.0 (16 B/cycle for one"
echo "128-bit response port). Verify against your own numbers before use."
