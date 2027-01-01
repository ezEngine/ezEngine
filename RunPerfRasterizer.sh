#!/bin/bash
# Profiles the rasterizer performance test using Linux perf and opens the result in hotspot.
# Usage: ./RunPerfRasterizer.sh [build-dir]
#   build-dir: directory containing RendererTest (default: Output/Bin/LinuxNinjaGccDev64)
# Environment:
#   PERF_CPU: CPU list the test is pinned to (taskset syntax). Defaults to the first performance core
#             on Intel hybrid CPUs, so results don't depend on whether the scheduler picks a P- or E-core.
#             Set PERF_CPU=all to disable pinning.
# Unprivileged user-space profiling requires kernel.perf_event_paranoid <= 2
# or suitable perf capabilities. This script does not change system permissions.

set -e

BUILD_DIR="${1:-Output/Bin/LinuxNinjaGccDev64}"
TEST_BIN="$BUILD_DIR/RendererTest"

if [ ! -f "$TEST_BIN" ]; then
  echo "Error: $TEST_BIN not found. Build RendererTest first."
  exit 1
fi

if ! command -v perf &> /dev/null; then
  echo "Error: perf not found. Install the Linux perf tools first." >&2
  exit 1
fi

PERF_DATA="perf.data"
PERF_FIFO_DIR="$(mktemp -d)"
trap 'rm -rf "$PERF_FIFO_DIR"' EXIT
mkfifo "$PERF_FIFO_DIR/ctl" "$PERF_FIFO_DIR/ack"

# The test sends 'enable'/'disable' through these FIFOs around its measured loops,
# so test framework startup and scene setup are not recorded.
export EZ_PERF_CTL_FIFO="$PERF_FIFO_DIR/ctl"
export EZ_PERF_ACK_FIFO="$PERF_FIFO_DIR/ack"

TEST_CMD=("$TEST_BIN" -agent -filter "GenericMOC - Top")
if [ -z "$PERF_CPU" ] && [ -r /sys/devices/cpu_core/cpus ]; then
  # Intel hybrid CPUs list their P-cores here, e.g. "0-11".
  PERF_CPU="$(cut -d, -f1 /sys/devices/cpu_core/cpus | cut -d- -f1)"
fi
if [ -n "$PERF_CPU" ] && [ "$PERF_CPU" != "all" ]; then
  if ! command -v taskset &> /dev/null; then
    echo "Error: taskset not found (util-linux). Set PERF_CPU=all to run without pinning." >&2
    exit 1
  fi
  echo "Pinning RendererTest to CPU $PERF_CPU"
  TEST_CMD=(taskset -c "$PERF_CPU" "${TEST_CMD[@]}")
fi

echo "=== Recording perf profile ==="
# Avoid perf's automatic precise-cycle event, which can record no samples with delayed FIFO capture.
if ! perf record -e cycles:u --all-user -g --call-graph dwarf -F 9999 -o "$PERF_DATA" --delay=-1 --control="fifo:$EZ_PERF_CTL_FIFO,$EZ_PERF_ACK_FIFO" -- "${TEST_CMD[@]}"; then
  echo "Error: perf recording failed; no profile will be opened." >&2
  echo "If access was denied, check: sysctl kernel.perf_event_paranoid" >&2
  echo "To allow user-space profiling, an administrator can run: sudo sysctl -w kernel.perf_event_paranoid=2" >&2
  echo "This changes the system-wide policy until reboot or another sysctl change; follow your system's security policy." >&2
  exit 1
fi

echo ""
echo "=== Profile recorded to $PERF_DATA ==="
echo ""

# Try hotspot first (best GUI), fall back to perf report
if command -v hotspot &> /dev/null; then
  echo "Opening hotspot..."
  hotspot "$PERF_DATA"
elif command -v perf &> /dev/null; then
  echo "hotspot not found, using perf report..."
  perf report -g --no-children -i "$PERF_DATA"
fi
