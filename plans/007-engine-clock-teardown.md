# Plan 007: Characterize EngineClock teardown and fix the detach path if it is reachable

> **Executor instructions**: This is an **investigate-then-decide** plan.
> Steps 1-3 gather evidence and add a test. Step 4 is a decision gate. You
> STOP there and report unless the operator has already chosen a fix option.
> Run every verification command and confirm the expected result before
> moving on. When done, update the status row for this plan in
> `plans/README.md`, unless a reviewer dispatched you and told you they
> maintain the index.
>
> **Drift check (run first)**:
> `git diff --stat e444a8f..HEAD -- src/audio/EngineClock.cpp src/audio/EngineClock.hpp src/Tx.cpp src/Tx.hpp tests/rack/`
> If any in-scope file changed since this plan was written, compare the
> "Current state" excerpts against the live code before proceeding. Treat any
> mismatch as a STOP condition.

## Status

- **Priority**: P3
- **Effort**: M
- **Risk**: MED (threading against Rack engine internals)
- **Depends on**: none (benefits from plan 005's Rack-linked test gate in CI and `build.sh`)
- **Category**: bug (investigate)
- **Planned at**: commit `e444a8f`, 2026-11-12
- **Decision**: DONE; maintainer accepted the unresolved teardown risk and
  chose documentation rather than a production fix.

## Investigation outcome and accepted risk

The debugger observed `EngineClock::~EngineClock()` call and return from
`std::thread::detach()` during `Engine::clear()`, while the clock thread was
blocked acquiring the engine's shared lock inside `stepBlock()`. The
one-second timeout can therefore occur in practice. The debugger did not
observe a use-after-free or crash.

An engine being destroyed can free its internals while the detached thread is
still blocked or executing, creating a potential use-after-free and undefined
behavior. A clear that returns while the engine remains alive does not itself
guarantee that the detached thread has finished before later teardown. This
path can occur in headless Rack, tests, or other callers that delete modules
under `Engine::clear()`; it is not established to be headless-only. Normal GUI
widget removal deletes the module after releasing the engine lock and avoids
the observed lock-held deletion path, but does not guarantee a timeout cannot
occur for another reason.

The maintainer accepted this risk without changing production behavior. The
three measured runs of 20 clears yielded 1, 0, and 0 slow clears; these
timings do not establish the frequency of detaches, crashes, or other effects
in real use.

## Why this matters

When a Tx module is the engine's master, a background thread (`EngineClock`)
drives `engine->stepBlock()` in real time. On destruction, `~EngineClock`
waits up to 1 s for the thread to exit. If it doesn't, it **detaches** the
thread. A detached thread that is still inside `Engine::stepBlock` can outlive
the engine (or even the plugin library) at shutdown, potentially causing
use-after-free or other undefined behavior. An earlier audit (`docs/audit.md`) said the thread
dereferences the deleted module. That's inaccurate: the module pointer is only
compared. The real question is *when the detach path is reachable* and what the detached thread touches
afterwards. Deletion under `Engine::clear()` can hold the engine lock while
the clock thread needs it. This plan characterizes that path, then lets the
maintainer decide how to proceed.

## Current state

### `src/audio/EngineClock.cpp` (whole teardown + loop)

```cpp
EngineClock::EngineClock(rack::engine::Module* module) : state(std::make_shared<State>()) {
  rack::Context* context = rack::contextGet();
  if (!context) return;
  thread = std::thread(run, state, context, module);
}

EngineClock::~EngineClock() {
  if (!thread.joinable()) return;
  bool exited;
  {
    std::unique_lock<std::mutex> lock(state->mutex);
    state->stop = true;
    state->cv.notify_all();
    exited = state->cv.wait_for(lock, std::chrono::seconds(1),
      [&]() { return state->exited; });
  }
  if (exited) {
    thread.join();
  } else {
    // stuck on the engine lock because we're being deleted under it
    WARN("Tx: engine clock thread busy at teardown, detaching");
    thread.detach();
  }
}

void EngineClock::run(std::shared_ptr<State> state, rack::Context* context, rack::engine::Module* module) {
  ...
  std::unique_lock<std::mutex> lock(state->mutex);
  while (!state->stop) {
    rack::engine::Engine* engine = context->engine;
    if (!engine || engine->getMasterModule() != module) { ...idle 20 ms...; continue; }
    ...
    lock.unlock();
    engine->stepBlock(frames);
    BlockClock::clock::time_point deadline = pacer.next(frames, sampleRate, BlockClock::clock::now());
    lock.lock();
    state->cv.wait_until(lock, deadline, [&]() { return state->stop; });
  }
  if (clocking) setHighResolutionTimer(false);
  state->exited = true;
  state->cv.notify_all();
}
```

After `stepBlock` returns, the thread touches only `state` (kept alive by the
`shared_ptr`) and the local `pacer` before it observes `stop`. It then exits
without re-reading `context->engine`, but still executes plugin code and
cleanup; a detached thread must also finish before its code is unloaded.

### `src/audio/EngineClock.hpp`

`State { std::mutex mutex; std::condition_variable cv; bool stop = false; bool exited = false; }`,
plus members `std::shared_ptr<State> state; std::thread thread;`.

### `src/Tx.cpp`

- Constructor ends with `engineClock = std::make_unique<tx_af::EngineClock>(this);`
- `Tx::~Tx() { engineClock.reset(); stopStreamer(); }` (lines 39-42)
- `Tx::onRemove(const RemoveEvent&) { stopStreamer(); }` (line 67)

### Rack engine facts (Rack 2 source, `src/engine/Engine.cpp`)

- `Engine::stepBlock` takes `std::lock_guard<std::mutex> stepLock(internal->blockMutex);`
  then `SharedLock<SharedMutex> lock(internal->mutex);`.
- `Engine::removeModule(m)` holds `internal->mutex` exclusively, calls
  `removeModule_NoLock(m)` (which dispatches `onRemove` and unsets the master
  if `m` is master), then **releases the lock**.
- `Engine::clear()` holds `internal->mutex` exclusively for the whole of
  `clear_NoLock()`, which does `removeModule_NoLock(module); delete module;`
  for each module. **Modules are deleted while the engine lock is held.**
- `Engine::~Engine()` calls `clear()`, asserts that it is empty, then
  `delete internal` (which frees the mutexes).
- `ModuleWidget::setModule()` (and so `~ModuleWidget`) does
  `APP->engine->removeModule(this->module); delete this->module;`. The delete
  happens **after** the lock is released.
- `Context::~Context` deletes `patch`, then `scene` (widgets, so modules are
  removed via `ModuleWidget`), then `engine`.

### Advisor's analysis (to be confirmed by Step 2)

| Teardown path | Engine lock held during `~Tx`? | Clock thread outcome |
|---|---|---|
| GUI: delete module / clear patch / quit (via `ModuleWidget`) | No | Normal teardown can join after the current `stepBlock` finishes. A timeout is still possible if the thread is delayed for another reason. |
| `Engine::clear()` / `~Engine` with modules that have no widget (headless Rack, test harness) | Yes (exclusive) | A thread waiting for the engine lock inside `stepBlock` cannot finish until `clear()` releases it. The destructor can time out and detach, leaving a potential engine-lifetime hazard. |

Rack's own `core/Audio.cpp` has a device callback that calls `stepBlock`, but
its teardown behavior was not established by this investigation.

### Test harness

Rack-linked tests: `tests/rack/test_*.cpp`, run by
`./tests/run-rack.sh [filter]`, which needs `plugin.so` (`./build-wsl.sh`) and
`$RACK_DIR/libRack.so`. Fixture pattern from
`tests/rack/test_param_interaction.cpp:68-105`:
```cpp
struct Fixture {
  rack::Context context;
  ...
  Fixture() {
    rack::contextSet(&context);
    context.event = new rack::widget::EventState;
    context.engine = new rack::engine::Engine;
    ...
    context.engine->addModule(&engineModule);
  }
  ~Fixture() {
    ...
    context.engine->removeModule(&engineModule);
    rack::contextSet(nullptr);
  }
```
That file's include preamble is
`#include <engine/Engine.hpp>` / `#undef PRIVATE` / `#include <rack.hpp>`.
Use `TEST`, `CHECK` and `CHECK_EQ` from `tests/test.hpp` (`CHECK_EQ` needs
`std::to_string`-able values).

## Commands you will need

| Purpose | Command | Expected on success |
|---|---|---|
| Build plugin | `./build-wsl.sh -j8` | exit 0 (never run two build wrappers at once) |
| Rack-linked tests | `./tests/run-rack.sh engine_clock` | `... tests, 0 failed checks` |
| Rack-free tests | `./tests/run.sh` | all pass |

## Scope

**In scope (Steps 1-3)**:
- `tests/rack/test_engine_clock.cpp` (create)

**In scope only after the decision gate (Step 5), per the chosen option**:
- `src/audio/EngineClock.cpp`, `src/audio/EngineClock.hpp`, `src/Tx.cpp`

**Out of scope**:
- Rack itself (`rack-git`, the SDK).
- `AudioStreamer` / `stopStreamer` ordering.
- `BlockClock` pacing.

## Git workflow

- Current branch, or `advisor/007-engine-clock-teardown` if asked.
- **Do not commit.** The maintainer reviews and commits.

## Steps

### Step 1: Confirm the Rack facts against the Rack tree you build with

`echo $RACK_DIR` names the tree. If it is a source tree (it has `src/`), run:
```bash
grep -n "void Engine::clear()" -A4 "$RACK_DIR/src/engine/Engine.cpp"
grep -n "void ModuleWidget::setModule" -A7 "$RACK_DIR/src/app/ModuleWidget.cpp"
grep -n "void Engine::stepBlock" -A6 "$RACK_DIR/src/engine/Engine.cpp"
```
**Verify**: `clear()` takes `std::lock_guard<SharedMutex>` and calls
`clear_NoLock()`. `setModule` calls `removeModule` and then `delete`.
`stepBlock` takes `blockMutex` then a `SharedLock`. If `$RACK_DIR` is the SDK
(headers only), skip this step and say so.

### Step 2: Write a test that measures both teardown paths

Create `tests/rack/test_engine_clock.cpp` with a minimal master module that
owns an `EngineClock`, the same way `Tx` does. Include
`"audio/EngineClock.hpp"`. The class is `tx_af::EngineClock`, and it is
compiled into `plugin.so`.

```cpp
struct ClockedModule : rack::engine::Module {
  std::atomic<int> processed{0};
  std::unique_ptr<tx_af::EngineClock> clock;
  ClockedModule() { config(0, 0, 0, 0); }
  void start() { clock = std::make_unique<tx_af::EngineClock>(this); }
  void process(const ProcessArgs&) override { ++processed; }
  ~ClockedModule() override { clock.reset(); }
};
```

Helper: `waitForSteps(module)` polls up to 2 s, in 5 ms sleeps, until
`processed > 100`, and returns whether it got there.

Tests (each sets up its own `rack::Context` with
`context.engine = new rack::engine::Engine;`, calls
`rack::contextSet(&context)`, and tears down with
`rack::contextSet(nullptr)`. Do NOT `delete context.engine` manually unless
the test needs it; check how `rack::Context::~Context` handles `engine` in your
Rack tree, and avoid a double delete):

1. `engine_clock_steps_the_engine_while_master`: `auto* m = new ClockedModule;`,
   `addModule(m)`, `setMasterModule(m)`, `m->start()` → `waitForSteps(*m)` is
   true. Clean up with `removeModule(m); delete m;`.
2. `engine_clock_joins_quickly_on_widget_style_removal`: same setup, then time
   `engine->removeModule(m); delete m;`. Expect it to take **< 500 ms**,
   meaning no detach.
3. `engine_clock_teardown_under_engine_clear`: same setup, then time
   `engine->clear();` (this deletes `m` under the lock). Run it 20 times in a
   loop (new module each time). Count iterations that took ≥ 1 s.
   **Don't CHECK the count.** Report it as a slow-clear count, not a proven
   detach count: scheduler delays could also make a clear take that long.
   After each iteration,
   `sleep_for(50ms)` before the next, so a detached thread can drain while the
   engine is still alive.

**Verify**: `./build-wsl.sh -j8` then `./tests/run-rack.sh engine_clock` →
tests 1-2 pass (`0 failed checks`), and test 3 prints a slow-clear count.
Record the count.

### Step 3: Interpret

- A slow clear is consistent with the destructor timeout, but elapsed time
  alone does not establish that a thread detached or that use-after-free
  occurred.
- A zero count does not prove that the timeout path is unreachable.
- The 50 ms delay is not a synchronization guarantee that a detached thread
  has exited. Do not infer safety from the delay.

On the current Rack source, three runs observed **1/20, 0/20, 0/20** slow
clears. The source confirms that `Engine::clear()` deletes modules under the
engine lock and `stepBlock()` takes that lock shared.

### Step 4: Decision gate. STOP and report

Report the three slow-clear counts and the Step 1 confirmation. **Do not
change `src/` until the operator chooses a path.** Neither B nor C below
eliminates the case where the clock is already blocked in `stepBlock()`, so
neither is a complete fix for the suspected lifetime hazard.

- **Option A (doc only, S)**: clarify the destructor comment without claiming
  that a timeout is impossible on other removal paths. Keep test 3 as a printed
  diagnostic.
- **Option B (no-step-after-stop, S/M)**: in `run()`, re-check `state->stop`
  under `state->mutex` immediately *before* `engine->stepBlock(frames)` and
  exit if set. This narrows the window to a thread already blocked inside
  `stepBlock`. It doesn't close it.
- **Option C (stop before destruction, M)**: stop the clock thread from
  `Tx::onRemove` (dispatched by `removeModule_NoLock`, *under* the engine
  lock). Set `stop` without waiting, so the next loop iteration exits. Then
  `~EngineClock` joins with the same 1 s timeout. On its own this doesn't
  unblock a thread waiting on the engine lock, so pair it with Option B.

### Step 5 (only after the operator chooses): implement the chosen option

Before implementing a fix, define how it eliminates or safely manages an
already-blocked `stepBlock()` call and how that behavior will be tested. The
slow-clear count is not a reliable assertion of thread lifetime or safety.

**Verify**: `./build-wsl.sh -j8` → exit 0; `./tests/run-rack.sh` → all pass;
`./tests/run.sh` → all pass.

## Test plan

- `tests/rack/test_engine_clock.cpp`: two asserted tests (the clock steps the
  engine; widget-style removal completes in < 500 ms) and one diagnostic (the
  slow-clear count under `Engine::clear()`, not a detach count).
- Manual check for the maintainer (GUI): make Tx master, delete it, undo, and
  quit Rack. `log.txt` should not contain
  `engine clock thread busy at teardown`.

## Done criteria

Investigation phase:
- Characterization tests and three timing runs were completed.
- The maintainer accepted the unresolved risk; production behavior is unchanged.
- The status row is `DONE (risk accepted)`.

## STOP conditions

- Step 4 always (decision gate), unless the operator already picked an option.
- `tx_af::EngineClock` isn't linkable from the test (symbol not exported
  from `plugin.so`). Report it. Don't change visibility flags.
- The test hangs (a deadlock in `Engine::clear()`): kill it after 30 s and
  report. That is itself an important finding.
- The Rack tree's `Engine::clear` / `ModuleWidget::setModule` differ from the
  facts above.

## Maintenance notes

- A stop request in `onRemove` alone cannot unblock a thread already waiting
  inside `stepBlock()`.
- Deleting modules outside the engine lock would avoid the observed
  lock-held deletion path, but does not prove all timeouts impossible.
