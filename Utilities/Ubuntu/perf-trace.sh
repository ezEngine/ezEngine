#!/usr/bin/env bash
# Perf-traces a running process for 10 seconds, capturing callstacks at 9000 Hz.
#
# Usage: ./perf-trace.sh <PID> [output.data]

set -euo pipefail

if [[ $# -lt 1 || $# -gt 2 ]]; then
    echo "Usage: $0 <PID> [output.data]" >&2
    exit 1
fi

PID="$1"
OUTPUT="${2:-perf-${PID}.data}"
DURATION=10
FREQUENCY=9000

if ! [[ "$PID" =~ ^[0-9]+$ ]]; then
    echo "Error: PID must be a positive integer (got '$PID')." >&2
    exit 1
fi

if ! kill -0 "$PID" 2>/dev/null; then
    echo "Error: process $PID does not exist or is not accessible." >&2
    exit 1
fi

if ! command -v perf >/dev/null 2>&1; then
    echo "Error: 'perf' is not installed or not in PATH." >&2
    exit 1
fi

echo "Recording PID $PID for ${DURATION}s at ${FREQUENCY} Hz with callstacks -> $OUTPUT"
perf record -F "$FREQUENCY" -p "$PID" --call-graph dwarf -o "$OUTPUT" -- sleep "$DURATION"

echo "Done. View results with:"
echo "  perf report -i $OUTPUT"
