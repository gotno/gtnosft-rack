#pragma once

#include "rack.hpp"

#include <cstdint>
#include <chrono>
#include <unordered_map>
#include <variant>

enum class DrawLayers {
  All,
  Base,
  LayerOne,
};

struct WidgetContainer : rack::widget::Widget {
  DrawLayers layers = DrawLayers::All;

  void draw(const DrawArgs& args) override {
    if (layers != DrawLayers::LayerOne) Widget::draw(args);
    if (layers != DrawLayers::Base) Widget::drawLayer(args, 1);
  }
};

// draws a widget without adopting it, for widgets who already have a parent
struct WidgetProxy : rack::widget::Widget {
  rack::widget::Widget* target;

  WidgetProxy(rack::widget::Widget* target): target(target) {
    box.size = target->box.size;
  }

  void draw(const DrawArgs& args) override {
    target->draw(args);
    target->drawLayer(args, 1);
  }
};

enum RenderStatus {
  Unknown,
  Failure,
  Success,
  Empty,
};

enum class RenderType {
	Unknown,
	Scaled,
	Exact
};

// Catalog
enum class TextureType;
struct Breadcrumbs;

struct Recipe {
	RenderType type{RenderType::Unknown};
	float scale{-1.f};
	int32_t height{-1};
	int32_t width{-1};

	Recipe() = default;
	Recipe(float _scale): type(RenderType::Scaled), scale(_scale) {};
	Recipe(int32_t _height): type(RenderType::Exact), height(_height) {};
	Recipe(int32_t _height, int32_t _width):
		type(RenderType::Exact), height(_height), width(_width) {};
};

struct RenderResult {
  // RGBA, rows bottom-up as read back from GL
  uint8_t* pixels{nullptr};
  int width{0};
  int height{0};

  RenderStatus status{RenderStatus::Unknown};
  std::string statusMessage{""};

  bool success() {
    return status == RenderStatus::Success;
  }

  bool failure() {
    return status == RenderStatus::Failure;
  }

  bool empty() {
    return status == RenderStatus::Empty;
  }

  RenderResult(): status(RenderStatus::Empty) {}

  RenderResult(uint8_t* pixels, int width, int height):
    pixels(pixels), width(width), height(height), status(RenderStatus::Success) {}

  RenderResult(const std::string& _statusMessage)
    : status(RenderStatus::Failure), statusMessage(_statusMessage) {}
};

struct KnobLayers {
  rack::widget::Widget* bg{NULL};
  rack::widget::Widget* mg{NULL};
  rack::widget::Widget* fg{NULL};
};

struct Renderer {
  Renderer(rack::widget::FramebufferWidget* framebuffer);
  ~Renderer();

  RenderResult render(rack::math::Vec scale);

  rack::widget::FramebufferWidget* framebuffer = NULL;

  static RenderResult UNKNOWN_TEXTURE_TYPE(
    std::string caller,
		const Breadcrumbs& breadcrumbs
  );

  static RenderResult MODEL_NOT_FOUND(
    std::string caller,
    const std::string& pluginSlug,
    const std::string& moduleSlug
  );

  static RenderResult MODULE_NOT_FOUND(std::string caller, int64_t moduleId);

  static RenderResult OVERLAY_BLOCKLISTED(std::string caller, int64_t moduleId);

  static RenderResult MODULE_WIDGET_ERROR(
    std::string caller,
    const std::string& pluginSlug,
    const std::string& moduleSlug
  );

  static RenderResult WIDGET_NOT_FOUND(
    std::string caller,
    const std::string& pluginSlug,
    const std::string& moduleSlug,
    int id = -1
  );

  static RenderResult renderTexture(
		const Breadcrumbs& breadcrumbs,
		const Recipe& recipe
	);

  // render from an existing module widget instead of building one;
  // not for Overlay, and Panel leaves the widget's children hidden
  static RenderResult renderTexture(
		const Breadcrumbs& breadcrumbs,
		const Recipe& recipe,
		rack::app::ModuleWidget* moduleWidget
	);

  // render with all children intact
  static RenderResult renderModule(
		rack::app::ModuleWidget* moduleWidget,
		const Recipe& recipe
  );

  static RenderResult renderPanel(
		rack::app::ModuleWidget* moduleWidget,
		const Recipe& recipe
  );

  static RenderResult renderOverlay(
    int64_t moduleId,
    const Recipe& recipe
  );

  // overlay surrogates (and their GL framebuffers) are reused across renders
  // so streamed overlay frames don't rebuild the widget tree every time
  struct OverlayCacheEntry {
    rack::app::ModuleWidget* moduleWidget;
    rack::app::ModuleWidget* surrogate;
    rack::widget::FramebufferWidget* framebuffer;
    std::chrono::steady_clock::time_point lastUsed;
  };
  static constexpr std::chrono::seconds OVERLAY_CACHE_IDLE_TIMEOUT{5};
  static inline std::unordered_map<int64_t, OverlayCacheEntry> overlayCache;
  // when false, each overlay render builds and destroys its own surrogate
  // (pre-cache behavior; used for baseline benchmarks)
  static inline bool overlayCacheEnabled = true;

  static void evictOverlay(int64_t moduleId);
  static void evictIdleOverlays();
  static void clearOverlayCache();

  static RenderResult renderKnob(
		rack::app::ParamWidget* knobWidget,
    const Breadcrumbs& breadcrumbs,
		const Recipe& recipe
  );

  // knob layers are found relative to the knob's TransformWidget.
  // for a knob without a TransformWidget, fall back to reundering its
  // entire framebuffer.
  static KnobLayers findKnobLayers(rack::widget::FramebufferWidget* framebuffer);

  static RenderResult renderSwitch(
		rack::app::ParamWidget* switchWidget,
    const Breadcrumbs& breadcrumbs,
		const Recipe& recipe
  );

  static RenderResult renderSlider(
		rack::app::ParamWidget* paramWidget,
    const Breadcrumbs& breadcrumbs,
		const Recipe& recipe
  );

  // for sliders that draw themselves; see slider_overrides
  static RenderResult renderSliderOverride(
		rack::app::ParamWidget* paramWidget,
    const Breadcrumbs& breadcrumbs,
		const Recipe& recipe
  );

  // these textures are rendered at specific parameter values
  static bool needsParamQuantity(TextureType type);

  static RenderResult renderPort(
		rack::app::PortWidget* portWidget,
    const Breadcrumbs& breadcrumbs,
		const Recipe& recipe
  );

  static rack::widget::FramebufferWidget* findFramebuffer(
    rack::widget::Widget* widget
  );

  // wrap Widget in container and framebuffer
  static rack::widget::FramebufferWidget* wrapForRendering(
    rack::widget::Widget* widget,
    DrawLayers layers = DrawLayers::All
  );
  // call removeChild on inner container
  static void removeFromWrapper(
    rack::widget::FramebufferWidget* fb,
    rack::widget::Widget* widget
  );

  // crop/pad to target dimensions as necessary
  uint8_t* normalizePixels(
    const uint8_t* source,
    int sourceWidth,
    int sourceHeight,
    int targetWidth,
    int targetHeight
  );

  // render framebuffer to pixel array
  uint8_t* renderPixels(
    rack::widget::FramebufferWidget* fb,
    int& width,
    int& height,
    rack::math::Vec scale,
    bool override = false,
    int targetWidth = -1,
    int targetHeight = -1
  );

  // render pixel array to png
  static void renderPng(
    uint8_t* pixels,
    int width,
    int height,
    std::string directory,
    std::string filename
  );
  static std::string makeFilename(rack::app::ModuleWidget* mw);

  static float getScaleFromVariant(
    rack::widget::FramebufferWidget* framebuffer,
    std::variant<float, int32_t> scaleOrHeight
  );

  static rack::math::Vec getScaleFromRecipe(
    rack::widget::FramebufferWidget* framebuffer,
    const Recipe& recipe
  );

  // hide shadows/screws/params/ports/lights widget children
  static void hideChildren(rack::widget::Widget* mw);
  // hide shadows/screws/params/ports/lights widget children, version with overrides
  static void hideChildren(
    rack::widget::Widget* widget,
    std::string pluginSlug,
    std::string moduleSlug
  );
};
