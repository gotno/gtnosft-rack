#include "ModuleStructureBundler.hpp"
#include "../../util/Util.hpp"
#include "../../util/ParamVisibility.hpp"
#include "../../util/SliderOverrides.hpp"
#include "../../texture/Catalog.hpp"
#include "../../texture/ConnectedWidgetCache.hpp"
#include "../../bench/Bench.hpp"

ModuleStructureBundler::ModuleStructureBundler(
  const std::string& _pluginSlug,
  const std::string& _moduleSlug
): Bundler("ModuleStructureBundler"),
  id(structureIdCounter),
  pluginSlug(_pluginSlug),
  moduleSlug(_moduleSlug)
{
  BENCH(bench::time_point buildStart = bench::clock::now();)
  rack::plugin::Model* model = gtnosft::util::findModel(pluginSlug, moduleSlug);
  rack::app::ModuleWidget* moduleWidget =
    gtnosft::util::makeConnectedModuleWidget(model);
  if (!moduleWidget) return;

  rack::math::Vec panelSize = gtnosft::util::vec2cm(moduleWidget->box.size);

  if (shouldLog) {
    INFO("ModuleStructureBundler: %s:%s", pluginSlug.c_str(), moduleSlug.c_str());
    INFO("  panel: %f/%f", panelSize.x, panelSize.y);
  }

  addLightMessages(moduleWidget);
  {
    ProbeWidgets probes(moduleWidget);
    addParamMessages(moduleWidget, probes);
    addPortMessages(moduleWidget, probes);
  }

  int64_t textureId = Catalog::pullPanelId(moduleWidget);

  messages.emplace(
    messages.begin(),
    "/set/module/structure",
    [=, this](osc::OutboundPacketStream& pstream) {
      pstream << id
        << pluginSlug.c_str()
        << moduleSlug.c_str()
        << panelSize.x
        << panelSize.y
        << textureId // Panel
        << numParams
        << numInputs
        << numOutputs
        << numLights
        ;
    }
  );

  {
    // includes removing the module from the engine. the widget is kept for
    // the slider and switch texture requests that follow a structure
    BENCH(
      static bench::Tally& deleteWidget =
        bench::tally("module_structure.delete_widget");
      bench::ScopedTally timer(deleteWidget);
    )
    gtnosft::connected_widgets::adopt(moduleWidget);
  }
  ++structureIdCounter;

  BENCH(
    float buildMs = std::chrono::duration<float, std::milli>(
      bench::clock::now() - buildStart
    ).count();
    bench::sample("module_structure.build_ms", buildMs);
    if (buildMs > 50.f)
      INFO("bench: slow module structure %s:%s took %.1f ms",
        pluginSlug.c_str(), moduleSlug.c_str(), buildMs);
  )
}

void ModuleStructureBundler::addLightMessage(const LightGroup& group) {
  rack::app::LightWidget* lightWidget = group.front();
  int32_t paramId = group.paramId;
  rack::math::Vec size = gtnosft::util::vec2cm(lightWidget->box.size);
  rack::math::Vec pos = gtnosft::util::vec2cm(lightWidget->box.pos);
  int32_t lightId = numLights;
  bool defaultVisible = group.isVisible();
  std::string bgColorHex = rack::color::toHexString(group.bgColor());

  if (shouldLog) {
    if (paramId == -1) INFO("  - light %d", lightId);
    if (paramId != -1) INFO("  - light %d (param %d)", lightId, paramId);
    if (group.widgets.size() > 1)
      INFO("    (%zu stacked widgets)", group.widgets.size());
  }

  messages.emplace_back(
    "/set/module/structure/light",
    [this, lightId, paramId, size, pos, defaultVisible, bgColorHex](
      osc::OutboundPacketStream& pstream
    ) {
      // TODO: we're assuming lights with a perfectly square size are
      //       circular. we should render the widget and check for
      //       transparent corners instead, because some square lights
      //       are probably rectangles
      LightShape lightShape =
        // "basically zero"
        size.x - size.y >= 0.f && size.x - size.y < 0.01f
          ? LightShape::Round
          : LightShape::Rectangle;

      pstream << id
        << lightId
        << paramId
        << (int32_t)lightShape
        << size.x
        << size.y
        << pos.x
        << pos.y
        << defaultVisible
        << bgColorHex.c_str()
        ;
    }
  );

  ++numLights;
}

void ModuleStructureBundler::addLightMessages(rack::app::ModuleWidget* moduleWidget) {
  for (const LightGroup& group : collectLightGroups(moduleWidget))
    addLightMessage(group);
}

void ModuleStructureBundler::addParamMessages(
  rack::app::ModuleWidget* moduleWidget,
  ProbeWidgets& probes
) {
  int32_t paramId;
  ParamType type;
  rack::math::Vec size, pos;
  std::string name, description;
  float defaultValue, minValue, maxValue;
  bool defaultVisible, snap;

  rack::app::SvgSlider* sliderWidget;
  rack::app::Knob* knobWidget;
  rack::app::Switch* switchWidget;

  auto visibility = gtnosft::param_visibility::collect(moduleWidget);
  for (rack::app::ParamWidget* & paramWidget : moduleWidget->getParams()) {
    rack::engine::ParamQuantity* pq = paramWidget->getParamQuantity();

    paramId = pq->paramId;
    size = gtnosft::util::vec2cm(paramWidget->box.size);
    pos = gtnosft::util::vec2cm(paramWidget->box.pos);

    // struct
    name = pq->getLabel(); // (name or #<paramId>)
    description = pq->getDescription();
    defaultValue = pq->getDefaultValue();
    minValue = pq->getMinValue();
    maxValue = pq->getMaxValue();
    defaultVisible = visibility.at(paramWidget);
    snap = pq->snapEnabled;

    type = ParamType::Unknown;
    sliderWidget = NULL;
    knobWidget = NULL;
    switchWidget = NULL;

    if (needsParamTypeOverride(paramId)) {
      type = getParamTypeOverride(paramId);
      if (type == ParamType::Switch || type == ParamType::Button) {
        switchWidget = dynamic_cast<rack::app::Switch*>(paramWidget);
      } else if (type == ParamType::Knob) {
        knobWidget = dynamic_cast<rack::app::Knob*>(paramWidget);
      } else if (type == ParamType::Slider) {
        sliderWidget = dynamic_cast<rack::app::SvgSlider*>(paramWidget);
      }
    }

    if (!needsParamTypeOverride(paramId)) {
      type = classifyParam(paramWidget);

      if (type == ParamType::Slider) {
        sliderWidget = dynamic_cast<rack::app::SvgSlider*>(paramWidget);
      } else if (type == ParamType::Knob) {
        knobWidget = dynamic_cast<rack::app::Knob*>(paramWidget);

        // sometimes a knob is not a knob (looking at you, Surge),
        // but functionally, that's the best way to represent it.
        // if x and y aren't equal, use the smaller of the two.
        size = size.x > size.y ? rack::math::Vec(size.y) : rack::math::Vec(size.x);
      } else if (type == ParamType::Button || type == ParamType::Switch) {
        switchWidget = dynamic_cast<rack::app::Switch*>(paramWidget);
      }
    }

    if (type == ParamType::Unknown) {
      WARN(
        "ModuleStructureBundler unable to determine ParamType for %s:%s paramId %d",
        pluginSlug.c_str(),
        moduleSlug.c_str(),
        paramId
      );
      continue;
    }

    if (shouldLog) {
      std::string typeString;
      switch(type) {
        case ParamType::Button:
          typeString = "button";
          break;
        case ParamType::Switch:
          typeString = "switch";
          break;
        case ParamType::Knob:
          typeString = "knob";
          break;
        case ParamType::Slider:
          typeString = "slider";
          break;
        case ParamType::Unknown:
          typeString = "???";
          break;
      }
      INFO("  - param %d (%s) %s", paramId, typeString.c_str(), name.c_str());
      INFO(
        "    min/max val %f/%f (default %f) %s",
        minValue, maxValue, defaultValue, snap ? "snap" : ""
      );
    }

    messages.emplace_back(
      "/set/module/structure/param",
      [=, this](osc::OutboundPacketStream& pstream) {
        pstream << id
          << paramId
          << (int32_t)type
          << name.c_str()
          << description.c_str()
          << size.x
          << size.y
          << pos.x
          << pos.y
          << defaultValue
          << minValue
          << maxValue
          << defaultVisible
          << snap
          ;
      }
    );
    ++numParams;

    if (type == ParamType::Knob && knobWidget) {
      // some knobs do min/max angle some other way?
      bool needsAngleOverride = false;
      if (pq->isBounded()) { // NOT an infinite encoder
        // BUT has default minAngle/maxAngle
        needsAngleOverride =
          knobWidget->minAngle == -float(M_PI) &&
          knobWidget->maxAngle == float(M_PI);
      }
      float minAngle = needsAngleOverride ? -0.75f * M_PI : knobWidget->minAngle;
      float maxAngle = needsAngleOverride ? 0.75f * M_PI : knobWidget->maxAngle;

      if (shouldLog) {
        INFO("    min/max angle %f/%f (actual)", knobWidget->minAngle, knobWidget->maxAngle);
      }

      std::vector<int64_t> textureIds =
        Catalog::pullIds(ParamType::Knob, knobWidget, probes);

      messages.emplace_back(
        "/set/module/structure/param/knob",
        [=, this](osc::OutboundPacketStream& pstream) {
          pstream << id
            << paramId
            << minAngle
            << maxAngle
            << textureIds[0] // Knob_bg
            << textureIds[1] // Knob_mg
            << textureIds[2] // Knob_fg
            ;
        }
      );
    }

    std::optional<gtnosft::slider_overrides::Geometry> sliderGeometry;
    if (type == ParamType::Slider) {
      if (sliderWidget) {
        sliderGeometry = {
          sliderWidget->handle->getBox().size,
          sliderWidget->minHandlePos,
          sliderWidget->maxHandlePos,
          sliderWidget->horizontal
        };
      } else {
        sliderGeometry = gtnosft::slider_overrides::find(paramWidget);
      }
    }

    if (sliderGeometry) {
      rack::math::Vec handleSize =
        gtnosft::util::vec2cm(sliderGeometry->handleSize);
      rack::math::Vec minHandlePos =
        gtnosft::util::vec2cm(sliderGeometry->minHandlePos);
      rack::math::Vec maxHandlePos =
        gtnosft::util::vec2cm(sliderGeometry->maxHandlePos);
      bool horizontal = sliderGeometry->horizontal;

      if (shouldLog) {
        INFO("    %s", horizontal ? "horizontal" : "vertical");
      }

      std::vector<int64_t> textureIds =
        Catalog::pullIds(ParamType::Slider, paramWidget, probes);

      messages.emplace_back(
        "/set/module/structure/param/slider",
        [=, this](osc::OutboundPacketStream& pstream) {
          pstream << id
            << paramId
            << handleSize.x
            << handleSize.y
            << minHandlePos.x
            << minHandlePos.y
            << maxHandlePos.x
            << maxHandlePos.y
            << horizontal
            << textureIds[0] // Slider_track
            << textureIds[1] // Slider_handle
            ;
        }
      );
    }

    if (type == ParamType::Button && switchWidget) {
      bool momentary = switchWidget->momentary;

      if (shouldLog) {
        INFO("    %s", momentary ? "momentary" : "latch");
      }

      std::vector<int64_t> textureIds =
        Catalog::pullIds(ParamType::Button, switchWidget, probes);

      messages.emplace_back(
        "/set/module/structure/param/button",
        [=, this](osc::OutboundPacketStream& pstream) {
          pstream << id
            << paramId
            << momentary
            ;

          for (int64_t textureId : textureIds) {
            pstream << textureId; // Switch_frame
          }
        }
      );
    }

    if (type == ParamType::Switch) {
      int numFrames = maxValue - minValue + 1;

      if (shouldLog) {
        INFO("    %d frames", numFrames);
      }

      std::vector<int64_t> textureIds =
        Catalog::pullIds(ParamType::Button, paramWidget, probes);

      messages.emplace_back(
        "/set/module/structure/param/switch",
        [=, this](osc::OutboundPacketStream& pstream) {
          pstream << id
            << paramId
            << numFrames
            ;

          for (int64_t textureId : textureIds) {
            pstream << textureId; // Switch_frame
          }
        }
      );
    }
  }
}

void ModuleStructureBundler::addPortMessages(
  rack::app::ModuleWidget* moduleWidget,
  ProbeWidgets& probes
) {
  int32_t portId;
  PortType type;
  rack::math::Vec size, pos;
  std::string name, description;
  bool defaultVisible;

  for (rack::app::PortWidget* portWidget : moduleWidget->getPorts()) {
    portId = portWidget->portId;
    type =
      portWidget->type == rack::engine::Port::INPUT
        ? PortType::Input
        : PortType::Output;
    size = gtnosft::util::vec2cm(portWidget->box.size);
    pos = gtnosft::util::vec2cm(portWidget->box.pos);
    name = portWidget->getPortInfo()->name;
    description = portWidget->getPortInfo()->description;
    defaultVisible = portWidget->isVisible();

    if (shouldLog) {
      INFO(
        "  - port %d (%s) %s",
        portId, type == PortType::Input ? "input" : "output", name.c_str()
      );
    }

    int64_t textureId = Catalog::pullId(type, portWidget, probes);

    messages.emplace_back(
      "/set/module/structure/port",
      [=, this](
        osc::OutboundPacketStream& pstream
      ) {
        pstream << id
          << portId
          << (int32_t)type
          << name.c_str()
          << description.c_str()
          << size.x
          << size.y
          << pos.x
          << pos.y
          << defaultVisible
          << textureId // Port_input | Port_output
          ;
      }
    );
    if (type == PortType::Input) ++numInputs;
    if (type == PortType::Output) ++numOutputs;
  }
}

ParamType ModuleStructureBundler::classifyParam(
  rack::app::ParamWidget* paramWidget
) {
  if (dynamic_cast<rack::app::SvgSlider*>(paramWidget)) return ParamType::Slider;
  // a SliderKnob that draws itself would otherwise be taken for a Knob
  if (gtnosft::slider_overrides::find(paramWidget)) return ParamType::Slider;
  if (dynamic_cast<rack::app::Knob*>(paramWidget)) return ParamType::Knob;

  if (auto* switchWidget = dynamic_cast<rack::app::Switch*>(paramWidget)) {
    auto* svgSwitchWidget = dynamic_cast<rack::app::SvgSwitch*>(paramWidget);
    bool latch = svgSwitchWidget && svgSwitchWidget->latch;
    return switchWidget->momentary || latch
      ? ParamType::Button
      : ParamType::Switch;
  }

  rack::engine::ParamQuantity* pq = paramWidget->getParamQuantity();
  if (!pq) return ParamType::Unknown;

  float minValue = pq->getMinValue();
  float maxValue = pq->getMaxValue();
  bool integerBounds =
    std::isfinite(minValue) && std::isfinite(maxValue) &&
    minValue == std::round(minValue) && maxValue == std::round(maxValue);
  return integerBounds ? ParamType::Switch : ParamType::Unknown;
}

bool ModuleStructureBundler::needsParamTypeOverride(int paramId) {
  return (bool)paramTypeOverrides.count(
    std::make_tuple(pluginSlug, moduleSlug, paramId)
  );
}

ParamType ModuleStructureBundler::getParamTypeOverride(int paramId) {
  return paramTypeOverrides.at(
    std::make_tuple(pluginSlug, moduleSlug, paramId)
  );
}
