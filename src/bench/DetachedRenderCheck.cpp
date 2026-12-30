#include "DetachedRenderCheck.hpp"

#ifdef GTNOSFT_BENCH

#include <cstring>

#include "rack.hpp"

#include "../osc/Bundler/ModuleStructureBundler.hpp"
#include "../texture/Catalog.hpp"
#include "../texture/Renderer.hpp"
#include "../util/Util.hpp"

namespace bench {

static std::vector<Breadcrumbs> connectedTextures(
  rack::app::ModuleWidget* moduleWidget
) {
  const std::string& pluginSlug = moduleWidget->model->plugin->slug;
  const std::string& moduleSlug = moduleWidget->model->slug;

  std::vector<Breadcrumbs> crumbs;
  for (rack::app::ParamWidget* paramWidget : moduleWidget->getParams()) {
    rack::engine::ParamQuantity* pq = paramWidget->getParamQuantity();
    if (!pq) continue;

    switch (ModuleStructureBundler::classifyParam(paramWidget)) {
      case ParamType::Slider:
        for (TextureType type : {TextureType::Slider_track, TextureType::Slider_handle})
          crumbs.emplace_back(pluginSlug, moduleSlug, pq->paramId, type);
        break;
      case ParamType::Button:
      case ParamType::Switch: {
        int numFrames = (int)(pq->getMaxValue() - pq->getMinValue()) + 1;
        for (int frameIdx = 0; frameIdx < numFrames; ++frameIdx)
          crumbs.emplace_back(
            pluginSlug, moduleSlug, pq->paramId, TextureType::Switch_frame, frameIdx
          );
        break;
      }
      default:
        break;
    }
  }
  return crumbs;
}

struct Renders {
  std::vector<RenderResult> results;

  Renders(
    const std::vector<Breadcrumbs>& crumbs,
    rack::app::ModuleWidget* moduleWidget
  ) {
    for (const Breadcrumbs& crumb : crumbs)
      results.push_back(Renderer::renderTexture(crumb, Recipe(1.f), moduleWidget));
  }
  ~Renders() {
    for (RenderResult& result : results) delete[] result.pixels;
  }
  Renders(const Renders&) = delete;
  Renders& operator=(const Renders&) = delete;
};

static int32_t countDifferingPixels(RenderResult& a, RenderResult& b) {
  if (a.status != b.status || a.width != b.width || a.height != b.height)
    return -1;
  if (!a.success()) return 0;

  int32_t differing = 0;
  size_t numPixels = (size_t)a.width * a.height;
  for (size_t i = 0; i < numPixels; ++i)
    if (std::memcmp(a.pixels + i * 4, b.pixels + i * 4, 4) != 0) ++differing;
  return differing;
}

// the module isn't in the engine, so the widget's destructor must not try to
// remove it
static void destroyDetached(rack::app::ModuleWidget* moduleWidget) {
  rack::engine::Module* module = moduleWidget->module;
  moduleWidget->module = NULL;
  delete moduleWidget;
  delete module;
}

DetachedRenderCheck checkDetachedRenders(rack::plugin::Model* model) {
  DetachedRenderCheck check;
  check.pluginSlug = model->plugin->slug;
  check.moduleSlug = model->slug;

  rack::app::ModuleWidget* inEngine =
    gtnosft::util::makeConnectedModuleWidget(model);
  if (!inEngine) return check;

  std::vector<Breadcrumbs> crumbs = connectedTextures(inEngine);
  check.textures = (int32_t)crumbs.size();

  Renders first(crumbs, inEngine);
  Renders second(crumbs, inEngine);

  APP->engine->removeModule(inEngine->module);
  Renders handoff(crumbs, inEngine);
  destroyDetached(inEngine);

  rack::engine::Module* module = model->createModule();
  rack::app::ModuleWidget* neverAdded = model->createModuleWidget(module);
  if (!neverAdded) {
    delete module;
    return check;
  }
  Renders miss(crumbs, neverAdded);
  destroyDetached(neverAdded);

  check.built = true;
  for (size_t i = 0; i < crumbs.size(); ++i) {
    // `second` and `handoff` both start from a widget that earlier renders
    // have already touched; `first` and `miss` both start from a fresh one
    int32_t reuse = countDifferingPixels(first.results[i], second.results[i]);
    int32_t handoffDiff =
      countDifferingPixels(second.results[i], handoff.results[i]);
    int32_t missDiff = countDifferingPixels(first.results[i], miss.results[i]);
    if (reuse == 0 && handoffDiff == 0 && missDiff == 0) continue;

    const Breadcrumbs& crumb = crumbs[i];
    const char* kind =
      crumb.textureType == TextureType::Slider_track ? "slider_track"
        : crumb.textureType == TextureType::Slider_handle ? "slider_handle"
        : "switch_frame";
    check.diffs.push_back(DetachedRenderDiff{
      crumb.componentId, kind, crumb.frameIdx, reuse, handoffDiff, missDiff
    });
  }
  return check;
}

} // namespace bench

#endif
