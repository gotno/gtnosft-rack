#include "Catalog.hpp"
#include "Renderer.hpp"
#include "../util/Util.hpp"

// ParamType, PortType
#include "../osc/Bundler/ModuleStructureBundler.hpp"

#include "rapidhash/rapidhash.h"

ProbeWidgets::ProbeWidgets(rack::app::ModuleWidget* _connected):
  connected(_connected) {}

ProbeWidgets::~ProbeWidgets() {
  delete unconnected;
}

rack::app::ModuleWidget* ProbeWidgets::get(TextureType type) {
  if (Renderer::needsParamQuantity(type)) return connected;

  if (!unconnected && !unconnectedFailed) {
    unconnected = gtnosft::util::makeModuleWidget(connected->getModel());
    unconnectedFailed = !unconnected;
  }
  return unconnected;
}

int64_t Catalog::ingest(Breadcrumbs breadcrumbs, ProbeWidgets& probes) {
  rack::app::ModuleWidget* moduleWidget = probes.get(breadcrumbs.textureType);
  if (!moduleWidget) return -1;

  RenderResult render =
    Renderer::renderTexture(breadcrumbs, Recipe(8, 8), moduleWidget);

  if (render.empty() || render.failure()) {
    // INFO("Catalog::ingest %s", render.empty() ? "empty" : "failure");
    return -1;
  }

  uint64_t hash = hashBitmap(render.pixels);

  // INFO("Catalog::ingest cache: %s", registry.contains(hash) ? "hit" : "miss");

  if (!registry.contains(hash)) {
    int64_t textureId = makeId();
    registry.emplace(hash, textureId);
    breadcrumbs.setTextureId(textureId);
    textureBreadcrumbs.emplace(textureId, breadcrumbs);
  }

  delete[] render.pixels;

  return registry.at(hash);
}

uint64_t Catalog::hashBitmap(uint8_t* pixels) {
  return rapidhash(pixels, 256);
}

int64_t Catalog::makeId() {
  int64_t id = -1;
  while (id < 0 || textureBreadcrumbs.contains(id))
    id = gtnosft::util::makeRackId();
  return id;
}

RenderResult Catalog::pullTexture(uint64_t id, Recipe recipe) {
  if (!textureBreadcrumbs.contains(id)) return RenderResult();
  return Renderer::renderTexture(textureBreadcrumbs.at(id), recipe);
}

int64_t Catalog::pullPanelId(rack::app::ModuleWidget* widget) {
  std::string& pluginSlug = widget->getModel()->plugin->slug;
  std::string& moduleSlug = widget->getModel()->slug;

  if (!panelTextureIds.contains(pluginSlug))
    panelTextureIds.emplace(
      pluginSlug,
      std::unordered_map<std::string, int64_t>()
    );

  if (!panelTextureIds.at(pluginSlug).contains(moduleSlug)) {
    int64_t panelTextureId = makeId();

    textureBreadcrumbs.emplace(
      panelTextureId,
      Breadcrumbs(pluginSlug, moduleSlug)
    );
    textureBreadcrumbs.at(panelTextureId).setTextureId(panelTextureId);

    panelTextureIds.at(pluginSlug).emplace(moduleSlug, panelTextureId);
  }

  return panelTextureIds.at(pluginSlug).at(moduleSlug);
}

int64_t Catalog::pullOverlayId(rack::app::ModuleWidget* widget) {
  int64_t moduleId = widget->getModule()->getId();

  if (!overlayTextureIds.contains(moduleId)) {
    int64_t overlayTextureId = makeId();
    textureBreadcrumbs.emplace(
      overlayTextureId,
      Breadcrumbs(moduleId)
    );

    overlayTextureIds.emplace(moduleId, overlayTextureId);
  }

  return overlayTextureIds.at(moduleId);
}

std::vector<int64_t> Catalog::pullIds(
  ParamType type,
  rack::app::ParamWidget* widget,
  ProbeWidgets& probes
) {
  std::vector<int64_t> textureIds;

  switch (type) {
    case ParamType::Knob:
      {
        std::vector<TextureType> types{
          TextureType::Knob_bg,
          TextureType::Knob_mg,
          TextureType::Knob_fg,
        };
        for (TextureType& type : types) {
          textureIds.push_back(Catalog::ingest(
            Breadcrumbs(
              widget->module->model->plugin->slug,
              widget->module->model->slug,
              widget->paramId,
              type
            ),
            probes
          ));
        }
      }
      break;
    case ParamType::Slider:
      {
        std::vector<TextureType> types{
          TextureType::Slider_track,
          TextureType::Slider_handle
        };
        for (TextureType& type : types) {
          textureIds.push_back(Catalog::ingest(
            Breadcrumbs(
              widget->module->model->plugin->slug,
              widget->module->model->slug,
              widget->paramId,
              type
            ),
            probes
          ));
        }
      }
      break;
    case ParamType::Button:
    case ParamType::Switch:
      {
        rack::engine::ParamQuantity* pq = widget->getParamQuantity();
        int numFrames = (int)(pq->getMaxValue() - pq->getMinValue()) + 1;
        for (int frameIdx = 0; frameIdx < numFrames; ++frameIdx) {
          textureIds.push_back(Catalog::ingest(
            Breadcrumbs(
              widget->module->model->plugin->slug,
              widget->module->model->slug,
              widget->paramId,
              TextureType::Switch_frame,
              frameIdx
            ),
            probes
          ));
        }
      }
      break;
    case ParamType::Unknown:
      break;
  }

  return textureIds;
}

int64_t Catalog::pullId(
  PortType portType,
  rack::app::PortWidget* widget,
  ProbeWidgets& probes
) {
  TextureType textureType;
  if (portType == PortType::Input) textureType = TextureType::Port_input;
  if (portType == PortType::Output) textureType = TextureType::Port_output;

  return Catalog::ingest(
    Breadcrumbs(
      widget->module->model->plugin->slug,
      widget->module->model->slug,
      widget->portId,
      textureType
    ),
    probes
  );
}
