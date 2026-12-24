# CANBench

A Linux CAN telemetry and benchmarking platform built in C using SocketCAN, POSIX threads and C11 atomics.

I built CANBench to answer a question I had while working with CAN telemetry. What happens when a system receives CAN frames faster than it can process and store them? More specifically, how much does the choice of queue implementation affect performance?

To investigate this, I built a traffic generator, two concurrent capture implementations, a binary logging and replay system, and an automated benchmarking pipeline.

The project compares a mutex and condition variable queue against a lock-free single producer, single consumer (SPSC) ring buffer under several traffic loads.

## Results

I collected 80 runs across four traffic loads on an Ubuntu ARM64 virtual machine using SocketCAN's virtual CAN interface.

Both implementations captured every frame at the three controlled traffic rates. The differences became more interesting when I removed the generator's rate limit.

### Capture throughput and delivery

| Metric | Mutex | Ring buffer |
|---|---:|---:|
| Generator throughput | 997,240 FPS | 881,020 FPS |
| Capture throughput | 671,069 FPS | 807,218 FPS |
| Frame delivery | 73.50% | 99.94% |
| Average kernel drops per run | 2,652,153 | 5,042 |
| P99 latency | 72.2 µs | 193.1 µs |

Under unthrottled traffic, the ring buffer recorded 20.3% higher capture throughput and substantially fewer dropped frames.

There is an important caveat here. The generator produced approximately 13.2% more traffic during the mutex runs. These results describe how each configuration behaved under saturation. The difference in offered traffic makes it difficult to isolate the effect of the queue implementation alone.

![Capture throughput comparison](results/published/charts/throughput.png)

### Latency

I measured latency from the point where the producer timestamps a received frame to when the consumer finishes writing the record through `fwrite()`.

| Traffic load | Mutex P99 | Ring buffer P99 |
|---|---:|---:|
| 100 FPS | 1,151.8 µs | 204.5 µs |
| 1,000 FPS | 78.6 µs | 172.7 µs |
| 5,000 FPS | 78.1 µs | 211.6 µs |
| Unthrottled | 72.2 µs | 193.1 µs |

These values are averages of the P99 latency estimates from individual runs.

The ring buffer performed better at 100 FPS, while the mutex implementation consistently recorded lower P99 latency at 1,000 and 5,000 FPS.

One thing I found interesting was that the mutex implementation continued to report low latency under saturation despite dropping a significant number of frames. The latency measurements only include frames that successfully reached the logging stage. Looking at latency alone would have given me an incomplete picture of how the system was performing.

![P99 latency comparison](results/published/charts/latency_p99.png)

### Frame delivery and loss

One of the first things I checked when frames started disappearing was whether the application queue was filling up.

In several tests, the queue still had available space. The kernel was dropping frames before the producer could receive them.

I added support for `SO_RXQ_OVFL` to track socket receive buffer overflows separately from application queue drops. This made it possible to identify where frame loss was occurring.

![Frame delivery by workload](results/published/charts/delivery.png)

The complete [benchmark report](results/published/report.md) includes the experimental configuration, statistical analysis, additional charts and limitations.

## How it works

CANBench uses SocketCAN to send and receive CAN frames through the Linux networking stack. The capture applications separate frame reception from file I/O so that both operations can run concurrently.

```mermaid
flowchart TD
    A["Seeded traffic generator"] --> B["SocketCAN / vcan0"]
    B --> C["Kernel receive buffer"]
    C --> D["Producer thread"]
    D --> E{"Queue implementation"}
    E --> F["Mutex and condition variable"]
    E --> G["Atomic SPSC ring buffer"]
    F --> H["Consumer thread"]
    G --> H
    H --> I["Binary log"]
    I --> J["Log reader"]
    I --> K["Replay"]
    K --> B
    D --> L["Performance metrics"]
    H --> L
    L --> M["Benchmark reports and charts"]
```

### Capture implementations

The project includes three capture programs.

| Program | Description |
|---|---|
| `capture` | Basic single threaded capture and binary logging |
| `capture_mutex` | Concurrent capture using a pthread mutex and condition variable |
| `capture_ringbuff` | Concurrent capture using an atomic SPSC ring buffer |

The two concurrent implementations use the same record format, queue capacity and performance instrumentation.

**Mutex queue**

The producer and consumer share a queue protected by a mutex. When the queue is empty, the consumer waits on a condition variable until the producer signals that a record is available.

**SPSC ring buffer**

The producer and consumer communicate through a circular array with atomic head and tail indices. Each thread owns one index and uses acquire and release ordering to make records visible to the other thread.

The consumer briefly sleeps when the ring is empty to reduce CPU usage.

Both queues hold 4,096 records and support draining pending records during graceful shutdown.

### Traffic generation

The traffic generator supports up to 32 independently configured CAN IDs. Each ID has its own transmission rate, payload length and payload pattern.

Supported features include:

* Fixed, incrementing, alternating and random payloads
* Deterministic random seeds
* Absolute transmission deadlines using `CLOCK_MONOTONIC`
* Configurable timing jitter
* Simulated periods of node inactivity
* Frame count and duration limits
* Unthrottled traffic generation
* Transmission and socket error statistics

Using a fixed seed makes it possible to reproduce payload sequences across experiments.

### Performance instrumentation

Both concurrent capture implementations collect the following metrics.

| Category | Measurements |
|---|---|
| Latency | P50, P95, P99 and maximum latency |
| Throughput | Frames per second and MiB per second |
| Frame loss | Kernel socket drops and queue capacity drops |
| CPU | User time, system time and CPU time per frame |
| Scheduling | Voluntary and involuntary context switches |
| Memory | Peak RSS and page faults |
| CAN telemetry | Per ID frequency, jitter and estimated bus utilization |
| Node monitoring | Inactivity and recovery events |

The capture programs export measurements as CSV files and support JSON summaries for automated analysis.

## Getting started

CANBench runs on Linux and can be tested without physical CAN hardware.

### 1. Install dependencies

On Ubuntu or Debian:

```bash
sudo apt update

sudo apt install build-essential git can-utils \
    iproute2 python3 python3-venv python3-pip
```

### 2. Clone and build

```bash
git clone https://github.com/aaryapatnaik/CANBench.git
cd CANBench

make -j4
```

Compiled executables are placed in `bin/`.

To remove generated binaries and dependency files:

```bash
make clean
```

### 3. Configure virtual CAN

```bash
sudo modprobe vcan

ip link show vcan0 >/dev/null 2>&1 || \
    sudo ip link add dev vcan0 type vcan

sudo ip link set vcan0 up

ip link show vcan0
```

The interface should now be available for sending and receiving CAN frames.

### 4. Capture your first frames

Open a terminal in the repository directory and start the mutex capture application.

```bash
./bin/capture_mutex -i vcan0 -o demo.bin
```

In a second terminal, generate 1,000 frames at 100 FPS.

```bash
./bin/traffic_gen \
    --interface vcan0 \
    --seed 12345 \
    --count 1000 \
    0x123:100:8:counter
```

Once the generator finishes, press `Ctrl+C` in the capture terminal.

The capture application will drain its queue, close the binary log and print a performance summary.

### 5. Inspect the captured data

```bash
./bin/read_log --input demo.bin | head -20
```

Example output:

```text
Sequence: 0 Timestamp: 90961487578623 ns ID: 0x123 DLC: 4
DATA: DE AD BE EF

Sequence: 1 Timestamp: 90961490716206 ns ID: 0x456 DLC: 8
DATA: 11 22 33 44 55 66 77 88
Delta: 3137583 ns
```

This example comes from a separate capture using manually transmitted CAN frames.

### 6. Replay a capture

Start a CAN monitor in another terminal.

```bash
candump vcan0
```

Replay the recorded frames at their original requested timing.

```bash
./bin/replay --input demo.bin --speed 1
```

Replay at twice the original speed.

```bash
./bin/replay --input demo.bin --speed 2
```

The replay application calculates delays from consecutive timestamps in the binary log. Actual transmission timing depends on Linux scheduling and system load.

## Additional usage examples

### Generate traffic from multiple nodes

```bash
./bin/traffic_gen \
    --seed 12345 \
    --duration 10 \
    0x123:100:8:counter \
    0x456:50:4:random \
    0x789:20:8:alternate
```

Each node follows the format `ID:RATE:DLC:PATTERN`.

### Simulate a silent node

```bash
./bin/traffic_gen \
    --duration 10 \
    --silent 0x123:2000:3000 \
    0x123:100:8:counter
```

Node `0x123` stops transmitting two seconds into the experiment and resumes three seconds later.

### Introduce timing jitter

```bash
./bin/traffic_gen \
    --seed 12345 \
    --duration 10 \
    --jitter-us 100 \
    0x123:100:8:random
```

### Export capture metrics

```bash
mkdir -p demo_results

CANBENCH_SUMMARY_JSON=demo_results/summary.json \
./bin/capture_ringbuff \
    vcan0 \
    demo_results/capture.bin \
    demo_results/latency.csv \
    demo_results/throughput.csv \
    demo_results/jitter.csv \
    demo_results/memory.csv \
    demo_results/can_stats.csv \
    demo_results/dead_nodes.csv
```

The mutex capture program accepts the same arguments.

All six executables support `--help`.

## Binary log format

Each captured frame is stored as a fixed size binary record.

```c
typedef struct {
    uint64_t timestamp_ns;
    uint32_t can_id;
    uint32_t sequence;
    uint8_t dlc;
    uint8_t data[8];
} LogRecord;
```

| Field | Size | Description |
|---|---:|---|
| `timestamp_ns` | 8 bytes | Monotonic receive timestamp |
| `can_id` | 4 bytes | SocketCAN identifier and flags |
| `sequence` | 4 bytes | Capture sequence number |
| `dlc` | 1 byte | Payload length |
| `data` | 8 bytes | CAN payload |

The fields occupy 25 bytes. Structure alignment brings the total record size to 32 bytes on the tested ARM64 system.

I chose binary logging to avoid formatting each frame as text during concurrent capture.

The current format uses native byte order and compiler alignment. Reading logs across systems with different layouts may require conversion. Replay should only be used with trusted, valid capture files.

## Running the benchmarks

The benchmarking pipeline uses Python and Bash to automate workload generation, capture, statistical analysis, chart generation and reporting.

### Install Python dependencies

```bash
python3 -m venv .venv
source .venv/bin/activate

python3 -m pip install -r requirements.txt
```

### Run the full experiment

Make sure `vcan0` is active and no other applications are generating traffic on it.

```bash
./run_benchmarks.sh \
    --seconds 10 \
    --trials 10 \
    --loads low medium high unthrottled \
    --warmup 2 \
    --cooldown 1
```

The full experiment consists of 80 individual runs.

| Workload | Target rate | Trials per implementation |
|---|---:|---:|
| Low | 100 FPS | 10 |
| Medium | 1,000 FPS | 10 |
| High | 5,000 FPS | 10 |
| Unthrottled | Maximum achievable rate | 10 |

The pipeline runs four stages.

| Script | Purpose |
|---|---|
| `benchmark.py` | Runs experiments and collects measurements |
| `analyze_stats.py` | Computes summary statistics and paired comparisons |
| `generate_charts.py` | Generates nine performance charts |
| `generate_report.py` | Produces the Markdown benchmark report |

Results are written to `results/controlled/`.

The original 80 run experiment is preserved in [results/published/](results/published/). Running a new benchmark leaves the published dataset unchanged.

### Experimental methodology

Each workload uses a fixed generator seed of `12345`. The execution order alternates between implementations across paired trials to reduce ordering bias.

The harness records the actual number of frames transmitted by the generator alongside the number written by each capture application.

Frame delivery is calculated as:

```text
Delivery fraction = frames written / frames successfully sent
```

The analysis includes:

* Mean, standard deviation, minimum and maximum
* Bootstrap 95% confidence intervals
* Paired differences between implementations
* Percentage differences
* Two sided paired permutation tests

The experiment also records system information, benchmark configuration and Git revision information to help reproduce the results.

## Experimental environment

| Component | Configuration |
|---|---|
| Operating system | Ubuntu Linux |
| Architecture | ARM64 |
| Environment | UTM virtual machine |
| CAN interface | SocketCAN `vcan0` |
| Implementation language | C |
| Synchronization | POSIX threads and C11 atomics |
| Benchmark automation | Python 3.14 and Bash |
| Visualization | Matplotlib |
| Queue capacity | 4,096 records |
| Total benchmark runs | 80 |

## Limitations

The results reflect the behavior of these implementations on one virtualized Linux system.

* Virtual CAN does not reproduce physical bus arbitration, electrical errors or hardware transmission limits.
* Virtual machine scheduling can introduce additional latency and timing variability.
* The unthrottled workloads produced different generator rates between implementations.
* The ring buffer's polling and sleep strategy affects both CPU usage and latency.
* Latency measurements exclude dropped frames and the time spent waiting in the kernel before reception.
* A successful `fwrite()` does not guarantee that data has reached persistent storage.
* Bus utilization is an estimate based on the configured bitrate.
* Statistical significance values are unadjusted for multiple comparisons.

## What I learned

Going into this project, I expected the lock-free ring buffer to perform better across most workloads. The results were more dependent on traffic rate and consumer scheduling than I originally expected.

At higher controlled traffic rates, the mutex implementation achieved lower tail latency. Under saturation, the ring buffer was able to preserve a much larger fraction of the generated traffic.

I also underestimated how much the operating system would influence the results. Tracking kernel receive buffer overflows turned out to be just as useful as measuring the performance of the queue itself.

Another important lesson was that using the same random seed does not guarantee that two experiments receive the same amount of traffic. Measuring the generator's actual output changed how I interpreted the saturation results.

If I were to extend this work, I would start by testing on physical CAN hardware, comparing additional consumer waiting strategies and running matched overload experiments with independently controlled traffic rates.

## Repository structure

| Path | Contents |
|---|---|
| `src/` | Capture, replay, traffic generation and log inspection tools |
| `include/` | Performance instrumentation and telemetry headers |
| `scripts/` | Benchmark automation and statistical analysis |
| `results/` | Experimental results, charts and reports |
| `bin/` | Locally compiled executables |
| `Makefile` | Build configuration |
| `run_benchmarks.sh` | Benchmark pipeline entry point |
## Documentation

* [System architecture](docs/architecture.md) explains the capture pipeline, queue implementations and memory ordering.
* [Benchmark methodology](docs/methodology.md) describes the experimental setup, workload controls and statistical analysis.
* [Published dataset](results/published/) contains the original measurements, system configuration and generated charts.
* [Benchmark report](results/published/report.md) presents the complete experimental findings.

## License

CANBench is released under the [MIT License](LICENSE).
