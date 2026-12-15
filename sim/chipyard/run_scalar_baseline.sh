#!/usr/bin/env bash
# Scalar CPU baseline driver: builds/runs each (CASE, FIELD) pair of
# scalar_baseline_test.c on the Chipyard Verilator simulator and assembles
# the kernel table. One metric per simulator run via the htif exit code,
# same mechanism as run_perf_baseline.sh.
#
# Usage:  ./run_scalar_baseline.sh
#         SIM=/path/to/simulator ./run_scalar_baseline.sh
set -uo pipefail
cd "$(dirname "$0")"

SIM="${SIM:-../../../chipyard/sims/verilator/simulator-chipyard.harness-chipyard.DecodeKvRocketConfig}"
CC="${CC:-riscv64-none-elf-gcc}"
ARCH="${ARCH:-rv64imac_zicsr}"
ABI="${ABI:-lp64}"
CHIPYARD_TESTS="${CHIPYARD_TESTS:-../../../chipyard/tests}"
TIMEOUT="${TIMEOUT:-300}"
RAW="${RAW:-/tmp/scalar_baseline_raw.csv}"

[ -x "$SIM" ] || { echo "simulator not found: $SIM" >&2; exit 1; }
command -v "$CC" >/dev/null || { echo "no $CC; run inside: nix shell nixpkgs#pkgsCross.riscv64-embedded.buildPackages.gcc" >&2; exit 1; }

BINS="$(mktemp -d)"
trap 'rm -rf "$BINS"' EXIT
: > "$RAW"

run_one() {
  local label="$1" defs="$2"
  local elf="$BINS/$label.riscv" log code

  if ! "$CC" -O2 -Wall -I"$CHIPYARD_TESTS" $defs -march="$ARCH" -mabi="$ABI" -mcmodel=medany \
       -ffreestanding -nostdlib -nostartfiles -T htif_min.ld crt0.S \
       scalar_baseline_test.c -o "$elf" 2>/dev/null; then
    echo "  BUILD-FAIL $label" >&2; return 1
  fi

  log="$(timeout "$TIMEOUT" "$SIM" "$elf" 2>&1 | grep -a -m1 'exit code = ' || true)"
  code="${log##*exit code = }"
  code="$(printf '%s' "$code" | tr -cd '0-9')"
  if [ -z "${code:-}" ]; then
    echo "  NO-RESULT  $label (timeout or clean exit)" >&2
    echo "$label,-1" >> "$RAW"; return 1
  fi

  printf '  %-16s packed=%s value=%s\n' "$label" "$code" "$((code & 0xFFFFFF))"
  echo "$label,$code" >> "$RAW"
}

echo "== building and running one metric per sim =="
for c in 0 1 2 3; do
  for f in 0 1 2; do
    run_one "case${c}_field${f}" "-DCASE=$c -DFIELD=$f"
  done
done

echo
echo "== results =="
python3 - "$RAW" <<'PY'
import sys

rows = {}
with open(sys.argv[1]) as fh:
    for line in fh:
        line = line.strip()
        if not line:
            continue
        label, packed = line.split(",")
        packed = int(packed)
        rows[label] = None if packed < 0 else (packed >> 24, packed & 0xFFFFFF)

KERNELS = [
    # case, name, work description, ops (MACs/elements) for cycles-per-op
    (0, "matadd i32",   "N=1024",          1024),
    (1, "matmul i32",   "32x32x32",        32 * 32 * 32),
    (2, "dp4a int4",    "1024 pairs x8",   1024 * 8),
    (3, "gemv int4x8",  "64x256",          64 * 256),
]

def get(case, field, want_tag):
    v = rows.get("case%d_field%d" % (case, field))
    if v is None:
        return None
    tag, val = v
    return val if tag == want_tag else None

ok_all = True
print("  %-14s %10s %10s %12s  %s" %
      ("kernel", "cycles", "cyc/op", "checksum", "verify"))
out = []
for case, name, work, ops in KERNELS:
    cyc = get(case, 0, 10 + case)
    chk = get(case, 1, 20 + case)
    bad = get(case, 2, 30 + case)
    if cyc is None or chk is None or bad is None:
        print("  %-14s MISSING (see raw above)" % name)
        ok_all = False
        continue
    verdict = "PASS" if bad == 0 else "FAIL first-mismatch=%d" % (bad - 1)
    if bad != 0:
        ok_all = False
    clamped = " (clamped)" if cyc == 0xFFFFFF else ""
    print("  %-14s %10d %10.2f %12d  %s%s" %
          (name, cyc, cyc / ops, chk, verdict, clamped))
    out.append((case, name, work, cyc, cyc / ops, chk, bad == 0))

print("\nCSV")
print("case,kernel,work,cycles,cycles_per_op,checksum,verify_pass")
for case, name, work, cyc, cpo, chk, passed in out:
    print("%d,%s,%s,%d,%.4f,%d,%s" % (case, name, work, cyc, cpo, chk, passed))

sys.exit(0 if ok_all else 1)
PY
