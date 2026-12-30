#include "ModuleAckBundler.hpp"

ModuleAckBundler::ModuleAckBundler(
  ModuleAckType type,
  int64_t moduleId,
  bool success,
  int64_t returnId
) : Bundler("ModuleAckBundler") {
  if (type == ModuleAckType::Add) {
    messages.emplace_back(
      "/ack/add/module",
      [=](osc::OutboundPacketStream& pstream) {
        pstream << returnId
          << moduleId
          << success;
      }
    );
  } else {
    messages.emplace_back(
      "/ack/remove/module",
      [=](osc::OutboundPacketStream& pstream) {
        pstream << moduleId
          << success;
      }
    );
  }
}
