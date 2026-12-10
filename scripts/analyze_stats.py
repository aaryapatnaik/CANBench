
#!/usr/bin/env python3
"""CANBench Phase 6: paired statistical benchmark analysis."""

import argparse
import csv
import itertools
import math
import random
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

METRICS = {
    "generator_frames_sent": "Generator frames sent",
    "generator_achieved_fps": "Generator offered FPS",
    "generator_send_errors": "Generator send errors",
    "generator_enobufs": "Generator ENOBUFS",
    "end_to_end_delivery_fraction": "Delivery fraction",

    "written_frames_per_s": "Capture throughput (FPS)",
    "latency_p50_us": "p50 latency (us)",
    "latency_p95_us": "p95 latency (us)",
    "latency_p99_us": "p99 latency (us)",
    "kernel_drops_observed": "Kernel drops",
    "cpu_us_per_frame": "CPU time/frame (us)",
    "context_switches_total": "Context switches",
    "peak_rss_kib": "Peak RSS (KiB)",
}

LOAD_ORDER = [
    "low",
    "medium",
    "high",
    "unthrottled",
]

BOOTSTRAP_SAMPLES = 5000
PERMUTATION_SAMPLES = 20000

SUMMARY_FIELDS = [
    "load",
    "implementation",
    "metric",
    "n",
    "mean",
    "stddev",
    "min",
    "max",
    "ci95_low",
    "ci95_high",
]

COMPARISON_FIELDS = [
    "load",
    "metric",
    "paired_trials",
    "mutex_mean",
    "ring_mean",
    "mean_difference",
    "percent_difference",
    "ci95_diff_low",
    "ci95_diff_high",
    "permutation_p_value",
    "significant_05",
]


def mean(values):
    return sum(values) / len(values)


def stddev(values):
    if len(values) < 2:
        return float("nan")

    avg = mean(values)

    return math.sqrt(
        sum((value - avg) ** 2 for value in values)
        / (len(values) - 1)
    )


def bootstrap_ci(values, rng, samples=BOOTSTRAP_SAMPLES):
    """Percentile bootstrap confidence interval for the mean."""

    n = len(values)

    if n < 2:
        return float("nan"), float("nan")

    estimates = []

    for _ in range(samples):
        sample = [
            values[rng.randrange(n)]
            for _ in range(n)
        ]

        estimates.append(mean(sample))

    estimates.sort()

    lower = estimates[int(0.025 * samples)]
    upper = estimates[min(
        int(0.975 * samples),
        samples - 1,
    )]

    return lower, upper


def paired_permutation_test(
    differences,
    rng,
    samples=PERMUTATION_SAMPLES,
):
    """Two-sided paired sign-flip randomization test."""

    n = len(differences)

    if n < 2:
        return float("nan")

    if all(difference == 0 for difference in differences):
        return 1.0

    observed = abs(mean(differences))

    if n <= 16:
        extreme = 0
        total = 0

        for signs in itertools.product(
            (-1, 1),
            repeat=n,
        ):
            statistic = abs(mean([
                sign * difference
                for sign, difference
                in zip(signs, differences)
            ]))

            if statistic >= observed - 1e-10:
                extreme += 1

            total += 1

        return extreme / total

    extreme = 0

    for _ in range(samples):
        statistic = abs(mean([
            difference * rng.choice((-1, 1))
            for difference in differences
        ]))

        if statistic >= observed - 1e-10:
            extreme += 1

    return (extreme + 1) / (samples + 1)


def read_results(path):
    """Read and validate complete benchmark run records."""

    if not path.is_file():
        raise ValueError(
            f"Results file not found: {path}"
        )

    records = {}

    with path.open(newline="") as file:
        reader = csv.DictReader(file)

        required = {
            "load",
            "implementation",
            "trial",
            *METRICS.keys(),
        }

        columns = set(reader.fieldnames or [])
        missing = required - columns

        if missing:
            raise ValueError(
                f"Missing CSV columns: {sorted(missing)}. "
                "Use the updated benchmark.py to collect "
                "generator metrics."
            )

        for row in reader:
            load = row["load"]
            implementation = row["implementation"]
            trial = int(row["trial"])

            if implementation not in ("mutex", "ring"):
                raise ValueError(
                    f"Unknown implementation: {implementation}"
                )

            if trial < 1:
                raise ValueError(
                    f"Invalid trial number: {trial}"
                )

            key = (load, trial, implementation)

            if key in records:
                raise ValueError(
                    f"Duplicate benchmark run: {key}"
                )

            values = {}

            for metric in METRICS:
                value = float(row[metric])

                if not math.isfinite(value):
                    raise ValueError(
                        f"Non-finite {metric} in {key}"
                    )

                values[metric] = value

            if (
                values["generator_frames_sent"] <= 0
                or not 0 <= values[
                    "end_to_end_delivery_fraction"
                ] <= 1
            ):
                raise ValueError(
                    f"Invalid generator/delivery data: {key}"
                )

            records[key] = values

    if not records:
        raise ValueError(
            "No benchmark records found"
        )

    return records


def sorted_loads(records):
    loads = {key[0] for key in records}

    return sorted(
        loads,
        key=lambda load: (
            LOAD_ORDER.index(load)
            if load in LOAD_ORDER
            else len(LOAD_ORDER),
            load,
        ),
    )


def write_csv(path, fields, rows):
    path.parent.mkdir(
        parents=True,
        exist_ok=True,
    )

    with path.open("w", newline="") as file:
        writer = csv.DictWriter(
            file,
            fieldnames=fields,
        )

        writer.writeheader()
        writer.writerows(rows)


def analyze(records):
    summary = []
    comparisons = []

    rng = random.Random(12345)

    for load in sorted_loads(records):
        trials = sorted({
            trial
            for (level, trial, _) in records
            if level == load
        })

        pairs = []

        for trial in trials:
            mutex = records.get(
                (load, trial, "mutex")
            )

            ring = records.get(
                (load, trial, "ring")
            )

            if mutex is None or ring is None:
                raise ValueError(
                    f"Incomplete pair: "
                    f"load={load}, trial={trial}"
                )

            pairs.append((mutex, ring))

        n = len(pairs)

        print(
            f"\n=== Load: {load} "
            f"({n} paired trials) ==="
        )

        if n < 5:
            print(
                "WARNING: Fewer than 5 paired trials. "
                "Treat confidence intervals as exploratory."
            )

        for metric, label in METRICS.items():
            mutex_values = [
                pair[0][metric]
                for pair in pairs
            ]

            ring_values = [
                pair[1][metric]
                for pair in pairs
            ]

            for implementation, values in (
                ("mutex", mutex_values),
                ("ring", ring_values),
            ):
                ci_low, ci_high = bootstrap_ci(
                    values, rng
                )

                summary.append({
                    "load": load,
                    "implementation": implementation,
                    "metric": metric,
                    "n": n,
                    "mean": mean(values),
                    "stddev": stddev(values),
                    "min": min(values),
                    "max": max(values),
                    "ci95_low": ci_low,
                    "ci95_high": ci_high,
                })

            differences = [
                ring - mutex
                for mutex, ring in zip(
                    mutex_values,
                    ring_values,
                )
            ]

            difference_mean = mean(differences)

            diff_low, diff_high = bootstrap_ci(
                differences, rng
            )

            p_value = paired_permutation_test(
                differences, rng
            )

            mutex_mean = mean(mutex_values)
            ring_mean = mean(ring_values)

            pct = (
                100 * difference_mean / mutex_mean
                if mutex_mean != 0
                else float("nan")
            )

            significant = (
                n >= 5
                and math.isfinite(p_value)
                and p_value < 0.05
            )

            comparisons.append({
                "load": load,
                "metric": metric,
                "paired_trials": n,
                "mutex_mean": mutex_mean,
                "ring_mean": ring_mean,
                "mean_difference": difference_mean,
                "percent_difference": pct,
                "ci95_diff_low": diff_low,
                "ci95_diff_high": diff_high,
                "permutation_p_value": p_value,
                "significant_05": significant,
            })

            print(
                f"{label}: "
                f"mutex={mutex_mean:,.3f}, "
                f"ring={ring_mean:,.3f}, "
                f"diff={difference_mean:+,.3f}, "
                f"p={p_value:.4f}"
            )

    return summary, comparisons


def main():
    parser = argparse.ArgumentParser(
        description="CANBench paired statistical analysis"
    )

    parser.add_argument(
        "--input",
        type=Path,
        default=(
            ROOT / "results/controlled/runs.csv"
        ),
    )

    parser.add_argument(
        "--output",
        type=Path,
        default=(
            ROOT / "results/controlled"
        ),
    )

    args = parser.parse_args()

    records = read_results(args.input)

    summary, comparisons = analyze(records)

    summary_path = (
        args.output / "stat_summary.csv"
    )

    comparison_path = (
        args.output / "paired_comparison.csv"
    )

    write_csv(
        summary_path,
        SUMMARY_FIELDS,
        summary,
    )

    write_csv(
        comparison_path,
        COMPARISON_FIELDS,
        comparisons,
    )

    print("\nStatistical analysis complete.")
    print(f"Summary: {summary_path}")
    print(f"Comparisons: {comparison_path}")

    print(
        "\nDifference = ring - mutex. "
        "Negative latency differences favor ring."
    )

    print(
        "Delivery fraction = written frames / "
        "actual generator frames sent."
    )

    print(
        "Bootstrap confidence intervals and paired "
        "sign-flip tests are unadjusted for multiple "
        "comparisons."
    )

    print(
        "A statistically detectable difference does "
        "not necessarily imply a practically "
        "meaningful difference."
    )


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)