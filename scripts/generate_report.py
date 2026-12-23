
#!/usr/bin/env python3
"""CANBench: reproducible Markdown benchmark report."""

import argparse
import csv
import json
import math
import sys
from collections import defaultdict
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_RESULTS = ROOT / "results" / "controlled"

LOAD_ORDER = ["low", "medium", "high", "unthrottled"]

METRICS = {
    "generator_frames_sent": ("Generator frames sent", "frames"),
    "generator_achieved_fps": ("Generator throughput", "FPS"),
    "generator_send_errors": ("Generator send errors", "count"),
    "generator_enobufs": ("Generator ENOBUFS", "count"),
    "end_to_end_delivery_fraction": ("End-to-end delivery", "fraction"),
    "written_frames_per_s": ("Capture throughput", "FPS"),
    "latency_p50_us": ("p50 latency upper bound", "us"),
    "latency_p95_us": ("p95 latency upper bound", "us"),
    "latency_p99_us": ("p99 latency upper bound", "us"),
    "kernel_drops_observed": ("Observed kernel drops", "frames"),
    "cpu_us_per_frame": ("CPU time per written frame", "us"),
    "context_switches_total": ("Context switches", "count"),
    "peak_rss_kib": ("Peak RSS", "KiB"),
}

CHARTS = [
    ("throughput.png", "Capture throughput"),
    ("delivery.png", "Frame delivery"),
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
        raise ValueError(f"Missing file: {path}")

    with path.open(newline="") as f:
        return list(csv.DictReader(f))


def read_json(path):
    if not path.is_file():
        raise ValueError(f"Missing file: {path}")

    with path.open() as f:
        return json.load(f)


def fmt(value, digits=2):
    if value is None or value == "":
        return "N/A"

    try:
        number = float(value)
    except (TypeError, ValueError):
        return str(value)

    if not math.isfinite(number):
        return "N/A"

    return f"{number:,.{digits}f}"


def escape(value):
    if value is None:
        return "Not available"

    return str(value).replace("|", "\\|").replace("\n", " ")


def table(headers, rows):
    lines = [
        "| " + " | ".join(headers) + " |",
        "| " + " | ".join("---" for _ in headers) + " |",
    ]

    for row in rows:
        lines.append(
            "| " + " | ".join(escape(v) for v in row) + " |"
        )

    return "\n".join(lines)


def mean(values):
    return sum(values) / len(values)


def loads_in_order(runs):
    loads = {r["load"] for r in runs}

    return sorted(
        loads,
        key=lambda name: (
            LOAD_ORDER.index(name)
            if name in LOAD_ORDER
            else len(LOAD_ORDER),
            name,
        ),
    )


def validate(runs, summaries, comparisons):
    if not runs or not summaries or not comparisons:
        raise ValueError("Benchmark or statistical results are empty")

    required = {
        "load", "trial", "implementation",
        "generator_frames_sent",
        "generator_achieved_fps",
        "generator_send_errors",
        "generator_enobufs",
        "end_to_end_delivery_fraction",
        "received", "written",
        "capture_exit", "generator_exit",
        "capture_failed",
    }

    seen = set()
    pairs = defaultdict(set)

    for run in runs:
        missing = required - set(run)

        if missing:
            raise ValueError(
                f"Missing benchmark columns: {sorted(missing)}"
            )

        key = (
            run["load"],
            int(run["trial"]),
            run["implementation"],
        )

        if key in seen:
            raise ValueError(f"Duplicate run: {key}")

        seen.add(key)

        if run["implementation"] not in ("mutex", "ring"):
            raise ValueError(f"Unexpected implementation: {key}")

        if (
            run["capture_exit"] != "0"
            or run["generator_exit"] != "0"
            or run["capture_failed"].lower() != "false"
        ):
            raise ValueError(f"Failed benchmark run: {key}")

        sent = int(run["generator_frames_sent"])
        written = int(run["written"])
        delivery = float(run["end_to_end_delivery_fraction"])

        if sent <= 0 or written > sent:
            raise ValueError(f"Invalid delivery counters: {key}")

        if not math.isclose(
            delivery, written / sent, abs_tol=1e-6
        ):
            raise ValueError(f"Delivery fraction mismatch: {key}")

        pairs[(run["load"], int(run["trial"]))].add(
            run["implementation"]
        )

    for pair, implementations in pairs.items():
        if implementations != {"mutex", "ring"}:
            raise ValueError(f"Incomplete trial pair: {pair}")

    summary_keys = {
        (r["load"], r["implementation"], r["metric"])
        for r in summaries
    }

    comparison_keys = {
        (r["load"], r["metric"])
        for r in comparisons
    }

    for load in loads_in_order(runs):
        for metric in METRICS:
            if (load, metric) not in comparison_keys:
                raise ValueError(
                    f"Missing statistical comparison: {load}/{metric}"
                )

            for implementation in ("mutex", "ring"):
                if (load, implementation, metric) not in summary_keys:
                    raise ValueError(
                        f"Missing statistical summary: "
                        f"{load}/{implementation}/{metric}"
                    )

            n = len({
                int(r["trial"])
                for r in runs if r["load"] == load
            })

            item = next(
                r for r in comparisons
                if r["load"] == load and r["metric"] == metric
            )

            if int(item["paired_trials"]) != n:
                raise ValueError(
                    f"Statistical trial count mismatch: {load}/{metric}"
                )


def workload_table(runs):
    rows = []

    for load in loads_in_order(runs):
        by_impl = {
            impl: [
                r for r in runs
                if r["load"] == load
                and r["implementation"] == impl
            ]
            for impl in ("mutex", "ring")
        }

        def avg(impl, field):
            return mean([
                float(r[field])
                for r in by_impl[impl]
            ])

        mutex_fps = avg("mutex", "generator_achieved_fps")
        ring_fps = avg("ring", "generator_achieved_fps")

        difference_pct = (
            100 * (ring_fps - mutex_fps) / mutex_fps
            if mutex_fps else float("nan")
        )

        rows.append([
            load,
            len(by_impl["mutex"]),
            fmt(avg("mutex", "generator_frames_sent"), 0),
            fmt(avg("ring", "generator_frames_sent"), 0),
            fmt(mutex_fps),
            fmt(ring_fps),
            fmt(difference_pct) + "%",
        ])

    return table(
        [
            "Load", "Pairs", "Mutex sent", "Ring sent",
            "Mutex generator FPS", "Ring generator FPS",
            "Generator FPS difference",
        ],
        rows,
    )


def delivery_table(runs):
    rows = []

    for load in loads_in_order(runs):
        rows_for_load = [
            r for r in runs if r["load"] == load
        ]

        for impl in ("mutex", "ring"):
            subset = [
                r for r in rows_for_load
                if r["implementation"] == impl
            ]

            def avg(field):
                return mean([
                    float(r[field]) for r in subset
                ])

            rows.append([
                load,
                impl,
                fmt(avg("generator_frames_sent"), 0),
                fmt(avg("written"), 0),
                fmt(100 * avg("end_to_end_delivery_fraction")) + "%",
                fmt(avg("generator_send_errors"), 0),
                fmt(avg("generator_enobufs"), 0),
                fmt(avg("kernel_drops_observed"), 0),
            ])

    return table(
        [
            "Load", "Implementation", "Sent", "Written",
            "Mean delivery", "Send errors",
            "ENOBUFS", "Observed kernel drops",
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

            percent = (
                fmt(item["percent_difference"]) + "%"
                if math.isfinite(float(item["percent_difference"]))
                else "N/A"
            )

            rows.append([
                f"{label} ({unit})",
                fmt(item["mutex_mean"]),
                fmt(item["ring_mean"]),
                fmt(item["mean_difference"]),
                percent,
                fmt(item["permutation_p_value"], 4),
            ])

        sections.append(
            f"### {load.capitalize()} load\n\n"
            + table(
                [
                    "Metric", "Mutex mean", "Ring mean",
                    "Ring - mutex", "Difference",
                    "Paired p-value",
                ],
                rows,
            )
        )

    return "\n\n".join(sections)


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
                item["paired_trials"],
                fmt(item["ci95_diff_low"]),
                fmt(item["ci95_diff_high"]),
                fmt(item["permutation_p_value"], 4),
            ])

    return table(
        [
            "Load", "Metric", "Pairs",
            "95% CI lower", "95% CI upper", "p-value",
        ],
        rows,
    )


def fairness_findings(runs):
    findings = []

    for load in loads_in_order(runs):
        per_trial = defaultdict(dict)

        for run in runs:
            if run["load"] == load:
                per_trial[int(run["trial"])][
                    run["implementation"]
                ] = float(run["generator_achieved_fps"])

        deviations = []

        for trial, values in sorted(per_trial.items()):
            mutex = values["mutex"]
            ring = values["ring"]

            if mutex <= 0:
                continue

            deviations.append(
                100 * (ring - mutex) / mutex
            )

        max_deviation = max(
            (abs(x) for x in deviations),
            default=float("nan"),
        )

        if max_deviation > 5:
            assessment = (
                "Material achieved-load mismatch detected. "
                "Throughput and loss differences may be "
                "confounded by generator scheduling."
            )
        else:
            assessment = (
                "Achieved generator rates were within "
                "5% for the paired trials. This does not "
                "guarantee equivalent instantaneous traffic."
            )

        findings.append(
            f"**{load.capitalize()}:** Maximum absolute "
            f"paired generator-rate deviation: "
            f"{fmt(max_deviation)}%. {assessment}"
        )

    return "\n\n".join(findings)


def system_table(info):
    governors = info.get("cpu_governors") or {}

    rows = [
        ("Timestamp UTC", info.get("timestamp_utc")),
        ("Hostname", info.get("hostname")),
        ("Architecture", info.get("architecture")),
        ("Kernel", info.get("kernel_version")),
        ("CPU model", info.get("cpu_model")),
        ("Logical CPUs", info.get("logical_cpu_count")),
        ("CPU governors", governors or "Not exposed"),
        ("Python version", info.get("python_version")),
        ("Git commit", info.get("git_commit")),
        ("Clean Git worktree", info.get("git_worktree_clean")),
        ("CAN interface", info.get("interface")),
        ("Generator seed", info.get("generator_seed")),
        ("Measurement duration (s)", info.get("duration_s")),
        ("Warm-up (s)", info.get("warmup_s")),
        ("Cooldown (s)", info.get("cooldown_s")),
        ("Trial ordering", info.get("trial_order")),
        ("Capture CPU pin", info.get("capture_cpu")),
        ("Generator CPU pin", info.get("generator_cpu")),
        ("Interface reset", info.get("reset_interface")),
        ("Minimum free disk (MiB)", info.get("min_free_mib")),
        ("Maximum temporary log (MiB)", info.get("max_log_mib")),
    ]

    return table(
        ["Property", "Recorded value"],
        [
            (name, value if value is not None else "Not set")
            for name, value in rows
        ],
    )


def chart_sections(chart_dir):
    sections = []

    for filename, label in CHARTS:
        path = chart_dir / filename

        if not path.is_file() or path.stat().st_size == 0:
            raise ValueError(f"Missing chart: {path}")

        sections.append(
            f"### {label}\n\n![{label}](charts/{filename})"
        )

    return "\n\n".join(sections)


def generate_report(results_dir):
    runs = read_csv(results_dir / "runs.csv")
    summaries = read_csv(results_dir / "stat_summary.csv")
    comparisons = read_csv(
        results_dir / "paired_comparison.csv"
    )
    info = read_json(results_dir / "system_info.json")

    validate(runs, summaries, comparisons)

    loads = loads_in_order(runs)

    trial_counts = {
        load: len({
            int(r["trial"])
            for r in runs if r["load"] == load
        })
        for load in loads
    }

    sections = []

    def add(value):
        sections.append(value)

    add("# CANBench — Linux CAN Performance Report")

    add(
        "*Generated: "
        + datetime.now(timezone.utc).strftime(
            "%Y-%m-%d %H:%M UTC"
        )
        + "*"
    )

    add("## 1. Executive Summary")

    add(
        "CANBench compares a mutex/condition-variable "
        "queue against a lock-free single-producer/"
        "single-consumer ring buffer for Linux SocketCAN "
        "capture and binary logging."
    )

    add(
        "This experiment measures completed writes, "
        "capture latency, CPU consumption, context "
        "switches, memory, and observed kernel drops. "
        "It also records the actual generator workload "
        "and end-to-end delivery fraction."
    )

    if any(n < 5 for n in trial_counts.values()):
        add(
            "**Preliminary dataset:** Some configurations "
            "contain fewer than five paired trials. "
            "Statistical intervals should be interpreted "
            "as exploratory."
        )

    add("## 2. System and Experimental Configuration")
    add(system_table(info))

    if not info.get("git_worktree_clean", False):
        add(
            "**Reproducibility warning:** The Git worktree "
            "was not clean when metadata was recorded. "
            "The commit hash alone cannot reproduce "
            "uncommitted source changes."
        )

    add("## 3. Benchmark Methodology")

    add(
        "A seeded traffic generator sends CAN frames "
        "through the configured SocketCAN interface. "
        "Each capture implementation is tested in a "
        "separate run, with implementation order "
        "alternated or randomized according to the "
        "recorded configuration."
    )

    add(
        "Warm-up traffic precedes measurement. The "
        "generator then sends traffic for a configured "
        "duration. The harness allows capture draining, "
        "signals graceful shutdown, validates frame "
        "counters, and collects capture and resource usage metrics."
    )

    add(
        "The generator summary supplies successful "
        "send counts, achieved FPS, send errors, and "
        "ENOBUFS events. End-to-end delivery is calculated "
        "as frames written divided by frames successfully "
        "sent, assuming no external or stale traffic."
    )

    add("## 4. Workload Fairness")

    add("### Actual transmitted traffic")
    add(workload_table(runs))

    add("### Paired workload assessment")
    add(fairness_findings(runs))

    add(
        "The 5% threshold above is a descriptive "
        "screening criterion, not a statistical test "
        "or proof of causal comparability. Generator "
        "content is seeded, but actual rates and timing "
        "depend on OS scheduling and contention."
    )

    add("## 5. End-to-End Delivery and Loss")
    add(delivery_table(runs))

    add(
        "Generator send errors are distinct from "
        "capture-side kernel socket overflow reports. "
        "The observed kernel drop counter may not "
        "account for every lost frame. Delivery "
        "fractions describe the successful-send-to-log "
        "path under the tested conditions."
    )

    add("## 6. Performance Results")

    add(
        "The tables report per-run metric means "
        "across paired trials. Differences are "
        "defined as ring minus mutex."
    )

    add(performance_tables(comparisons, loads))

    add("## 7. Statistical Analysis")

    add(
        "Runs are paired by load and trial number. "
        "The statistical analysis calculates sample "
        "means, standard deviations, observed min/max, "
        "bootstrap 95% confidence intervals, and "
        "two-sided paired sign-flip permutation tests."
    )

    add(confidence_table(comparisons, loads))

    add(
        "Confidence intervals refer to paired mean "
        "differences. P-values are unadjusted for "
        "multiple comparisons, and small or "
        "statistically detectable effects are not "
        "necessarily practically important."
    )

    add("## 8. Benchmark Charts")
    add(chart_sections(results_dir / "charts"))

    add("## 9. Limitations")

    add(
        "- **Virtual CAN:** Results are for Linux `vcan`, "
        "not physical CAN arbitration or transceivers.\n"
        "- **Workload comparability:** Separate generator "
        "runs may achieve different transmitted rates.\n"
        "- **Host and VM interference:** Scheduling, "
        "CPU frequency, and concurrent processes may "
        "change timing and throughput.\n"
        "- **CPU measurement:** CPU time per written frame "
        "depends on throughput and the run's elapsed "
        "measurement window.\n"
        "- **Latency:** p50, p95, and p99 values are "
        "histogram upper bounds, not exact percentiles.\n"
        "- **Kernel drops:** Observed socket drops do not "
        "necessarily represent all loss mechanisms.\n"
        "- **Memory:** Peak RSS may reflect baseline "
        "process memory and operating-system accounting.\n"
        "- **Statistics:** Paired tests rely on the "
        "experimental design; multiple metrics are "
        "tested without correction.\n"
        "- **Single environment:** Results do not "
        "establish universal performance superiority."
    )

    add("## 10. Conclusion")

    add(
        "The measured data characterize how each "
        "implementation behaves under the tested "
        "workloads. Any throughput advantage must "
        "be interpreted alongside actual offered "
        "load, end-to-end delivery, latency, and "
        "CPU usage."
    )

    add(
        "The results support workload-specific "
        "performance comparisons, not a blanket "
        "claim that lock-free queues are faster "
        "than mutex-based queues."
    )

    output = results_dir / "report.md"

    output.write_text(
        "\n\n".join(sections) + "\n",
        encoding="utf-8",
    )

    return output, loads, trial_counts


def main():
    parser = argparse.ArgumentParser(
        description="Generate CANBench benchmark Markdown report"
    )

    parser.add_argument(
        "--results",
        type=Path,
        default=DEFAULT_RESULTS,
    )

    args = parser.parse_args()

    output, loads, counts = generate_report(
        args.results.resolve()
    )

    print("\nCANBench Report Generator")
    print(f"Loads included: {', '.join(loads)}")

    for load in loads:
        print(f"  {load}: {counts[load]} paired trials")

    print(f"\nGenerated: {output}")
    print(f"Embedded charts: {len(CHARTS)}")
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
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
