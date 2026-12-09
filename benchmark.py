
#!/usr/bin/env python3
"""CANBench Phase 6: reproducible and disk-safe benchmark harness."""

import argparse
import csv
import json
import os
import platform
import random
import shutil
import signal
import subprocess
import sys
import time

from datetime import datetime, timezone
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

MIB = 1024 * 1024

FIELDS = [
    "implementation", "load", "trial", "run_order",
    "requested_fps", "duration_s", "seed",
    "warmup_s", "cooldown_s",
    "capture_cpu", "generator_cpu",
    "capture_exit", "generator_exit",
    "log_bytes", "run_directory",
    "elapsed_s", "capture_failed",
    "received", "queued", "written",
    "kernel_drops_observed", "queue_full_drops",
    "observed_kernel_drop_fraction",
    "written_frames_per_s", "log_mib_per_s",
    "latency_samples", "latency_p50_us",
    "latency_p95_us", "latency_p99_us",
    "latency_max_us", "latency_overflow_threshold_us",
    "cpu_user_s", "cpu_system_s", "cpu_total_s",
    "cpu_us_per_frame", "cpu_average_one_core_pct",
    "context_switches_voluntary",
    "context_switches_involuntary",
    "context_switches_total",
    "peak_rss_kib", "minor_faults", "major_faults",
    "bus_bitrate_bps", "bus_estimated_bits",
    "bus_estimated_load_pct", "bus_error_frames",
    "bus_untracked_frames", "bus_wire_load_measured",
    "dead_node_count", "dead_node_silence_events",
    "dead_node_recoveries",
]


def command_output(command):
    try:
        result = subprocess.run(
            command,
            capture_output=True,
            text=True,
            timeout=5,
            check=False,
        )
        if result.returncode == 0:
            return result.stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        pass
    return None


def read_text(path):
    try:
        return Path(path).read_text().strip()
    except OSError:
        return None


def system_information(args):
    cpuinfo = read_text("/proc/cpuinfo")
    cpu_model = None

    if cpuinfo:
        for line in cpuinfo.splitlines():
            if line.startswith(("model name", "Hardware")):
                cpu_model = line.split(":", 1)[-1].strip()
                break

    governors = {}
    governor_root = Path("/sys/devices/system/cpu/cpufreq")

    for path in sorted(
        governor_root.glob("policy*/scaling_governor")
    ):
        governors[path.parent.name] = read_text(path)

    git_commit = command_output(
        ["git", "-C", str(ROOT), "rev-parse", "HEAD"]
    )
    git_status = command_output(
        ["git", "-C", str(ROOT), "status", "--porcelain"]
    )

    return {
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "hostname": platform.node(),
        "operating_system": platform.platform(),
        "kernel_version": platform.release(),
        "architecture": platform.machine(),
        "cpu_model": cpu_model,
        "logical_cpu_count": os.cpu_count(),
        "cpu_governors": governors,
        "available_cpu_affinity": (
            sorted(os.sched_getaffinity(0))
            if hasattr(os, "sched_getaffinity")
            else None
        ),
        "python_version": platform.python_version(),
        "git_commit": git_commit,
        "git_worktree_clean": git_status == "",
        "git_status": git_status,
        "interface": args.interface,
        "generator_seed": SEED,
        "loads": args.loads,
        "trials": args.trials,
        "duration_s": args.seconds,
        "warmup_s": args.warmup,
        "cooldown_s": args.cooldown,
        "trial_order": args.order,
        "order_seed": args.order_seed,
        "capture_cpu": args.capture_cpu,
        "generator_cpu": args.generator_cpu,
        "reset_interface": args.reset_interface,
        "capture_start_delay_s": 0.5,
        "post_generator_drain_delay_s": 0.3,
        "generator_quiet": True,
        "keep_logs": args.keep_logs,
        "min_free_mib": args.min_free_mib,
        "max_log_mib": args.max_log_mib,
        "disk_check_interval_s": 0.1,
    }


def stop_process(proc, timeout=20):
    if proc is None:
        return None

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


def cleanup_process(proc):
    if proc is not None and proc.poll() is None:
        try:
            stop_process(proc, timeout=3)
        except RuntimeError:
            pass


def with_cpu_affinity(command, cpu):
    if cpu is None:
        return command
    return ["taskset", "-c", str(cpu), *command]


def generator_command(load, seconds, cpu=None):
    rate = LOADS[load]

    cmd = [
        str(GENERATOR),
        "--seed", str(SEED),
        "--duration", str(seconds),
        "--quiet",
    ]

    if rate is None:
        cmd.append("--unthrottled")
        rate = 100

    cmd.append(f"0x123:{rate}:8:counter")

    return with_cpu_affinity(cmd, cpu)


def available_disk_mib(path):
    return shutil.disk_usage(path).free / MIB


def check_disk_space(path, minimum_mib):
    free_mib = available_disk_mib(path)

    if free_mib < minimum_mib:
        raise RuntimeError(
            f"Insufficient disk space: {free_mib:.1f} MiB "
            f"free, minimum required {minimum_mib} MiB"
        )


def monitor_generator(
    generator,
    capture,
    log_path,
    results_root,
    seconds,
    min_free_mib,
    max_log_mib,
):
    """Wait for traffic while enforcing disk safety limits."""

    deadline = time.monotonic() + seconds + 30

    while generator.poll() is None:
        if capture.poll() is not None:
            raise RuntimeError(
                "Capture exited during traffic generation"
            )

        check_disk_space(results_root, min_free_mib)

        if log_path.is_file():
            size_mib = log_path.stat().st_size / MIB

            if size_mib > max_log_mib:
                raise RuntimeError(
                    f"Temporary capture log exceeded "
                    f"{max_log_mib} MiB"
                )

        if time.monotonic() > deadline:
            raise RuntimeError(
                "Traffic generator exceeded its timeout"
            )

        time.sleep(0.1)

    return generator.returncode


def reset_interface(interface):
    print(f"  Resetting {interface}...", flush=True)

    subprocess.run(
        ["ip", "link", "set", interface, "down"],
        check=True,
    )
    subprocess.run(
        ["ip", "link", "set", interface, "up"],
        check=True,
    )


def perform_warmup(args, load, run_dir):
    if args.warmup == 0:
        return

    print(f"  Warm-up: {args.warmup}s", flush=True)

    cmd = generator_command(
        load, args.warmup, args.generator_cpu
    )

    warmup_error = run_dir / "warmup.stderr.txt"
    proc = None

    try:
        with warmup_error.open("w") as error_file:
            proc = subprocess.Popen(
                cmd,
                cwd=ROOT,
                stdout=subprocess.DEVNULL,
                stderr=error_file,
            )

            exit_code = proc.wait(
                timeout=args.warmup + 30
            )

        if exit_code != 0:
            raise RuntimeError(
                f"Warm-up generator failed: {warmup_error}"
            )

    finally:
        cleanup_process(proc)


def load_summary(path, implementation, interface):
    if not path.is_file():
        raise RuntimeError(f"Missing summary JSON: {path}")

    with path.open() as f:
        data = json.load(f)

    expected = {
        "mutex": "mutex",
        "ring": "ring_buffer",
    }[implementation]

    if data["schema_version"] != 1:
        raise RuntimeError("Unsupported JSON schema")

    if data["implementation"] != expected:
        raise RuntimeError("Implementation mismatch")

    if data["interface"] != interface:
        raise RuntimeError("CAN interface mismatch")

    if data["capture_failed"]:
        raise RuntimeError("Capture reported failure")

    frames = data["frames"]

    received = frames["received"]
    queued = frames["queued"]
    written = frames["written"]
    kernel_drops = frames["kernel_drops_observed"]
    queue_drops = frames["queue_full_drops"]

    if received != queued + queue_drops:
        raise RuntimeError("Inconsistent received/queued counters")

    if queued != written:
        raise RuntimeError("Capture queue did not fully drain")

    latency = data["latency"]

    if latency["samples"] != written:
        raise RuntimeError("Latency sample count mismatch")

    cpu = data["cpu"]
    switches = data["context_switches"]
    memory = data["memory"]
    bus = data["bus"]
    nodes = data["dead_nodes"]["nodes"]

    denominator = received + kernel_drops

    drop_fraction = (
        kernel_drops / denominator
        if denominator else 0.0
    )

    return {
        "elapsed_s": data["elapsed_s"],
        "capture_failed": data["capture_failed"],
        "received": received,
        "queued": queued,
        "written": written,
        "kernel_drops_observed": kernel_drops,
        "queue_full_drops": queue_drops,
        "observed_kernel_drop_fraction": drop_fraction,
        "written_frames_per_s":
            data["throughput"]["written_frames_per_s"],
        "log_mib_per_s":
            data["throughput"]["log_mib_per_s"],
        "latency_samples": latency["samples"],
        "latency_p50_us": latency["p50_upper_us"],
        "latency_p95_us": latency["p95_upper_us"],
        "latency_p99_us": latency["p99_upper_us"],
        "latency_max_us": latency["max_us"],
        "latency_overflow_threshold_us":
            latency["percentile_overflow_threshold_us"],
        "cpu_user_s": cpu["user_s"],
        "cpu_system_s": cpu["system_s"],
        "cpu_total_s": cpu["total_s"],
        "cpu_us_per_frame": cpu["us_per_written_frame"],
        "cpu_average_one_core_pct":
            cpu["average_one_core_pct"],
        "context_switches_voluntary":
            switches["voluntary"],
        "context_switches_involuntary":
            switches["involuntary"],
        "context_switches_total":
            switches["total"],
        "peak_rss_kib": memory["peak_rss_kib"],
        "minor_faults": memory["minor_faults"],
        "major_faults": memory["major_faults"],
        "bus_bitrate_bps": bus["bitrate_bps"],
        "bus_estimated_bits": bus["estimated_bits"],
        "bus_estimated_load_pct":
            bus["estimated_load_pct"],
        "bus_error_frames": bus["error_frames"],
        "bus_untracked_frames": bus["untracked_frames"],
        "bus_wire_load_measured": bus["wire_load_measured"],
        "dead_node_count": len(nodes),
        "dead_node_silence_events": sum(
            n["silence_events"] for n in nodes
        ),
        "dead_node_recoveries": sum(
            n["recoveries"] for n in nodes
        ),
    }


def run_trial(name, binary, load, trial, run_order, args):
    """Execute a benchmark with temporary-log cleanup."""

    run_dir = (
        args.results
        / load
        / f"trial_{trial}"
        / name
    )

    run_dir.mkdir(parents=True, exist_ok=True)

    log_path = run_dir / "capture.bin"
    summary_path = run_dir / "summary.json"
    capture_output = run_dir / "capture.stdout.txt"
    generator_error = run_dir / "generator.stderr.txt"

    metric_files = [
        run_dir / "latency.csv",
        run_dir / "throughput.csv",
        run_dir / "jitter.csv",
        run_dir / "memory.csv",
        run_dir / "can_stats.csv",
        run_dir / "dead_nodes.csv",
    ]

    for path in [log_path, summary_path, *metric_files]:
        path.unlink(missing_ok=True)

    check_disk_space(args.results, args.min_free_mib)

    if args.reset_interface:
        reset_interface(args.interface)

    perform_warmup(args, load, run_dir)

    capture_cmd = with_cpu_affinity(
        [
            str(binary),
            args.interface,
            str(log_path),
            *[str(path) for path in metric_files],
        ],
        args.capture_cpu,
    )

    gen_cmd = generator_command(
        load,
        args.seconds,
        args.generator_cpu,
    )

    capture_env = os.environ.copy()
    capture_env["CANBENCH_SUMMARY_JSON"] = str(
        summary_path
    )

    capture = None
    generator = None

    try:
        with capture_output.open("w") as cap_out, \
             generator_error.open("w") as gen_err:

            capture = subprocess.Popen(
                capture_cmd,
                cwd=run_dir,
                stdout=cap_out,
                stderr=subprocess.STDOUT,
                env=capture_env,
            )

            time.sleep(0.5)

            if capture.poll() is not None:
                raise RuntimeError(
                    f"Capture exited before traffic: {capture_output}"
                )

            generator = subprocess.Popen(
                gen_cmd,
                cwd=ROOT,
                stdout=subprocess.DEVNULL,
                stderr=gen_err,
            )

            gen_exit = monitor_generator(
                generator,
                capture,
                log_path,
                args.results,
                args.seconds,
                args.min_free_mib,
                args.max_log_mib,
            )

            if gen_exit != 0:
                raise RuntimeError(
                    f"Generator failed: {generator_error}"
                )

            if capture.poll() is not None:
                raise RuntimeError(
                    f"Capture exited prematurely: {capture_output}"
                )

            time.sleep(0.3)

            cap_exit = stop_process(capture, timeout=20)

            if cap_exit != 0:
                raise RuntimeError(
                    f"Capture failed: {capture_output}"
                )

        metrics = load_summary(
            summary_path, name, args.interface
        )

        if not log_path.is_file():
            raise RuntimeError("Missing binary capture log")

        log_bytes = log_path.stat().st_size

        if log_bytes != metrics["written"] * 32:
            raise RuntimeError(
                "Binary log size does not match frame count"
            )

        if metrics["written"] == 0:
            raise RuntimeError("No frames captured")

        return {
            "implementation": name,
            "load": load,
            "trial": trial,
            "run_order": run_order,
            "requested_fps": (
                LOADS[load]
                if LOADS[load] is not None
                else "unthrottled"
            ),
            "duration_s": args.seconds,
            "seed": SEED,
            "warmup_s": args.warmup,
            "cooldown_s": args.cooldown,
            "capture_cpu": args.capture_cpu,
            "generator_cpu": args.generator_cpu,
            "capture_exit": cap_exit,
            "generator_exit": gen_exit,
            "log_bytes": log_bytes,
            "run_directory": str(run_dir),
            **metrics,
        }

    finally:
        # Stop the generator first, then the capture.
        cleanup_process(generator)
        cleanup_process(capture)

        # Delete temporary binary logs, even on failure.
        if not args.keep_logs:
            log_path.unlink(missing_ok=True)


def validate_configuration(args, parser):
    for binary in [*PROGRAMS.values(), GENERATOR]:
        if not binary.is_file():
            parser.error(f"Missing executable: {binary}")

        if not os.access(binary, os.X_OK):
            parser.error(f"Not executable: {binary}")

    if args.seconds < 1 or args.trials < 1:
        parser.error("seconds and trials must be positive")

    if args.warmup < 0 or args.cooldown < 0:
        parser.error("warmup/cooldown cannot be negative")

    if args.min_free_mib < 1 or args.max_log_mib < 1:
        parser.error("Disk safety limits must be positive")

    if len(args.loads) != len(set(args.loads)):
        parser.error("Duplicate load levels are not allowed")

    pinned = [
        cpu for cpu in
        (args.capture_cpu, args.generator_cpu)
        if cpu is not None
    ]

    if pinned:
        if shutil.which("taskset") is None:
            parser.error("CPU pinning requires taskset")

        if hasattr(os, "sched_getaffinity"):
            available = os.sched_getaffinity(0)

            for cpu in pinned:
                if cpu not in available:
                    parser.error(
                        f"CPU {cpu} unavailable: "
                        f"{sorted(available)}"
                    )

    if args.reset_interface:
        if os.geteuid() != 0:
            parser.error(
                "--reset-interface requires root privileges"
            )
        if not args.interface.startswith("vcan"):
            parser.error(
                "Automatic reset restricted to vcan interfaces"
            )

    result = subprocess.run(
        ["ip", "link", "show", args.interface],
        capture_output=True,
        text=True,
        check=False,
    )

    if result.returncode != 0:
        parser.error(
            f"CAN interface not found: {args.interface}"
        )


def main():
    parser = argparse.ArgumentParser(
        description="Reproducible disk-safe CANBench harness"
    )

    parser.add_argument("--interface", default="vcan0")
    parser.add_argument("--seconds", type=int, default=5)
    parser.add_argument("--trials", type=int, default=1)

    parser.add_argument(
        "--loads",
        nargs="+",
        choices=list(LOADS),
        default=["low"],
    )

    parser.add_argument(
        "--results",
        type=Path,
        default=ROOT / "results" / "controlled",
    )

    parser.add_argument("--warmup", type=int, default=2)
    parser.add_argument("--cooldown", type=float, default=1.0)

    parser.add_argument(
        "--order",
        choices=["alternating", "random"],
        default="alternating",
    )

    parser.add_argument("--order-seed", type=int, default=67890)
    parser.add_argument("--capture-cpu", type=int, default=None)
    parser.add_argument("--generator-cpu", type=int, default=None)
    parser.add_argument("--reset-interface", action="store_true")
    parser.add_argument("--keep-logs", action="store_true")

    parser.add_argument(
        "--min-free-mib",
        type=int,
        default=1024,
        help="Abort when available disk space falls below this",
    )

    parser.add_argument(
        "--max-log-mib",
        type=int,
        default=512,
        help="Maximum temporary binary log size per run",
    )

    args = parser.parse_args()

    validate_configuration(args, parser)

    args.results = args.results.resolve()
    args.results.mkdir(parents=True, exist_ok=True)

    check_disk_space(args.results, args.min_free_mib)

    metadata = system_information(args)

    with (args.results / "system_info.json").open("w") as f:
        json.dump(metadata, f, indent=2)

    csv_path = args.results / "runs.csv"
    rng = random.Random(args.order_seed)

    print("\nCANBench Controlled Benchmark")
    print(f"Interface: {args.interface}")
    print(f"Loads: {', '.join(args.loads)}")
    print(f"Trials per load: {args.trials}")
    print(f"Measured duration: {args.seconds}s")
    print(f"Warm-up: {args.warmup}s")
    print(f"Cooldown: {args.cooldown}s")
    print(f"Execution order: {args.order}")
    print(f"Minimum free disk: {args.min_free_mib} MiB")
    print(f"Maximum log size: {args.max_log_mib} MiB")
    print(f"Git commit: {metadata['git_commit']}\n")

    with csv_path.open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=FIELDS)
        writer.writeheader()

        for load in args.loads:
            for trial in range(1, args.trials + 1):
                order = list(PROGRAMS.items())

                if args.order == "alternating":
                    if trial % 2 == 0:
                        order.reverse()
                else:
                    rng.shuffle(order)

                for index, (name, binary) in enumerate(
                    order, start=1
                ):
                    print(
                        f"Running {name} | load={load} | "
                        f"trial={trial}/{args.trials} | "
                        f"order={index}",
                        flush=True,
                    )

                    record = run_trial(
                        name, binary, load, trial, index, args
                    )

                    writer.writerow(record)
                    f.flush()

                    print(
                        f"  Written: {record['written']:,} | "
                        f"FPS: {record['written_frames_per_s']:,.1f} | "
                        f"p99 < {record['latency_p99_us']} us | "
                        f"Kernel drops: "
                        f"{record['kernel_drops_observed']:,}",
                        flush=True,
                    )

                    if args.cooldown > 0:
                        time.sleep(args.cooldown)

    print("\nBenchmark complete.")
    print(f"Results: {csv_path}")
    print(f"Metadata: {args.results / 'system_info.json'}")


if __name__ == "__main__":
    try:
        main()
    except (
        OSError,
        RuntimeError,
        ValueError,
        KeyError,
        json.JSONDecodeError,
        subprocess.TimeoutExpired,
        subprocess.CalledProcessError,
    ) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        print("Benchmark interrupted", file=sys.stderr)
        sys.exit(130)