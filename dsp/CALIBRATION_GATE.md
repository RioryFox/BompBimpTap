# Synthetic calibration controller v0.1

Host-only, event-driven reference integrating PR3 tone measurement (exact
7d720c19aa4ab792e6c460fd2d0298ba82635e03 files) with PR4 profiles and PR5
shared cut-only fit. This PR is stacked on PR5, not main. The PR3 files are
included unchanged to keep the host test self-contained; reconcile them when
PR3 is merged. No HAL, DMA, ADC driver, generator, interrupt, flash, firmware
output, physical calibration, automatic boost or PLAY implementation.

## Contract

- One noncopyable instance, serialized callbacks on its owning thread; keep it
  alive until all callbacks drain. Do not construct a fresh instance while
  events for a prior instance may still arrive. Run IDs, internal coefficient
  revisions and capture IDs share a monotonic 64-bit sequence. Baseline revision
  is supplied by the mock DSP owner and must exceed the last issued ID. Zero is
  invalid; exhaustion fails closed. No retry loop; each run has at most 2
  channels × 2 phases × (32+3) captures. Timeout/cancel is supplied by the event
  owner; the class has no clock, scheduler, mutex or hardware authority.
- Begin with acknowledged bypass at a muted block boundary; supply a stable,
  synthetic setup identifier binding immutable profile data, actual sample
  rates, gain/AGC, geometry, stimulus chain and units. Backing profile curves
  and identifiers must remain alive and immutable throughout the run. The list
  of frequencies is copied. Synthetic evidence is mandatory, including the
  analog band and target profiles. No field mode exists here. Configuration
  changes must be reported immediately, invalidating pending evidence.
- `request()` exposes one outstanding capture at a time (same ID until
  consumed). Complete only with the exact run, active revision, phase, channel,
  configuration, Hz, stimulus level and request ID. Reject old/mismatched
  completions without mutating state. Any bad evidence matching the pending
  request rejects the run. Driver must attest settled windows and actual
  stimulus/configuration; token echo alone cannot prove physical application.
- For each channel, measure a complete known frequency grid and then three
  consecutive reference tones A, B, A at two bounded synthetic levels. The
  measurement core checks raw clipping, valid fundamental, SNR, finite values,
  available THD and configured distortion bound. Gain-normalized response is
  20 log10(measured fundamental peak / commanded pre-EQ stimulus peak);
  this retains the absolute transfer level in consistent normalized units.
  Require the reference sweep point and A-B-A gains to agree, including
  conservative uncertainty. A-B-A at one frequency does not qualify analog
  linearity at all other frequencies or establish a real uncertainty budget.
- Fit exactly once via `fitSharedCut` with both captured curves; no candidate
  means rejected, not permission to bypass into PLAY. Propose revision and
  settings; only an exact current ACK of actual settings at a muted block
  boundary starts a fresh post-apply capture sequence. Report unexpected
  active coefficient revisions separately via activeRevisionChanged (the
  intended transition is represented by acknowledge, not an external
  revision-change event).
- Fresh post-apply capture for each frequency, each channel, then A-B-A.
  Independently compare measured transfer difference to actual acknowledged
  `StereoEq::magnitudeDb(f)` including preamp, with a specific reference-tone
  tolerance distinct from shape tolerance. A uniform 12 dB loss fails despite
  unchanged normalized shape. A real cut at the anchor is allowed when
  predicted and measured consistently. Require both normalized channel
  responses to improve independently against their own target; conservative
  lower/upper squared-error comparison on measured grid points, not proof
  about between-point behavior. Invalid/missing profile evidence or uncertainty
  rejects. All tolerances and signal levels are **synthetic fixture values**,
  not recommended real hardware settings.
- Only `syntheticEligible()` can become true; it never authorizes hardware
  output. Reset/cancel/timeout/configuration change/unexpected active revision
  invalidates this result. A future field implementation needs real immutable
  metadata/evidence, calibrated reference repeatability and uncertainty,
  measured safe levels, verified acquisition/transport, DSP ownership,
  explicit muted-state interlock, time limits and hardware validation.

## Tests

From repository root:

```sh
g++ -std=c++11 -O2 -Wall -Wextra -Werror -pedantic dsp/test_calibration_gate.cpp -o /tmp/bomp_gate
/tmp/bomp_gate
g++ -std=c++11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer dsp/test_calibration_gate.cpp -o /tmp/bomp_gate_san
ASAN_OPTIONS=detect_leaks=0 /tmp/bomp_gate_san
```

Generate individual synthetic tone windows, pass raw data to measureTone rather
than constructing guaranteed-good FitQuality from callback labels. Verify:
valid both-channel post-fit and nonzero expected reference cut; cancel/run
rollover with identical proposed settings and old capture; old revision,
wrong channel, phase, configuration and duplicate; uniform 12 dB loss on R,
reference-only loss on R; wrong applied settings or missing muted boundary;
raw clipping, quiet sample, A-B-A drift, timeout, invalid field evidence,
unmuted begin and reused baseline revision. Tests exercise full host gate.
No board test, cross-compile claim, or target performance evidence.
