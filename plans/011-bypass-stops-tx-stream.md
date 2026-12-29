# Plan 011: Bypassing a Tx module stops its audio stream cleanly

> **Executor instructions**: Follow this plan step by step. Run every
> verification command and confirm the expected result before moving to the
> next step. If anything in the "STOP conditions" section occurs, stop and
> report. Do not improvise. When done, update the status row for this plan in
> `plans/README.md`, unless a reviewer dispatched you and told you they
> maintain the index.
>
> **Drift check (run first)**:
> `git diff --stat cf8b523..HEAD -- src/Tx.cpp src/Tx.hpp src/audio/AudioStreamer.cpp API.md`
> Plans 009 and 010 must already be DONE; plan 010 changes
> `Tx::syncPresetKnob` and adds `Tx::trySetPreset`, which is expected drift.
> For anything else, compare the "Current state" excerpts against the live
> code before proceeding. Treat any other mismatch as a STOP condition.

## Status

- **Priority**: P2
- **Effort**: S
- **Risk**: LOW-MED (touches the engine-thread path and the streamer's restart condition)
- **Depends on**: `plans/009-tx-config-characterization-tests.md`,
  `plans/010-nonblocking-preset-knob.md` (same functions; do them in order)
- **Category**: bug
- **Planned at**: commit `cf8b523`, 2026-11-29

## Why this matters

When a user bypasses a module, Rack stops calling its `process()` and calls
`processBypass()` instead. `Tx` does not override `processBypass()`, so while
bypassed nothing feeds the audio ring, yet the streamer thread still believes
it is streaming: no packets go out, the status light stays "streaming"
(white), the VU lights freeze at their last level, and the preset knob stops
syncing (so on un-bypass a stale knob position can override a preset the
client chose meanwhile).

The maintainer decided: **bypass stops the stream.** After this plan a
bypassed Tx closes its socket and shows a not-streaming status light and dark
VU meters, and un-bypassing restarts the stream as a fresh epoch. The preset
knob keeps working while bypassed.

## Current state

Files:

- `src/Tx.hpp`, `src/Tx.cpp` — the module. `process()` is at
  `src/Tx.cpp:77-155`.
- `src/audio/AudioStreamer.cpp` — worker thread that drains the ring,
  encodes and sends. Its loop decides when to (re)start the stream.
- `tests/rack/test_tx.cpp` — Tx tests from plans 009 and 010.
- `API.md` — network protocol doc for client authors; section
  "### Audio (Tx expander)".

How Rack dispatches (Rack source, `src/engine/Module.cpp`, for reference
only; do not edit Rack):

```cpp
	if (!internal->bypassed)
		process(args);
	else
		processBypass(args);
```

Both run on the engine thread. The bypass flag can also change without an
`onBypass` event (patch or preset load writes it directly), so this plan
detects bypass from *which of the two functions is being called*, not from
events.

`Tx::process()` today (`src/Tx.cpp:77-106`, then lights to line 155):

```cpp
void Tx::process(const ProcessArgs& args) {
  const float gain = std::pow(params[LEVEL_PARAM].getValue(), 2.f);
  const bool rightConnected = inputs[RIGHT_INPUT].isConnected();

  dsp::Frame<2> frame;
  for (int c = 0; c < 2; ++c) {
    ...
    vuMeters[c].process(args.sampleTime, v);
  }

  if (streaming.load(std::memory_order_relaxed)) {
    if (ring.full()) ringOverflows.fetch_add(1, std::memory_order_relaxed);
    else ring.push(frame);
  }

  if (lightDivider.process()) {
    syncPresetKnob();

    {
      float r = 0.f, g = 0.f, b = 0.f;
      bool streamingEnabled = streaming.load(std::memory_order_relaxed);
      if (sendFailing.load(std::memory_order_relaxed)) {
        r = 1.f;
      } else if (streamingEnabled) {
        ... white
      } else if (managed.load(std::memory_order_relaxed)) {
        ... dim white
      }
      lights[STATUS_LIGHT + 0].setBrightness(r);
      ...
    }
    { ... QUALITY_LIGHT from getPreset() ... }
    for (int c = 0; c < 2; ++c) { ... 6 VU lights per channel from vuMeters[c] ... }
  }
}
```

The whole `if (lightDivider.process()) { ... }` body (preset-knob sync plus
all three light groups) ends at the closing brace of `process()`.

Public atomics on `Tx` that the streamer already reads/writes
(`src/Tx.hpp:46-55`):

```cpp
  dsp::RingBuffer<dsp::Frame<2>, 16384> ring;
  // set by the streamer; process() only pushes while it's true
  std::atomic<bool> streaming{false};
  std::atomic<float> engineSampleRate{0.f};
  std::atomic<uint32_t> ringOverflows{0};
  std::atomic<uint16_t> epoch{0};
  std::atomic<bool> sendFailing{false};
  bool dcFilterEnabled = true;
```

The streamer loop (`src/audio/AudioStreamer.cpp:20-49`):

```cpp
void AudioStreamer::run() {
  uint64_t seenVersion = std::numeric_limits<uint64_t>::max();
  int seenRate = -1;

  while (running.load()) {
    TxSnapshot snap = module->getSnapshot();
    int rate = (int)std::lround(module->engineSampleRate.load());

    if (snap.version != seenVersion || rate != seenRate) {
      seenVersion = snap.version;
      seenRate = rate;
      reset(snap.config, rate);
    } else if (
      wantOpen && !socket.isOpen()
        && clock::now() - lastOpenAttempt >= std::chrono::seconds(1)
    ) {
      if (openSocket()) setStreaming(true);
    }
    ...
```

`reset(config, rate)` (`src/audio/AudioStreamer.cpp:59-93`) sets
`streaming = false`, clears buffers, bumps the epoch, closes the socket,
clears `sendFailing`, and then only reopens when
`wantOpen = config.enabled && rate > 0;` is true. So calling `reset` with a
config whose `enabled` is false is exactly "stop the stream".

With the stream stopped, `streaming` is false, so the existing status-light
code already shows "not streaming" (off, or dim white when managed by ctrl).
No status-light logic needs to change.

Rack's `dsp::VuMeter2` has `void reset() { v = 0.f; }`.

**Client contract (important, do not change):** the ctrl module announces the
stream to its client with `/set/audio_stream`, whose `enabled` field comes
from `Tx::getSnapshot().config.enabled`. The client treats `enabled = 0` as
an offer and immediately re-requests the stream. Therefore bypass must
**not** alter what `getSnapshot()` returns; it must stay local to the
streamer. While bypassed the announcement keeps saying `enabled = 1` and
simply no packets arrive.

Repo conventions: 2-space indent; comments only where they add something.
`AGENTS.md` rules that apply: "Keep `Tx::process()` free of locks,
allocations, codec and network I/O" (this applies equally to the new
`processBypass()`); "`API.md` is for API consumers. Document ... externally
observable behavior ... Omit internal implementation details and design
rationale."

## Commands you will need

Run from the repository root. `RACK_DIR` must point at the Rack tree.

| Purpose | Command | Expected on success |
|---|---|---|
| Build | `./build-wsl.sh -j8` | exit 0 |
| Tx tests | `./tests/run-rack.sh tx_module` | all `PASS`, `0 failed checks` |
| All Rack-linked tests | `./tests/run-rack.sh` | `0 failed checks` |
| Rack-free tests | `./tests/run.sh` | `0 failed checks` |

Use `./build-wsl.sh`, not plain `make`. Never run two build wrappers at once.
`tests/run-rack.sh` links the built `plugin.so`: **rebuild after every change
to `src/` before running it**.

## Scope

**In scope** (the only files you should modify):
- `src/Tx.hpp`
- `src/Tx.cpp`
- `src/audio/AudioStreamer.cpp`
- `tests/rack/test_tx.cpp`
- `API.md` (one sentence)
- `plans/README.md` (status row only)

**Out of scope** (do NOT touch):
- `Tx::getSnapshot`, `Tx::updateConfig`, or the `version` counter — see
  "Client contract" above.
- `src/Ctrl.cpp`, `src/osc/` — no new OSC message, no announcement change.
- `src/audio/AudioStreamer.hpp` — `reset`'s signature stays as it is.
- `src/audio/EngineClock.*` — a bypassed Tx that is the engine's master
  module keeps clocking the engine. That is correct.
- `Tx::onBypass` / `onUnBypass` overrides — not reliable (see above).

## Git workflow

- **Do not commit, push, or open a PR.** The maintainer reviews and commits.

## Steps

### Step 1: Confirm the baseline

**Verify**: `./build-wsl.sh -j8` exits 0, then
`./tests/run-rack.sh tx_module` → `20 tests, 0 failed checks`. Fewer than 20
means plan 009 or 010 hasn't landed: STOP.

### Step 2: Extract the control tick, no behavior change

In `src/Tx.hpp`, private section, next to `syncPresetKnob`, declare:

```cpp
  void stepControls();
```

In `src/Tx.cpp`, move the entire body of `if (lightDivider.process()) { ... }`
out of `process()` into `void Tx::stepControls()` (defined right after
`process()`), unchanged: the `syncPresetKnob()` call and the three light
blocks. `process()` then ends with:

```cpp
  if (lightDivider.process()) stepControls();
}
```

**Verify**: `./build-wsl.sh -j8` exits 0, then
`./tests/run-rack.sh tx_module` → `20 tests, 0 failed checks`.

### Step 3: Track bypass on the engine thread

In `src/Tx.hpp`:

- Add next to the other public atomics:
  ```cpp
  // engine thread -> streamer: true while Rack is calling processBypass()
  std::atomic<bool> bypassed{false};
  ```
- Add next to `process`:
  ```cpp
  void processBypass(const ProcessArgs& args) override;
  ```

In `src/Tx.cpp`:

- As the first statement of `Tx::process()`:
  ```cpp
  if (bypassed.load(std::memory_order_relaxed))
    bypassed.store(false, std::memory_order_relaxed);
  ```
- Define, right after `process()`:
  ```cpp
  void Tx::processBypass(const ProcessArgs& args) {
    if (!bypassed.load(std::memory_order_relaxed)) {
      bypassed.store(true, std::memory_order_relaxed);
      for (auto& meter : vuMeters) meter.reset();
    }
    if (lightDivider.process()) stepControls();
  }
  ```

No ring push, no input reads, no locks in `processBypass`. (`stepControls`
reaches `trySetPreset` from plan 010, which only try-locks.)

**Verify**: `./build-wsl.sh -j8` exits 0, then
`./tests/run-rack.sh tx_module` → `20 tests, 0 failed checks`.

### Step 4: Make the streamer stop while bypassed

In `src/audio/AudioStreamer.cpp`, `AudioStreamer::run()`, track the flag like
`seenRate` and treat a change as a restart; pass `reset` a config with
`enabled` forced off while bypassed:

```cpp
  uint64_t seenVersion = std::numeric_limits<uint64_t>::max();
  int seenRate = -1;
  bool seenBypassed = false;

  while (running.load()) {
    TxSnapshot snap = module->getSnapshot();
    int rate = (int)std::lround(module->engineSampleRate.load());
    bool bypassed = module->bypassed.load();

    if (snap.version != seenVersion || rate != seenRate || bypassed != seenBypassed) {
      seenVersion = snap.version;
      seenRate = rate;
      seenBypassed = bypassed;
      if (bypassed) snap.config.enabled = false;
      reset(snap.config, rate);
    } else if (
```

Leave the `else if` branch and everything after it unchanged. (`snap` is a
local copy, so modifying it does not affect the module.)

**Verify**: `./build-wsl.sh -j8` exits 0, then
`./tests/run-rack.sh tx_module` → `20 tests, 0 failed checks`.

### Step 5: Add tests

In `tests/rack/test_tx.cpp`.

(a) Two direct-call tests. Add a helper beside `runControlTick` that does the
same loop with `tx.processBypass(args)` (name it `runBypassTick`), then:

| Test name | Arrange / act | Assert |
|---|---|---|
| `tx_module_bypass_flag_follows_dispatch` | fresh `Tx tx`; `runBypassTick(tx)` | `tx.bypassed.load()` is true. Then `runControlTick(tx)` → false |
| `tx_module_knob_syncs_while_bypassed` | `runBypassTick(tx)`; `tx.setPreset(3)`; `runBypassTick(tx)` | preset knob param == 3. Then set the knob param to `0.f`; `runBypassTick(tx)` → `tx.getPreset() == 0` |

(b) One end-to-end test through a real engine. Add
`#include <engine/Engine.hpp>` as the **first** include of the file followed
by `#undef PRIVATE`, exactly as `tests/rack/test_engine_clock.cpp:1-3` does,
and copy that file's context pattern (`tests/rack/test_engine_clock.cpp:32-42`):

```cpp
struct EngineFixture {
  rack::Context context;
  EngineFixture() {
    rack::contextSet(&context);
    context.engine = new rack::engine::Engine;
  }
  ~EngineFixture() { rack::contextSet(nullptr); }
};

bool waitForStreaming(Tx& tx, bool want) {
  using namespace std::chrono_literals;
  auto deadline = std::chrono::steady_clock::now() + 3s;
  while (tx.streaming.load() != want) {
    if (std::chrono::steady_clock::now() >= deadline) return false;
    std::this_thread::sleep_for(5ms);
  }
  return true;
}

TEST(tx_module_bypass_stops_and_unbypass_restarts_stream) {
  EngineFixture fixture;
  rack::engine::Engine* engine = fixture.context.engine;

  Tx* tx = new Tx;
  tx->id = 4242;
  engine->addModule(tx);         // starts the streamer thread
  engine->setMasterModule(tx);   // Tx's own clock now steps the engine
  // UDP needs no listener; nothing has to receive these packets
  tx->setStandalone([](TxConfig& c) { c.enabled = true; c.host = "127.0.0.1"; c.port = 47747; });

  CHECK(waitForStreaming(*tx, true));
  uint16_t epochBefore = tx->epoch.load();

  engine->bypassModule(tx, true);
  CHECK(waitForStreaming(*tx, false));
  CHECK(tx->getSnapshot().config.enabled);   // announcement state is untouched

  engine->bypassModule(tx, false);
  CHECK(waitForStreaming(*tx, true));
  CHECK(tx->epoch.load() != epochBefore);    // restart is a new epoch

  engine->removeModule(tx);
  delete tx;
}
```

`<chrono>` and `<thread>` are already included by plan 010's test.

**Verify**: `./tests/run-rack.sh tx_module` → `23 tests, 0 failed checks`.
Run it three times; all three must pass (the end-to-end test is timing
based).

### Step 6: Document the observable behavior

In `API.md`, section `### Audio (Tx expander)`, the opening paragraph ends
with "Audio uses its own UDP socket, not OSC." Append to that paragraph:

> While the Tx is bypassed in Rack it sends no audio packets, but `enabled` in
> `/set/audio_stream` does not change. Packets resume with a new epoch when it
> is un-bypassed.

(The announcement's `epoch` field does advance on bypass, because stopping the
stream bumps it. Don't write that the whole announcement is unchanged.)

Nothing else in `API.md` changes.

**Verify**: `grep -n "bypassed in Rack" API.md` → exactly one match.

### Step 7: Run both full suites

**Verify**: `./tests/run-rack.sh` → `0 failed checks`.
**Verify**: `./tests/run.sh` → `0 failed checks`.

## Test plan

- New (step 5): `tx_module_bypass_flag_follows_dispatch`,
  `tx_module_knob_syncs_while_bypassed`,
  `tx_module_bypass_stops_and_unbypass_restarts_stream`.
- Existing 20 `tx_module_*` tests must stay green; step 2 is a pure
  refactor and they are its guard.
- Manual check for the maintainer (the executor cannot do this headless):
  in Rack, stream to a client, bypass Tx (status light leaves white, VU goes
  dark, audio stops), un-bypass (audio resumes).

## Done criteria

ALL must hold:

- [ ] `./build-wsl.sh -j8` exits 0
- [ ] `./tests/run-rack.sh tx_module` prints `23 tests, 0 failed checks`, three runs in a row
- [ ] `./tests/run-rack.sh` and `./tests/run.sh` end with `0 failed checks`
- [ ] `grep -n "processBypass" src/Tx.hpp src/Tx.cpp` shows the declaration and the definition
- [ ] `grep -n "bypassed" src/audio/AudioStreamer.cpp` shows the flag read in `run()`
- [ ] `git diff --stat -- src/Ctrl.cpp src/osc src/audio/AudioStreamer.hpp` is empty
- [ ] `grep -c "bypassed in Rack" API.md` prints `1`
- [ ] `plans/README.md` status row for 011 updated
- [ ] Nothing committed

## STOP conditions

Stop and report back (do not improvise) if:

- The Tx test file has fewer than 20 tests at step 1.
- The excerpts in "Current state" don't match the live code (other than plan
  010's documented change to `syncPresetKnob`).
- Any pre-existing `tx_module_*` test fails after step 2, 3 or 4.
- The end-to-end test fails or is intermittent after you have re-checked
  step 4. Report which `CHECK` and whether `streaming` ever became true at
  all (if the first `waitForStreaming(*tx, true)` fails, the problem is the
  test setup, not bypass; report it rather than rewriting the fixture).
- The test process hangs or crashes at `engine->removeModule(tx)` /
  `delete tx`. Teardown of Tx's engine clock has a known, accepted edge
  (`plans/007-engine-clock-teardown.md`); report rather than work around it.
- Making this work seems to require changing `getSnapshot()`, the `version`
  counter, or anything under `src/osc/` or `src/Ctrl.cpp`.

## Maintenance notes

- Bypass is deliberately invisible to `/set/audio_stream`. RackSim (the
  client) reads `enabled = 0` as an offer and re-requests the stream at once,
  so reporting bypass there would loop. If the client should *know* about
  bypass, that needs a protocol addition and a client change, not a reuse of
  `enabled`.
- Client side, from reading RackSim's `RSJitterBuffer.cpp` (not observed
  running): the gap counts as one underrun, then the client waits for packets.
  Ctrl's chunk pacer (`src/osc/ChunkPacer.cpp`, `onStats`) therefore slows
  texture transfers at most once per bypass, then recovers.
- The flag only updates while the engine is running. With the engine paused
  the streamer keeps its last state, same as before this plan.
- Reviewer: confirm `processBypass` does no locking or allocation, and that
  the streamer's restart condition still fires on version and sample-rate
  changes.
