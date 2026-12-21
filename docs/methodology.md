# Benchmark Methodology

## Objective

The purpose of this experiment was to understand how the choice of synchronization mechanism affects CAN capture performance as incoming traffic increases.

I wanted to answer four questions.

1. How much traffic can each implementation process?
2. How does capture latency change with workload?
3. Where do frames get lost when the system becomes saturated?
4. How much CPU time and memory does each implementation require?

The experiment compares a mutex and condition variable queue against an atomic SPSC ring buffer.

## Experimental setup

| Parameter | Configuration |
|---|---|
| Operating system | Ubuntu Linux |
| Architecture | ARM64 |
| Virtualization | UTM |
| Logical CPUs | 4 |
| CAN interface | SocketCAN vcan0 |
| Queue capacity | 4,096 records |
| Generator seed | 12345 |
| CAN ID | 0x123 |
| Payload length | 8 bytes |
| Payload pattern | Counter |
| Warmup duration | 2 seconds |
| Measurement duration | 10 seconds |
| Cooldown duration | 1 second |
| Paired trials per workload | 10 |
| Total capture runs | 80 |

The harness records additional environment information in `system_info.json`, including the kernel version, Python version, benchmark configuration and Git revision.

## Workloads

The experiment uses three controlled traffic rates and one unthrottled workload.

| Workload | Target rate | Purpose |
|---|---:|---|
| Low | 100 FPS | Observe behavior with long intervals between frames |
| Medium | 1,000 FPS | Compare performance under sustained traffic |
| High | 5,000 FPS | Evaluate increased processing demand |
| Unthrottled | Maximum achievable | Investigate saturation and frame loss |

The controlled workloads evaluate how the implementations behave when the generator follows a requested transmission schedule.

The unthrottled workload removes transmission pacing and allows the generator to send frames as quickly as the system permits.

These workloads exercise the Linux software stack. The higher rates are possible because the experiment uses virtual CAN.

## Experimental procedure

Each paired trial runs both capture implementations under the same requested workload.

The execution order alternates between trials.

| Trial | First implementation | Second implementation |
|---|---|---|
| 1 | Mutex | Ring buffer |
| 2 | Ring buffer | Mutex |
| 3 | Mutex | Ring buffer |
| 4 | Ring buffer | Mutex |

This pattern continues through all ten paired trials.

Alternating the order helps reduce bias from running one implementation first throughout the experiment.

### Individual run sequence

```mermaid
flowchart TD
    A["Generate warmup traffic"]
    B["Start capture process"]
    C["Wait 500 ms"]
    D["Run measured traffic generator"]
    E["Wait 300 ms"]
    F["Request graceful shutdown"]
    G["Drain queue and export metrics"]
    H["Validate results"]
    I["Cooldown"]

    A --> B --> C --> D --> E
    E --> F --> G --> H --> I
```

The warmup generator runs before the measured capture process starts.

Once capture begins, the harness waits 500 ms before starting the measured generator. After traffic generation finishes, it waits another 300 ms before requesting capture shutdown.

These delays give the capture program time to initialize and process outstanding traffic.

The capture process measures elapsed time independently of the generator. Its elapsed time includes startup waiting, the traffic generation period and shutdown processing.

This distinction matters when comparing generator throughput with capture throughput.

## Workload fairness

Both implementations use the same requested traffic configuration, payload pattern, queue capacity and instrumentation.

The generator uses absolute deadlines based on `CLOCK_MONOTONIC` for paced workloads. This reduces accumulated timing drift from repeatedly sleeping for relative intervals.

The harness also records the actual generator output for every run.

* Frames successfully transmitted
* Achieved transmission rate
* Transmission errors
* Send buffer exhaustion events

I initially expected a fixed seed and identical generator arguments to produce equivalent workloads.

During saturation testing, the generator achieved different transmission rates depending on which capture implementation was running. Both processes competed for resources within the same virtual machine.

| Unthrottled workload | Mean generator throughput |
|---|---:|
| Mutex | 997,240 FPS |
| Ring buffer | 881,020 FPS |

The mutex runs received approximately 13.2% more offered traffic than the ring buffer runs.

This limits how confidently the saturation results can be attributed to the queue implementation alone. I therefore report the achieved generator rate alongside capture throughput and frame delivery.

## Metrics

### Capture throughput

Capture throughput measures the number of records successfully written per second of capture process elapsed time.

```text
Capture throughput = Written frames / Capture elapsed time
```

The capture measurement includes queue draining and the time surrounding the generator's execution.

### Generator throughput

Generator throughput measures how quickly the traffic generator successfully transmitted frames.

```text
Generator throughput = Successfully sent frames / Generator elapsed time
```

The generator and capture process use different measurement windows. Their throughput values should not be divided directly to calculate delivery.

### Frame delivery

Frame delivery measures the fraction of successfully transmitted frames that appear in the binary log.

```text
Delivery fraction = Written frames / Successfully sent frames
```

The harness computes this value independently for each run.

A delivery fraction of 1.0 indicates that the written and transmitted frame counts match.

This calculation assumes the benchmark generator is the only source of traffic on the interface. It is a count based measurement and does not independently verify every payload.

### Capture latency

Capture latency measures the interval between the producer timestamp and completion of the consumer's `fwrite()` call.

The capture programs report P50, P95, P99 and maximum latency.

Percentiles are estimated independently for each run using a histogram with one microsecond resolution.

The reported average P99 value is the mean of the individual trial P99 estimates. It differs from calculating a single percentile over all frames from every trial.

Frames that are dropped before reaching the consumer do not contribute latency samples. This makes it important to interpret latency alongside delivery and frame loss.

### Frame loss

CANBench separates two sources of frame loss.

| Metric | Description |
|---|---|
| Kernel drops | Frames discarded before the application could receive them |
| Queue drops | Received frames discarded because the application queue was full |

Observed kernel drops come from `SO_RXQ_OVFL` ancillary data.

The application also records the number of frames received, queued and written so that delivery through the capture process can be checked independently.

### CPU usage

The capture process records user CPU time, system CPU time and context switches.

CPU time per written frame is calculated using:

```text
CPU time per frame = Total CPU time in microseconds / Written frames
```

This provides a way to compare processing costs when the implementations achieve different capture rates.

### Memory usage

The capture programs collect resident memory measurements, peak RSS and page fault statistics.

Both queue implementations use fixed storage, which prevents queue memory consumption from growing with experiment duration.

### Additional telemetry

The capture applications also collect per ID frequency, interarrival jitter, estimated bus utilization and node inactivity events.

These measurements are useful for investigating traffic behavior and validating synthetic workloads.

## Statistical analysis

Each implementation is evaluated ten times at each workload.

The analysis script calculates the following descriptive statistics.

* Arithmetic mean
* Sample standard deviation
* Minimum and maximum
* Bootstrap 95% confidence interval

### Bootstrap confidence intervals

The analysis uses 5,000 bootstrap resamples to estimate confidence intervals for the mean.

Each resample is constructed by selecting trial measurements with replacement. The mean is calculated for every resample, and the resulting distribution is used to estimate the confidence interval.

The charts display trial means and bootstrap confidence intervals where available.

### Paired comparisons

Each ring buffer run is paired with the mutex run from the same workload and trial number.

For each metric, the analysis calculates:

```text
Paired difference = Ring buffer value - Mutex value
```

A positive difference indicates that the ring buffer recorded a larger value.

Whether that represents an improvement depends on the metric. Higher throughput is generally desirable, while lower latency and fewer dropped frames are preferable.

The analysis also calculates a percentage difference relative to the mutex mean whenever that mean is nonzero.

### Permutation testing

The analysis uses a two sided paired sign flip permutation test to evaluate differences between implementations.

With ten paired observations, there are 1,024 possible sign combinations.

The analysis evaluates every combination and compares the absolute mean difference against the observed result.

Several latency, throughput and delivery comparisons produced a p value of approximately 0.002.

These values are unadjusted for multiple comparisons. The small sample size and shared virtualized environment should also be considered when interpreting them.

Statistical significance does not establish that the queue implementation caused the entire observed difference.

## Validation

The benchmark harness performs several checks before accepting a run.

* Capture and generator processes complete successfully.
* Required output files are present.
* Generator statistics are available.
* Capture counters are internally consistent.
* Written frame counts do not exceed successfully transmitted frame counts.
* Available disk space remains within configured limits.

The harness also limits temporary binary log size to prevent an unthrottled experiment from exhausting available storage.

## Generated artifacts

| File | Contents |
|---|---|
| `runs.csv` | Individual experimental measurements |
| `system_info.json` | Environment and execution configuration |
| `stat_summary.csv` | Descriptive statistics and confidence intervals |
| `paired_comparison.csv` | Paired differences and permutation test results |
| `charts/` | Performance visualizations |
| `report.md` | Generated benchmark report |

## Limitations

The experiment was conducted on a single ARM64 virtual machine. Performance may differ on native Linux hardware, other CPU architectures or systems with different scheduling policies.

Virtual CAN removes many of the constraints associated with physical CAN networks, including arbitration, propagation delay and physical bitrate limits.

The unthrottled configurations also experienced different achieved generator rates. These runs are useful for evaluating overall system behavior under saturation, but additional workload matching would improve the comparison between queue implementations.

Ten paired trials provide a starting point for estimating variability. More trials across multiple systems would provide stronger evidence about how consistently the results generalize.

## Reproducing the experiment

After following the installation instructions in the [README](../README.md), run the following command from the repository root.

```bash
./run_benchmarks.sh \
    --seconds 10 \
    --trials 10 \
    --loads low medium high unthrottled \
    --warmup 2 \
    --cooldown 1
```

Ensure that `vcan0` is active and that no unrelated applications are transmitting frames on the interface.

The pipeline writes its outputs to `results/controlled/`. Preserve any existing experiment before running the command again.

Exact results will vary with available CPU resources, kernel configuration, storage performance and scheduling behavior.