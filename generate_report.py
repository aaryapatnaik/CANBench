
#!/usr/bin/env python3
"""CANBench Phase 6.6: automated Markdown benchmark report."""

import argparse
import csv
import json
import math
from collections import defaultdict
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent
DEFAULT_RESULTS = ROOT / "results" / "controlled"

LOAD_ORDER = ["low", "medium", "high", "unthrottled"]

METRICS = {
    "written_frames_per_s": ("Throughput", "FPS"),
    "latency_p50_us": ("p50 latency", "us"),
    "latency_p95_us": ("p95 latency", "us"),
    "latency_p99_us": ("p99 latency", "us"),
    "kernel_drops_observed": ("Kernel drops", "frames"),
    "cpu_us_per_frame": ("CPU time/frame", "us"),
    "context_switches_total": ("Context switches", "count"),
    "peak_rss_kib": ("Peak RSS", "KiB"),
}

CHARTS = [
    ("throughput.png", "Capture throughput"),
    ("latency_p50.png", "p50 latency"),
    ("latency_p95.png", "p95 latency"),
    ("latency_p99.png", "p99 latency"),
    ("kernel_drops.png", "Observed kernel drops"),
    ("cpu_per_frame.png", "CPU time per frame"),
    ("context_switches.png", "Context switches"),
    ("memory.png", "Peak memory usage"),
]


def read_csv(path):
    if not path.is_file():
        raise ValueError(f"Missing input file: {path}")

    with path.open(newline="") as f:
        return list(csv.DictReader(f))


def read_json(path):
    if not path.is_file():
        raise ValueError(f"Missing input file: {path}")

    with path.open() as f:
        return json.load(f)


def number(value, decimals=2):
    """Format numbers without misrepresenting missing values."""
    if value is None or value == "":
        return "N/A"

    try:
        n = float(value)
    except (TypeError, ValueError):
        return "N/A"

    if not math.isfinite(n):
        return "N/A"

    return f"{n:,.{decimals}f}"


def integer(value):
    try:
        return f"{int(value):,}"
    except (TypeError, ValueError):
        return "N/A"


def md(value):
    """Escape values inserted into Markdown tables."""
    if value is None:
        return "Not available"

    return (
        str(value)
        .replace("|", "\\|")
        .replace("\n", " ")
        .replace("\r", " ")
    )


def mean(values):
    return sum(values) / len(values)


def ordered_loads(runs):
    available = {r["load"] for r in runs}

    return sorted(
        available,
        key=lambda load: (
            LOAD_ORDER.index(load)
            if load in LOAD_ORDER
            else len(LOAD_ORDER),
            load,
        ),
    )


def validate_data(runs, summaries, comparisons):
    if not runs:
        raise ValueError("runs.csv is empty")

    if not summaries or not comparisons:
        raise ValueError("Statistical analysis files are empty")

    seen = set()
    pairs = defaultdict(set)

    for run in runs:
        key = (
            run["load"],
            int(run["trial"]),
            run["implementation"],
        )

        if key in seen:
            raise ValueError(f"Duplicate run: {key}")

        seen.add(key)

        if run["implementation"] not in ("mutex", "ring"):
            raise ValueError(f"Unknown implementation: {key}")

        if run.get("capture_exit") != "0":
            raise ValueError(f"Capture failed: {key}")

        if run.get("generator_exit") != "0":
            raise ValueError(f"Generator failed: {key}")

        if run.get("capture_failed", "").lower() != "false":
            raise ValueError(f"Capture reported failure: {key}")

        pairs[(run["load"], int(run["trial"]))].add(
            run["implementation"]
        )

    for key, implementations in pairs.items():
        if implementations != {"mutex", "ring"}:
            raise ValueError(f"Incomplete trial pair: {key}")

    expected_pairs = {
        (load, metric)
        for load in ordered_loads(runs)
        for metric in METRICS
    }

    actual_pairs = {
        (row["load"], row["metric"])
        for row in comparisons
    }

    if not expected_pairs.issubset(actual_pairs):
        missing = expected_pairs - actual_pairs
        raise ValueError(
            f"Statistical comparisons missing: {sorted(missing)}"
        )

    summary_keys = {
        (r["load"], r["implementation"], r["metric"])
        for r in summaries
    }

    for load, metric in expected_pairs:
        for impl in ("mutex", "ring"):
            if (load, impl, metric) not in summary_keys:
                raise ValueError(
                    f"Missing statistical summary: "
                    f"{load}/{impl}/{metric}"
                )


def make_table(headers, rows):
    lines = [
        "| " + " | ".join(headers) + " |",
        "| " + " | ".join("---" for _ in headers) + " |",
    ]

    for row in rows:
        lines.append(
            "| " + " | ".join(md(v) for v in row) + " |"
        )

    return "\n".join(lines)


def configuration_table(runs, info):
    def values(field):
        return sorted({
            str(run[field])
            for run in runs
            if run.get(field) not in ("", None)
        })

    def display(field):
        items = values(field)
        return ", ".join(items) if items else "Not recorded"

    rows = [
        ("CAN interface", info.get("interface")),
        ("Generator seed", info.get("generator_seed")),
        ("Measured duration (s)", display("duration_s")),
        ("Warm-up duration (s)", display("warmup_s")),
        ("Cooldown (s)", display("cooldown_s")),
        ("Trial order", info.get("trial_order")),
        ("Ordering seed", info.get("order_seed")),
        ("Capture CPU pin", info.get("capture_cpu")),
        ("Generator CPU pin", info.get("generator_cpu")),
        ("Interface reset enabled", info.get("reset_interface")),
        ("Capture startup delay (s)",
         info.get("capture_start_delay_s")),
        ("Post-generator drain delay (s)",
         info.get("post_generator_drain_delay_s")),
    ]

    return make_table(
        ["Setting", "Recorded value"],
        [(key, value if value is not None else "Not set")
         for key, value in rows],
    )


def system_table(info):
    governors = info.get("cpu_governors") or {}

    if governors:
        governor_text = ", ".join(
            f"{key}: {value}"
            for key, value in governors.items()
        )
    else:
        governor_text = "Not exposed"

    rows = [
        ("Hostname", info.get("hostname")),
        ("Architecture", info.get("architecture")),
        ("OS", info.get("operating_system")),
        ("Kernel", info.get("kernel_version")),
        ("CPU model", info.get("cpu_model")),
        ("Logical CPUs", info.get("logical_cpu_count")),
        ("CPU governors", governor_text),
        ("Available CPU affinity",
         info.get("available_cpu_affinity")),
        ("Python", info.get("python_version")),
        ("Git commit", info.get("git_commit")),
        ("Git working tree clean",
         info.get("git_worktree_clean")),
        ("Benchmark timestamp (UTC)",
         info.get("timestamp_utc")),
    ]

    return make_table(
        ["Property", "Value"],
        [(key, value if value is not None else "Not available")
         for key, value in rows],
    )


def workload_table(runs):
    rows = []

    for load in ordered_loads(runs):
        subset = [r for r in runs if r["load"] == load]

        requested = sorted({
            str(r["requested_fps"]) for r in subset
        })

        trials = {int(r["trial"]) for r in subset}

        mutex = [r for r in subset
                 if r["implementation"] == "mutex"]

        ring = [r for r in subset
                if r["implementation"] == "ring"]

        rows.append([
            load,
            ", ".join(requested),
            len(trials),
            number(mean([
                float(r["received"]) for r in mutex
            ]), 0),
            number(mean([
                float(r["received"]) for r in ring
            ]), 0),
            number(mean([
                float(r["kernel_drops_observed"])
                for r in mutex
            ]), 0),
            number(mean([
                float(r["kernel_drops_observed"])
                for r in ring
            ]), 0),
        ])

    return make_table(
        [
            "Load", "Requested FPS", "Trial pairs",
            "Mutex received", "Ring received",
            "Mutex kernel drops", "Ring kernel drops",
        ],
        rows,
    )


def performance_tables(comparisons, loads):
    lookup = {
        (r["load"], r["metric"]): r
        for r in comparisons
    }

    sections = []

    for load in loads:
        rows = []

        for metric, (label, unit) in METRICS.items():
            item = lookup[(load, metric)]

            rows.append([
                f"{label} ({unit})",
                number(item["mutex_mean"]),
                number(item["ring_mean"]),
                number(item["mean_difference"]),
                number(item["percent_difference"]) + "%",
                number(item["permutation_p_value"], 4),
            ])

        sections.append(f"### {load.capitalize()} load\n")
        sections.append(
            make_table(
                [
                    "Metric", "Mutex mean", "Ring mean",
                    "Ring - mutex", "Difference (%)",
                    "Paired p-value",
                ],
                rows,
            )
        )
        sections.append(
            "\nA negative difference means the ring buffer "
            "has a lower measured value. Whether that is "
            "desirable depends on the metric.\n"
        )

    return "\n".join(sections)


def confidence_table(comparisons, loads):
    lookup = {
        (r["load"], r["metric"]): r
        for r in comparisons
    }

    rows = []

    for load in loads:
        for metric, (label, unit) in METRICS.items():
            item = lookup[(load, metric)]

            rows.append([
                load,
                f"{label} ({unit})",
                integer(item["paired_trials"]),
                number(item["ci95_diff_low"]),
                number(item["ci95_diff_high"]),
                number(item["permutation_p_value"], 4),
            ])

    return make_table(
        [
            "Load", "Metric", "Pairs",
            "95% CI: diff low", "95% CI: diff high",
            "Paired p-value",
        ],
        rows,
    )


def findings(comparisons, runs):
    lookup = {
        (r["load"], r["metric"]): r
        for r in comparisons
    }

    result = []

    for load in ordered_loads(runs):
        p99 = lookup[(load, "latency_p99_us")]
        cpu = lookup[(load, "cpu_us_per_frame")]
        throughput = lookup[(load, "written_frames_per_s")]

        result.append(
            f"**{load.capitalize()} load:** "
            f"The ring buffer's mean p99 histogram upper "
            f"bound was {number(p99['ring_mean'])} us versus "
            f"{number(p99['mutex_mean'])} us for mutex. "
            f"Mean CPU time per written frame was "
            f"{number(cpu['ring_mean'])} us for ring versus "
            f"{number(cpu['mutex_mean'])} us for mutex. "
            f"Mean written throughput was "
            f"{number(throughput['ring_mean'])} FPS "
            f"versus {number(throughput['mutex_mean'])} FPS."
        )

    return "\n\n".join(result)


def chart_sections(chart_dir):
    parts = []

    for filename, title in CHARTS:
        path = chart_dir / filename

        if not path.is_file():
            raise ValueError(f"Missing chart: {path}")

        parts.append(
            f"### {title}\n\n"
            f"![{title}](charts/{filename})"
        )

    return "\n\n".join(parts)


def generate_report(results_dir):
    runs = read_csv(results_dir / "runs.csv")
    summaries = read_csv(results_dir / "stat_summary.csv")
    comparisons = read_csv(
        results_dir / "paired_comparison.csv"
    )
    info = read_json(results_dir / "system_info.json")

    validate_data(runs, summaries, comparisons)

    loads = ordered_loads(runs)

    pair_counts = {
        load: len({
            int(r["trial"])
            for r in runs if r["load"] == load
        })
        for load in loads
    }

    sections = []

    def add(content):
        sections.append(content)

    add("# CANBench — Linux CAN Benchmark Report")

    add(
        f"*Report generated: "
        f"{datetime.now(timezone.utc).strftime('%Y-%m-%d %H:%M UTC')}*"
    )

    add("## 1. Executive Summary")

    add(
        "CANBench compares two Linux SocketCAN capture "
        "implementations: a mutex/condition-variable queue "
        "and a lock-free single-producer/single-consumer "
        "ring buffer. Both write received CAN frames "
        "to a binary log."
    )

    add(findings(comparisons, runs))

    if any(n < 5 for n in pair_counts.values()):
        add(
            "**Preliminary results:** Some load levels have "
            "fewer than five paired trials. Confidence "
            "intervals and significance tests should be "
            "treated as exploratory."
        )

    add("## 2. Experimental Methodology")

    add(
        "The harness uses a seeded synthetic CAN traffic "
        "generator and runs both capture implementations "
        "separately on the configured SocketCAN interface. "
        "Each implementation receives a new generator run "
        "with the same seed and requested load."
    )

    add(
        "Warm-up traffic is generated before measured "
        "capture begins. The generator controls the "
        "measurement traffic duration. After generation, "
        "the harness allows a short drain interval and "
        "signals the capture process to shut down cleanly."
    )

    add(
        "The harness uses the recorded execution-order "
        "policy and cooldown interval to reduce systematic "
        "run-order effects. Repeated runs remain subject "
        "to OS and virtual-machine scheduling noise."
    )

    add(configuration_table(runs, info))

    add("### Workloads and delivered frames")

    add(workload_table(runs))

    add(
        "Requested FPS describes the configured generator "
        "rate. Received frame counts and observed kernel "
        "drops come from the capture instrumentation. "
        "The current dataset does not independently "
        "measure every frame offered by the generator."
    )

    add("## 3. Test System")

    add(system_table(info))

    if not info.get("git_worktree_clean", False):
        add(
            "**Reproducibility note:** The working tree "
            "was not clean when benchmark metadata was "
            "recorded. The Git commit identifies the "
            "base revision, but does not capture all "
            "uncommitted modifications."
        )

    add("## 4. Performance Results")

    add(
        "All values in the following tables are averages "
        "across the recorded trials. Difference is defined "
        "as ring buffer minus mutex."
    )

    add(performance_tables(comparisons, loads))

    add("## 5. Statistical Analysis")

    add(
        "Trial comparisons are paired by load level and "
        "trial number. The analysis reports sample means, "
        "sample standard deviations, min/max values, "
        "percentile-bootstrap 95% confidence intervals, "
        "and two-sided paired sign-flip permutation tests."
    )

    add(confidence_table(comparisons, loads))

    add(
        "The confidence intervals above describe the "
        "estimated difference in trial means under "
        "bootstrap resampling. With small sample sizes, "
        "these intervals can be unstable. P-values are "
        "unadjusted for comparisons across multiple "
        "metrics and load levels."
    )

    add(
        "Statistical significance should not be inferred "
        "from a large percentage difference alone. "
        "Experimental assumptions, noise, and repeated "
        "measurements also matter."
    )

    add("## 6. Performance Charts")

    add(chart_sections(results_dir / "charts"))

    add("## 7. Limitations")

    add(
        "- **Virtual CAN:** `vcan` measures a Linux virtual "
        "CAN path rather than physical CAN-controller "
        "behavior or real bus arbitration.\n"
        "- **Single environment:** Results reflect the "
        "recorded VM, kernel, and resource configuration.\n"
        "- **Scheduling noise:** Host and guest workloads, "
        "CPU scheduling, and resource contention can "
        "affect timing.\n"
        "- **Requested versus achieved load:** A fixed "
        "seed reproduces intended traffic content, not "
        "necessarily precise arrival timing.\n"
        "- **Throughput denominator:** The capture summary "
        "uses elapsed capture time including drain, rather "
        "than only the generator's active traffic duration.\n"
        "- **Latency precision:** Reported p50/p95/p99 "
        "values are histogram upper bounds, not exact "
        "sample percentiles.\n"
        "- **Kernel drops:** The counter reports observed "
        "socket-overflow notifications and may not equal "
        "all traffic lost along the complete path.\n"
        "- **CPU cost:** CPU time per frame and context "
        "switches can expose a latency-versus-resource "
        "tradeoff between implementations.\n"
        "- **Memory:** Peak RSS can reflect process/runtime "
        "effects and should be compared across multiple "
        "runs before drawing conclusions.\n"
        "- **Statistical power:** Small trial counts limit "
        "the strength of conclusions."
    )

    add("## 8. Conclusion")

    add(
        "The results characterize the observed behavior "
        "of the mutex and lock-free ring-buffer approaches "
        "under the tested workloads. They establish "
        "measured tradeoffs within this experimental setup, "
        "not universal performance superiority on physical "
        "CAN hardware."
    )

    add(
        "More repeated trials and careful verification "
        "of actual offered load are required before making "
        "stronger comparative claims."
    )

    output = results_dir / "report.md"

    output.write_text(
        "\n\n".join(sections) + "\n",
        encoding="utf-8",
    )

    return output, loads, pair_counts


def main():
    parser = argparse.ArgumentParser(
        description="Generate a CANBench Markdown report"
    )

    parser.add_argument(
        "--results",
        type=Path,
        default=DEFAULT_RESULTS,
    )

    args = parser.parse_args()

    output, loads, pairs = generate_report(
        args.results.resolve()
    )

    print("\nCANBench Report Generator")
    print(f"Loads included: {', '.join(loads)}")

    for load in loads:
        print(f"  {load}: {pairs[load]} paired trials")

    print(f"\nGenerated: {output}")
    print("Embedded charts: 8")
    print("Report generation complete.")


if __name__ == "__main__":
    try:
        main()
    except (
        OSError,
        ValueError,
        KeyError,
        TypeError,
        json.JSONDecodeError,
    ) as exc:
        print(f"ERROR: {exc}")
        raise SystemExit(1)