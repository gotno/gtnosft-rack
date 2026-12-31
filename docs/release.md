# Releasing

Pushing a `v*` tag builds, tests and publishes a GitHub release. There is no
separate release step. Everything is defined in
[`.github/workflows/build-plugin.yml`](../.github/workflows/build-plugin.yml).

## Steps

The examples use `2.0.4`; substitute the version you are releasing.

1. Set `version` in `plugin.json` to the new version (no `v` prefix) and commit.
2. Push `main` and wait for CI to pass:

   ```sh
   git push origin main
   gh run list --branch main --limit 1
   ```

3. Tag that commit and push the tag. The tag must be `v` followed by the exact
   version in `plugin.json`:

   ```sh
   git tag v2.0.4
   git push origin v2.0.4
   ```

4. Once the tag's run finishes, check the release and its files:

   ```sh
   gh release view v2.0.4
   ```

   There should be a `.vcvplugin` file for each of the four platforms: Windows
   x64, Linux x64, macOS x64 and macOS arm64.

5. Edit the generated release notes if needed, for example to remove internal
   commits.

## What CI runs

These jobs run on every push, including tag pushes, and on pull requests:

| Job | What it does |
| --- | --- |
| `modify-plugin-version` | Appends the short commit hash to the version for non-tag builds. Tag builds keep the exact version. |
| `test` | Runs the Rack-free C++ tests, build lock tests, OSC address check and bench analysis tests. |
| `rack-tests` | Builds the plugin against the Rack SDK and runs the headless widget tests. |
| `build` | Builds win-x64 and lin-x64 in the Rack plugin toolchain container. |
| `build-mac` | Builds mac-x64 and mac-arm64. |

The `publish` job runs only for `v*` tags, and only after `test`, `rack-tests`,
`build` and `build-mac` all pass. It:

1. Checks that the tag matches the version in `plugin.json`.
2. Generates release notes listing every non-merge commit since the previous `v*`
   tag, each with its linked hash and subject line, plus a link to the full
   comparison.
3. Creates a public (non-draft) GitHub release named `Release <tag>` with those
   notes.
4. Attaches the `.vcvplugin` files from all four builds.

## If the release fails

A failed test, build or version check stops the release from being created, but
the tag stays on GitHub.

- **Flaky failure:** rerun the failed jobs.

  ```sh
  gh run rerun <run-id> --failed
  ```

- **Code fix or version mismatch:** delete the tag, commit and push the fix, then
  tag the fixed commit.

  ```sh
  git tag -d v2.0.4
  git push origin :refs/tags/v2.0.4
  ```

The version check runs in `publish`, so a mismatch only shows up after all the
builds have finished.

## VCV Library

The workflow publishes to GitHub only. It does not submit anything to the VCV
Library.
