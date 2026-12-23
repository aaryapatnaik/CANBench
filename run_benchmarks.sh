
#!/usr/bin/env bash
# CANBench Phase 6.7: complete benchmarking pipeline.

set -Eeuo pipefail

# Always execute from the repository directory.
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"

RESULTS="$ROOT/results/controlled"

# Use the current Python interpreter.
# Activate .venv before running this script.
PYTHON="${PYTHON:-python3}"

echo "========================================"
echo " CANBench — Full Benchmark Pipeline"
echo "========================================"
echo

# Verify required scripts and binaries.
for file in \
    scripts/benchmark.py \
    scripts/analyze_stats.py \
    scripts/generate_charts.py \
    scripts/generate_report.py
do
    if [[ ! -f "$file" ]]; then
        echo "ERROR: Missing $file" >&2
        exit 1
    fi
done

for binary in \
    bin/capture_mutex \
    bin/capture_ringbuff \
    bin/traffic_gen
do
    if [[ ! -x "$binary" ]]; then
        echo "ERROR: Missing executable $binary" >&2
        exit 1
    fi
done

# Verify Python dependencies before starting.
if ! "$PYTHON" -c "import matplotlib" 2>/dev/null; then
    echo "ERROR: matplotlib is unavailable." >&2
    echo "Activate your .venv and try again." >&2
    exit 1
fi

# Exit immediately if the CAN interface is missing.
if ! ip link show vcan0 >/dev/null 2>&1; then
    echo "ERROR: vcan0 is unavailable." >&2
    exit 1
fi

mkdir -p "$RESULTS"

# Clean up child processes if interrupted.
on_interrupt() {
    echo
    echo "Benchmark interrupted." >&2
    exit 130
}

trap on_interrupt INT TERM

# Default configuration for the full sweep.
# Command-line arguments override these defaults
# by supplying an explicit benchmark configuration.
if [[ $# -eq 0 ]]; then
    BENCH_ARGS=(
        --interface vcan0
        --seconds 10
        --trials 10
        --loads low medium high unthrottled
        --warmup 2
        --cooldown 1
        --order alternating
    )
else
    BENCH_ARGS=("$@")
fi

echo "Step 1/4: Running controlled benchmarks"
echo "----------------------------------------"

"$PYTHON" scripts/benchmark.py \
    --results "$RESULTS" \
    "${BENCH_ARGS[@]}"

echo
echo "Step 2/4: Statistical analysis"
echo "----------------------------------------"

"$PYTHON" scripts/analyze_stats.py \
    --input "$RESULTS/runs.csv" \
    --output "$RESULTS"

echo
echo "Step 3/4: Generating charts"
echo "----------------------------------------"

"$PYTHON" scripts/generate_charts.py \
    --input "$RESULTS/stat_summary.csv" \
    --output "$RESULTS/charts"

echo
echo "Step 4/4: Generating Markdown report"
echo "----------------------------------------"

"$PYTHON" scripts/generate_report.py \
    --results "$RESULTS"

# Verify every expected artifact.
echo
echo "Verifying generated artifacts..."

REQUIRED_OUTPUTS=(
    "$RESULTS/runs.csv"
    "$RESULTS/system_info.json"
    "$RESULTS/stat_summary.csv"
    "$RESULTS/paired_comparison.csv"
    "$RESULTS/report.md"
    "$RESULTS/charts/throughput.png"
    "$RESULTS/charts/delivery.png"
    "$RESULTS/charts/latency_p50.png"
    "$RESULTS/charts/latency_p95.png"
    "$RESULTS/charts/latency_p99.png"
    "$RESULTS/charts/kernel_drops.png"
    "$RESULTS/charts/cpu_per_frame.png"
    "$RESULTS/charts/context_switches.png"
    "$RESULTS/charts/memory.png"
)

for file in "${REQUIRED_OUTPUTS[@]}"; do
    if [[ ! -s "$file" ]]; then
        echo "ERROR: Missing or empty: $file" >&2
        exit 1
    fi
done

echo
echo "========================================"
echo " CANBench Pipeline Complete"
echo "========================================"
echo
echo "All benchmark stages passed."
echo
echo "Results: $RESULTS"
echo "Report:  $RESULTS/report.md"
echo "Charts:  $RESULTS/charts/"
echo