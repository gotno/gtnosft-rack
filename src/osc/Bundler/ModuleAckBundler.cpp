#include "ModuleAckBundler.hpp"

ModuleAckBundler::ModuleAckBundler(
  int64_t moduleId,
  bool success
) : Bundler("ModuleAckBundler") {
  messages.emplace_back(
    "/ack/remove/module",
    [=](osc::OutboundPacketStream& pstream) {
      pstream << moduleId
        << success;
    }
  );
}
