#include <engine/Engine.hpp>
#undef PRIVATE
#include <rack.hpp>

#include "test.hpp"
#include "osc/Bundler/DirectHeartbeatBundler.hpp"
#include "osc/Bundler/ModuleStubsBundler.hpp"
#include "oscpack/osc/OscReceivedElements.h"
#include "util/ListMarker.hpp"

#include <string>
#include <vector>

namespace {

struct Fixture {
  rack::Context context;
  rack::plugin::Plugin plugin;
  rack::plugin::Model model;
  rack::engine::Module engineModule;

  Fixture() {
    rack::contextSet(&context);
    context.engine = new rack::engine::Engine;
    plugin.slug = "gtnosft-test";
    model.plugin = &plugin;
    model.slug = "Listed";
    engineModule.model = &model;
    engineModule.id = 7;
    context.engine->addModule(&engineModule);
  }

  ~Fixture() {
    context.engine->removeModule(&engineModule);
    rack::contextSet(nullptr);
  }
};

struct Packed {
  std::vector<char> data;

  explicit Packed(Bundler& bundler) {
    std::vector<char> buffer(1024);
    osc::OutboundPacketStream pstream(buffer.data(), buffer.size());
    pstream << osc::BeginBundleImmediate;
    bundler.bundle(pstream);
    pstream << osc::EndBundle;
    data.assign(pstream.Data(), pstream.Data() + pstream.Size());
  }

  std::vector<osc::ReceivedMessage> messages() const {
    std::vector<osc::ReceivedMessage> found;
    osc::ReceivedBundle bundle(osc::ReceivedPacket(data.data(), data.size()));
    for (auto it = bundle.ElementsBegin(); it != bundle.ElementsEnd(); ++it)
      found.emplace_back(*it);
    return found;
  }
};

int64_t int64At(const osc::ReceivedMessage& message, int index) {
  auto args = message.ArgumentsBegin();
  while (index-- > 0) ++args;
  return args->AsInt64();
}

} // namespace

TEST(list_bundlers_repeat_the_request_id_and_report_a_marker) {
  Fixture f;
  ModuleStubsBundler bundler(1234);
  const Packed packed(bundler);
  const std::vector<osc::ReceivedMessage> messages = packed.messages();

  CHECK_EQ(messages.size(), size_t(2));
  if (messages.size() != 2) return;

  CHECK(messages[0].AddressPattern() == std::string("/set/module/stub"));
  CHECK_EQ(int64At(messages[0], 0), int64_t(7));
  CHECK_EQ(int64At(messages[0], 3), int64_t(1234));

  const int64_t marker = gtnosft::list_marker::forModules({7});
  CHECK(messages[1].AddressPattern() == std::string("/report/module/count"));
  CHECK_EQ(int64At(messages[1], 0), int64_t(1));
  CHECK_EQ(int64At(messages[1], 1), int64_t(1234));
  CHECK_EQ(int64At(messages[1], 2), marker);
  CHECK_EQ(bundler.marker, marker);
}

TEST(list_bundlers_heartbeat_ends_with_the_markers) {
  Fixture f;
  DirectHeartbeatBundler bundler(11, -22);
  const Packed packed(bundler);
  const std::vector<osc::ReceivedMessage> messages = packed.messages();

  CHECK_EQ(messages.size(), size_t(1));
  if (messages.size() != 1) return;
  CHECK_EQ(int64At(messages[0], 2), int64_t(11));
  CHECK_EQ(int64At(messages[0], 3), int64_t(-22));
}
