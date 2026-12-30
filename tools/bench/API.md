# ctrl benchmarking API Documentation
## API Reference
### Benchmark-only API

These routes are available only in builds compiled with `GTNOSFT_BENCH`.

#### `/bench/reset` and `/bench/report`

Both requests take no arguments.

`/bench/reset` starts a new measurement window and responds with
`/bench/reset/ack`:

| index | type | contents | description |
|---:|---|---|---|
| 0 | int64 | generation | id of the new measurement window |

`/bench/report` responds with these messages:

| Path | Arguments |
|---|---|
| `/bench/report/begin` | `int64` generation, `float` window seconds |
| `/bench/stat` | `string` name, `int32` count, `float` mean, min, p50, p95, p99, max |
| `/bench/counter` | `string` name, `int64` value |
| `/bench/texture` | `int64` texture id, `string` kind, `int32` completed, `int32` failed, `float` fps |
| `/bench/report/end` | `int32` total message count, including this message |

#### `/bench/detached_renders`

Takes no arguments. For each distinct module model in the patch, renders every
slider and switch texture from a module that is in the engine and from modules
that are not, and compares the pixels. Each model is checked on its own UI
frame, and its name is written to Rack's log before it starts.

| Path | Arguments |
|---|---|
| `/bench/detached_renders/begin` | `int32` number of models to check |
| `/bench/detached_renders/model` | `string` plugin slug, `string` module slug, `int32` built (0 if a widget could not be created), `int32` textures compared, `int32` textures that differ |
| `/bench/detached_renders/diff` | `string` plugin slug, `string` module slug, `int32` param id, `string` kind (`slider_track`, `slider_handle`, `switch_frame`), `int32` frame index, `int32` reuse, `int32` handoff, `int32` miss |
| `/bench/detached_renders/end` | `int32` number of models checked |

One `diff` message is sent per texture where any comparison differs. Each of
the last three values is a count of differing pixels, or `-1` if the two
renders differ in status or size:

- `reuse`: a second render from the same widget, module still in the engine.
- `handoff`: the same widget after its module is removed from the engine.
- `miss`: a new widget whose module was never added to the engine.

#### Benchmark toggles

Each toggle request takes one `int32` argument (`0` = disabled, nonzero =
enabled) and responds at the request path plus `/ack` with the resulting
`int32` state.

| Request path |
|---|
| `/bench/overlay_cache` |
| `/bench/connected_widget_cache` |
| `/bench/prep_worker` |
| `/bench/adaptive_retry` |
| `/bench/back_pressure` |
| `/bench/heartbeat_direct` |
| `/bench/action_budget` |
| `/bench/supersede` |
| `/bench/chunk_pacing` |

---
