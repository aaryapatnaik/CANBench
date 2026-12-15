import argparse
import csv
import math
from pathlib import Path

import matplotlib

matplotlib.use("Agg")

import matplotlib.pyplot as plt
from matplotlib.ticker import FuncFormatter, MaxNLocator, LogLocator


BASE = Path(__file__).resolve().parents[1] / "results/controlled"

LOADS = {
    "low": "100 FPS",
    "medium": "1,000 FPS",
    "high": "5,000 FPS",
    "unthrottled": "Unthrottled",
}

STYLES = {
    "mutex": ("Mutex", "#2263AC", "o", 0.16),
    "ring": ("SPSC ring", "#B44B13", "s", -0.16),
}

CHARTS = [
    (
        "end_to_end_delivery_fraction",
        "delivery",
        "Frame delivery",
        "Frames written as a percentage of frames successfully sent",
    ),
    (
        "written_frames_per_s",
        "throughput",
        "Capture throughput",
        "Frames written per second",
    ),
    (
        "latency_p50_us",
        "latency_p50",
        "Median capture latency",
        "Histogram upper bound (µs)",
    ),
    (
        "latency_p95_us",
        "latency_p95",
        "P95 capture latency",
        "Histogram upper bound (µs)",
    ),
    (
        "latency_p99_us",
        "latency_p99",
        "P99 capture latency",
        "Histogram upper bound (µs)",
    ),
    (
        "kernel_drops_observed",
        "kernel_drops",
        "Kernel drops",
        "Observed drops per run",
    ),
    (
        "cpu_us_per_frame",
        "cpu_per_frame",
        "CPU time",
        "µs per written frame",
    ),
    (
        "context_switches_total",
        "context_switches",
        "Context switches",
        "Switches per run",
    ),
    (
        "peak_rss_kib",
        "memory",
        "Peak resident memory",
        "KiB",
    ),
]


def format_tick(value, position):
    if abs(value) >= 1000 and float(value).is_integer():
        return f"{value:,.0f}"

    return f"{value:g}"


def draw(data, loads, chart, out):
    metric, name, title, unit = chart

    rows = [
        data[load, metric, impl]
        for load in loads
        for impl in STYLES
    ]

    values = [
        value
        for row in rows
        for value in row
        if math.isfinite(value)
    ]

    delivery = name == "delivery"
    log = not delivery and (
        min(values) > 0
        and max(values) / min(values) > 8
    )

    fig, ax = plt.subplots(figsize=(10, 4.9))

    fig.subplots_adjust(
        left=0.17,
        right=0.725,
        top=0.77,
        bottom=0.22,
    )

    fig.text(
        0.045,
        0.9,
        title,
        fontsize=19,
        weight="bold",
        color="#162E46",
    )

    fig.text(
        0.045,
        0.835,
        unit + ("   ·   Log scale" if log else ""),
        fontsize=11,
        color="#44576A",
    )

    ax.set_ylim(-0.5, len(loads) - 0.5)

    ax.set_yticks(
        range(len(loads)),
        [LOADS[x] for x in reversed(loads)],
    )

    if log:
        ax.set_xscale("log")

        ax.set_xlim(
            min(values) / 1.25,
            max(values) * 1.25,
        )

        if max(values) / min(values) < 100:
            ax.xaxis.set_major_locator(
                LogLocator(base=10, subs=(1, 2, 5))
            )

    else:
        top = max(values) or 1

        ax.set_xlim(
            -0.025 * top,
            top * 1.05,
        )

        ax.xaxis.set_major_locator(MaxNLocator(5))

    ax.xaxis.set_major_formatter(
        FuncFormatter(format_tick)
    )

    if delivery:
        ax.set_xlim(-0.025, 1.025)
        ax.set_xticks([0, .2, .4, .6, .8, 1])
        ax.xaxis.set_major_formatter(
            FuncFormatter(lambda x, _: f"{x:.0%}")
        )

    ax.minorticks_off()

    ax.tick_params(
        length=0,
        pad=9,
        colors="#31475C",
        labelsize=10,
    )

    ax.spines[:].set_visible(False)

    ax.grid(
        axis="x",
        color="#DFE7EF",
    )

    for j, (label, color, _, _) in enumerate(STYLES.values()):
        fig.text(
            0.835 + 0.12 * j,
            0.8,
            ("● " if j == 0 else "■ ") + label,
            color=color,
            ha="right",
            weight="bold",
        )

    for i, load in enumerate(reversed(loads)):
        if i % 2:
            ax.axhspan(
                i - 0.5,
                i + 0.5,
                color="#F3F7FB",
                zorder=-1,
            )

        for j, (impl, style) in enumerate(STYLES.items()):
            _, color, marker, offset = style

            mean, lo, hi = data[load, metric, impl]

            y = i + offset

            if math.isfinite(lo) and math.isfinite(hi):
                ax.hlines(
                    y,
                    lo,
                    hi,
                    color=color,
                    lw=2,
                )

                ax.plot(
                    [lo, hi],
                    [y, y],
                    "|",
                    color=color,
                    ms=10,
                )

            ax.plot(
                mean,
                y,
                marker,
                color=color,
                ms=7,
            )

            if name.startswith("latency"):
                text = f"{mean:,.1f}"
            else:
                text = f"{mean:,.2f}".rstrip("0").rstrip(".")

            if delivery:
                text = f"{mean:.2%}"
            elif mean and float(text.replace(",", "")) == 0:
                text = f"{mean:.3g}"

            ax.text(
                1.20 + 0.216 * j,
                i,
                text,
                transform=ax.get_yaxis_transform(),
                ha="right",
                va="center",
                color=color,
                fontsize=11,
                weight="bold",
            )

    ci = any(
        math.isfinite(lower) and math.isfinite(upper)
        for _, lower, upper in rows
    )

    note = "Trial means" + (
        "   ·   Whiskers show 95% bootstrap intervals where available"
        if ci
        else "   ·   Intervals unavailable"
    )

    fig.text(
        0.045,
        0.08,
        note,
        fontsize=9,
        color="#46586B",
    )

    if "unthrottled" in loads:
        fig.text(
            0.045,
            0.035,
            "Unthrottled runs can have different offered rates.",
            fontsize=9,
            color="#46586B",
        )

    fig.savefig(
        out / (name + ".png"),
        dpi=180,
    )

    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(
        description="Generate CANBench performance charts"
    )

    parser.add_argument(
        "--input",
        type=Path,
        default=BASE / "stat_summary.csv",
    )

    parser.add_argument(
        "--output",
        type=Path,
        default=BASE / "charts",
    )

    args = parser.parse_args()

    data = {}
    counts = []

    with args.input.open(newline="") as f:
        for row in csv.DictReader(f):
            key = (
                row["load"],
                row["metric"],
                row["implementation"],
            )

            if (
                key in data
                or key[0] not in LOADS
                or key[2] not in STYLES
                or int(row["n"]) < 1
            ):
                raise ValueError(
                    f"Invalid or duplicate row: {key}"
                )

            counts.append(int(row["n"]))

            mean = float(row["mean"])

            lower, upper = (
                float(row[column] or "nan")
                for column in ("ci95_low", "ci95_high")
            )

            if (
                not math.isfinite(mean)
                or lower > mean
                or upper < mean
            ):
                raise ValueError(
                    f"Invalid mean or interval: {key}"
                )

            data[key] = mean, lower, upper

    if not data:
        raise ValueError("Empty summary")

    if min(counts) < 5:
        print(
            "Warning: fewer than five trials in some groups. "
            "Intervals are exploratory."
        )

    loads = [
        load
        for load in LOADS
        if load in {key[0] for key in data}
    ]

    args.output.mkdir(
        parents=True,
        exist_ok=True,
    )

    for chart in CHARTS:
        draw(data, loads, chart, args.output)
        print(f"Generated: {chart[1]}.png")

    print(f"\nAll {len(CHARTS)} charts saved to {args.output}")


if __name__ == "__main__":
    main()