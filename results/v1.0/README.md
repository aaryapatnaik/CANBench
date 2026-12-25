# CANBench v1.0 Benchmark Results

This directory contains the final benchmark results for CANBench v1.0. I ran the full experiment again after completing the CLI improvements, repository cleanup and reproducibility checks.

The [original experiment](../published/) is also available for comparison.

## Experiment configuration

| Parameter | Value |
|---|---|
| Interface | vcan0 |
| Architecture | ARM64 |
| Logical CPUs | 4 |
| Generator seed | 12345 |
| Measurement duration | 10 seconds |
| Warmup | 2 seconds |
| Cooldown | 1 second |
| Trial order | Alternating |
| Trials per workload | 10 paired trials |
| Total runs | 80 |

## Results

Both implementations successfully logged every generated frame at 100, 1,000 and 5,000 FPS.

The differences became more apparent when the generator ran without a rate limit.

| Unthrottled metric | Mutex | SPSC ring |
|---|---:|---:|
| Generator throughput | 872,548 FPS | 790,157 FPS |
| Capture throughput | 584,180 FPS | 722,848 FPS |
| Mean frame delivery | 73.11% | 99.88% |
| Mean p99 latency | 98.6 µs | 212.0 µs |
| Mean observed kernel drops per run | 2,344,613 | 7,908 |
| CPU time per written frame | 1.948 µs | 1.161 µs |

The ring buffer logged 23.7% more frames per second under saturation. The generator also produced 10.4% more traffic during the mutex runs, so the difference cannot be attributed entirely to the queue implementation.

The mutex implementation recorded lower p99 latency at 1,000 FPS, 5,000 FPS and under saturation. The ring buffer recorded lower p99 latency at 100 FPS.

Latency measurements only include successfully captured frames. Reported percentiles use histogram bucket upper bounds.

## Frame loss

The following counts cover all 80 runs.

| Counter | Mutex | SPSC ring |
|---|---:|---:|
| Frames sent | 87,864,795 | 79,625,690 |
| Frames received | 64,418,660 | 79,546,606 |
| Frames written | 64,418,660 | 79,539,007 |
| Observed kernel drops | 23,446,129 | 79,084 |
| Queue full drops | 0 | 7,599 |
| Unaccounted frames | 6 | 0 |

All 7,599 ring buffer queue drops occurred during a single unthrottled trial.

Six frames across two mutex trials could not be accounted for by the recorded drop counters. The available measurements do not establish the cause.

Every frame successfully queued by either implementation was written to the binary log.

## Comparison with the original experiment

The original experiment showed a 20.3% throughput advantage for the ring buffer under saturation. The release experiment measured 23.7%.

Absolute throughput varied between experiments, but both showed the same general tradeoff between throughput, delivery and latency.

Both experiments used virtual CAN inside the same Linux VM. Performance will depend on the host system, scheduler and available CPU resources. These results do not measure physical CAN bus performance.

## Files

| File | Contents |
|---|---|
| [runs.csv](runs.csv) | Individual measurements from all 80 runs |
| [stat_summary.csv](stat_summary.csv) | Summary statistics and confidence intervals |
| [paired_comparison.csv](paired_comparison.csv) | Paired differences and permutation tests |
| [system_info.json](system_info.json) | System information and benchmark configuration |
| [report.md](report.md) | Complete benchmark report |
| [charts/](charts/) | Nine performance charts |

## Provenance

The experiment ran from a clean checkout of commit
`88ca28bf8cf207fa3e6d8858fc3247a0ccc9f284`.

All six executables were built using the repository Makefile with its default compiler flags.

The benchmark harness recorded a clean working tree before execution. The original system metadata has been preserved.

Machine specific prefixes were removed from the run_directory column in runs.csv. All measurement values remain unchanged. Temporary binary captures and individual run directories are excluded.

## Reproducing the experiment

Follow the installation and interface setup instructions in the [project README](../../README.md), then run the following command from the repository root.

```bash
./run_benchmarks.sh \
    --interface vcan0 \
    --seconds 10 \
    --trials 10 \
    --loads low medium high unthrottled \
    --warmup 2 \
    --cooldown 1

```

New results are written to `results/controlled/`, leaving both published datasets untouched.

See the [benchmark methodology](../../docs/methodology.md) for details about workload generation, statistical analysis and experimental limitations.
