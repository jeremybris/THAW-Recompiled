// thaw - picture shapes other than the game's own 16:9
//
// The game always renders 1280x720. For another shape, the runtime presents that frame at the
// chosen ratio and the game is told the screen has that ratio, so its cameras widen or heighten
// the view and the 3D scene comes out undistorted. The 2D layer (HUD, menus) is laid out on a
// 640x448 canvas mapped to the whole frame, so its vertical scale is reduced by the same factor
// the presented frame is stretched by, about the middle of the screen.

#include "thaw_aspect.h"

#include <atomic>
#include <bit>
#include <chrono>
#include <thread>
#include <cstdlib>
#include <string>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/settings_registry.h>

namespace thaw {
namespace {

std::atomic<float> g_aspect{0.0f};
std::jthread g_keeper;

// 1/448 in the game's constants: canvas rows to a fraction of the frame height.
constexpr rex::u32 kRowScaleAddress = 0x82004548;
constexpr float kRowScale = 1.0f / 448.0f;
// The engine's vertical glyph scale, which the game sets when the video mode changes.
constexpr rex::u32 kGlyphScaleAddress = 0x825D7210;
constexpr float kGameAspect = 16.0f / 9.0f;

float LoadFloat(rex::kernel::GuestMemory& memory, rex::u32 address) {
  auto bits = memory.Load<rex::u32>(address);
  return bits ? std::bit_cast<float>(std::byteswap(*bits)) : 0.0f;
}

bool StoreFloat(rex::kernel::GuestMemory& memory, rex::u32 address, float value) {
  return static_cast<bool>(memory.Store(address, std::byteswap(std::bit_cast<rex::u32>(value))));
}

void Keep(std::stop_token stop) {
  float applied = 1.0f;       // factor now in the game's memory
  float glyph_written = 0.0f; // glyph scale as this thread last left it
  float glyph_game = 0.0f;    // the game's own value behind it
  bool unlocked = false;
  while (!stop.stop_requested()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    rex::kernel::TitleRuntime* runtime = rex::kernel::GetProcessRuntime();
    if (!runtime || !runtime->IsRunning()) {
      continue;
    }
    rex::kernel::GuestMemory& memory = runtime->GetGuestMemory();
    const float forced = ForcedAspect();
    const float factor = forced > 0.0f ? forced / kGameAspect : 1.0f;

    if (factor != applied) {
      if (!unlocked) {
        unlocked = static_cast<bool>(
            memory.Protect(kRowScaleAddress, 4, rex::kernel::GuestProtect::kReadWrite));
      }
      if (StoreFloat(memory, kRowScaleAddress, kRowScale * factor)) {
        applied = factor;
      }
    }

    // A value other than the one left here is the game's own, set since.
    const float glyph = LoadFloat(memory, kGlyphScaleAddress);
    if (glyph > 0.0f && glyph != glyph_written) {
      glyph_game = glyph;
    }
    if (glyph_game > 0.0f) {
      const float wanted = glyph_game * factor;
      if (glyph != wanted && StoreFloat(memory, kGlyphScaleAddress, wanted)) {
        glyph_written = wanted;
      }
    }
  }
}

}  // namespace

void RefreshAspect() {
  float aspect = 0.0f;
  if (auto found = rex::GetSettingsRegistry().Find("gpu.xenos.present_aspect"); found && *found) {
    const std::string text = (*found)->GetText();
    const size_t colon = text.find(':');
    if (colon != std::string::npos) {
      const float width = std::strtof(text.c_str(), nullptr);
      const float height = std::strtof(text.c_str() + colon + 1, nullptr);
      if (width > 0.0f && height > 0.0f) {
        aspect = width / height;
      }
    }
  }
  // Outside this range the setting is a mistake rather than a screen.
  if (aspect < 1.0f || aspect > 4.0f) {
    aspect = 0.0f;
  }
  g_aspect.store(aspect, std::memory_order_relaxed);
}

float ForcedAspect() {
  return g_aspect.load(std::memory_order_relaxed);
}

void StartAspect() {
  RefreshAspect();
  g_keeper = std::jthread(Keep);
}

void StopAspect() {
  g_keeper = {};
}

}  // namespace thaw
