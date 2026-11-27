# Bogaudio param compatibility: custom-drawn knobs, buttons and sliders

## Goal

Make three kinds of Bogaudio param widget work in RackSim:

1. The small knobs in Matrix88 render black.
2. Buttons such as those in MX88M and Switch1616 are not collected at all.
3. Sliders are collected as knobs.

Prefer fixes that recognise the widget generically over a list of
plugin/module/paramId combinations.

## Status

The root causes come from reading the Bogaudio, Rack and RackSim sources.
Nothing has been run against Bogaudio yet, so each cause is a trace, not a
reproduction. No code has been written.

## Shared cause

The collector (`ModuleStructureBundler::addParamMessages`) and the renderer
(`Renderer::renderKnob`, `renderSlider`, `renderSwitch`) assume Rack's stock
widget anatomy: `SvgKnob`, `SvgSlider`, `Switch`/`SvgSwitch`, each with a
`FramebufferWidget` child holding known sub-widgets. Bogaudio derives these
widgets from `Knob`, `SliderKnob` and `ParamWidget` directly and draws them
itself.

| Bogaudio widget | Base | Used by | Today |
|---|---|---|---|
| `IndicatorKnob19` | `Knob` | Matrix18/44/88 | Collected as a knob with texture ids `-1, -1, -1` |
| `SoloMuteButton` | `ParamWidget` | MX88M, mixers | Skipped as `ParamType::Unknown` |
| `InvertingIndicatorButton9/18` | `ParamWidget` | Switch44/88/1616 and others | Skipped |
| `StatefulButton9/18` | `ParamWidget` | 14 module files | Skipped |
| `VUSlider`, `VUSlider151` | `SliderKnob` | 7 module files | Collected as a knob |

## Decisions

| Topic | Decision |
|---|---|
| Knob without layers | Render the whole knob at its zero angle as the midground. The indicator colour is dropped. |
| Bare `ParamWidget` | A switch, whatever the position count. Requires integer min and max. No cap on frame count. |
| Bare `ParamWidget` rendering | When the widget has no framebuffer child, render the widget itself. |
| `SliderKnob` that is not `SvgSlider` | Class-name registry with hard-coded handle geometry, with entries for `bogaudio::VUSlider` and `bogaudio::VUSlider151`. |
| `StatefulButton` pressed look | Not shown for now. All frames are the unpressed image. |
| Protocol | No message format change. No `API.md` change. |
| RackSim | One fix: the switch actor accepts repeated frame texture ids. |

## 1. Matrix88 knobs render black

### Root cause

`KnobMatrixModuleWidget::createKnob` creates an `IndicatorKnob19`
(`matrix_base.cpp:215`). It derives from `Knob`, not `SvgKnob`. Its
framebuffer holds a `CircularShadow` and one `IKWidget` that draws the whole
knob with NanoVG (`widgets.cpp:228-242`).

`Renderer::renderKnob` identifies layers by position relative to a
`TransformWidget` child (`Renderer.cpp:451-466`). There is none, so background,
midground and foreground all come back empty and the knob message carries
`-1` for all three. RackSim has no texture to apply.

Two properties of this knob matter for any fix:

- It applies its own rotation inside `IKWidget::draw` (`nvgRotate`).
- Its fill colour depends on value: orange below zero, green above, with
  alpha equal to the magnitude.

### Options

| Option | How | Tradeoffs |
|---|---|---|
| A. Whole-knob fallback | With no `TransformWidget`, render the whole framebuffer as the midground. | Generic. No protocol or client change. Loses the indicator colour. |
| B. Frame-based knob | Describe "appearance depends on value" and send sampled frames, or let the client re-request on change. | Faithful. Needs a protocol addition and a client change. |
| C. Overlay | Leave such params visible in the overlay render. | Cheap on the wire. Knob motion is tied to the overlay refresh rate. |

### Decision: A

Knob textures are rendered from the unconnected probe widget. There the knob
has no `ParamQuantity`, so `IKWidget` keeps its defaults: angle zero and a
transparent indicator colour. The plain render is already the neutral,
upright knob that the client should rotate.

Known limits:

- No indicator colour. A possible follow-up is to treat these knobs as having
  an attached light.
- The collector substitutes ±0.75π when a bounded knob reports the default
  ±π. This knob actually sweeps ±0.83π, so the drawn angle is slightly short
  at the extremes. The sweep is symmetric in both its bipolar and unipolar
  modes, so a linear map from min/max value is otherwise correct.

## 2. MX88M and Switch1616 buttons are not collected

### Root cause

`SoloMuteButton` (`mixer.hpp:86`), `InvertingIndicatorButton` and
`StatefulButton` derive from `ParamWidget`. The collector tests for
`SvgSlider`, then `Knob`, then `Switch`. All three casts fail, the type is
`Unknown`, and the param is skipped with a warning
(`ModuleStructureBundler.cpp:199-209`).

Rendering would fail next for two of them. `renderSwitch` needs a
`FramebufferWidget` child. `InvertingIndicatorButton` has one;
`SoloMuteButton` and `StatefulButton` hold a bare `SvgWidget` and shadow.

### What RackSim can represent

| | Button (`RSButtonActor`) | Switch (`RSSwitchActor`) |
|---|---|---|
| Frames read | First two only (unpressed, pressed) | Any number |
| Frame shown | Only when value equals min or max | `value - min` |
| Engage | Toggle between min and max | Value + 1, wrapping to min |
| Mesh | Cylinder | Cube |

Both send `/set/param/value` by default. As buttons, the multi-position
widgets would misbehave: `SoloMuteButton` (0..3) would toggle between unmuted
and soloed and never reach muted, and Switch1616 (-1..1) could never return to
off.

### Options

Classification:

| Option | How | Tradeoffs |
|---|---|---|
| A. By elimination | A `ParamWidget` that is not a `Knob` has no drag behaviour in Rack, so it is click-driven. | Generic. Catches all three widgets. Could misclassify an exotic custom control. |
| B. By `SwitchQuantity` | Treat params configured with `configSwitch`/`configButton` as switches. | Misses Switch1616, which uses plain `configParam(-1, 1)` (`matrix_base.cpp:375`). |

Button or switch:

| Option | Tradeoffs |
|---|---|
| Always a latching button | Wrong for more than two positions, as above. |
| Split by position count | Two-position params become buttons on the round mesh. Nothing else is gained, and the same widget class gets different meshes on different modules. |
| Always a switch | One rule. A two-position switch behaves exactly like a latching button in RackSim. Round two-state buttons sit on the cube mesh. |

### Decision: A, always a switch

A bare `ParamWidget` whose min and max are both integers is a switch with
`max - min + 1` frames. The frame count is not capped. One with non-integer
bounds stays `Unknown` and is skipped with the existing warning.

This agrees with the existing rule for stock widgets, which are sent as
buttons only when they are `momentary` or `latch`. A bare `ParamWidget` has
neither flag.

Resulting behaviour with direct value writes:

| Widget | Sent as | Cycle |
|---|---|---|
| `SoloMuteButton` | Switch, 4 frames | unmuted → muted → soloed → soloed (last two look the same) |
| `InvertingIndicatorButton` | Switch, 3 frames | inverted → off → on |
| `StatefulButton` | Switch, 2–7 frames | Same order as the widget's own press handling |

Switch1616's row and column exclusivity runs from the widget's `onChange`, so
it still applies to direct value writes.

Rendering: when there is no framebuffer child, render the param widget itself
through a wrapper. `WidgetContainer` already draws layer 1, which is required
because these widgets draw only in layer 1 when lit.

Implementation notes:

- The switch branch currently emits only when the `rack::app::Switch*` cast
  succeeded. It needs to accept a plain `ParamWidget`.
- The param widget already has a parent. Wrapping it for a render has to
  account for that.
- The widget's own `CircularShadow` child must be hidden for the render.

RackSim change: frames that look identical share a texture id, as with the
two soloed frames of `SoloMuteButton` and every frame of `StatefulButton`.
`RSSwitchActor::SetTexture` stored coordinates only for the first frame with
a given id, so such a switch never counted as fully textured and loaded
without a texture. It now stores them for every matching frame.

Known limits:

- **Continuous bare params.** A click-driven `ParamWidget` with a continuous
  range and integer bounds (say 0..10) still becomes a switch, with one frame
  per integer step. None is known.
- **Switch1616 inverting setting.** A context-menu option changes the param
  minimum between 0 and -1, but structure is cached per module type. Collected
  at -1, the inverted step clamps to off when inverting is disabled. Collected
  at 0, inverted is unreachable from RackSim.
- **Solo by right-click.** Natively solo is a right-click. In RackSim it is
  reached by cycling.
- **Mesh shape.** These round buttons are drawn on RackSim's cube
  mesh. How that looks has not been checked.

### `StatefulButton` pressed look

`StatefulButton` shows its pressed SVG only between `onDragStart` and
`onDragEnd`. It does not depend on value, so every value frame is the
unpressed image.

Rendering the pressed frame is straightforward: call `onDragStart` on the
probe widget, render, call `onDragEnd`, and restore the value that
`onDragStart` advanced. The difficulty is that RackSim chooses a frame from
the value alone, so there is nowhere to show a transient look.

| Option | How | Tradeoffs |
|---|---|---|
| A. Leave flat | All frames unpressed. | Correct at rest. No press feedback. No extra work. |
| B. Transient pressed texture | Send unpressed and pressed; RackSim shows pressed while the param is engaged. | Faithful. Needs a client change. |
| C. Pressed as the max-value frame | Two-state only. | No client change. The button looks stuck down in its second mode, and it does nothing for the multi-position majority. |

Decision: A now, B as a possible follow-up.

Follow-up B need not change the message format. The switch message would be
documented as: when there are exactly two frame textures but more than two
positions, the second texture is the pressed look, not a value frame. RackSim
would need to handle that case, since it currently reads one frame id per
position. Detection could be generic: render any bare `ParamWidget` before and
during a synthetic drag start, and treat a difference as a transient pressed
look.

That convention cannot signal a pressed look for a two-position switch, where
two frames already mean one per position. The two-state `StatefulButton`s
(PEQ6, PEQ14, Additator) would need another signal.

## 3. Sliders are collected as knobs

### Root cause

`VUSlider` derives from `SliderKnob` (`widgets.hpp:219`). `SliderKnob` is a
`Knob` but not an `SvgSlider`, so the collector's first cast fails and the
`Knob` cast succeeds. The existing comment at
`ModuleStructureBundler.cpp:179` flags this case.

`VUSlider` draws its track and handle with NanoVG in one `draw` call. It has
no `background` or `handle` child, no `minHandlePos`/`maxHandlePos`, and no
framebuffer, so neither geometry nor separate textures can be read from it.

### Options

| Option | How | Tradeoffs |
|---|---|---|
| A. Render-diff | Cast to `SliderKnob` first. Render at min and max value, diff the images, and take the two changed boxes as the handle at each end. | Generic for any procedural slider. Two extra renders per slider. The handle texture includes what is behind it. Fails if the boxes overlap or if anything else changes with value. |
| B. Class-name registry | Key on the widget's class name, with hard-coded handle geometry. | Exact and simple. One entry per procedural slider class. |

### Decision: B

`VUSlider` is the only non-SVG `SliderKnob` encountered so far, so the
registry is the smaller commitment. Render-diff remains available if more
appear.

- Key the registry on the widget's exact class name. `VUSlider` and
  `VUSlider151` each have an entry. Matching base classes would need
  compiler-specific type information that is not available on every build
  target.
- Entry: handle 13 px long, spanning the widget's width and travelling its
  full height, vertical, maximum at the top. Positions are derived from the
  widget's size.
- Check for a registry match before the `Knob` cast.

Textures are drawn from the widget directly, with no pixel cropping:

- Handle: draw the widget at its minimum value, offset so the handle fills
  the texture.
- Track: draw the widget twice, clipped. The end the handle covers at minimum
  is taken from a draw at maximum, and the rest from a draw at minimum.
- Moving the handle needs a `ParamQuantity`, so slider textures are now
  rendered from the connected probe widget, for stock `SvgSlider`s as well.
  On-demand slider texture requests therefore create a module, as switch
  frames already do.

`renderSlider` no longer dereferences a failed `SvgSlider` cast; a slider
that is not an `SvgSlider` goes to the registry path.

Known limits:

- The VU meter drawn on the handle is not shown, because params are hidden
  from the overlay render.

## Testing

- Automated tests cover the classification rule and the registry lookup,
  including base-class matching.
- No headless tests against the real Bogaudio widgets.
- The Bogaudio modules themselves are checked by hand in RackSim.

## Out of scope

- Knob indicator colour.
- `StatefulButton` pressed feedback (follow-up B above).
- Restricting synthetic clicks to params known to need them.
- Other Bogaudio widgets not listed here.
