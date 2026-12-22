# CANBench — Linux CAN Performance Report

*Generated: 2026-11-25 20:13 UTC*

## 1. Executive Summary

CANBench compares a mutex/condition-variable queue against a lock-free single-producer/single-consumer ring buffer for Linux SocketCAN capture and binary logging.

This experiment measures completed writes, capture latency, CPU consumption, context switches, memory, and observed kernel drops. It also records the actual generator workload and end-to-end delivery fraction.

## 2. System and Experimental Configuration

| Property | Recorded value |
| --- | --- |
| Timestamp UTC | 2026-11-25T19:55:03.295839+00:00 |
| Hostname | canbench |
| Architecture | aarch64 |
| Kernel | 7.0.0-38-generic |
| CPU model | Not set |
| Logical CPUs | 4 |
| CPU governors | Not exposed |
| Python version | 3.14.4 |
| Git commit | 26b081c228f49ba19bdec52a04da7991c5904699 |
| Clean Git worktree | False |
| CAN interface | vcan0 |
| Generator seed | 12345 |
| Measurement duration (s) | 10 |
| Warm-up (s) | 2 |
| Cooldown (s) | 1.0 |
| Trial ordering | alternating |
| Capture CPU pin | Not set |
| Generator CPU pin | Not set |
| Interface reset | False |
| Minimum free disk (MiB) | 1024 |
| Maximum temporary log (MiB) | 512 |

**Reproducibility warning:** The Git worktree was not clean when metadata was recorded. The commit hash alone cannot reproduce uncommitted source changes.

## 3. Benchmark Methodology

A seeded traffic generator sends CAN frames through the configured SocketCAN interface. Each capture implementation is tested in a separate run, with implementation order alternated or randomized according to the recorded configuration.

Warm-up traffic precedes measurement. The generator then sends traffic for a configured duration. The harness allows capture draining, signals graceful shutdown, validates frame counters, and collects Phase 5 instrumentation.

The generator summary supplies successful send counts, achieved FPS, send errors, and ENOBUFS events. End-to-end delivery is calculated as frames written divided by frames successfully sent, assuming no external or stale traffic.

## 4. Workload Fairness

### Actual transmitted traffic

| Load | Pairs | Mutex sent | Ring sent | Mutex generator FPS | Ring generator FPS | Generator FPS difference |
| --- | --- | --- | --- | --- | --- | --- |
| low | 10 | 1,000 | 1,000 | 100.08 | 100.09 | 0.00% |
| medium | 10 | 10,000 | 10,000 | 1,000.09 | 1,000.09 | -0.00% |
| high | 10 | 50,000 | 50,000 | 5,000.06 | 5,000.06 | -0.00% |
| unthrottled | 10 | 9,972,400 | 8,810,205 | 997,239.73 | 881,020.31 | -11.65% |

### Paired workload assessment

**Low:** Maximum absolute paired generator-rate deviation: 0.02%. Achieved generator rates were within 5% for the paired trials. This does not guarantee equivalent instantaneous traffic.

**Medium:** Maximum absolute paired generator-rate deviation: 0.00%. Achieved generator rates were within 5% for the paired trials. This does not guarantee equivalent instantaneous traffic.

**High:** Maximum absolute paired generator-rate deviation: 0.00%. Achieved generator rates were within 5% for the paired trials. This does not guarantee equivalent instantaneous traffic.

**Unthrottled:** Maximum absolute paired generator-rate deviation: 17.24%. Material achieved-load mismatch detected. Throughput and loss differences may be confounded by generator scheduling.

The 5% threshold above is a descriptive screening criterion, not a statistical test or proof of causal comparability. Generator content is seeded, but actual rates and timing depend on OS scheduling and contention.

## 5. End-to-End Delivery and Loss

| Load | Implementation | Sent | Written | Mean delivery | Send errors | ENOBUFS | Observed kernel drops |
| --- | --- | --- | --- | --- | --- | --- | --- |
| low | mutex | 1,000 | 1,000 | 100.00% | 0 | 0 | 0 |
| low | ring | 1,000 | 1,000 | 100.00% | 0 | 0 | 0 |
| medium | mutex | 10,000 | 10,000 | 100.00% | 0 | 0 | 0 |
| medium | ring | 10,000 | 10,000 | 100.00% | 0 | 0 | 0 |
| high | mutex | 50,000 | 50,000 | 100.00% | 0 | 0 | 0 |
| high | ring | 50,000 | 50,000 | 100.00% | 0 | 0 | 0 |
| unthrottled | mutex | 9,972,400 | 7,320,246 | 73.50% | 0 | 0 | 2,652,153 |
| unthrottled | ring | 8,810,205 | 8,805,164 | 99.94% | 0 | 0 | 5,042 |

Generator send errors are distinct from capture-side kernel socket overflow reports. The observed kernel drop counter may not account for every lost frame. Delivery fractions describe the successful-send-to-log path under the tested conditions.

## 6. Performance Results

The tables report per-run metric means across paired trials. Differences are defined as ring minus mutex.

### Low load

| Metric | Mutex mean | Ring mean | Ring - mutex | Difference | Paired p-value |
| --- | --- | --- | --- | --- | --- |
| Generator frames sent (frames) | 1,000.00 | 1,000.00 | 0.00 | 0.00% | 1.0000 |
| Generator throughput (FPS) | 100.08 | 100.09 | 0.00 | 0.00% | 0.5000 |
| Generator send errors (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| Generator ENOBUFS (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| End-to-end delivery (fraction) | 1.00 | 1.00 | 0.00 | 0.00% | 1.0000 |
| Capture throughput (FPS) | 91.75 | 91.77 | 0.02 | 0.02% | 0.1094 |
| p50 latency upper bound (us) | 98.30 | 82.90 | -15.40 | -15.67% | 0.0020 |
| p95 latency upper bound (us) | 393.50 | 166.30 | -227.20 | -57.74% | 0.0020 |
| p99 latency upper bound (us) | 1,151.80 | 204.50 | -947.30 | -82.25% | 0.0020 |
| Observed kernel drops (frames) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| CPU time per written frame (us) | 151.95 | 480.81 | 328.86 | 216.43% | 0.0020 |
| Context switches (count) | 2,023.40 | 68,238.60 | 66,215.20 | 3,272.47% | 0.0020 |
| Peak RSS (KiB) | 20,488.00 | 20,488.00 | 0.00 | 0.00% | 1.0000 |

### Medium load

| Metric | Mutex mean | Ring mean | Ring - mutex | Difference | Paired p-value |
| --- | --- | --- | --- | --- | --- |
| Generator frames sent (frames) | 10,000.00 | 10,000.00 | 0.00 | 0.00% | 1.0000 |
| Generator throughput (FPS) | 1,000.09 | 1,000.09 | -0.00 | -0.00% | 1.0000 |
| Generator send errors (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| Generator ENOBUFS (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| End-to-end delivery (fraction) | 1.00 | 1.00 | 0.00 | 0.00% | 1.0000 |
| Capture throughput (FPS) | 916.62 | 916.95 | 0.33 | 0.04% | 0.0078 |
| p50 latency upper bound (us) | 26.40 | 79.90 | 53.50 | 202.65% | 0.0020 |
| p95 latency upper bound (us) | 49.10 | 153.50 | 104.40 | 212.63% | 0.0020 |
| p99 latency upper bound (us) | 78.60 | 172.70 | 94.10 | 119.72% | 0.0020 |
| Observed kernel drops (frames) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| CPU time per written frame (us) | 30.25 | 80.17 | 49.91 | 164.98% | 0.0020 |
| Context switches (count) | 20,017.20 | 74,906.50 | 54,889.30 | 274.21% | 0.0020 |
| Peak RSS (KiB) | 20,488.00 | 20,488.00 | 0.00 | 0.00% | 1.0000 |

### High load

| Metric | Mutex mean | Ring mean | Ring - mutex | Difference | Paired p-value |
| --- | --- | --- | --- | --- | --- |
| Generator frames sent (frames) | 50,000.00 | 50,000.00 | 0.00 | 0.00% | 1.0000 |
| Generator throughput (FPS) | 5,000.06 | 5,000.06 | -0.01 | -0.00% | 0.1250 |
| Generator send errors (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| Generator ENOBUFS (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| End-to-end delivery (fraction) | 1.00 | 1.00 | 0.00 | 0.00% | 1.0000 |
| Capture throughput (FPS) | 4,583.26 | 4,584.42 | 1.16 | 0.03% | 0.0371 |
| p50 latency upper bound (us) | 27.50 | 90.80 | 63.30 | 230.18% | 0.0020 |
| p95 latency upper bound (us) | 54.10 | 184.30 | 130.20 | 240.67% | 0.0020 |
| p99 latency upper bound (us) | 78.10 | 211.60 | 133.50 | 170.93% | 0.0020 |
| Observed kernel drops (frames) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| CPU time per written frame (us) | 28.81 | 29.64 | 0.84 | 2.90% | 0.2148 |
| Context switches (count) | 99,808.60 | 111,772.80 | 11,964.20 | 11.99% | 0.0020 |
| Peak RSS (KiB) | 20,488.00 | 20,488.00 | 0.00 | 0.00% | 1.0000 |

### Unthrottled load

| Metric | Mutex mean | Ring mean | Ring - mutex | Difference | Paired p-value |
| --- | --- | --- | --- | --- | --- |
| Generator frames sent (frames) | 9,972,399.80 | 8,810,205.20 | -1,162,194.60 | -11.65% | 0.0020 |
| Generator throughput (FPS) | 997,239.73 | 881,020.31 | -116,219.42 | -11.65% | 0.0020 |
| Generator send errors (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| Generator ENOBUFS (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| End-to-end delivery (fraction) | 0.74 | 1.00 | 0.26 | 35.97% | 0.0020 |
| Capture throughput (FPS) | 671,069.16 | 807,218.00 | 136,148.84 | 20.29% | 0.0020 |
| p50 latency upper bound (us) | 8.70 | 90.40 | 81.70 | 939.08% | 0.0020 |
| p95 latency upper bound (us) | 29.90 | 165.30 | 135.40 | 452.84% | 0.0020 |
| p99 latency upper bound (us) | 72.20 | 193.10 | 120.90 | 167.45% | 0.0020 |
| Observed kernel drops (frames) | 2,652,153.40 | 5,041.60 | -2,647,111.80 | -99.81% | 0.0020 |
| CPU time per written frame (us) | 1.83 | 1.12 | -0.71 | -38.99% | 0.0020 |
| Context switches (count) | 410,266.20 | 113,761.60 | -296,504.60 | -72.27% | 0.0020 |
| Peak RSS (KiB) | 20,488.00 | 20,488.00 | 0.00 | 0.00% | 1.0000 |

## 7. Statistical Analysis

Runs are paired by load and trial number. The statistical analysis calculates sample means, standard deviations, observed min/max, bootstrap 95% confidence intervals, and two-sided paired sign-flip permutation tests.

| Load | Metric | Pairs | 95% CI lower | 95% CI upper | p-value |
| --- | --- | --- | --- | --- | --- |
| low | Generator frames sent (frames) | 10 | 0.00 | 0.00 | 1.0000 |
| low | Generator throughput (FPS) | 10 | 0.00 | 0.01 | 0.5000 |
| low | Generator send errors (count) | 10 | 0.00 | 0.00 | 1.0000 |
| low | Generator ENOBUFS (count) | 10 | 0.00 | 0.00 | 1.0000 |
| low | End-to-end delivery (fraction) | 10 | 0.00 | 0.00 | 1.0000 |
| low | Capture throughput (FPS) | 10 | 0.00 | 0.04 | 0.1094 |
| low | p50 latency upper bound (us) | 10 | -19.50 | -10.70 | 0.0020 |
| low | p95 latency upper bound (us) | 10 | -269.10 | -190.50 | 0.0020 |
| low | p99 latency upper bound (us) | 10 | -1,062.90 | -853.10 | 0.0020 |
| low | Observed kernel drops (frames) | 10 | 0.00 | 0.00 | 1.0000 |
| low | CPU time per written frame (us) | 10 | 318.20 | 343.78 | 0.0020 |
| low | Context switches (count) | 10 | 66,048.80 | 66,342.20 | 0.0020 |
| low | Peak RSS (KiB) | 10 | 0.00 | 0.00 | 1.0000 |
| medium | Generator frames sent (frames) | 10 | 0.00 | 0.00 | 1.0000 |
| medium | Generator throughput (FPS) | 10 | -0.00 | 0.00 | 1.0000 |
| medium | Generator send errors (count) | 10 | 0.00 | 0.00 | 1.0000 |
| medium | Generator ENOBUFS (count) | 10 | 0.00 | 0.00 | 1.0000 |
| medium | End-to-end delivery (fraction) | 10 | 0.00 | 0.00 | 1.0000 |
| medium | Capture throughput (FPS) | 10 | 0.14 | 0.55 | 0.0078 |
| medium | p50 latency upper bound (us) | 10 | 37.00 | 69.00 | 0.0020 |
| medium | p95 latency upper bound (us) | 10 | 92.70 | 115.40 | 0.0020 |
| medium | p99 latency upper bound (us) | 10 | 78.00 | 106.50 | 0.0020 |
| medium | Observed kernel drops (frames) | 10 | 0.00 | 0.00 | 1.0000 |
| medium | CPU time per written frame (us) | 10 | 48.61 | 51.35 | 0.0020 |
| medium | Context switches (count) | 10 | 54,690.60 | 55,067.90 | 0.0020 |
| medium | Peak RSS (KiB) | 10 | 0.00 | 0.00 | 1.0000 |
| high | Generator frames sent (frames) | 10 | 0.00 | 0.00 | 1.0000 |
| high | Generator throughput (FPS) | 10 | -0.01 | -0.00 | 0.1250 |
| high | Generator send errors (count) | 10 | 0.00 | 0.00 | 1.0000 |
| high | Generator ENOBUFS (count) | 10 | 0.00 | 0.00 | 1.0000 |
| high | End-to-end delivery (fraction) | 10 | 0.00 | 0.00 | 1.0000 |
| high | Capture throughput (FPS) | 10 | 0.32 | 2.05 | 0.0371 |
| high | p50 latency upper bound (us) | 10 | 59.40 | 67.60 | 0.0020 |
| high | p95 latency upper bound (us) | 10 | 117.70 | 140.40 | 0.0020 |
| high | p99 latency upper bound (us) | 10 | 116.30 | 149.10 | 0.0020 |
| high | Observed kernel drops (frames) | 10 | 0.00 | 0.00 | 1.0000 |
| high | CPU time per written frame (us) | 10 | -0.43 | 1.98 | 0.2148 |
| high | Context switches (count) | 10 | 11,474.30 | 12,506.50 | 0.0020 |
| high | Peak RSS (KiB) | 10 | 0.00 | 0.00 | 1.0000 |
| unthrottled | Generator frames sent (frames) | 10 | -1,453,208.10 | -860,663.60 | 0.0020 |
| unthrottled | Generator throughput (FPS) | 10 | -145,254.98 | -85,358.24 | 0.0020 |
| unthrottled | Generator send errors (count) | 10 | 0.00 | 0.00 | 1.0000 |
| unthrottled | Generator ENOBUFS (count) | 10 | 0.00 | 0.00 | 1.0000 |
| unthrottled | End-to-end delivery (fraction) | 10 | 0.24 | 0.29 | 0.0020 |
| unthrottled | Capture throughput (FPS) | 10 | 119,243.45 | 151,508.18 | 0.0020 |
| unthrottled | p50 latency upper bound (us) | 10 | 78.70 | 84.80 | 0.0020 |
| unthrottled | p95 latency upper bound (us) | 10 | 126.80 | 144.30 | 0.0020 |
| unthrottled | p99 latency upper bound (us) | 10 | 98.20 | 143.70 | 0.0020 |
| unthrottled | Observed kernel drops (frames) | 10 | -2,932,574.40 | -2,360,051.80 | 0.0020 |
| unthrottled | CPU time per written frame (us) | 10 | -0.76 | -0.67 | 0.0020 |
| unthrottled | Context switches (count) | 10 | -343,788.10 | -246,455.60 | 0.0020 |
| unthrottled | Peak RSS (KiB) | 10 | 0.00 | 0.00 | 1.0000 |

Confidence intervals refer to paired mean differences. P-values are unadjusted for multiple comparisons, and small or statistically detectable effects are not necessarily practically important.

## 8. Benchmark Charts

### Frame delivery

![Frame delivery](charts/delivery.png)

### Capture throughput

![Capture throughput](charts/throughput.png)

### p50 latency

![p50 latency](charts/latency_p50.png)

### p95 latency

![p95 latency](charts/latency_p95.png)

### p99 latency

![p99 latency](charts/latency_p99.png)

### Observed kernel drops

![Observed kernel drops](charts/kernel_drops.png)

### CPU time per frame

![CPU time per frame](charts/cpu_per_frame.png)

### Context switches

![Context switches](charts/context_switches.png)

### Peak memory usage

![Peak memory usage](charts/memory.png)

## 9. Limitations

- **Virtual CAN:** Results are for Linux `vcan`, not physical CAN arbitration or transceivers.
- **Workload comparability:** Separate generator runs may achieve different transmitted rates.
- **Host and VM interference:** Scheduling, CPU frequency, and concurrent processes may change timing and throughput.
- **CPU measurement:** CPU time per written frame depends on throughput and the run's elapsed measurement window.
- **Latency:** p50, p95, and p99 values are histogram upper bounds, not exact percentiles.
- **Kernel drops:** Observed socket drops do not necessarily represent all loss mechanisms.
- **Memory:** Peak RSS may reflect baseline process memory and operating-system accounting.
- **Statistics:** Paired tests rely on the experimental design; multiple metrics are tested without correction.
- **Single environment:** Results do not establish universal performance superiority.

## 10. Conclusion

The measured data characterize how each implementation behaves under the tested workloads. Any throughput advantage must be interpreted alongside actual offered load, end-to-end delivery, latency, and CPU usage.

The results support workload-specific performance comparisons, not a blanket claim that lock-free queues are faster than mutex-based queues.
