#!/usr/bin/env python3
"""CANBench preliminary automated comparison (Linux + can-utils)."""
import argparse
import csv
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import time

COUNTERS = re.compile(
    r"Received:\s*(\d+)\s*\|\s*Queued:\s*(\d+)\s*\|\s*"
    r"Kernel socket drops \(observed\):\s*(\d+)\s*\|\s*"
    r"Queue-full drops:\s*(\d+)\s*\|\s*Written:\s*(\d+)"
)
STATS = re.compile(
    r"Elapsed \(including drain\):\s*([\d.]+)\s*s\s*\|\s*"
    r"Written throughput:\s*([\d.]+)\s*frames/s\s*\|\s*"
    r"Log rate:\s*([\d.]+)\s*MiB/s"
)
FIELDS = ["implementation", "gap_ms", "trial", "traffic_seconds", "elapsed_seconds",
          "received", "queued", "kernel_drops_observed", "queue_full_drops",
          "written", "written_frames_per_second", "log_mib_per_second", "socket_drop_fraction_observed"]


def stop_process(proc, timeout=15):
    if proc.poll() is None:
        proc.send_signal(signal.SIGINT)
        try:
            proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            raise RuntimeError(f"Process {proc.args!r} did not stop within {timeout}s")


def run_trial(binary, interface, gap, seconds, log_path):
    capture = subprocess.Popen([str(binary), interface, str(log_path)],
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               text=True, bufsize=1)
    generator = None
    try:
        # Ensure the capture process has had time to bind its socket.
        time.sleep(0.5)
        if capture.poll() is not None:
            raise RuntimeError(f"Capture exited before traffic started: {capture.stdout.read()}")
        generator = subprocess.Popen(["cangen", interface, "-g", str(gap)],
                                     stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                                     text=True)
        time.sleep(seconds)
        stop_process(generator, timeout=3)
        if generator.returncode not in (0, -signal.SIGINT, 130):
            raise RuntimeError(f"cangen failed (exit {generator.returncode}): {generator.stderr.read()}")
        # Allow the kernel socket backlog to drain before ending capture.
        time.sleep(0.3)
        stop_process(capture, timeout=20)
        output = capture.communicate()[0]
        if capture.returncode != 0:
            raise RuntimeError(f"Capture failed (exit {capture.returncode}):\n{output}")
        counts = COUNTERS.search(output)
        stats = STATS.search(output)
        if not counts or not stats:
            raise RuntimeError(f"Unable to parse capture output:\n{output}")
        received, queued, kernel, full, written = map(int, counts.groups())
        if received != queued + full or queued != written:
            raise RuntimeError(f"Inconsistent delivery counters:\n{output}")
        elapsed, throughput, mib_rate = map(float, stats.groups())
        return dict(traffic_seconds=seconds, elapsed_seconds=elapsed, received=received,
                    queued=queued, kernel_drops_observed=kernel, queue_full_drops=full,
                    written=written, written_frames_per_second=throughput,
                    log_mib_per_second=mib_rate,
                    socket_drop_fraction_observed=(kernel / (kernel + received) if kernel + received else 0))
    finally:
        for proc in (generator, capture):
            if proc is not None and proc.poll() is None:
                try:
                    stop_process(proc, timeout=3)
                except RuntimeError:
                    pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--interface", default="vcan0")
    parser.add_argument("--seconds", type=float, default=10)
    parser.add_argument("--trials", type=int, default=3)
    parser.add_argument("--gaps", type=int, nargs="+", default=[10, 1, 0],
                        help="cangen -g gaps in milliseconds (0 = unthrottled)")
    parser.add_argument("--results", type=Path, default=Path("results/benchmarks.csv"))
    parser.add_argument("--keep-logs", action="store_true")
    args = parser.parse_args()
    if args.seconds <= 0 or args.trials < 1 or any(g < 0 for g in args.gaps):
        parser.error("seconds/trials must be positive, gaps nonnegative")

    root = Path.cwd()
    programs = {"mutex": root / "capture_mutex", "ringbuff": root / "capture_ringbuff"}
    for binary in programs.values():
        if not binary.is_file() or not os.access(binary, os.X_OK):
            parser.error(f"Missing executable {binary}; compile both programs first")
    args.results.parent.mkdir(parents=True, exist_ok=True)
    log_dir = args.results.parent / "logs"
    log_dir.mkdir(parents=True, exist_ok=True)
    existing = args.results.exists() and args.results.stat().st_size > 0
    # Alternating implementation first across trials reduces some order bias.
    with args.results.open("a", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=FIELDS)
        if not existing:
            writer.writeheader()
        for gap in args.gaps:
            for trial in range(1, args.trials + 1):
                order = list(programs.items())
                if trial % 2 == 0:
                    order.reverse()
                for name, binary in order:
                    log_path = log_dir / f"{name}_gap{gap}_trial{trial}.bin"
                    print(f"Testing {name}: gap={gap}ms trial={trial}/{args.trials} ...", flush=True)
                    try:
                        stats = run_trial(binary, args.interface, gap, args.seconds, log_path)
                        record = {"implementation": name, "gap_ms": gap, "trial": trial, **stats}
                        writer.writerow(record)
                        f.flush()
                        print(f"  {stats['written_frames_per_second']:,.0f} frames/s; "
                              f"observed socket drops={stats['kernel_drops_observed']:,}", flush=True)
                    finally:
                        if not args.keep_logs:
                            log_path.unlink(missing_ok=True)
    print(f"Saved results to {args.results}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        print("Interrupted", file=sys.stderr)
        sys.exit(130)
