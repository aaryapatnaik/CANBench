# CANBench — Linux CAN Performance Report

*Generated: 2026-12-28 05:29 UTC*

## 1. Executive Summary

CANBench compares a mutex/condition-variable queue against a lock-free single-producer/single-consumer ring buffer for Linux SocketCAN capture and binary logging.

This experiment measures completed writes, capture latency, CPU consumption, context switches, memory, and observed kernel drops. It also records the actual generator workload and end-to-end delivery fraction.

## 2. System and Experimental Configuration

| Property | Recorded value |
| --- | --- |
| Timestamp UTC | 2026-12-28T05:10:50.001999+00:00 |
| Hostname | canbench |
| Architecture | aarch64 |
| Kernel | 7.0.0-38-generic |
| CPU model | Not set |
| Logical CPUs | 4 |
| CPU governors | Not exposed |
| Python version | 3.14.4 |
| Git commit | 88ca28bf8cf207fa3e6d8858fc3247a0ccc9f284 |
| Clean Git worktree | True |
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

## 3. Benchmark Methodology

A seeded traffic generator sends CAN frames through the configured SocketCAN interface. Each capture implementation is tested in a separate run, with implementation order alternated or randomized according to the recorded configuration.

Warm-up traffic precedes measurement. The generator then sends traffic for a configured duration. The harness allows capture draining, signals graceful shutdown, validates frame counters, and collects capture and resource usage metrics.

The generator summary supplies successful send counts, achieved FPS, send errors, and ENOBUFS events. End-to-end delivery is calculated as frames written divided by frames successfully sent, assuming no external or stale traffic.

## 4. Workload Fairness

### Actual transmitted traffic

| Load | Pairs | Mutex sent | Ring sent | Mutex generator FPS | Ring generator FPS | Generator FPS difference |
| --- | --- | --- | --- | --- | --- | --- |
| low | 10 | 1,000 | 1,000 | 100.08 | 100.09 | 0.00% |
| medium | 10 | 10,000 | 10,000 | 1,000.09 | 1,000.09 | -0.00% |
| high | 10 | 50,000 | 50,000 | 5,000.05 | 5,000.04 | -0.00% |
| unthrottled | 10 | 8,725,480 | 7,901,569 | 872,547.86 | 790,156.76 | -9.44% |

### Paired workload assessment

**Low:** Maximum absolute paired generator-rate deviation: 0.02%. Achieved generator rates were within 5% for the paired trials. This does not guarantee equivalent instantaneous traffic.

**Medium:** Maximum absolute paired generator-rate deviation: 0.00%. Achieved generator rates were within 5% for the paired trials. This does not guarantee equivalent instantaneous traffic.

**High:** Maximum absolute paired generator-rate deviation: 0.00%. Achieved generator rates were within 5% for the paired trials. This does not guarantee equivalent instantaneous traffic.

**Unthrottled:** Maximum absolute paired generator-rate deviation: 16.36%. Material achieved-load mismatch detected. Throughput and loss differences may be confounded by generator scheduling.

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
| unthrottled | mutex | 8,725,480 | 6,380,866 | 73.11% | 0 | 0 | 2,344,613 |
| unthrottled | ring | 7,901,569 | 7,892,901 | 99.88% | 0 | 0 | 7,908 |

Generator send errors are distinct from capture-side kernel socket overflow reports. The observed kernel drop counter may not account for every lost frame. Delivery fractions describe the successful-send-to-log path under the tested conditions.

## 6. Performance Results

The tables report per-run metric means across paired trials. Differences are defined as ring minus mutex.

### Low load

| Metric | Mutex mean | Ring mean | Ring - mutex | Difference | Paired p-value |
| --- | --- | --- | --- | --- | --- |
| Generator frames sent (frames) | 1,000.00 | 1,000.00 | 0.00 | 0.00% | 1.0000 |
| Generator throughput (FPS) | 100.08 | 100.09 | 0.00 | 0.00% | 0.6250 |
| Generator send errors (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| Generator ENOBUFS (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| End-to-end delivery (fraction) | 1.00 | 1.00 | 0.00 | 0.00% | 1.0000 |
| Capture throughput (FPS) | 91.55 | 91.73 | 0.19 | 0.20% | 0.3105 |
| p50 latency upper bound (us) | 121.90 | 82.90 | -39.00 | -31.99% | 0.0020 |
| p95 latency upper bound (us) | 350.70 | 164.90 | -185.80 | -52.98% | 0.0020 |
| p99 latency upper bound (us) | 847.60 | 212.80 | -634.80 | -74.89% | 0.0020 |
| Observed kernel drops (frames) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| CPU time per written frame (us) | 137.37 | 458.53 | 321.16 | 233.80% | 0.0020 |
| Context switches (count) | 2,024.70 | 66,765.60 | 64,740.90 | 3,197.56% | 0.0020 |
| Peak RSS (KiB) | 18,624.00 | 18,624.00 | 0.00 | 0.00% | 1.0000 |

### Medium load

| Metric | Mutex mean | Ring mean | Ring - mutex | Difference | Paired p-value |
| --- | --- | --- | --- | --- | --- |
| Generator frames sent (frames) | 10,000.00 | 10,000.00 | 0.00 | 0.00% | 1.0000 |
| Generator throughput (FPS) | 1,000.09 | 1,000.09 | -0.00 | -0.00% | 0.5000 |
| Generator send errors (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| Generator ENOBUFS (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| End-to-end delivery (fraction) | 1.00 | 1.00 | 0.00 | 0.00% | 1.0000 |
| Capture throughput (FPS) | 916.24 | 914.73 | -1.51 | -0.17% | 0.6797 |
| p50 latency upper bound (us) | 30.40 | 85.60 | 55.20 | 181.58% | 0.0020 |
| p95 latency upper bound (us) | 57.00 | 172.60 | 115.60 | 202.81% | 0.0020 |
| p99 latency upper bound (us) | 83.30 | 189.60 | 106.30 | 127.61% | 0.0020 |
| Observed kernel drops (frames) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| CPU time per written frame (us) | 30.22 | 74.34 | 44.11 | 145.95% | 0.0020 |
| Context switches (count) | 20,042.20 | 70,204.70 | 50,162.50 | 250.28% | 0.0020 |
| Peak RSS (KiB) | 18,624.00 | 18,624.00 | 0.00 | 0.00% | 1.0000 |

### High load

| Metric | Mutex mean | Ring mean | Ring - mutex | Difference | Paired p-value |
| --- | --- | --- | --- | --- | --- |
| Generator frames sent (frames) | 50,000.00 | 50,000.00 | 0.00 | 0.00% | 1.0000 |
| Generator throughput (FPS) | 5,000.05 | 5,000.04 | -0.01 | -0.00% | 0.2500 |
| Generator send errors (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| Generator ENOBUFS (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| End-to-end delivery (fraction) | 1.00 | 1.00 | 0.00 | 0.00% | 1.0000 |
| Capture throughput (FPS) | 4,572.21 | 4,573.86 | 1.65 | 0.04% | 0.5605 |
| p50 latency upper bound (us) | 30.80 | 83.40 | 52.60 | 170.78% | 0.0020 |
| p95 latency upper bound (us) | 65.70 | 190.60 | 124.90 | 190.11% | 0.0020 |
| p99 latency upper bound (us) | 100.50 | 212.90 | 112.40 | 111.84% | 0.0020 |
| Observed kernel drops (frames) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| CPU time per written frame (us) | 30.23 | 27.63 | -2.60 | -8.59% | 0.0039 |
| Context switches (count) | 99,756.80 | 107,997.60 | 8,240.80 | 8.26% | 0.0020 |
| Peak RSS (KiB) | 18,624.00 | 18,624.00 | 0.00 | 0.00% | 1.0000 |

### Unthrottled load

| Metric | Mutex mean | Ring mean | Ring - mutex | Difference | Paired p-value |
| --- | --- | --- | --- | --- | --- |
| Generator frames sent (frames) | 8,725,479.50 | 7,901,569.00 | -823,910.50 | -9.44% | 0.0039 |
| Generator throughput (FPS) | 872,547.86 | 790,156.76 | -82,391.10 | -9.44% | 0.0039 |
| Generator send errors (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| Generator ENOBUFS (count) | 0.00 | 0.00 | 0.00 | N/A | 1.0000 |
| End-to-end delivery (fraction) | 0.73 | 1.00 | 0.27 | 36.61% | 0.0020 |
| Capture throughput (FPS) | 584,179.96 | 722,848.24 | 138,668.27 | 23.74% | 0.0020 |
| p50 latency upper bound (us) | 10.80 | 95.60 | 84.80 | 785.19% | 0.0020 |
| p95 latency upper bound (us) | 44.10 | 180.50 | 136.40 | 309.30% | 0.0020 |
| p99 latency upper bound (us) | 98.60 | 212.00 | 113.40 | 115.01% | 0.0020 |
| Observed kernel drops (frames) | 2,344,612.90 | 7,908.40 | -2,336,704.50 | -99.66% | 0.0020 |
| CPU time per written frame (us) | 1.95 | 1.16 | -0.79 | -40.40% | 0.0020 |
| Context switches (count) | 328,817.80 | 102,941.10 | -225,876.70 | -68.69% | 0.0020 |
| Peak RSS (KiB) | 18,624.00 | 18,624.00 | 0.00 | 0.00% | 1.0000 |

## 7. Statistical Analysis

Runs are paired by load and trial number. The statistical analysis calculates sample means, standard deviations, observed min/max, bootstrap 95% confidence intervals, and two-sided paired sign-flip permutation tests.

| Load | Metric | Pairs | 95% CI lower | 95% CI upper | p-value |
| --- | --- | --- | --- | --- | --- |
| low | Generator frames sent (frames) | 10 | 0.00 | 0.00 | 1.0000 |
| low | Generator throughput (FPS) | 10 | -0.00 | 0.01 | 0.6250 |
| low | Generator send errors (count) | 10 | 0.00 | 0.00 | 1.0000 |
| low | Generator ENOBUFS (count) | 10 | 0.00 | 0.00 | 1.0000 |
| low | End-to-end delivery (fraction) | 10 | 0.00 | 0.00 | 1.0000 |
| low | Capture throughput (FPS) | 10 | -0.01 | 0.55 | 0.3105 |
| low | p50 latency upper bound (us) | 10 | -50.00 | -27.90 | 0.0020 |
| low | p95 latency upper bound (us) | 10 | -222.20 | -152.20 | 0.0020 |
| low | p99 latency upper bound (us) | 10 | -812.30 | -477.00 | 0.0020 |
| low | Observed kernel drops (frames) | 10 | 0.00 | 0.00 | 1.0000 |
| low | CPU time per written frame (us) | 10 | 310.06 | 332.71 | 0.0020 |
| low | Context switches (count) | 10 | 63,650.80 | 65,780.10 | 0.0020 |
| low | Peak RSS (KiB) | 10 | 0.00 | 0.00 | 1.0000 |
| medium | Generator frames sent (frames) | 10 | 0.00 | 0.00 | 1.0000 |
| medium | Generator throughput (FPS) | 10 | -0.00 | 0.00 | 0.5000 |
| medium | Generator send errors (count) | 10 | 0.00 | 0.00 | 1.0000 |
| medium | Generator ENOBUFS (count) | 10 | 0.00 | 0.00 | 1.0000 |
| medium | End-to-end delivery (fraction) | 10 | 0.00 | 0.00 | 1.0000 |
| medium | Capture throughput (FPS) | 10 | -5.03 | 0.63 | 0.6797 |
| medium | p50 latency upper bound (us) | 10 | 50.10 | 60.50 | 0.0020 |
| medium | p95 latency upper bound (us) | 10 | 103.70 | 127.50 | 0.0020 |
| medium | p99 latency upper bound (us) | 10 | 91.30 | 121.30 | 0.0020 |
| medium | Observed kernel drops (frames) | 10 | 0.00 | 0.00 | 1.0000 |
| medium | CPU time per written frame (us) | 10 | 42.67 | 45.67 | 0.0020 |
| medium | Context switches (count) | 10 | 49,975.00 | 50,427.00 | 0.0020 |
| medium | Peak RSS (KiB) | 10 | 0.00 | 0.00 | 1.0000 |
| high | Generator frames sent (frames) | 10 | 0.00 | 0.00 | 1.0000 |
| high | Generator throughput (FPS) | 10 | -0.02 | 0.00 | 0.2500 |
| high | Generator send errors (count) | 10 | 0.00 | 0.00 | 1.0000 |
| high | Generator ENOBUFS (count) | 10 | 0.00 | 0.00 | 1.0000 |
| high | End-to-end delivery (fraction) | 10 | 0.00 | 0.00 | 1.0000 |
| high | Capture throughput (FPS) | 10 | -23.03 | 25.39 | 0.5605 |
| high | p50 latency upper bound (us) | 10 | 45.10 | 61.90 | 0.0020 |
| high | p95 latency upper bound (us) | 10 | 117.00 | 132.80 | 0.0020 |
| high | p99 latency upper bound (us) | 10 | 104.30 | 120.60 | 0.0020 |
| high | Observed kernel drops (frames) | 10 | 0.00 | 0.00 | 1.0000 |
| high | CPU time per written frame (us) | 10 | -3.70 | -1.48 | 0.0039 |
| high | Context switches (count) | 10 | 7,431.20 | 9,031.00 | 0.0020 |
| high | Peak RSS (KiB) | 10 | 0.00 | 0.00 | 1.0000 |
| unthrottled | Generator frames sent (frames) | 10 | -1,056,449.70 | -558,608.00 | 0.0039 |
| unthrottled | Generator throughput (FPS) | 10 | -105,097.26 | -54,604.29 | 0.0039 |
| unthrottled | Generator send errors (count) | 10 | 0.00 | 0.00 | 1.0000 |
| unthrottled | Generator ENOBUFS (count) | 10 | 0.00 | 0.00 | 1.0000 |
| unthrottled | End-to-end delivery (fraction) | 10 | 0.24 | 0.29 | 0.0020 |
| unthrottled | Capture throughput (FPS) | 10 | 121,441.33 | 156,358.52 | 0.0020 |
| unthrottled | p50 latency upper bound (us) | 10 | 83.00 | 86.80 | 0.0020 |
| unthrottled | p95 latency upper bound (us) | 10 | 125.60 | 145.80 | 0.0020 |
| unthrottled | p99 latency upper bound (us) | 10 | 93.20 | 132.40 | 0.0020 |
| unthrottled | Observed kernel drops (frames) | 10 | -2,585,386.40 | -2,098,395.40 | 0.0020 |
| unthrottled | CPU time per written frame (us) | 10 | -0.84 | -0.74 | 0.0020 |
| unthrottled | Context switches (count) | 10 | -270,072.60 | -181,917.00 | 0.0020 |
| unthrottled | Peak RSS (KiB) | 10 | 0.00 | 0.00 | 1.0000 |

Confidence intervals refer to paired mean differences. P-values are unadjusted for multiple comparisons, and small or statistically detectable effects are not necessarily practically important.

## 8. Benchmark Charts

### Capture throughput

![Capture throughput](charts/throughput.png)

### Frame delivery

![Frame delivery](charts/delivery.png)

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
