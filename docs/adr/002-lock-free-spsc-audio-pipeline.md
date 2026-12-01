# ADR 002: Lock-Free SPSC Audio Pipeline

- **Status:** Accepted
- **Date:** 2026-12-01

## Context

The audio callback has a strict real-time deadline. Waiting for disk or UI work can cause
underruns, while callback-side allocation, file access, JNI, or mutex contention has
unbounded latency. Recording, playback, control, and presentation therefore need explicit
ownership and bounded communication between threads.

The current portable DSP layer provides `dsp::SpscRingBuffer<T>`, a fixed-capacity
single-producer/single-consumer queue whose storage is prepared at construction. Each
queue has one producer and one consumer, matching the audio-to-disk and disk-to-audio
handoff patterns. Lock-free atomics publish indices without requiring a mutex.

## Decision

Separate work across Audio, Disk I/O, and UI/control threads. Pass fixed-size audio blocks
through preallocated `dsp::SpscRingBuffer` instances and communicate small state/counters
through appropriate atomics or queues. The audio callback performs only bounded processing
and non-blocking queue operations; it never allocates, takes a mutex, accesses files, makes
system calls, calls JNI, or waits for another thread. Full/empty queues are handled without
blocking, with overruns/underruns reported out of band.

Each SPSC queue must have exactly one producer and one consumer. Allocate and configure
queues before stream start; stop both sides before resetting or destroying queue state.

## Consequences

- Disk I/O and UI stalls cannot directly block the audio callback.
- Queue capacity and overflow/underflow policy must be explicit and tested.
- Ownership rules prohibit casually adding a second producer or consumer.
- Atomic lock-free properties must be valid on each supported target ABI.
- Thread handoff and shutdown ordering become part of engine lifecycle correctness.
- TSan and stress tests can validate concurrent queue use on Linux.
