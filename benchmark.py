
#!/usr/bin/env python3
"""CANBench Phase 6: reproducible controlled benchmark harness."""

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
    """Run an informational command without raising on failure."""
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
    """Collect reproducibility information."""

    cpu_model = None
    cpuinfo = read_text("/proc/cpuinfo")

    if cpuinfo:
        for line in cpuinfo.splitlines():
            if line.startswith(("model name", "Hardware")):
                cpu_model = line.split(":", 1)[-1].strip()
                break

    governor_root = Path(
        "/sys/devices/system/cpu/cpufreq"
    )

    governors = {}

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
        "timestamp_utc":
            datetime.now(timezone.utc).isoformat(),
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
    }


def stop_process(proc, timeout=20):
    """Stop one benchmark-owned process cleanly."""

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
            f"Process failed to stop: {proc.args}"
        )


def cleanup_process(proc):
    """Best-effort cleanup after a failed or interrupted run."""
    if proc is not None and proc.poll() is None:
        try:
            stop_process(proc, timeout=3)
        except RuntimeError:
            pass


def with_cpu_affinity(command, cpu):
    """Optionally run a command on a specific CPU."""
    if cpu is None:
        return command

    return ["taskset", "-c", str(cpu), *command]


def generator_command(load, seconds, cpu=None):
    """Build the reproducible traffic workload."""

    rate = LOADS[load]

    cmd = [
        str(GENERATOR),
        "--seed", str(SEED),
        "--duration", str(seconds),
    ]

    if rate is None:
        cmd.append("--unthrottled")
        rate = 100

    cmd.append(f"0x123:{rate}:8:counter")

    return with_cpu_affinity(cmd, cpu)


def reset_interface(interface):
    """Optionally reset a virtual CAN interface.

    Requires sufficient network-administration privileges.
    """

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
    """Generate warm-up traffic before starting measurement."""

    if args.warmup == 0:
        return

    print(
        f"  Warm-up: {args.warmup}s",
        flush=True,
    )

    warmup_log = run_dir / "warmup.stdout.txt"

    cmd = generator_command(
        load,
        args.warmup,
        args.generator_cpu,
    )

    with warmup_log.open("w") as output:
        proc = subprocess.Popen(
            cmd,
            cwd=ROOT,
            stdout=output,
            stderr=subprocess.STDOUT,
        )

        try:
            exit_code = proc.wait(
                timeout=args.warmup + 30
            )
        finally:
            cleanup_process(proc)

    if exit_code != 0:
        raise RuntimeError(
            f"Warm-up generator failed: {warmup_log}"
        )


def load_summary(path, implementation, interface):
    """Parse and validate the Phase 5 JSON output."""

    if not path.is_file():
        raise RuntimeError(
            f"Missing summary JSON: {path}"
        )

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
        raise RuntimeError(
            "Received/queued counters inconsistent"
        )

    if queued != written:
        raise RuntimeError(
            "Capture queue did not fully drain"
        )

    latency = data["latency"]

    if latency["samples"] != written:
        raise RuntimeError(
            "Latency sample count mismatch"
        )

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
        "cpu_us_per_frame":
            cpu["us_per_written_frame"],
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
        "bus_untracked_frames":
            bus["untracked_frames"],
        "bus_wire_load_measured":
            bus["wire_load_measured"],

        "dead_node_count": len(nodes),
        "dead_node_silence_events": sum(
            n["silence_events"] for n in nodes
        ),
        "dead_node_recoveries": sum(
            n["recoveries"] for n in nodes
        ),
    }


def run_trial(
    name,
    binary,
    load,
    trial,
    run_order,
    args,
):
    """Execute one isolated benchmark run."""

    run_dir = (
        args.results.resolve()
        / load
        / f"trial_{trial}"
        / name
    )

    run_dir.mkdir(parents=True, exist_ok=True)

    log_path = run_dir / "capture.bin"
    summary_path = run_dir / "summary.json"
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

    # Prevent stale files from a previous invocation.
    for path in [log_path, summary_path, *metric_files]:
        path.unlink(missing_ok=True)

    if args.reset_interface:
        reset_interface(args.interface)

    perform_warmup(args, load, run_dir)

    # Warm-up is completed before capture starts.
    capture_cmd = [
        str(binary),
        args.interface,
        str(log_path),
        *[str(p) for p in metric_files],
    ]

    capture_cmd = with_cpu_affinity(
        capture_cmd,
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
             generator_output.open("w") as gen_out:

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
                    f"Capture exited before traffic: "
                    f"{capture_output}"
                )

            generator = subprocess.Popen(
                gen_cmd,
                cwd=ROOT,
                stdout=gen_out,
                stderr=subprocess.STDOUT,
            )

            gen_exit = generator.wait(
                timeout=args.seconds + 30
            )

            if gen_exit != 0:
                raise RuntimeError(
                    f"Generator failed: {generator_output}"
                )

            if capture.poll() is not None:
                raise RuntimeError(
                    f"Capture exited prematurely: "
                    f"{capture_output}"
                )

            time.sleep(0.3)

            cap_exit = stop_process(
                capture,
                timeout=20,
            )

            if cap_exit != 0:
                raise RuntimeError(
                    f"Capture failed: {capture_output}"
                )

        metrics = load_summary(
            summary_path,
            name,
            args.interface,
        )

        if not log_path.is_file():
            raise RuntimeError("Missing binary log")

        log_bytes = log_path.stat().st_size

        if log_bytes != metrics["written"] * 32:
            raise RuntimeError(
                "Binary log size does not match frame count"
            )

        if metrics["written"] == 0:
            raise RuntimeError("No frames captured")

        record = {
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
        }

        record.update(metrics)

        if not args.keep_logs:
            log_path.unlink(missing_ok=True)

        return record

    finally:
        cleanup_process(generator)
        cleanup_process(capture)


def validate_configuration(args, parser):
    """Validate executables and benchmarking options."""

    for binary in [*PROGRAMS.values(), GENERATOR]:
        if not binary.is_file():
            parser.error(f"Missing executable: {binary}")

        if not os.access(binary, os.X_OK):
            parser.error(f"Not executable: {binary}")

    if args.seconds < 1 or args.trials < 1:
        parser.error("seconds and trials must be positive")

    if args.warmup < 0 or args.cooldown < 0:
        parser.error("warmup/cooldown cannot be negative")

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
                        f"CPU {cpu} is not in available "
                        f"affinity set: {sorted(available)}"
                    )

    if args.reset_interface:
        if os.geteuid() != 0:
            parser.error(
                "--reset-interface requires root privileges"
            )

        if not args.interface.startswith("vcan"):
            parser.error(
                "Automatic reset is restricted to vcan interfaces"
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
        description="Reproducible CANBench benchmark harness"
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

    parser.add_argument(
        "--warmup",
        type=int,
        default=2,
        help="Warm-up traffic duration in seconds",
    )

    parser.add_argument(
        "--cooldown",
        type=float,
        default=1.0,
        help="Delay between benchmark runs",
    )

    parser.add_argument(
        "--order",
        choices=["alternating", "random"],
        default="alternating",
    )

    parser.add_argument(
        "--order-seed",
        type=int,
        default=67890,
    )

    parser.add_argument(
        "--capture-cpu",
        type=int,
        default=None,
    )

    parser.add_argument(
        "--generator-cpu",
        type=int,
        default=None,
    )

    parser.add_argument(
        "--reset-interface",
        action="store_true",
    )

    parser.add_argument(
        "--keep-logs",
        action="store_true",
    )

    args = parser.parse_args()

    validate_configuration(args, parser)

    args.results = args.results.resolve()
    args.results.mkdir(parents=True, exist_ok=True)

    # Record system/environment information.
    metadata = system_information(args)

    metadata_path = args.results / "system_info.json"

    with metadata_path.open("w") as f:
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
    print(f"Git commit: {metadata['git_commit']}")
    print()

    with csv_path.open("w", newline="") as f:
        writer = csv.DictWriter(
            f,
            fieldnames=FIELDS,
        )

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
                    order,
                    start=1,
                ):
                    print(
                        f"Running {name} | "
                        f"load={load} | "
                        f"trial={trial}/{args.trials} | "
                        f"order={index}",
                        flush=True,
                    )

                    record = run_trial(
                        name,
                        binary,
                        load,
                        trial,
                        index,
                        args,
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
    print(f"System information: {metadata_path}")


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