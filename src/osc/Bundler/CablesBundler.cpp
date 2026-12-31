#include "CablesBundler.hpp"

namespace list_marker = gtnosft::list_marker;

CablesBundler::CablesBundler(int64_t requestId): Bundler("CablesBundler") {
  std::vector<list_marker::Cable> cables = readCables();
  marker = list_marker::forCables(cables);

  for (const list_marker::Cable& cable : cables) {
    messages.emplace_back(
      "/set/cable",
      [cable, requestId](osc::OutboundPacketStream& pstream) {
        pstream << cable.id
          << cable.inputModuleId
          << cable.outputModuleId
          << cable.inputId
          << cable.outputId
          << cable.color.c_str()
          << requestId
          ;
      }
    );
  }

  int64_t count = cables.size();
  messages.emplace_back(
    "/report/cable/count",
    [count, requestId, marker = marker](osc::OutboundPacketStream& pstream) {
      pstream << count << requestId << marker;
    }
  );
}

std::vector<list_marker::Cable> CablesBundler::readCables() {
  std::vector<list_marker::Cable> cables;
  for (rack::app::CableWidget* widget : APP->scene->rack->getCompleteCables()) {
    rack::engine::Cable* cable = widget->getCable();
    if (!cable || !cable->inputModule || !cable->outputModule) continue;

    cables.push_back({
      cable->id,
      cable->inputModule->getId(),
      cable->outputModule->getId(),
      cable->inputId,
      cable->outputId,
      rack::color::toHexString(widget->color)
    });
  }
  return cables;
}
