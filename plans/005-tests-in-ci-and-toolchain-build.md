# Plan 005: Gate CI publishing and local release builds on tests

## Status

- **Priority**: P2
- **Effort**: M
- **Risk**: MED (shared build locking and release scripts)
- **Depends on**: plan 001 (`tools/check_api_addresses.py`)
- **Originally planned at**: `e444a8f`
- **Refreshed against**: `f74d30b`

## Context and decisions

CI builds the plugin but does not run its tests. The local toolchain scripts
also cross-build without a test gate. The original plan's SDK version and
locking assumptions drifted: CI now uses Rack SDK 2.6.6, and the old
`build-common.sh` both used a non-atomic check-then-create lock and removed
another process's lock when acquisition failed.

The maintainer approved making publishing depend on both test jobs, defaulting
the toolchain scripts to the main checkout with a `PLUGIN_DIR` override, and
removing and rebuilding existing release packages. The maintainer also approved
atomic locking and rejecting checkouts that do not yet support the new lock
protocol. The current main checkout must receive the lock change before it can
be used by the updated toolchain scripts.

## Scope

- `.github/workflows/build-plugin.yml`: add `test` and `rack-tests` jobs;
  include both in `publish.needs`. Leave the existing build jobs unchanged.
- `build-common.sh`: acquire `.build-lock` atomically and release only a lock
  owned by the current process. Mark the new protocol.
- `tests/test_build_lock.py`: exercise lock ownership and contention.
- `../rack-plugin-toolchain/build.sh` and `clean.sh`: honor `PLUGIN_DIR`,
  reject older lock protocols, and serialize access to both the selected
  checkout and the shared toolchain output.
- `../rack-plugin-toolchain/clean`: remove the untracked duplicate that
  shadows the toolchain's `make clean` goal.

Do not edit other files in the toolchain repository, the Rack SDK, or the
main checkout. The maintainer reviews and commits; do not commit.

## Implementation

1. Change the shared build lock to exclusive creation using Bash noclobber.
   Track ownership and only remove the lock on exit if acquired. Preserve a
   lock belonging to another process. Use an absolute lock path so cleanup
   remains correct after changing directories.
2. Add the Rack-free, lock, address-check, and bench-analysis tests to CI.
   Add a separate Rack-linked test job using the existing Rack SDK version.
   Make publishing require both test jobs and the existing build jobs.
3. Default local scripts to `../gtnosft-rack`; allow `PLUGIN_DIR` to select
   another checkout. Reject targets without `BUILD_LOCK_PROTOCOL=1` before
   running any build or cleanup. Use the selected checkout's shared lock and
   a separate atomic toolchain lock for its shared output directory.
4. Run the native build and test gate before cross-building. Retain the
   explicit `--skip-tests` packaging option. Ensure a failed test stops
   before cross-building. `clean.sh` uses `plugin-build-clean` and respects
   both locks.
5. Run the verification commands below. The cross-build removes generated
   plugin build artifacts and replaces packages in the toolchain output.
   Never run build wrappers concurrently.

## Verification

| Purpose | Command | Expected result |
|---|---|---|
| Lock tests | `python3 -m unittest discover -s tests -p test_build_lock.py` | all pass |
| Rack-free tests | `./tests/run.sh` | zero failed checks |
| Native build | `./build-wsl.sh -j8` | exit 0 |
| Rack-linked tests | `./tests/run-rack.sh` | zero failed checks |
| Address check | `python3 tools/check_api_addresses.py` | `OK: ... addresses match` |
| Bench analysis | `(cd tools/bench && python3 -m unittest -q test_audio_analysis)` | `OK` |
| Shell syntax | `bash -n build-common.sh ../rack-plugin-toolchain/{build,clean}.sh` | exit 0 |
| Workflow syntax | `python3 -c "import yaml; yaml.safe_load(open('.github/workflows/build-plugin.yml'))"` | exit 0 |
| Clean and rebuild | `PLUGIN_DIR="$PWD" ../rack-plugin-toolchain/clean.sh` then `PLUGIN_DIR="$PWD" ../rack-plugin-toolchain/build.sh` | four release packages, no locks left |

Additionally test the toolchain scripts with a temporary fake checkout and fake
external commands: a failing test must prevent packaging, an existing checkout
or toolchain lock must survive a rejected attempt, an old lock protocol must
be rejected, and `--skip-tests` must only package.

## Maintenance

- The local scripts intentionally reject an unupgraded checkout, including the
  default main checkout until the atomic lock change is integrated there.
- If `OPUS_CMAKE_FLAGS` changes in the Makefile, update the CI test job's
  corresponding CMake options.
- A stale `.build-lock` or `.gtnosft-build-lock` must only be removed after
  confirming that no associated build is running.
- Test job success on GitHub Actions can only be confirmed by an actual CI run.
