#!/usr/bin/env python3
"""CANBench Phase 6: controlled benchmark harness."""

import argparse
import csv
import os
import signal
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent

PROGRAMS = {
    "mutex": ROOT / "capture_mutex",
    "ring": ROOT / "capture_ringbuff",
}

GENERATOR = ROOT / "traffic_gen"
SEED = 12345

LOADS = {
    "low": 100,
    "medium": 1000,
    "high": 5000,
    "unthrottled": None,
}

FIELDS = [
    "implementation",
    "load",
    "trial",
    "requested_fps",
    "duration_s",
    "seed",
    "capture_exit",
    "generator_exit",
    "log_bytes",
    "run_directory",
]


def stop_process(proc, timeout=20):
    if proc.poll() is not None:
        return proc.returncode

    proc.send_signal(signal.SIGINT)

    try:
        return proc.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
        raise RuntimeError(
            f"Process did not stop cleanly: {proc.args}"
        )


def generator_command(load, seconds):
    cmd = [
        str(GENERATOR),
        "--seed", str(SEED),
        "--duration", str(seconds),
    ]

    if load == "unthrottled":
        cmd.append("--unthrottled")
        rate = 100
    else:
        rate = LOADS[load]

    cmd.append(f"0x123:{rate}:8:counter")

    return cmd


def run_trial(name, binary, load, trial,
              seconds, interface, output_root,
              keep_logs):

    run_dir = output_root / load / f"trial_{trial}" / name
    run_dir.mkdir(parents=True, exist_ok=True)

    log_path = run_dir / "capture.bin"
    capture_output = run_dir / "capture.stdout.txt"
    generator_output = run_dir / "generator.stdout.txt"

    metric_files = [
        run_dir / "latency.csv",
        run_dir / "throughput.csv",
        run_dir / "jitter.csv",
        run_dir / "memory.csv",
        run_dir / "can_stats.csv",
        run_dir / "dead_nodes.csv",
    ]

    capture_cmd = [
        str(binary),
        interface,
        str(log_path),
        *[str(path) for path in metric_files],
    ]

    gen_cmd = generator_command(load, seconds)

    capture = None
    generator = None

    try:
        with capture_output.open("w") as cap_out, \
             generator_output.open("w") as gen_out:

            capture = subprocess.Popen(
                capture_cmd,
                cwd=run_dir,
                stdout=cap_out,
                stderr=subprocess.STDOUT,
            )

            # Give SocketCAN capture time to initialize.
            time.sleep(0.5)

            if capture.poll() is not None:
                raise RuntimeError(
                    f"{name} exited before traffic started"
                )

            generator = subprocess.Popen(
                gen_cmd,
                cwd=ROOT,
                stdout=gen_out,
                stderr=subprocess.STDOUT,
            )

            # Generator owns the timed traffic window.
            gen_exit = generator.wait(
                timeout=seconds + 30
            )

            if gen_exit != 0:
                raise RuntimeError(
                    f"Generator exited with code {gen_exit}"
                )

            if capture.poll() is not None:
                raise RuntimeError(
                    f"{name} exited during traffic generation"
                )

            # Allow pending frames to be consumed.
            time.sleep(0.3)

            cap_exit = stop_process(capture)

            if cap_exit != 0:
                raise RuntimeError(
                    f"{name} exited with code {cap_exit}"
                )

        size = log_path.stat().st_size

        if size == 0:
            raise RuntimeError("Capture log is empty")

        record = {
            "implementation": name,
            "load": load,
            "trial": trial,
            "requested_fps": (
                LOADS[load]
                if LOADS[load] is not None
                else "unthrottled"
            ),
            "duration_s": seconds,
            "seed": SEED,
            "capture_exit": cap_exit,
            "generator_exit": gen_exit,
            "log_bytes": size,
            "run_directory": str(run_dir),
        }

        if not keep_logs:
            log_path.unlink(missing_ok=True)

        return record

    finally:
        for proc in (generator, capture):
            if proc is not None and proc.poll() is None:
                try:
                    stop_process(proc, timeout=3)
                except RuntimeError:
                    pass


def main():
    parser = argparse.ArgumentParser(
        description="Controlled CANBench benchmark harness"
    )

    parser.add_argument(
        "--interface", default="vcan0"
    )
    parser.add_argument(
        "--seconds", type=int, default=5
    )
    parser.add_argument(
        "--trials", type=int, default=1
    )
    parser.add_argument(
        "--loads",
        nargs="+",
        choices=LOADS.keys(),
        default=["low"],
    )
    parser.add_argument(
        "--results",
        type=Path,
        default=ROOT / "results" / "controlled",
    )
    parser.add_argument(
        "--keep-logs", action="store_true"
    )

    args = parser.parse_args()

    if args.seconds <= 0 or args.trials <= 0:
        parser.error("seconds and trials must be positive")

    for binary in [*PROGRAMS.values(), GENERATOR]:
        if not binary.is_file() or not os.access(binary, os.X_OK):
            parser.error(f"Missing executable: {binary}")

    args.results.mkdir(parents=True, exist_ok=True)

    csv_path = args.results / "runs.csv"

    # Start fresh for each benchmark invocation.
    with csv_path.open("w", newline="") as file:
        writer = csv.DictWriter(
            file, fieldnames=FIELDS
        )
        writer.writeheader()

        for load in args.loads:
            for trial in range(1, args.trials + 1):

                order = list(PROGRAMS.items())

                if trial % 2 == 0:
                    order.reverse()

                for name, binary in order:
                    print(
                        f"Running {name} | "
                        f"load={load} | "
                        f"trial={trial}/{args.trials}",
                        flush=True,
                    )

                    record = run_trial(
                        name,
                        binary,
                        load,
                        trial,
                        args.seconds,
                        args.interface,
                        args.results,
                        args.keep_logs,
                    )

                    writer.writerow(record)
                    file.flush()

                    print(
                        f"  Complete: "
                        f"{record['log_bytes']:,} bytes logged",
                        flush=True,
                    )

    print(f"\nResults saved to {csv_path}")


if __name__ == "__main__":
    try:
        main()
    except (
        OSError,
        RuntimeError,
        subprocess.TimeoutExpired,
    ) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        print("Interrupted", file=sys.stderr)
        sys.exit(130)