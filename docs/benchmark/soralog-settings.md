[//]: # (
Copyright Soramitsu Co., 2021-2023
Copyright Quadrivium Co., 2023
All Rights Reserved
SPDX-License-Identifier: Apache-2.0
)

# soralog: how performance depends on settings and load

What the settings of the file sink and the shape of the load do to the cost
of logging and to how soon events reach the file, measured one factor at a
time around the defaults. The full tables are in the generated reports for
[Apple M4 Max](results/apple-m4-max-macos-27.2/soralog-settings/report.md)
and
[AMD Ryzen 7 5800H](results/amd-ryzen-7-5800h-linux-mint-22.3/soralog-settings/report.md);
this page explains them and draws the conclusions. The method and the
meaning of the columns are in the [benchmark docs](README.md).

## Measurements and assumptions — measured 2026-11-30

- soralog 0.5.0, Release build, the same runs as described in
  [Results](README.md#results) of the benchmark docs.
- Apple M4 Max (12 performance + 4 efficiency cores), 48 GB, macOS 27.2.1,
  APFS on the internal SSD, Homebrew clang 23. The queue of a sink has a
  ring per writer thread there (64-bit ARM).
- AMD Ryzen 7 5800H (8 cores, 16 threads), 15 GB, Linux Mint 22.3, ext4 on
  an NVMe SSD, g++ 13. The queue is one ring shared by all writers.
- Suite `soralog-settings` of `benchmark/compare/run_compare.py`, 3 repeats
  per point; throughput and CPU as the median of the repeats, latencies as
  percentiles over all events of all repeats.
- Defaults, kept for everything not varied: queue of 2048 events, message
  limit 1024 B, write buffer 4 MB, latency 1000 ms, 64-byte messages
  (112-byte lines), logging through `Logger`.
- Every run verified the file: all events present, once, in order.
- On the Apple M4 Max other applications were open (load average up to 4.7);
  throughput of 2 and more writers varies there between repeats by up to
  ~50%, see the min–max column of the report before trusting a difference
  smaller than that. The Ryzen was otherwise idle and its repeats mostly
  agree within 5%.

## How the sink works, and the formula that follows

A logging call formats the message into a slot of the queue and returns.
A worker thread wakes up and formats the queued events into the write
buffer; with a nonzero latency another thread of the sink writes the buffer
into the file. It wakes up for the first of three reasons: the
latency timer expires; the queue is about 80% full; events come at 200,000
a second or more, and then it lets them gather for about 100 µs before each
write (see [what the numbers depend on](README.md#what-the-numbers-depend-on)).
Below that rate, with a steady rate λ, the queue fills to 80% in
`0.8 × capacity / λ`, so the worker writes every

    T = min(latency, 0.8 × capacity / λ)

and an event waits for the next write: delivery is spread over 0…T, its
median about T/2, its p99 about T. The measurements agree (delivery on
M4 / Ryzen):

| Queue | Latency | Rate | T by the formula | Delivery p50 | Delivery p99 |
|---:|---:|---:|---:|---:|---:|
| 512 | 1000 ms | 100,000/s | 4.1 ms | 2.2 / 2.4 ms | 4.2 / 4.7 ms |
| 2048 | 1000 ms | 100,000/s | 16.4 ms | 8.4 / 8.9 ms | 16.8 / 17.8 ms |
| 8192 | 100 ms | 100,000/s | 65.5 ms | 33.6 / 33.6 ms | 67.0 / 67.1 ms |
| 2048 | 1000 ms | 10,000/s | 164 ms | 84 / 84 ms | 167 / 168 ms |
| 2048 | 10 ms | 100,000/s | 10 ms | 6.3 / 5.5 ms | 12.6 / 10.5 ms |
| 2048 | 1 ms | 100,000/s | 1 ms | 0.69 / 0.62 ms | 1.3 / 1.2 ms |

With a ring per writer thread the fill of the queue is estimated from the
ring of the writer times the number of rings, so the formula holds for the
total rate: 100,000 events/s from 4 writers deliver like those from one.

When the latency is the bound (the last two rows) the real period is
longer than the setting: about 1.05–1.25× at 10 ms and 1.2–1.3× at 1 ms.
Treat the latency as "about", not as a hard bound, when it is small.

So under a load below 200,000 events/s the latency setting matters only
while `λ × latency < 0.8 × capacity`; above that, the queue size decides how
fresh the file is. From 200,000 events/s on, neither does: the worker
writes about every 100 µs.

## Factor by factor

### Number of writers

| Writers | 1 | 2 | 4 | 8 | 12 |
|---|---:|---:|---:|---:|---:|
| M4: saturation, events/s | 16.7 M | 32.1 M (20.9–32.3 M) | 33.0 M | 24.5 M | 20.3 M |
| M4: `push` p99.9 at saturation | 0.13 µs | 0.17 µs | 2.6 µs | 10 µs | 32 µs |
| M4: `push` p99 at 500,000/s in total | 0.09 µs | 0.13 µs | 0.26 µs | 0.30 µs | 0.43 µs |
| Ryzen: saturation, events/s | 9.4 M | 13.4 M | 14.3 M | 8.8 M | 6.7 M |
| Ryzen: `push` p99.9 at saturation | 0.22 µs | 0.38 µs | 0.80 µs | 5.6 µs | 20 µs |
| Ryzen: `push` p99 at 500,000/s in total | 0.12 µs | 0.15 µs | 0.15 µs | 0.23 µs | 0.22 µs |

With one writer its own formatting is the limit: the threads of the sink
take 60% of a core on M4. With more writers the sink writing the file
becomes the limit. On M4, where each writer has its own ring, four writers
write about twice as much as one (two writers vary most between repeats,
20.9–32.3 M), and from eight on the total falls; 12 writers and the sink
outnumber the 12 performance cores. On the
Ryzen, with one ring for all, the total grows by half up to four writers
and falls below that of one writer from eight on, when the writers and the
sink outnumber its 8 cores. The same total rate split among more writers
costs little on both: the contention hurts only at saturation.

### Latency

At 100,000 events/s the latency changes how fresh the file is and little
else: `push` p99.9 of one writer stays at 0.09–0.30 µs on M4 and
0.18–0.23 µs on the Ryzen for 1…1000 ms; the sink takes 0.4–2% of a core
on M4 and 1.4–4% on the Ryzen, the most at 1 ms; saturation throughput of
one writer is the same for every latency from 1 to 1000 ms (16.4–16.7 M
and 9.2–9.6 M events/s). **A short latency is cheap**: 10 ms keeps delivery
p99 at 10–13 ms at almost no cost; 1 ms gives 1.2–1.3 ms for 2–4% of
a core.

#### Latency 0: synchronous mode

Every logging call writes its event to the file (into the OS) before it
returns; there is no worker.

| | M4, 1000 ms | M4, 0 | Ryzen, 1000 ms | Ryzen, 0 |
|---|---:|---:|---:|---:|
| saturation, 1 writer | 16.7 M/s | 637 k/s | 9.6 M/s | 739 k/s |
| saturation, 4 writers | 32.0 M/s | 486 k/s | 14.4 M/s | 1.26 M/s |
| `push` p50 at 100,000/s, 1 writer | 0.04 µs | 1.5 µs | 0.07 µs | 1.3 µs |
| `push` p99.9 at 100,000/s, 1 writer | 0.30 µs | 7.9 µs | 0.18 µs | 6.4 µs |
| delivery p99 at 100,000/s | 16.8 ms | 0.13 ms | 17.8 ms | 0.16 ms |

The reader resolves 0.1 ms. Synchronous mode costs 13–26× in throughput
with one writer and 11–66× with four, and a system call in every logging
call. Use it when an event must be in the file before the code goes on
(right before a crash-prone operation, for instance); a latency of 1 ms
gets within ~1.3 ms of that at asynchronous cost.

### Queue capacity

| Capacity | 256 | 1024 | 2048 | 8192 | 32768 |
|---|---:|---:|---:|---:|---:|
| memory of a ring (limit 1024 B, slot 1152 B) | 288 KiB | 1.1 MiB | 2.25 MiB | 9 MiB | 36 MiB |
| M4: saturation, 1 writer | 13.0 M | 15.7 M | 16.6 M | 17.4 M | 17.4 M |
| M4: saturation, 4 writers | 30.2 M | 36.0 M | 35.5 M | 30.0 M | 21.9 M |
| Ryzen: saturation, 1 writer | 9.3 M | 9.5 M | 9.6 M | 9.6 M | 9.4 M |
| Ryzen: saturation, 4 writers | 14.0 M | 14.5 M | 14.5 M | 14.7 M | 12.8 M |
| M4: at 1 M/s, 4 writers: delivery p99 | 0.43 ms | 0.44 ms | 0.48 ms | 0.62 ms | 5.0 ms |
| Ryzen: at 1 M/s, 4 writers: delivery p99 | 0.31 ms | 0.31 ms | 0.31 ms | 0.31 ms | 2.2 ms |

With a small queue the worker wakes too often, and on M4 one writer loses
a fifth of its throughput at 256 events; on the Ryzen the queue size hardly
matters below 32768. A large queue costs memory, and on M4 each of four
writers has a ring of its own: with 32768 events they take 144 MiB, and
the throughput falls to 22 M. At a high steady rate the worker writes about
every 100 µs whatever the capacity: at 1 M events/s the sink takes 12% of
a core on M4 and 19% on the Ryzen for every capacity, and delivery stays
within a millisecond up to 8192 events. With 32768 its p99 grows to 2–5 ms,
the maximum to 27 ms; the cause is not established. 2048–8192 is the sweet
spot.

### Message length limit

With 64-byte messages, raising the limit from 128 B to 4096 B does not
change single-writer throughput (16.3–17.0 M/s on M4, 9.4–9.7 M/s on the
Ryzen) and lowers that of 4 writers on M4 by about a tenth (from 33 M to
30 M/s), not at all on the Ryzen; a ring grows from 512 KiB to 8.25 MiB.
Set the limit to what the messages need; longer ones are cut.

### Write buffer

With a nonzero latency the buffer is split in two halves: the worker fills
one while another thread of the sink writes the other out.

| Buffer | 16 KiB | 64 KiB | 256 KiB | 1 MiB | 4 MiB | 16 MiB |
|---|---:|---:|---:|---:|---:|---:|
| M4: saturation, 1 writer | 4.8 M | 15.5 M | 16.2 M | 16.6 M | 16.4 M | 16.7 M |
| M4: saturation, 4 writers | 4.9 M | 20.8 M | 28.4 M | 28.9 M | 30.7 M | 34.8 M |
| Ryzen: saturation, 1 writer | 4.4 M | 9.6 M | 9.6 M | 9.6 M | 9.5 M | 9.5 M |
| Ryzen: saturation, 4 writers | 4.2 M | 9.6 M | 12.8 M | 14.1 M | 14.4 M | 13.9 M |

A small buffer means more write calls: 16 KiB cuts throughput to a half
or less. One writer needs 64 KiB; several writers need 1–4 MiB, and on M4
16 MiB added another tenth. The default 4 MB is right for most uses.

### Message size

| Message | 36 B | 64 B | 256 B | 1000 B |
|---|---:|---:|---:|---:|
| M4: saturation, 1 writer | 16.5 M | 16.6 M | 15.7 M | 8.9 M (8.5–9.1 M) |
| M4: bytes to the file | 1.4 GB/s | 1.9 GB/s | 4.8 GB/s | 9.4 GB/s |
| Ryzen: saturation, 1 writer | 9.5 M | 9.7 M | 5.4 M | 1.7 M |
| Ryzen: bytes to the file | 0.8 GB/s | 1.1 GB/s | 1.7 GB/s | 1.7 GB/s |

On M4 the cost per event is nearly flat up to a few hundred bytes; with
long messages the worker writes over 9 GB/s, and throughput varies a lot
between runs (see Pitfalls in the benchmark docs). On the Ryzen writing
the file into the page cache is the limit from 256-byte messages on, at
about 1.7 GB/s for one writer and for four alike.

### Rate and bursts

With 4 writers the sink keeps up with 10 M events/s on both machines, below
their saturation: `push` p99.9 0.30 µs on M4 and 0.41 µs on the Ryzen,
delivery p99 1.0 and 2.1 ms, the threads of the sink taking 57% and 112% of
a core. Past saturation writers fall behind the schedule and the response
time grows without bound: the closed-loop saturation is the ceiling for a
steady rate. In one run at 1 M events/s on M4 a call stalled for 14 ms and
0.1% of the events were late by 10 ms or more, up to 17 ms; the same load in
the comparison suite had no such stall.

Bursts of 256 events behave like a steady rate: the queue fills up, and
delivery p99 is 16–17 ms. From 2048 events per burst on, delivery p99 is
0.9–1.4 ms on both machines (5.5 ms on the Ryzen with 16384), most likely
because a burst comes faster than 200,000 events a second and the worker
writes every ~100 µs while it lasts; with 1024 the machines differ: 1.2 ms
on M4, 11 ms on the Ryzen. The rare maximum reached 25 ms on M4 and 41 ms
on the Ryzen.

The response time in the burst scenario (p99.9 of 1.1–6.5 ms on M4,
0.4–3.3 ms on the Ryzen) has two sources. On M4 it is mostly the lateness
of the load generator itself waking up for the burst: it jumps by about
5 ms from bursts of 1024 on, while `push` max stays far below it. The
generator sleeps through long gaps between events, and the OS wakes it
late; this affects the response columns of sparse schedules only. On the
Ryzen it grows with the size of the burst, as a writer logs the burst call
after call.

## Recommendations

| Situation | Settings |
|---|---|
| general use | defaults; consider a latency of 10–100 ms, it costs nothing measurable |
| the file must follow closely (tail -f, a crash may come) | latency 1–10 ms |
| an event must be in the file when the call returns | latency 0, expect 0.5–1.3 M events/s and µs-scale calls |
| high steady rate | defaults: from 200,000 events/s on the worker writes every ~100 µs whatever the capacity; keep the capacity at 8192 or below |
| memory is tight | capacity 1024–2048, message limit to fit the messages; on 64-bit ARM count a ring per writer thread, up to 16 |
| several writers at saturation | a write buffer of 1–4 MiB, as by default |
| many writer threads | expect the total throughput to fall at saturation from 8 writers on; well below it, more writers cost little |
