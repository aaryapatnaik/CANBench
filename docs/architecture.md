# System Architecture

## Design goals

The main goal of CANBench is to capture incoming CAN traffic while keeping track of how much time and computing power the capture process consumes.

I started with a single threaded implementation that received a frame, recorded its timestamp and wrote it to a binary file before receiving the next frame.

This worked well at lower traffic rates, but it meant that every file operation could delay the next socket read. I wanted to investigate what would happen if frame reception and logging could progress independently.

This led to two concurrent implementations that share the same general architecture but use different synchronization mechanisms.

## Data flow

```mermaid
flowchart TD
    A["Traffic generator"] --> B["SocketCAN"]
    B --> C["Kernel receive buffer"]
    C --> D["Producer thread"]
    D --> E["Timestamp and telemetry"]
    E --> F["Bounded queue"]
    F --> G["Consumer thread"]
    G --> H["Binary log"]
    G --> I["Latency histogram"]
    D --> J["Frame and drop counters"]
    I --> K["Performance summary"]
    J --> K
```

The producer receives frames from SocketCAN, timestamps them and collects per ID statistics. It then attempts to insert each record into a bounded queue.

The consumer removes records from the queue and writes them to the binary log. It also measures the time between the producer's timestamp and the completion of each successful write.

Separating these responsibilities allows the producer to continue receiving frames while the consumer handles file operations.

## Queue capacity

Both concurrent implementations use a queue capacity of 4,096 records.

Each record occupies 32 bytes on the tested ARM64 system, bringing the record storage requirement to 128 KiB per queue.

A fixed capacity makes memory consumption predictable and avoids allocating memory for each incoming frame. It also gives both implementations the same amount of buffering during the comparison.

The amount of time the queue can absorb incoming traffic depends on the arrival rate.

| Arrival rate | Time to fill an empty queue |
|---|---:|
| 100 FPS | 40.96 seconds |
| 1,000 FPS | 4.096 seconds |
| 5,000 FPS | 819.2 ms |
| 100,000 FPS | 40.96 ms |
| 1,000,000 FPS | 4.096 ms |

These estimates assume the consumer stops removing records completely.

I used 4,096 as a practical starting point. Finding the optimal queue capacity would require a separate experiment that varies queue size while keeping the workload constant.

## Mutex and condition variable queue

The mutex implementation maintains a circular array with a head index, a tail index and a count of occupied entries.

The producer locks the mutex before inserting a record. If the queue has available space, it stores the record, advances the tail and signals the consumer through a condition variable.

The consumer waits on the condition variable whenever the queue is empty and the producer is still running.

```c
while (ctx->queue.count == 0 && !ctx->queue.finished) {
    pthread_cond_wait(
        &ctx->queue.not_empty,
        &ctx->queue.mutex
    );
}
```

The condition is checked in a loop because a thread can wake up without a record being available.

Once a record has been removed, the consumer releases the mutex before writing to the file. This keeps file I/O outside the critical section.

The advantage of this approach is that the consumer can sleep while waiting for work. The potential costs include lock contention, thread wakeups and scheduler overhead.

## SPSC ring buffer

The second implementation uses a single producer, single consumer ring buffer.

This design fits the application because exactly one thread inserts records and one thread removes them.

The producer owns the tail index, while the consumer owns the head index. Both indices are atomic.

| Index | Updated by | Read by |
|---|---|---|
| Head | Consumer | Producer and consumer |
| Tail | Producer | Producer and consumer |

The indices advance continuously, and the array position is calculated using the queue capacity.

```c
q->items[tail % CAPACITY] = *record;
```

The queue is empty when the head and tail are equal. It is full when the unsigned difference between the tail and head reaches the queue capacity.

This allows all 4,096 entries to be used.

### Memory ordering

One of the more important parts of implementing the ring buffer was making sure the consumer could never read a partially written record.

The producer first copies the record into the array and then publishes the updated tail using release ordering.

```c
q->items[tail % CAPACITY] = *record;

atomic_store_explicit(
    &q->tail,
    tail + 1,
    memory_order_release
);
```

The consumer reads the tail using acquire ordering.

```c
size_t tail = atomic_load_explicit(
    &q->tail,
    memory_order_acquire
);
```

When the consumer observes the published tail, it can safely access the record written before that publication.

The same principle applies in the opposite direction. The consumer publishes its updated head after copying a record, and the producer checks that head before reusing the slot.

Each thread can use relaxed ordering when reading the index it owns because it is the only thread that modifies that index.

This synchronization scheme depends on the single producer and single consumer assumption. Supporting multiple producers or consumers would require a different design.

### Waiting for incoming records

When the ring buffer is empty, the consumer requests a 100 µs sleep before checking again.

This avoids continuously spinning while waiting for traffic. It also introduces a tradeoff between CPU usage and the time it takes to notice newly available records.

The actual sleep duration depends on the operating system scheduler. This is particularly relevant when comparing latency measurements inside a virtual machine.

## Understanding frame loss

There are two main places where incoming frames can be lost before reaching the binary log.

### Kernel receive buffer

Linux temporarily stores incoming frames in the socket's receive buffer.

If the producer cannot retrieve frames quickly enough, the kernel can discard incoming traffic before it reaches the application.

Both concurrent implementations enable `SO_RXQ_OVFL` and use `recvmsg()` to retrieve overflow information through ancillary data.

The reported counter is cumulative, so the capture program calculates the difference between observations to track additional drops.

The final observed value can underestimate total loss if no subsequent frame arrives carrying an updated counter.

### Application queue

A frame can also be lost after the producer receives it.

If the application queue is full, the producer increments the queue drop counter and continues receiving traffic.

Tracking these counters separately helped me identify situations where the kernel was dropping frames even though the application queue still had available space.

## Timestamping and latency

CANBench uses `CLOCK_MONOTONIC` for capture timestamps and elapsed time measurements.

This avoids discontinuities caused by changes to the system's wall clock.

The producer records a timestamp after receiving a frame. The consumer records another timestamp after a successful `fwrite()`.

The difference between these timestamps represents the measured capture latency.

This measurement includes:

* Producer processing after timestamping
* Queue insertion and removal
* Time spent waiting in the queue
* Consumer scheduling delays
* Time spent inside the binary write operation

It excludes time spent waiting in the kernel before timestamping and any subsequent storage operations needed to make buffered data persistent.

### Latency histogram

The consumer records latency measurements using a fixed histogram containing 65,536 one microsecond buckets and an additional overflow bucket.

This allows percentile estimates to be calculated without storing every individual latency sample.

The histogram is owned by the consumer thread, so updating it requires no additional synchronization.

Reported percentiles represent histogram bucket upper bounds. Measurements at or above 65,536 µs are grouped into the overflow bucket.

## Graceful shutdown

Both concurrent capture programs handle `SIGINT` and `SIGTERM`.

The signal handler requests a stop. The producer then exits its receive loop and marks production as complete.

The consumer continues processing pending records until the queue is empty.

In the mutex implementation, the producer signals the condition variable so that a sleeping consumer can observe completion.

In the ring buffer implementation, the producer publishes an atomic completion flag. The consumer checks the queue again after observing this flag to avoid missing a final record.

After both threads finish, the application closes the binary log and exports its performance statistics.

For a successful capture, the following relationships should hold.

```text
Received = Queued + Queue full drops

Queued = Written
```

These checks help identify incomplete delivery within the application. Kernel drops are tracked separately because those frames never reached the producer.

## Source files

| File | Responsibility |
|---|---|
| `src/capture.c` | Basic capture implementation |
| `src/capture_mutex.c` | Mutex queue and concurrent capture |
| `src/capture_ringbuff.c` | Atomic SPSC queue and concurrent capture |
| `src/traffic_gen.c` | Synthetic traffic generation |
| `src/read_log.c` | Binary log inspection |
| `src/replay.c` | Timestamp based replay |
| `include/latency_hist.h` | Latency distribution |
| `include/throughput_interval.h` | Throughput measurements |
| `include/jitter_per_id.h` | Per ID timing variation |
| `include/cpu_usage.h` | CPU and scheduling statistics |
| `include/rss_sampler.h` | Memory sampling |
| `include/can_bus_stats.h` | CAN traffic statistics |
| `include/dead_node.h` | Node inactivity monitoring |
| `include/run_summary.h` | JSON summary generation |