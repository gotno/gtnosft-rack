#include "DirectHeartbeatBundler.hpp"

DirectHeartbeatBundler::DirectHeartbeatBundler(
  int64_t modulesMarker,
  int64_t cablesMarker
): Bundler("DirectHeartbeatBundler") {
  float avg = (float)APP->engine->getMeterAverage() * 100;
  float max = (float)APP->engine->getMeterMax() * 100;

  messages.emplace_back(
    "/heartbeat",
    [=](osc::OutboundPacketStream& pstream) {
      pstream << avg << max << modulesMarker << cablesMarker;
    }
  );
}
