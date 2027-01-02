# Continuous duplex DMA ownership contract (host reference v0.1)

This is an allocation-free, serialized event monitor, independent of the
one-shot PR1 transport and the calibration controller. It does **not** operate
DMA memory or an actual peripheral, control an amplifier, authorize PLAY,
construct a calibration measurement, or prove hardware mute.

## Required witnesses

A generation begins only after the external driver has established a stopped,
quiescent transport, initialized TX and muted output. The caller must allocate
strictly increasing nonzero run IDs for this monitor instance, and ensure
callbacks from an old transport cannot be tagged as new. Do not construct a new
monitor while old callbacks can arrive. A fault is latched until a new
generation is explicitly begun; never automatically restart after an error.

Epoch is a monotonic half-buffer completion number shared by RX and TX;
half = epoch mod 2. A DMA half has a short, exclusive CPU window only after
its **own** completion, ending before hardware reuses it. Caller supplies an
independently proven conservative `validUntil` (non-wrapping ticks). A
combined HAL callback must not impersonate two independent witnesses. RX and TX
can arrive in either order. The monitor requires both for the same run/epoch
and half; the earlier safe expiry or watchdog deadline wins. New boundary
while a previous block is pending/claimed is a fault, not queued PCM. The
first epoch may be nonzero when both stream counters are externally aligned.
The watchdog `maxInterval` bounds callback absence; it is not evidence of
CPU buffer ownership or a measured half-period. Time equal to deadline is
already too late.

All event and worker calls are serialized, nonblocking and constant-space.
Call `observe` at independent boundary observation, **not** from a delayed
worker queue. Provide the actual generation and current time; a hardware
event cannot be made safe by relabeling it or supplying a fresh fabricated
deadline. The adapter must account for interrupt latency/real DMA state;
if it cannot establish ownership, request failure. Call `tick` even if both
callbacks stop. Reject stale events/tokens, skipped or duplicate active-run
completions, backward time, elapsed deadline, overflow, transport failure;
none can authorize an access. Older-generation events are ignored without
advancing the current clock. An active generation cannot be reset in place.

## Host contract flow

- First RX/TX witness is diagnostic only. `claim(now,budget,lease)` grants
  one exact paired lease if nonzero budget fits strictly before expiry.
- Recheck `authorize(lease,now,budget)` before buffer access; budget includes
  actual computation, copying, cache work and margin, not just average DSP
  time. `complete` acknowledges finished access/cache work, not a future
  operation, and advances the epoch exactly once. Invalid tokens cannot count
  another block. No access after completion.
- A missed block, bad sequence, transport error or timeout revokes the lease,
  requests muted fallback (`muteRequested`), and stops issuing claims.
  This flag is a request, never proof of physical silence; false is never
  permission to unmute. The caller must not zero/refill DMA-owned memory
  merely because fallback was requested.
- No buffers are stored here. A queued token does not preserve PCM. A future
  bounded immutable copy may outlive RX ownership only if made entirely
  inside the certified RX window and independently associated with its run
  and epoch. This version deliberately has no such queue.
- A lease is a host data contract, not an actual lock on an autonomous DMA
  engine, a security boundary or an atomic instruction. The target driver
  must prove valid ownership throughout the requested access, including
  worst-case latency and interrupt/cache effects. Do not convert a check
  before access into a guarantee that a late write is harmless.

## Run
From repository root:

```sh
g++ -std=c++11 -Wall -Wextra -Werror -pedantic -O2 dsp/test_duplex_ownership.cpp -o /tmp/bomp_duplex
/tmp/bomp_duplex
g++ -std=c++11 -Wall -Wextra -Werror -pedantic -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer dsp/test_duplex_ownership.cpp -o /tmp/bomp_duplex_san
ASAN_OPTIONS=detect_leaks=0 /tmp/bomp_duplex_san
```

Tests include RX-only/TX-only, independent order, one claim, expiry at equality,
watchdog earlier than declared reuse, next epoch before prior completion,
duplicate/skip/wrong half or side, invalid time, missing stream, transport
error, restart and stale token/old-run events, overflow. Time and data are
synthetic. The existing stereo EQ host test is independent. No ARM compilation
or target bench was performed for this contract.

## Target implementation pending

Before wiring this into a real STM32H723 transport, verify the specific pinned
HAL and the independent DMA status/half-boundaries: the examined upstream
`HAL_I2SEx_TransmitReceive_DMA` attaches composite callbacks to RX, which
does not by itself prove TX memory release. Validate DMA accessibility,
linker placement, cache-line alignment/ownership/isolation, invalidation and
clean ordering, memory barriers, actual clocks, and hard timing bound. Stop
or safe mute must have a separate, verified physical mechanism; DMA circular
reuse continues without software permission. Confirm PR1 on hardware first
and maintain CS4344 startup/analog verification requirements separately.
No change to the original firmware or calibration gate.

Reference:
- https://github.com/STMicroelectronics/stm32h7xx-hal-driver/blob/master/Src/stm32h7xx_hal_i2s.c#L1621-L1628
- https://www.st.com/content/ccc/resource/training/technical/product_training/group0/86/28/2f/08/4d/ad/49/61/STM32H7-System-Direct_memory_access_controller_DMA/files/STM32H7-System-Direct_memory_access_controller_DMA.pdf/_jcr_content/translations/en.STM32H7-System-Direct_memory_access_controller_DMA.pdf
