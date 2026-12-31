#include "ModuleStubsBundler.hpp"

#include "../../util/ListMarker.hpp"

ModuleStubsBundler::ModuleStubsBundler(int64_t requestId):
  Bundler("ModuleStubsBundler") {
  std::vector<int64_t> moduleIds = APP->engine->getModuleIds();
  marker = gtnosft::list_marker::forModules(moduleIds);

  rack::plugin::Model* model;
  for (const auto& id : moduleIds) {
    model = APP->engine->getModule(id)->getModel();
    std::string pluginSlug = model->plugin->slug;
    std::string moduleSlug = model->slug;

    messages.emplace_back(
      "/set/module/stub",
      [id, pluginSlug, moduleSlug, requestId](
        osc::OutboundPacketStream& pstream
      ) {
        pstream << id
          << pluginSlug.c_str()
          << moduleSlug.c_str()
          << requestId
          ;
      }
    );
  }

  int64_t count = moduleIds.size();
  messages.emplace_back(
    "/report/module/count",
    [count, requestId, marker = marker](osc::OutboundPacketStream& pstream) {
      pstream << count << requestId << marker;
    }
  );
}
