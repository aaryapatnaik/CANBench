
#!/usr/bin/env python3
"""CANBench Phase 6.5: generate benchmark comparison charts."""

import argparse
import csv
import math
from pathlib import Path

import matplotlib

matplotlib.use("Agg")

import matplotlib.pyplot as plt

ROOT = Path(__file__).resolve().parents[1]

LOAD_ORDER = [
    "low",
    "medium",
    "high",
    "unthrottled",
]

LOAD_LABELS = {
    "low": "Low\n100 FPS",
    "medium": "Medium\n1,000 FPS",
    "high": "High\n5,000 FPS",
    "unthrottled": "Unthrottled",
}

IMPLEMENTATIONS = {
    "mutex": {
        "label": "Mutex + Condvar",
        "color": "#2878B5",
        "marker": "o",
    },
    "ring": {
        "label": "Lock-free SPSC Ring",
        "color": "#E28A36",
        "marker": "s",
    },
}

CHARTS = [
    {
        "metric": "written_frames_per_s",
        "filename": "throughput.png",
        "title": "Capture Throughput vs. Load",
        "ylabel": "Written frames per second",
    },
    {
        "metric": "latency_p50_us",
        "filename": "latency_p50.png",
        "title": "p50 Capture Latency vs. Load",
        "ylabel": "Latency histogram upper bound (us)",
    },
    {
        "metric": "latency_p95_us",
        "filename": "latency_p95.png",
        "title": "p95 Capture Latency vs. Load",
        "ylabel": "Latency histogram upper bound (us)",
    },
    {
        "metric": "latency_p99_us",
        "filename": "latency_p99.png",
        "title": "p99 Capture Latency vs. Load",
        "ylabel": "Latency histogram upper bound (us)",
    },
    {
        "metric": "kernel_drops_observed",
        "filename": "kernel_drops.png",
        "title": "Observed Kernel Drops vs. Load",
        "ylabel": "Observed kernel drops per run",
    },
    {
        "metric": "cpu_us_per_frame",
        "filename": "cpu_per_frame.png",
        "title": "CPU Time per Written Frame",
        "ylabel": "CPU time per frame (us)",
    },
    {
        "metric": "context_switches_total",
        "filename": "context_switches.png",
        "title": "Context Switches vs. Load",
        "ylabel": "Total context switches per run",
    },
    {
        "metric": "peak_rss_kib",
        "filename": "memory.png",
        "title": "Peak Resident Memory vs. Load",
        "ylabel": "Peak RSS (KiB)",
    },
]


def read_statistics(path):
    """Load statistical summaries indexed by load and metric."""

    if not path.is_file():
        raise ValueError(
            f"Statistical summary not found: {path}"
        )

    required = {
        "load",
        "implementation",
        "metric",
        "n",
        "mean",
        "ci95_low",
        "ci95_high",
    }

    results = {}

    with path.open(newline="") as file:
        reader = csv.DictReader(file)

        if not required.issubset(reader.fieldnames or []):
            missing = required - set(reader.fieldnames or [])
            raise ValueError(
                f"Missing columns: {sorted(missing)}"
            )

        for row in reader:
            implementation = row["implementation"]

            if implementation not in IMPLEMENTATIONS:
                raise ValueError(
                    f"Unknown implementation: {implementation}"
                )

            key = (
                row["load"],
                row["metric"],
                implementation,
            )

            if key in results:
                raise ValueError(
                    f"Duplicate statistical result: {key}"
                )

            mean = float(row["mean"])
            lower = float(row["ci95_low"])
            upper = float(row["ci95_high"])
            n = int(row["n"])

            if not math.isfinite(mean):
                raise ValueError(
                    f"Invalid mean for {key}"
                )

            if n < 1:
                raise ValueError(
                    f"Invalid trial count for {key}"
                )

            if math.isfinite(lower) and math.isfinite(upper):
                if lower > mean or upper < mean:
                    raise ValueError(
                        f"Invalid confidence interval for {key}"
                    )

            results[key] = {
                "mean": mean,
                "ci_low": lower,
                "ci_high": upper,
                "n": n,
            }

    if not results:
        raise ValueError(
            "Statistical summary contains no results"
        )

    return results


def get_loads(results):
    """Return measured loads in the intended sweep order."""

    present = {
        load
        for load, _, _ in results
    }

    return sorted(
        present,
        key=lambda load: (
            LOAD_ORDER.index(load)
            if load in LOAD_ORDER
            else len(LOAD_ORDER),
            load,
        ),
    )


def draw_chart(chart, results, loads, output_dir):
    """Plot mean and bootstrap confidence interval."""

    fig, ax = plt.subplots(figsize=(9, 5.5))

    metric = chart["metric"]

    for implementation, style in IMPLEMENTATIONS.items():
        x_values = []
        means = []
        lower_errors = []
        upper_errors = []
        confidence_available = True

        offset = (
            -0.08 if implementation == "mutex"
            else 0.08
        )

        for index, load in enumerate(loads):
            key = (load, metric, implementation)

            if key not in results:
                continue

            item = results[key]

            x_values.append(index + offset)
            means.append(item["mean"])

            lower = item["ci_low"]
            upper = item["ci_high"]

            if math.isfinite(lower) and math.isfinite(upper):
                lower_errors.append(
                    max(0.0, item["mean"] - lower)
                )
                upper_errors.append(
                    max(0.0, upper - item["mean"])
                )
            else:
                confidence_available = False
                lower_errors.append(0.0)
                upper_errors.append(0.0)

        if not means:
            continue

        error_bars = None

        if confidence_available:
            error_bars = [
                lower_errors,
                upper_errors,
            ]

        ax.errorbar(
            x_values,
            means,
            yerr=error_bars,
            fmt=style["marker"] + "-",
            color=style["color"],
            label=style["label"],
            linewidth=2,
            markersize=8,
            capsize=5,
        )

    ax.set_title(
        chart["title"],
        fontsize=15,
        fontweight="bold",
        pad=15,
    )

    ax.set_xlabel(
        "Requested traffic load",
        fontsize=11,
    )

    ax.set_ylabel(
        chart["ylabel"],
        fontsize=11,
    )

    ax.set_xticks(range(len(loads)))

    ax.set_xticklabels([
        LOAD_LABELS.get(load, load)
        for load in loads
    ])

    ax.set_xlim(-0.5, len(loads) - 0.5)

    ax.set_ylim(bottom=0)

    ax.grid(
        axis="y",
        alpha=0.25,
        linestyle="--",
    )

    ax.set_axisbelow(True)

    ax.legend(
        loc="best",
        frameon=False,
    )

    fig.text(
        0.5,
        0.015,
        "Points show trial means; error bars show "
        "95% bootstrap confidence intervals where available.",
        ha="center",
        fontsize=8,
        color="#555555",
    )

    fig.tight_layout(rect=[0, 0.055, 1, 1])

    output_path = output_dir / chart["filename"]

    fig.savefig(
        output_path,
        dpi=180,
        bbox_inches="tight",
    )

    plt.close(fig)

    return output_path


def main():
    parser = argparse.ArgumentParser(
        description="Generate CANBench performance charts"
    )

    parser.add_argument(
        "--input",
        type=Path,
        default=(
            ROOT / "results/controlled/stat_summary.csv"
        ),
    )

    parser.add_argument(
        "--output",
        type=Path,
        default=(
            ROOT / "results/controlled/charts"
        ),
    )

    args = parser.parse_args()

    results = read_statistics(args.input)
    loads = get_loads(results)

    args.output.mkdir(
        parents=True,
        exist_ok=True,
    )

    print("\nCANBench Chart Generator")
    print(f"Loads available: {', '.join(loads)}")

    trial_counts = {
        item["n"]
        for item in results.values()
    }

    if min(trial_counts) < 5:
        print(
            "WARNING: Fewer than 5 trials in some "
            "configurations. Confidence intervals "
            "are exploratory."
        )

    print()

    for chart in CHARTS:
        output_path = draw_chart(
            chart,
            results,
            loads,
            args.output,
        )

        print(f"Generated: {output_path.name}")

    print(
        f"\nAll {len(CHARTS)} charts saved to "
        f"{args.output}"
    )

    print(
        "Note: Requested load is not the same as "
        "measured offered traffic."
    )


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as exc:
        print(f"ERROR: {exc}")
        raise SystemExit(1)