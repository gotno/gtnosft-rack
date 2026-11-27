# Plan 010: The preset knob no longer blocks or allocates on the engine thread

> **Executor instructions**: Follow this plan step by step. Run every
> verification command and confirm the expected result before moving to the
> next step. If anything in the "STOP conditions" section occurs, stop and
> report. Do not improvise. When done, update the status row for this plan in
> `plans/README.md`, unless a reviewer dispatched you and told you they
> maintain the index.
>
> **Drift check (run first)**:
> `git diff --stat cf8b523..HEAD -- src/Tx.cpp src/Tx.hpp`
> Plan 009 adds `tests/rack/test_tx.cpp` and must already be DONE. If
> `src/Tx.cpp` or `src/Tx.hpp` changed since this plan was written, compare
> the "Current state" excerpts against the live code before proceeding. Treat
> any mismatch as a STOP condition.

## Status

- **Priority**: P2
- **Effort**: S
- **Risk**: LOW
- **Depends on**: `plans/009-tx-config-characterization-tests.md` (its tests
  guard this change and this plan extends its test file)
- **Category**: bug
- **Planned at**: commit `cf8b523`, 2026-11-29

## Why this matters

`Tx::process()` runs on Rack's real-time engine (audio) thread. The repo rule
(`AGENTS.md`) is: "Keep `Tx::process()` free of locks, allocations, codec and
network I/O". Today, turning the preset knob breaks that rule: `process()`
calls `syncPresetKnob()`, which calls `setPreset()`, which takes
`configMutex` with a blocking lock and copies a `TxConfig` (a `std::string`
copy, which allocates when the host name is longer than 15 characters). The
streamer thread takes the same mutex about every millisecond while streaming,
and the UI thread takes it too, so the audio thread can be made to wait on a
lower-priority thread. After this plan, the engine thread only *tries* the
lock and retries on the next tick if it is busy, and makes no copy.

## Current state

Files:

- `src/Tx.cpp` — the module implementation.
- `src/Tx.hpp` — its declaration.
- `tests/rack/test_tx.cpp` — Tx tests added by plan 009 (must exist).

The engine-thread call chain. `src/Tx.cpp:103-104`, inside `Tx::process()`:

```cpp
  if (lightDivider.process()) {
    syncPresetKnob();
```

`src/Tx.cpp:157-170`:

```cpp
void Tx::syncPresetKnob() {
  int currentKnobValue = (int)std::round(params[PRESET_PARAM].getValue());
  int currentPreset = getPreset();

  if (lastPresetKnobValue >= 0 && currentKnobValue != lastPresetKnobValue) {
    lastPresetKnobValue = currentKnobValue;
    setPreset(currentKnobValue);
    return;
  }

  if (currentKnobValue != currentPreset)
    params[PRESET_PARAM].setValue((float)currentPreset);
  lastPresetKnobValue = currentPreset;
}
```

`src/Tx.cpp:172-186`:

```cpp
void Tx::updateConfig(const std::function<void()>& update) {
  std::lock_guard<std::mutex> lock(configMutex);
  TxConfig priorConfig = getEffectiveConfig();
  update();
  presetCache = getEffectiveConfig().preset;
  if (!(getEffectiveConfig() == priorConfig)) ++version;
}

void Tx::setPreset(int preset) {
  updateConfig([&]() {
    if (!tx_af::isValidPreset(preset)) return;
    standaloneConfig.preset = preset;
    managedConfig.preset = preset;
  });
}
```

Relevant private members, `src/Tx.hpp:95-113`:

```cpp
  std::mutex configMutex;
  TxConfig standaloneConfig;
  TxConfig managedConfig;
  std::atomic<bool> managed{false};  // written under configMutex
  uint64_t version = 0;
  TxClientStats stats;
  std::atomic<int> presetCache{tx_af::DEFAULT_PRESET};
  int lastPresetKnobValue = -1;  // engine thread

  ...
  const TxConfig& getEffectiveConfig() const {
    return managed ? managedConfig : standaloneConfig;
  }
  // runs change under the lock and bumps version if the effective config moved
  void updateConfig(const std::function<void()>& change);
  void stopStreamer();
  void syncPresetKnob();
```

Other callers of `Tx::setPreset` (the context menu in `src/Tx.cpp`, and
`src/osc/OscReceiver.cpp` for `/set/audio/preset`) run on the UI thread. They
keep using the blocking `setPreset` unchanged.

`setStandalone(fn)` (`src/Tx.cpp:198-200`) runs `fn` **while holding
`configMutex`**. The new test uses this to hold the lock on purpose.

Repo conventions: 2-space indent; comments only where they add something;
short lowercase comments (see the existing `// engine thread` note).

## Commands you will need

Run from the repository root. `RACK_DIR` must point at the Rack tree.

| Purpose | Command | Expected on success |
|---|---|---|
| Build | `./build-wsl.sh -j8` | exit 0 |
| Tx tests | `./tests/run-rack.sh tx_module` | all `PASS`, `0 failed checks` |
| All Rack-linked tests | `./tests/run-rack.sh` | `0 failed checks` |
| Rack-free tests | `./tests/run.sh` | `0 failed checks` |

Use `./build-wsl.sh`, not plain `make`. Never run two build wrappers at once.
`tests/run-rack.sh` links the built `plugin.so`, so **rebuild after every
change to `src/` before running it**.

## Scope

**In scope** (the only files you should modify):
- `src/Tx.cpp`
- `src/Tx.hpp`
- `tests/rack/test_tx.cpp`
- `plans/README.md` (status row only)

**Out of scope** (do NOT touch):
- `Tx::updateConfig`, `Tx::setPreset` and every other config method — their
  behavior for UI-thread callers must not change.
- `src/audio/AudioStreamer.cpp` — its `getSnapshot()` polling is fine; it is
  not on the engine thread.
- `src/osc/OscReceiver.cpp`, `src/Ctrl.cpp`.
- Any attempt to make the config lock-free. Not needed.

## Git workflow

- **Do not commit, push, or open a PR.** The maintainer reviews and commits.

## Steps

### Step 1: Confirm the baseline

**Verify**: `./build-wsl.sh -j8` exits 0, then
`./tests/run-rack.sh tx_module` → `19 tests, 0 failed checks`. If the Tx
tests don't exist, plan 009 hasn't landed: STOP.

### Step 2: Add a non-blocking preset setter for the engine thread

In `src/Tx.hpp`, in the private section next to `syncPresetKnob`, declare:

```cpp
  // engine thread: never blocks; false means the config lock was busy
  bool trySetPreset(int preset);
```

In `src/Tx.cpp`, directly after `Tx::setPreset`, define it. It must do
exactly what `setPreset` does to the state, without `updateConfig` (no
`TxConfig` copy, no `std::function`):

```cpp
bool Tx::trySetPreset(int preset) {
  std::unique_lock<std::mutex> lock(configMutex, std::try_to_lock);
  if (!lock.owns_lock()) return false;
  if (!tx_af::isValidPreset(preset)) return true;

  bool changed = getEffectiveConfig().preset != preset;
  standaloneConfig.preset = preset;
  managedConfig.preset = preset;
  presetCache = preset;
  if (changed) ++version;
  return true;
}
```

Why this is equivalent: only the two `preset` fields change, so "effective
config changed" reduces to "effective preset changed".

**Verify**: `./build-wsl.sh -j8` exits 0.

### Step 3: Use it from `syncPresetKnob`

Change the knob-moved branch so that a busy lock leaves
`lastPresetKnobValue` untouched; the next tick (512 samples later) then sees
the same difference and retries:

```cpp
  if (lastPresetKnobValue >= 0 && currentKnobValue != lastPresetKnobValue) {
    if (trySetPreset(currentKnobValue)) lastPresetKnobValue = currentKnobValue;
    return;
  }
```

Leave the rest of `syncPresetKnob` as is.

**Verify**: `./build-wsl.sh -j8` exits 0, then
`./tests/run-rack.sh tx_module` → still `19 tests, 0 failed checks`.

**Verify**: `grep -n "setPreset(" src/Tx.cpp` shows no call to the blocking
`setPreset(` inside `Tx::syncPresetKnob` (only `trySetPreset(` there).

### Step 4: Add the contention test

In `tests/rack/test_tx.cpp`, add `#include <atomic>`, `#include <chrono>`
and `#include <thread>`, and this test. It reuses the `runControlTick`
helper already in the file:

```cpp
TEST(tx_module_knob_turn_never_blocks_on_config_lock) {
  using namespace std::chrono_literals;
  Tx tx;
  runControlTick(tx);

  // setStandalone runs its callback under the config lock: hold it there
  std::atomic<bool> held{false}, release{false};
  std::thread holder([&]() {
    tx.setStandalone([&](TxConfig&) {
      held = true;
      while (!release) std::this_thread::sleep_for(1ms);
    });
  });
  while (!held) std::this_thread::sleep_for(1ms);

  tx.params[Tx::PRESET_PARAM].setValue(0.f);
  auto start = std::chrono::steady_clock::now();
  runControlTick(tx);
  auto blocked = std::chrono::steady_clock::now() - start;

  CHECK(blocked < 500ms);
  CHECK_EQ(tx.getPreset(), tx_af::DEFAULT_PRESET);  // not applied yet

  release = true;
  holder.join();

  runControlTick(tx);
  CHECK_EQ(tx.getPreset(), 0);  // retried once the lock was free
}
```

Note: against the old code this test does not fail, it hangs forever (the
engine-thread call waits for a lock the test only releases afterwards). A
hang here after your change means step 3 was not applied.

**Verify**: `./tests/run-rack.sh tx_module` → `20 tests, 0 failed checks`,
finishing in a few seconds.

### Step 5: Run both full suites

**Verify**: `./tests/run-rack.sh` → `0 failed checks`.
**Verify**: `./tests/run.sh` → `0 failed checks`.

## Test plan

- New: `tx_module_knob_turn_never_blocks_on_config_lock` (step 4) — the
  regression test for this plan.
- Existing guards from plan 009 that must stay green:
  `tx_module_knob_turn_sets_preset`,
  `tx_module_knob_turn_sets_preset_while_managed`,
  `tx_module_knob_follows_external_preset_change`,
  `tx_module_set_preset_validates`.

## Done criteria

ALL must hold:

- [ ] `./build-wsl.sh -j8` exits 0
- [ ] `./tests/run-rack.sh tx_module` prints `20 tests, 0 failed checks`
- [ ] `./tests/run-rack.sh` and `./tests/run.sh` end with `0 failed checks`
- [ ] `grep -n "trySetPreset" src/Tx.cpp src/Tx.hpp` shows one declaration,
      one definition and one call (in `syncPresetKnob`)
- [ ] `git status --short` lists only `src/Tx.cpp`, `src/Tx.hpp`,
      `tests/rack/test_tx.cpp`, `plans/README.md` (plus plan 009's file if
      still uncommitted)
- [ ] `plans/README.md` status row for 010 updated
- [ ] Nothing committed

## STOP conditions

Stop and report back (do not improvise) if:

- `tests/rack/test_tx.cpp` does not exist or has no `runControlTick` helper
  (plan 009 has not landed).
- The excerpts in "Current state" don't match the live code.
- Any plan 009 test fails after step 3. Do not edit those tests to pass.
- The new test hangs or fails twice after you have re-checked steps 2-3.
- You find another blocking lock, allocation or I/O call reachable from
  `Tx::process()`. Report it; do not fix it under this plan.

## Maintenance notes

- `trySetPreset` duplicates `setPreset`'s state change on purpose. If the
  preset ever lives in more places than `standaloneConfig`/`managedConfig`,
  update both functions.
- A knob turn can now apply up to one extra tick (512 samples, about 11 ms at
  48 kHz) late when the lock is busy. That is the intended trade.
- The engine thread still releases a mutex after a successful try-lock. If a
  profile ever shows that matters, the next step is to hand the knob value to
  the streamer thread through an atomic instead; deferred as unnecessary now.
- Reviewer: check that `lastPresetKnobValue` is only updated on success, and
  that nothing else in `process()` reaches `updateConfig`.
