#pragma once

#include "Bundler.hpp"
#include "LightGroups.hpp"

#include <tuple>

struct ProbeWidgets;

enum class ParamType {
  Unknown, Knob, Slider, Button, Switch
};

enum class PortType {
  Unknown, Input, Output
};

enum class LightShape {
  Unknown, Round, Rectangle
};

struct ModuleStructureBundler : Bundler {
  ModuleStructureBundler(
    const std::string& pluginSlug,
    const std::string& moduleSlug
  );

  static inline int32_t structureIdCounter = 0;
  int32_t id;

  std::string pluginSlug, moduleSlug;

  typedef std::tuple<std::string, std::string, int> ParamTuple;
  std::map<ParamTuple, ParamType> paramTypeOverrides = {
    {{"Befaco", "Muxlicer", 0}, ParamType::Switch}
  };
  static ParamType classifyParam(rack::app::ParamWidget* paramWidget);

  bool needsParamTypeOverride(int paramId);
  ParamType getParamTypeOverride(int paramId);

  int32_t numParams{0}, numInputs{0}, numOutputs{0}, numLights{0};

  bool shouldLog{false};

  void addLightMessages(rack::app::ModuleWidget* moduleWidget);
  void addLightMessage(const LightGroup& group);
  void addParamMessages(
    rack::app::ModuleWidget* moduleWidget,
    ProbeWidgets& probes
  );
  void addPortMessages(
    rack::app::ModuleWidget* moduleWidget,
    ProbeWidgets& probes
  );
};
