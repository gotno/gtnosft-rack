# Plan 009: Characterization tests pin Tx's config state machine and preset-knob sync

> **Executor instructions**: Follow this plan step by step. Run every
> verification command and confirm the expected result before moving to the
> next step. If anything in the "STOP conditions" section occurs, stop and
> report. Do not improvise. When done, update the status row for this plan in
> `plans/README.md`, unless a reviewer dispatched you and told you they
> maintain the index.
>
> **Drift check (run first)**:
> `git diff --stat cf8b523..HEAD -- src/Tx.cpp src/Tx.hpp tests/rack/`
> If `src/Tx.cpp` or `src/Tx.hpp` changed since this plan was written, compare
> the "Current state" excerpts against the live code before proceeding. Treat
> any mismatch as a STOP condition.

## Status

- **Priority**: P2
- **Effort**: M
- **Risk**: LOW (adds one test file; no production code changes)
- **Depends on**: none
- **Category**: tests
- **Planned at**: commit `cf8b523`, 2026-11-29

## Why this matters

`Tx` is the audio-streaming Rack module. It holds two configurations
(standalone and ctrl-managed), a version counter that restarts the stream, a
preset shared by a panel knob, a menu and a network client, and patch
save/load. None of this has a test: no file under `tests/` references `Tx`.
Plans 010 and 011 change this code (the engine-thread preset path and bypass
handling). These tests pin today's behavior first, so those changes can't
silently break it.

This plan adds tests only. **If a test you write from this plan fails, the
test or this plan is wrong, or you found a real bug. Do not edit production
code to make it pass. See STOP conditions.**

## Current state

Files:

- `src/Tx.hpp` — declares `TxConfig`, `TxClientStats`, `TxSnapshot`, `Tx`.
- `src/Tx.cpp` — implements them (config logic at lines 157-266).
- `src/audio/Presets.hpp` — `tx_af::PRESETS` (4 presets, ids 0-3),
  `tx_af::DEFAULT_PRESET = 1`, `tx_af::PRESET_COUNT = 4`,
  `tx_af::isValidPreset(id)`.
- `src/audio/Packet.hpp:15` — `tx_af::DEFAULT_PORT = 7747`.
- `tests/rack/test_engine_clock.cpp`, `tests/rack/test_param_encoder.cpp` —
  existing Rack-linked tests; the structural pattern to follow.
- `tests/test.hpp` — the test macros: `TEST(name) { ... }`, `CHECK(cond)`,
  `CHECK_EQ(a, b)` (`CHECK_EQ` calls `std::to_string` on both sides, so use it
  only for numbers; use `CHECK(a == b)` for strings and bools).
- `tests/run-rack.sh` — compiles `tests/main.cpp tests/rack/*.cpp`, links
  `plugin.so` and `libRack.so`, runs the binary. A new file in `tests/rack/`
  is picked up automatically. An optional argument filters tests by
  case-sensitive name substring.

The public API under test (`src/Tx.hpp:15-38`, `:67-88`):

```cpp
struct TxConfig {
  bool enabled = false;
  std::string host = "127.0.0.1";
  int port = tx_af::DEFAULT_PORT;
  int preset = tx_af::DEFAULT_PRESET;
  bool operator==(const TxConfig&) const = default;
};
struct TxClientStats { int underruns, lost, recovered; float jitterMs, bufferMs; bool valid = false; };
struct TxSnapshot { TxConfig config; bool managed = false; uint64_t version = 0; };

// on Tx:
TxSnapshot getSnapshot();              // effective config + managed + version
bool isManaged() const;
TxConfig getStandaloneConfig();
void setStandalone(const std::function<void(TxConfig&)>& editConfig);
void attachToCtrl();
void detachFromCtrl();
void setManagedStreamEnabled(bool enabled, const std::string& host, int port);
int getPreset() const;
void setPreset(int preset);
void setClientStats(const TxClientStats& newStats);
TxClientStats getClientStats();
json_t* dataToJson();  void dataFromJson(json_t* rootJ);
bool dcFilterEnabled = true;           // public field
```

The logic being pinned (`src/Tx.cpp:172-221`):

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
...
void Tx::attachToCtrl() {
  updateConfig([&]() {
    if (managed) return;
    managedConfig.enabled = false;
    managedConfig.preset = standaloneConfig.preset;
    stats = {};
    managed = true;
  });
}

void Tx::detachFromCtrl() {
  updateConfig([&]() { managed = false; });
}

void Tx::setManagedStreamEnabled(bool enabled, const std::string& host, int port) {
  updateConfig([&]() {
    if (!managed) return;
    managedConfig.enabled = enabled;
    if (enabled) {
      managedConfig.host = host;
      managedConfig.port = port;
    }
  });
}
```

The "effective" config is `managedConfig` while managed, otherwise
`standaloneConfig`. `version` only increases when the *effective* config
changes.

Preset-knob sync (`src/Tx.cpp:157-170`) runs on the engine thread from
`process()`, once every 512 calls (`lightDivider.setDivision(512)` in the
constructor; Rack's `ClockDivider::process()` returns true on the 512th call):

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

So: a preset set from elsewhere moves the knob; a knob moved by the user sets
the preset.

Patch save/load (`src/Tx.cpp:233-266`): `dataToJson` writes `dcFilter`,
`enabled`, `preset`, `host`, `port` from the **standalone** config.
`dataFromJson` ignores an invalid preset, an empty host, and a port outside
1-65535.

Construction notes:

- `Tx::Tx()` creates an `EngineClock`, which starts a thread only when a Rack
  context is set (`src/audio/EngineClock.cpp:8-11`). With no context it does
  nothing. These tests don't set a context.
- The streamer thread starts in `Tx::onAdd`, which only the engine calls.
  These tests never add the module to an engine, so no streamer and no
  network I/O.

Repo conventions: 2-space indent, `TEST(snake_case_name)`, anonymous
namespace for helpers, comments only where needed. Match
`tests/rack/test_engine_clock.cpp`.

## Commands you will need

Run from the repository root. `RACK_DIR` must point at the Rack source/SDK
tree (it holds `libRack.so`).

| Purpose | Command | Expected on success |
|---|---|---|
| Build plugin (needed once, for `plugin.so`) | `./build-wsl.sh -j8` | exit 0, `plugin.so` exists |
| Rack-linked tests, Tx only | `./tests/run-rack.sh tx_module` | all `tx_module_*` tests `PASS`, last line `N tests, 0 failed checks` |
| Rack-linked tests, all | `./tests/run-rack.sh` | `0 failed checks` |
| Rack-free tests | `./tests/run.sh` | `0 failed checks` |

Never run two build wrappers at once (`build-wsl.sh`, `build-msys.sh`); they
share `build/` and `.build-lock`. Use `./build-wsl.sh`, not plain `make`.

## Scope

**In scope** (the only file you should modify):
- `tests/rack/test_tx.cpp` (create)
- `plans/README.md` (status row only)

**Out of scope** (do NOT touch):
- `src/Tx.cpp`, `src/Tx.hpp`, anything under `src/` — this plan changes no
  production code, not even to expose a private member for testing.
- `tests/run-rack.sh`, `tests/test.hpp`, `tests/main.cpp`.
- `tests/test_*.cpp` — those are the Rack-free suite; `Tx` needs Rack.

## Git workflow

- **Do not commit, push, or open a PR.** The maintainer reviews and commits
  (`AGENTS.md`). Leave the changes in the working tree.

## Steps

### Step 1: Confirm the baseline

Run `./tests/run-rack.sh`. If it reports that `plugin.so` or `libRack.so` is
missing, run `./build-wsl.sh -j8` first, then retry.

**Verify**: `./tests/run-rack.sh` → last line ends with `0 failed checks`.

### Step 2: Create the test file with a smoke test

Create `tests/rack/test_tx.cpp`:

```cpp
#include <rack.hpp>

#include "test.hpp"
#include "Tx.hpp"

#include <string>

namespace {

// one light-divider period: the engine-thread control sync runs once per 512 process() calls
void runControlTick(Tx& tx) {
  rack::engine::Module::ProcessArgs args;
  args.sampleRate = 48000.f;
  args.sampleTime = 1.f / 48000.f;
  args.frame = 0;
  for (int i = 0; i < 512; ++i) tx.process(args);
}

int knob(Tx& tx) {
  return (int)tx.params[Tx::PRESET_PARAM].getValue();
}

}

TEST(tx_module_defaults) {
  Tx tx;
  TxSnapshot snap = tx.getSnapshot();
  CHECK(!snap.managed);
  CHECK(!snap.config.enabled);
  CHECK(snap.config.host == "127.0.0.1");
  CHECK_EQ(snap.config.port, tx_af::DEFAULT_PORT);
  CHECK_EQ(snap.config.preset, tx_af::DEFAULT_PRESET);
  CHECK_EQ(snap.version, (uint64_t)0);
  CHECK_EQ(tx.getPreset(), tx_af::DEFAULT_PRESET);
  CHECK(!tx.getClientStats().valid);
}
```

**Verify**: `./tests/run-rack.sh tx_module` → `PASS tx_module_defaults`,
`1 tests, 0 failed checks`. If it fails to compile, link, or crashes, see
STOP conditions.

### Step 3: Add the config state-machine tests

Add one `TEST` per row. Names must start with `tx_module_`. Each test
constructs its own `Tx tx;`. "version" means `tx.getSnapshot().version`.

| Test name | Arrange / act | Assert |
|---|---|---|
| `tx_module_standalone_edit_bumps_version_once` | `setStandalone` setting `enabled = true`, `host = "10.0.0.5"`, `port = 9000` | version is 1; snapshot config has those values; then a `setStandalone` whose lambda changes nothing leaves version at 1 |
| `tx_module_set_preset_validates` | `setPreset(2)` | `getPreset() == 2`, `getStandaloneConfig().preset == 2`, version 1. Then `setPreset(-1)` and `setPreset(tx_af::PRESET_COUNT)`: preset still 2, version still 1. Then `setPreset(2)` again: version still 1 |
| `tx_module_attach_starts_disabled` | `setStandalone` enabling with host `"10.0.0.5"`; record version; `attachToCtrl()` | `isManaged()`; snapshot `managed` true; effective `enabled` false; version increased by exactly 1; `getStandaloneConfig().enabled` still true |
| `tx_module_attach_carries_preset_and_clears_stats` | `setPreset(3)`; `setClientStats` with `underruns = 5`; `attachToCtrl()` | effective preset 3; `getClientStats().valid` false and `.underruns == 0` |
| `tx_module_managed_enable_uses_client_address` | `attachToCtrl()`; `setManagedStreamEnabled(true, "192.168.1.9", 9001)` | effective `enabled` true, host `"192.168.1.9"`, port 9001; `getStandaloneConfig().host == "127.0.0.1"` (standalone untouched). The port must differ from `DEFAULT_PORT`, or an ignored port goes unnoticed |
| `tx_module_managed_disable_keeps_address` | as above, then `setManagedStreamEnabled(false, "", 0)` | effective `enabled` false, host still `"192.168.1.9"`, port still 9001 |
| `tx_module_managed_enable_ignored_when_standalone` | no attach; record version; `setManagedStreamEnabled(true, "192.168.1.9", 7747)` | snapshot unchanged: `enabled` false, host `"127.0.0.1"`, version unchanged |
| `tx_module_reattach_is_a_noop` | attach; enable managed stream; record version; `attachToCtrl()` again | effective `enabled` still true; version unchanged |
| `tx_module_detach_restores_standalone` | `setStandalone` enabling with host `"10.0.0.5"`, port 9000; attach; enable managed to `"192.168.1.9"`; `detachFromCtrl()` | `!isManaged()`; effective host `"10.0.0.5"`, port 9000, `enabled` true |
| `tx_module_preset_is_shared_across_modes` | attach; `setPreset(0)`; detach | `getStandaloneConfig().preset == 0`; `getPreset() == 0` |
| `tx_module_client_stats_round_trip` | `setClientStats` with `underruns = 1, lost = 2, recovered = 3, jitterMs = 4.5f, bufferMs = 6.5f` | `getClientStats()` returns those values and `valid == true` |

**Verify**: `./tests/run-rack.sh tx_module` → 12 tests, all `PASS`,
`0 failed checks`.

### Step 4: Add the patch save/load tests

Use jansson (available through `rack.hpp`): `json_object_get`,
`json_boolean_value`, `json_integer_value`, `json_string_value`,
`json_object()`, `json_object_set_new`, `json_decref`. Always `json_decref`
the root you obtained or created.

| Test name | Arrange / act | Assert |
|---|---|---|
| `tx_module_json_round_trip` | On `a`: `dcFilterEnabled = false`; `setStandalone` to `enabled = true`, `host = "10.0.0.5"`, `port = 9000`; `setPreset(2)`. `json_t* j = a.dataToJson();` then `b.dataFromJson(j);` on a fresh `Tx b` | `b.dcFilterEnabled == false`; `b.getStandaloneConfig() == a.getStandaloneConfig()`; `b.getPreset() == 2` |
| `tx_module_json_saves_standalone_while_managed` | `setStandalone` host `"10.0.0.5"`; attach; `setManagedStreamEnabled(true, "192.168.1.9", 7747)`; `dataToJson()` | JSON `host` is `"10.0.0.5"`, `enabled` is false (the managed client's address and state are not saved) |
| `tx_module_json_rejects_invalid_values` | Build a JSON object with `preset = 99`, `host = ""`, `port = 70000`; `dataFromJson` on a fresh `Tx`. Repeat with `port = 0` | standalone config still equals a default-constructed `TxConfig{}`; version still 0 |

**Verify**: `./tests/run-rack.sh tx_module` → 15 tests, all `PASS`.

### Step 5: Add the preset-knob sync tests

These call `process()` directly through the `runControlTick` helper from
step 2. The module is not in an engine, `streaming` is false, so `process()`
only reads inputs (unconnected, 0 V) and updates lights.

| Test name | Arrange / act | Assert |
|---|---|---|
| `tx_module_knob_follows_loaded_preset` | `setPreset(3)` (knob param is still at its default, 1); `runControlTick(tx)` | `knob(tx) == 3`; `getPreset() == 3` |
| `tx_module_knob_follows_external_preset_change` | `runControlTick(tx)`; `setPreset(0)`; `runControlTick(tx)` | `knob(tx) == 0` |
| `tx_module_knob_turn_sets_preset` | `runControlTick(tx)`; `tx.params[Tx::PRESET_PARAM].setValue(2.f)`; `runControlTick(tx)` | `getPreset() == 2`; `getStandaloneConfig().preset == 2`; `knob(tx) == 2` |
| `tx_module_knob_turn_sets_preset_while_managed` | attach; `runControlTick(tx)`; set knob param to `0.f`; `runControlTick(tx)`; detach | `getPreset() == 0`; `getStandaloneConfig().preset == 0` |

**Verify**: `./tests/run-rack.sh tx_module` → 19 tests, all `PASS`,
`0 failed checks`.

### Step 6: Run both full suites

**Verify**: `./tests/run-rack.sh` → `0 failed checks`.
**Verify**: `./tests/run.sh` → `0 failed checks`.

## Test plan

The whole plan is the test plan: 19 tests in `tests/rack/test_tx.cpp`,
structured like `tests/rack/test_engine_clock.cpp` (includes, anonymous
namespace for helpers, one behavior per `TEST`).

## Done criteria

ALL must hold:

- [ ] `tests/rack/test_tx.cpp` exists and contains 19 `TEST(tx_module_...)` cases
      (`grep -c "^TEST(tx_module_" tests/rack/test_tx.cpp` prints `19`)
- [ ] `./tests/run-rack.sh tx_module` prints `19 tests, 0 failed checks`
- [ ] `./tests/run-rack.sh` and `./tests/run.sh` both end with `0 failed checks`
- [ ] `git status --short` lists only `tests/rack/test_tx.cpp` and
      `plans/README.md` (build output directories are git-ignored)
- [ ] `plans/README.md` status row for 009 updated
- [ ] Nothing committed

## STOP conditions

Stop and report back (do not improvise) if:

- The excerpts in "Current state" don't match `src/Tx.cpp` / `src/Tx.hpp`.
- The step 2 smoke test doesn't link (undefined `Tx::` symbols from
  `plugin.so`) or crashes constructing/destroying a `Tx` without a Rack
  context. Report the exact error; the fix may need a fixture like the one in
  `tests/rack/test_engine_clock.cpp` or a build change, and that is the
  maintainer's call.
- Any test from the tables fails after you have re-read the cited production
  code and confirmed your test matches the table. That means this plan
  mis-describes the behavior, or the behavior is a bug. Report which test, the
  expected and actual values. **Do not change production code and do not
  weaken or delete the test to get green.**
- A test passes only intermittently.

## Maintenance notes

- Plan 010 (engine-thread preset path) and plan 011 (bypass stops the stream)
  both edit `src/Tx.cpp` and extend this file. These tests must stay green
  through both.
- The knob tests depend on the light divider being 512 (`Tx::Tx()`,
  `lightDivider.setDivision(512)`). If that changes, update `runControlTick`.
- Not covered here, deliberately: the `AudioStreamer` thread, sockets, and
  the widget/menu. They need an engine or a window.
