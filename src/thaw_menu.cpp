// thaw - the port's settings menu
//
// A curated front for the runtime's settings: every control reads and writes a registered setting
// by name, and each change is saved to the config file at once. The runtime's own overlay (F4)
// still lists every setting.

#include "thaw_menu.h"

#include "thaw_aspect.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include <SDL3/SDL.h>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <rex/app/app.h>
#include <rex/settings_registry.h>

namespace thaw {
namespace {

struct Choice {
  const char* text;  /**< The setting's value. */
  const char* label; /**< What the menu shows. */
};

rex::SettingBase* Find(std::string_view name) {
  auto found = rex::GetSettingsRegistry().Find(name);
  return found ? *found : nullptr;
}

std::string Get(std::string_view name) {
  rex::SettingBase* setting = Find(name);
  return setting ? setting->GetText() : std::string();
}

/** What the pad watcher should next do to the menu overlay. */
enum class Wanted { kNothing, kHide, kToggle };
std::atomic<Wanted> g_wanted{Wanted::kNothing};

/** The pads as SDL sees them, every pad merged into one. */
struct PadSnapshot {
  bool buttons[SDL_GAMEPAD_BUTTON_COUNT] = {};
  float left_x = 0.0f; /**< -1 to 1, right is positive. */
  float left_y = 0.0f; /**< -1 to 1, down is positive. */
};

/**
 * Reads the pads straight from SDL. The runtime's own pad state reads neutral while a menu holds
 * the input block, and the runtime gives ImGui no pad, so the menu reads them itself. SDL locks
 * its pad list, so this is safe on any thread.
 */
/**
 * Development aid: THAW_PAD_SCRIPT="20:down,21.5:a,24:b" presses pad buttons for the menu at
 * those seconds after start, each held 0.2 s, on a virtual pad the runtime sees like a real one. Names: a b x y up down left right lb rb start back.
 */
void DriveScriptedPad() {
  struct Press {
    double at;
    SDL_GamepadButton button;
  };
  static const auto start = std::chrono::steady_clock::now();
  static const std::vector<Press> presses = [] {
    std::vector<Press> list;
    const char* text = std::getenv("THAW_PAD_SCRIPT");
    static constexpr struct {
      const char* name;
      SDL_GamepadButton button;
    } kNames[] = {
        {"a", SDL_GAMEPAD_BUTTON_SOUTH},        {"b", SDL_GAMEPAD_BUTTON_EAST},
        {"x", SDL_GAMEPAD_BUTTON_WEST},         {"y", SDL_GAMEPAD_BUTTON_NORTH},
        {"up", SDL_GAMEPAD_BUTTON_DPAD_UP},     {"down", SDL_GAMEPAD_BUTTON_DPAD_DOWN},
        {"left", SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {"right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
        {"lb", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}, {"rb", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
        {"start", SDL_GAMEPAD_BUTTON_START},    {"back", SDL_GAMEPAD_BUTTON_BACK},
    };
    while (text && *text) {
      char* end = nullptr;
      const double at = std::strtod(text, &end);
      if (end == text || *end != ':') {
        break;
      }
      const char* name = end + 1;
      const char* stop = name;
      while (*stop && *stop != ',') {
        ++stop;
      }
      for (const auto& known : kNames) {
        if (std::string_view(name, stop - name) == known.name) {
          list.push_back({at, known.button});
        }
      }
      text = *stop ? stop + 1 : stop;
    }
    return list;
  }();
  if (presses.empty()) {
    return;
  }
  static SDL_Joystick* const pad = [] {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    return SDL_OpenJoystick(SDL_AttachVirtualJoystick(&desc));
  }();
  if (!pad) {
    return;
  }
  const double now =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  bool down[SDL_GAMEPAD_BUTTON_COUNT] = {};
  for (const Press& press : presses) {
    if (now >= press.at && now < press.at + 0.2) {
      down[press.button] = true;
    }
  }
  for (int button = 0; button < SDL_GAMEPAD_BUTTON_COUNT; ++button) {
    SDL_SetJoystickVirtualButton(pad, button, down[button]);
  }
}

PadSnapshot ReadPads() {
  PadSnapshot pads;
  int count = 0;
  SDL_JoystickID* ids = SDL_GetGamepads(&count);
  if (!ids) {
    return pads;
  }
  for (int i = 0; i < count; ++i) {
    // The runtime opened the pad already. A pad it has not opened yet is skipped.
    SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i]);
    if (!pad) {
      continue;
    }
    for (int button = 0; button < SDL_GAMEPAD_BUTTON_COUNT; ++button) {
      pads.buttons[button] |= SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(button));
    }
    const float x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
    const float y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
    if (std::fabs(x) > std::fabs(pads.left_x)) {
      pads.left_x = x;
    }
    if (std::fabs(y) > std::fabs(pads.left_y)) {
      pads.left_y = y;
    }
  }
  SDL_free(ids);
  return pads;
}

/** Hands the pads to ImGui's navigation. A neutral snapshot releases everything. */
void FeedPads(ImGuiIO& io, const PadSnapshot& pads) {
  static constexpr struct {
    SDL_GamepadButton button;
    ImGuiKey key;
  } kButtons[] = {
      {SDL_GAMEPAD_BUTTON_SOUTH, ImGuiKey_GamepadFaceDown},
      {SDL_GAMEPAD_BUTTON_EAST, ImGuiKey_GamepadFaceRight},
      {SDL_GAMEPAD_BUTTON_WEST, ImGuiKey_GamepadFaceLeft},
      {SDL_GAMEPAD_BUTTON_NORTH, ImGuiKey_GamepadFaceUp},
      {SDL_GAMEPAD_BUTTON_DPAD_UP, ImGuiKey_GamepadDpadUp},
      {SDL_GAMEPAD_BUTTON_DPAD_DOWN, ImGuiKey_GamepadDpadDown},
      {SDL_GAMEPAD_BUTTON_DPAD_LEFT, ImGuiKey_GamepadDpadLeft},
      {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, ImGuiKey_GamepadDpadRight},
      {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, ImGuiKey_GamepadL1},
      {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, ImGuiKey_GamepadR1},
      {SDL_GAMEPAD_BUTTON_START, ImGuiKey_GamepadStart},
      {SDL_GAMEPAD_BUTTON_BACK, ImGuiKey_GamepadBack},
  };
  io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
  for (const auto& map : kButtons) {
    io.AddKeyEvent(map.key, pads.buttons[map.button]);
  }
  // The left stick moves the highlight like the D-pad.
  constexpr float kDeadZone = 0.35f;
  const auto axis = [&io](ImGuiKey key, float value) {
    const float amount = value > kDeadZone ? (value - kDeadZone) / (1.0f - kDeadZone) : 0.0f;
    io.AddKeyAnalogEvent(key, amount > 0.0f, amount);
  };
  axis(ImGuiKey_GamepadLStickLeft, -pads.left_x);
  axis(ImGuiKey_GamepadLStickRight, pads.left_x);
  axis(ImGuiKey_GamepadLStickUp, -pads.left_y);
  axis(ImGuiKey_GamepadLStickDown, pads.left_y);
}

class SettingsMenu final : public rex::ui::DialogBase {
 public:
  explicit SettingsMenu(rex::ui::IUISystem& ui) : ui_(ui) {}

  bool WantsExclusiveInput() const override { return true; }

  void OnShow() override {
    status_.clear();
    focus_first_ = true;
    wait_release_ = true;
  }

  bool Draw(ImGuiIO& io) override {
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    const PadSnapshot pads = ReadPads();
    // The buttons that opened the menu stay ignored until they are let go, so Back + Start does
    // not close it again at once and the press does not land on a setting.
    if (wait_release_) {
      bool any = false;
      for (bool down : pads.buttons) {
        any |= down;
      }
      wait_release_ = any;
    }
    FeedPads(io, wait_release_ ? PadSnapshot{} : pads);

    const float scale = std::max(1.0f, io.DisplaySize.y / 720.0f);
    const ImVec2 size(std::min(io.DisplaySize.x * 0.9f, 620.0f * scale),
                      std::min(io.DisplaySize.y * 0.9f, 500.0f * scale));
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.94f);

    bool open = true;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("Tony Hawk's American Wasteland - Settings###thaw_menu", &open, flags)) {
      ImGui::SetWindowFontScale(scale);
      if (focus_first_) {
        ImGui::SetWindowFocus();
      }
      label_width_ = size.x * 0.42f;

      const float footer = ImGui::GetFrameHeightWithSpacing() * 1.5f +
                           ImGui::GetTextLineHeightWithSpacing() * 3.0f;
      hovered_help_ = nullptr;
      focused_help_ = nullptr;

      // LB and RB, or Page Up and Page Down, change the page, as do the tabs themselves.
      int select = -1;
      if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) ||
          ImGui::IsKeyPressed(ImGuiKey_PageUp, false)) {
        select = (page_ + kPages - 1) % kPages;
      } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) ||
                 ImGui::IsKeyPressed(ImGuiKey_PageDown, false)) {
        select = (page_ + 1) % kPages;
      }
      const auto tab_flags = [select](int page) {
        return select == page ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
      };
      if (ImGui::BeginChild("tabs", ImVec2(0, -footer))) {
        ImGui::SetWindowFontScale(scale);
        if (ImGui::BeginTabBar("pages")) {
          if (ImGui::BeginTabItem("Display", nullptr, tab_flags(0))) {
            ShowPage(0);
            DrawDisplay();
            ImGui::EndTabItem();
          }
          if (ImGui::BeginTabItem("Audio", nullptr, tab_flags(1))) {
            ShowPage(1);
            DrawAudio();
            ImGui::EndTabItem();
          }
          if (ImGui::BeginTabItem("Controls", nullptr, tab_flags(2))) {
            ShowPage(2);
            DrawControls();
            ImGui::EndTabItem();
          }
          ImGui::EndTabBar();
        }
      }
      ImGui::EndChild();

      ImGui::Separator();
      DrawFooter(open);
    }
    ImGui::End();

    // B or Escape closes, unless a combo or the quit prompt is using it.
    // ImGui closes a list on the same press before this runs, so a list that was open on the last
    // frame still counts: B backs out of the list first and of the menu on the next press.
    const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    const bool popup_before = popup_open_;
    popup_open_ = popup;
    if (!popup && !popup_before && !ImGui::IsAnyItemActive() &&
        (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
         ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))) {
      open = false;
    }
    if (!open) {
      FeedPads(io, PadSnapshot{});  // Nothing stays held in ImGui while the menu is away.
      // An overlay hides through the UI system. Returning false would remove it for good.
      g_wanted.store(Wanted::kHide);
    }
    return true;
  }

 private:
  /** Notes the page being drawn. Navigation starts on the first setting of a page just opened. */
  void ShowPage(int page) {
    if (page_ != page) {
      page_ = page;
      focus_first_ = true;
    }
  }

  void DrawDisplay() {
    Toggle("Fullscreen", "ui.fullscreen", "Borderless fullscreen. Off runs in a window.");
    AspectCombo();
    PresetCombo();
    ResolutionScale();
    static constexpr Choice kPost[] = {
        {"none", "Off"},
        {"fxaa", "FXAA"},
        {"fxaa_extreme", "FXAA, high quality"},
    };
    Combo("Anti-aliasing", "gpu.xenos.swap_post_effect", kPost,
          "Smooths edges in the finished picture.");
    static constexpr Choice kAniso[] = {
        {"-1", "Game default"}, {"0", "Off"}, {"1", "1x"},   {"2", "2x"},
        {"3", "4x"},            {"4", "8x"},  {"5", "16x"},
    };
    Combo("Texture filtering", "gpu.anisotropic_override", kAniso,
          "Anisotropic filtering. Higher keeps the ground sharp at a distance.");
    Toggle("VSync", "gpu.vsync", "Waits for the display before showing a frame. Off can tear.");
    static constexpr Choice kLimit[] = {
        {"0", "Off"}, {"30", "30 fps"}, {"60", "60 fps"}, {"120", "120 fps"}, {"144", "144 fps"},
    };
    Combo("Frame limit", "gpu.frame_limit", kLimit,
          "Most frames shown per second. The game itself runs at up to 60.");
    Toggle("Skip intro videos", "thaw.skip_intro",
           "Go straight to the main menu when the game starts, without the publisher and studio "
           "videos.");
  }

  void DrawAudio() {
    Slider("Volume", "apu.gain", 0.0, 2.0, 100.0, "%.0f%%", "100% is the game's own level.");
    Toggle("Mute", "apu.mute", nullptr);
    Toggle("Mute in background", "apu.mute_unfocused",
           "Silences the game while another window is in front.");
    Toggle("Force stereo", "apu.force_stereo",
           "Folds surround sound to two channels. Use it when voices are quiet on headphones.");
  }

  void DrawControls() {
    Toggle("Vibration", "hid.vibration", nullptr);
    Slider("Left stick dead zone", "hid.left_stick_deadzone", 0.0, 0.5, 100.0, "%.0f%%",
           "Raise it if the skater drifts with the stick released.");
    Slider("Right stick dead zone", "hid.right_stick_deadzone", 0.0, 0.5, 100.0, "%.0f%%",
           "Raise it if the camera drifts with the stick released.");
    Toggle("Controller works in background", "hid.sdl.background_events",
           "The pad keeps working while another window is in front.");
    Toggle("Keyboard as controller", "hid.mnk_mode",
           "W A S D is the left stick, the arrow keys the right stick, Space A, Backspace B, "
           "L X, P Y, Enter Start, Tab Back, Q and E the triggers, 1 and 3 the shoulders. "
           "Hold Shift with the arrow keys for the D-pad.");
    ImGui::Spacing();
    ImGui::TextDisabled("F1 or Back + Start opens this menu.");
    ImGui::TextDisabled("F4 lists every setting, key bindings included.");
  }

  void DrawFooter(bool& open) {
    const auto pending = rex::GetSettingsRegistry().GetRestartPending();
    if (!pending.empty()) {
      ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f),
                         "Some changes take effect after a restart.");
    } else if (!status_.empty()) {
      ImGui::TextDisabled("%s", status_.c_str());
    } else {
      ImGui::TextDisabled("Saved as you change them. LB / RB or Page Up / Down: page. B or Esc: close.");
    }
    const char* help = hovered_help_ ? hovered_help_ : focused_help_;
    const float help_height = ImGui::GetTextLineHeightWithSpacing() * 2.0f;
    if (ImGui::BeginChild("help", ImVec2(0, help_height))) {
      ImGui::SetWindowFontScale(std::max(1.0f, ImGui::GetIO().DisplaySize.y / 720.0f));
      if (help) {
        ImGui::TextWrapped("%s", help);
      }
    }
    ImGui::EndChild();

    if (ImGui::Button("Resume")) {
      open = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("Defaults")) {
      ResetAll();
    }
    if (!pending.empty()) {
      ImGui::SameLine();
      if (ImGui::Button("Restart now")) {
        rex::app::RequestRestart();
      }
    }
    ImGui::SameLine();
    if (ImGui::Button("Quit game")) {
      ImGui::OpenPopup("Quit?");
    }
    if (ImGui::BeginPopupModal("Quit?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
      ImGui::SetWindowFontScale(ImGui::GetIO().DisplaySize.y / 720.0f);
      ImGui::TextUnformatted("Quit to the desktop? Progress since the last save is lost.");
      if (ImGui::Button("Quit")) {
        rex::app::RequestShutdown(0);
        ImGui::CloseCurrentPopup();
      }
      ImGui::SameLine();
      if (ImGui::Button("Cancel")) {
        ImGui::CloseCurrentPopup();
      }
      ImGui::SetItemDefaultFocus();
      ImGui::EndPopup();
    }
  }

  // Every setting the menu shows, for Defaults.
  static constexpr std::string_view kNames[] = {
      "ui.fullscreen",
      "gpu.xenos.present_letterbox",
      "gpu.xenos.present_aspect",
      "gpu.resolution_scale_x",
      "gpu.resolution_scale_y",
      "gpu.xenos.swap_post_effect",
      "gpu.anisotropic_override",
      "gpu.vsync",
      "gpu.frame_limit",
      "thaw.skip_intro",
      "apu.gain",
      "apu.mute",
      "apu.mute_unfocused",
      "apu.force_stereo",
      "hid.vibration",
      "hid.left_stick_deadzone",
      "hid.right_stick_deadzone",
      "hid.sdl.background_events",
      "hid.mnk_mode",
  };

  void ResetAll() {
    for (std::string_view name : kNames) {
      if (rex::SettingBase* setting = Find(name)) {
        (void)setting->Reset();
      }
    }
    RefreshAspect();
    Save();
  }

  void Set(std::string_view name, std::string_view text) {
    auto result = rex::GetSettingsRegistry().SetText(name, text);
    if (!result) {
      status_ = "That setting cannot change right now.";
      return;
    }
    Save();
  }

  void Save() {
    const std::string file = Get("app.config_file");
    if (file.empty()) {
      return;
    }
    auto result = rex::GetSettingsRegistry().Save(std::filesystem::path(file));
    status_ = result ? "Saved." : "The settings file could not be written.";
  }

  /** Starts a row: the label on the left, the control filling the rest. */
  bool BeginRow(const char* label, std::string_view name) {
    if (!Find(name)) {
      return false;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(label_width_);
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::PushID(label);
    return true;
  }

  void EndRow(const char* help) {
    // The footer explains the setting under the pointer, or else the one navigation is on.
    if (help && ImGui::IsItemHovered()) {
      hovered_help_ = help;
    } else if (help && ImGui::IsItemFocused()) {
      focused_help_ = help;
    }
    if (focus_first_) {
      // Keyboard and pad navigation starts on the first setting of the page. FocusItem does not
      // activate it, where SetKeyboardFocusHere would open a slider for typing.
      ImGui::FocusItem();
      ImGui::SetNavCursorVisible(true);
      focus_first_ = false;
    }
    ImGui::PopID();
  }

  void Toggle(const char* label, std::string_view name, const char* help) {
    if (!BeginRow(label, name)) {
      return;
    }
    bool value = Get(name) == "true";
    if (ImGui::Checkbox("##v", &value)) {
      Set(name, value ? "true" : "false");
    }
    EndRow(help);
  }

  template <size_t N>
  void Combo(const char* label, std::string_view name, const Choice (&choices)[N],
             const char* help) {
    if (!BeginRow(label, name)) {
      return;
    }
    const std::string current = Get(name);
    const char* shown = current.c_str();
    for (const Choice& choice : choices) {
      if (current == choice.text) {
        shown = choice.label;
      }
    }
    if (ImGui::BeginCombo("##v", shown)) {
      for (const Choice& choice : choices) {
        const bool selected = current == choice.text;
        if (ImGui::Selectable(choice.label, selected) && !selected) {
          Set(name, choice.text);
        }
        if (selected) {
          ImGui::SetItemDefaultFocus();
        }
      }
      ImGui::EndCombo();
    }
    EndRow(help);
  }

  /**
   * The picture shape, one choice over two runtime settings: whether the frame keeps its ratio
   * when presented, and which ratio that is.
   */
  void AspectCombo() {
    if (!BeginRow("Aspect ratio", "gpu.xenos.present_letterbox")) {
      return;
    }
    struct Shape {
      const char* label;
      const char* letterbox;
      const char* aspect;
    };
    static constexpr Shape kShapes[] = {
        {"Original 16:9", "true", ""},
        {"Widescreen 16:10", "true", "16:10"},
        {"Stretch to the window", "false", ""},
    };
    const std::string letterbox = Get("gpu.xenos.present_letterbox");
    const std::string aspect = Get("gpu.xenos.present_aspect");
    int current = 0;
    for (int i = 0; i < static_cast<int>(std::size(kShapes)); ++i) {
      if (letterbox == kShapes[i].letterbox && aspect == kShapes[i].aspect) {
        current = i;
      }
    }
    if (ImGui::BeginCombo("##v", kShapes[current].label)) {
      for (int i = 0; i < static_cast<int>(std::size(kShapes)); ++i) {
        const bool selected = i == current;
        if (ImGui::Selectable(kShapes[i].label, selected) && !selected) {
          Set("gpu.xenos.present_aspect", kShapes[i].aspect);
          Set("gpu.xenos.present_letterbox", kShapes[i].letterbox);
          RefreshAspect();
        }
        if (selected) {
          ImGui::SetItemDefaultFocus();
        }
      }
      ImGui::EndCombo();
    }
    EndRow("Original shows the game's 16:9 picture with black bars on other screens. Widescreen "
           "16:10 fills a 16:10 screen and shows more of the world above and below; videos are "
           "stretched to fit. Stretch fills any window and distorts the picture.");
  }

  /** A slider over a number setting, shown multiplied by display_scale. */
  void Slider(const char* label, std::string_view name, double min, double max,
              double display_scale, const char* format, const char* help) {
    if (!BeginRow(label, name)) {
      return;
    }
    float value = static_cast<float>(std::atof(Get(name).c_str()) * display_scale);
    if (ImGui::SliderFloat("##v", &value, static_cast<float>(min * display_scale),
                           static_cast<float>(max * display_scale), format,
                           ImGuiSliderFlags_AlwaysClamp)) {
      char text[32];
      std::snprintf(text, sizeof(text), "%.3f", std::round(value) / display_scale);
      Set(name, text);
    }
    EndRow(help);
  }

  /** One choice that sets render resolution, anti-aliasing and texture filtering together. */
  void PresetCombo() {
    struct Preset {
      const char* label;
      const char* scale;
      const char* post;
      const char* aniso;
    };
    static constexpr Preset kPresets[] = {
        {"Performance (720p, FXAA)", "1", "fxaa_extreme", "3"},
        {"Balanced (1440p)", "2", "none", "4"},
        {"Quality (2160p)", "3", "none", "5"},
    };
    if (!BeginRow("Preset", "gpu.resolution_scale_x")) {
      return;
    }
    const std::string scale = Get("gpu.resolution_scale_x");
    const std::string scale_y = Get("gpu.resolution_scale_y");
    const std::string post = Get("gpu.xenos.swap_post_effect");
    const std::string aniso = Get("gpu.anisotropic_override");
    const auto matches = [&](const Preset& preset) {
      return scale == preset.scale && scale_y == preset.scale && post == preset.post &&
             aniso == preset.aniso;
    };
    const char* shown = "Custom";
    for (const Preset& preset : kPresets) {
      if (matches(preset)) {
        shown = preset.label;
      }
    }
    if (ImGui::BeginCombo("##v", shown)) {
      for (const Preset& preset : kPresets) {
        const bool selected = matches(preset);
        if (ImGui::Selectable(preset.label, selected) && !selected) {
          Set("gpu.resolution_scale_x", preset.scale);
          Set("gpu.resolution_scale_y", preset.scale);
          Set("gpu.xenos.swap_post_effect", preset.post);
          Set("gpu.anisotropic_override", preset.aniso);
        }
        if (selected) {
          ImGui::SetItemDefaultFocus();
        }
      }
      ImGui::EndCombo();
    }
    EndRow("Sets render resolution, anti-aliasing and texture filtering together. Performance is "
           "the fastest, Quality the sharpest. Shows Custom when those settings match no preset. "
           "Needs a restart.");
  }

  /** One control for both axes of the draw resolution scale. */
  void ResolutionScale() {
    static constexpr Choice kScale[] = {
        {"1", "1x (1280 x 720)"},
        {"2", "2x (2560 x 1440)"},
        {"3", "3x (3840 x 2160)"},
        {"4", "4x (5120 x 2880)"},
    };
    if (!BeginRow("Render resolution", "gpu.resolution_scale_x")) {
      return;
    }
    const std::string current = Get("gpu.resolution_scale_x");
    const char* shown = current.c_str();
    for (const Choice& choice : kScale) {
      if (current == choice.text) {
        shown = choice.label;
      }
    }
    if (ImGui::BeginCombo("##v", shown)) {
      for (const Choice& choice : kScale) {
        const bool selected = current == choice.text;
        if (ImGui::Selectable(choice.label, selected) && !selected) {
          Set("gpu.resolution_scale_x", choice.text);
          Set("gpu.resolution_scale_y", choice.text);
        }
        if (selected) {
          ImGui::SetItemDefaultFocus();
        }
      }
      ImGui::EndCombo();
    }
    EndRow("The game draws at this multiple of its original 720p and the result is scaled to the "
           "window. Higher is sharper and costs more GPU time. Needs a restart.");
  }

  rex::ui::IUISystem& ui_;
  std::string status_;
  static constexpr int kPages = 3;
  int page_ = 0;
  const char* hovered_help_ = nullptr;
  const char* focused_help_ = nullptr;
  float label_width_ = 0.0f;
  bool focus_first_ = true;
  bool wait_release_ = true;
  bool popup_open_ = false;
};

std::unique_ptr<rex::ui::IDialog> CreateMenu(rex::ui::IUISystem& ui) {
  return std::make_unique<SettingsMenu>(ui);
}

std::jthread g_pad_watch;

/** F1 held while this app's window is in front. */
bool MenuKeyDown() {
  DWORD process = 0;
  GetWindowThreadProcessId(GetForegroundWindow(), &process);
  return process == GetCurrentProcessId() && (GetAsyncKeyState(VK_F1) & 0x8000) != 0;
}

}  // namespace

rex::Result<void> AddSettingsMenu(rex::ui::IUISystem& ui, rex::hid::IInputSystem& input) {
  const rex::ui::OverlayConfig overlays[] = {
      {.name = kMenuOverlay, .default_key = {rex::VirtualKey::kNone}, .create = &CreateMenu},
  };
  if (auto added = ui.AddOverlays(overlays); !added) {
    return added;
  }

  // Back + Start on any pad, or F1, opens the menu and closes it again. The overlay changes only
  // on the UI thread and only while no game input call is inside the runtime, see InputGate. A
  // change that finds the gate taken is tried again on the next tick: the UI thread never waits.
  (void)input;
  g_pad_watch = std::jthread([&ui](std::stop_token stop) {
    bool pad_held = false;
    bool key_held = false;
    static std::atomic<bool> posted{false};
    while (!stop.stop_requested()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(16));
      DriveScriptedPad();
      const PadSnapshot pads = ReadPads();
      const bool pad_down =
          pads.buttons[SDL_GAMEPAD_BUTTON_BACK] && pads.buttons[SDL_GAMEPAD_BUTTON_START];
      const bool key_down = MenuKeyDown();
      if ((pad_down && !pad_held) || (key_down && !key_held)) {
        g_wanted.store(Wanted::kToggle);
      }
      pad_held = pad_down;
      key_held = key_down;

      if (g_wanted.load() != Wanted::kNothing && !posted.exchange(true)) {
        ui.PostTask([&ui] {
          if (std::unique_lock gate(InputGate(), std::try_to_lock); gate) {
            switch (g_wanted.exchange(Wanted::kNothing)) {
              case Wanted::kHide:
                ui.ShowOverlay(kMenuOverlay, false);
                break;
              case Wanted::kToggle:
                ui.ToggleOverlay(kMenuOverlay);
                break;
              case Wanted::kNothing:
                break;
            }
          }
          posted.store(false);
        });
      }
    }
  });
  return {};
}

void StopSettingsMenu() {
  if (g_pad_watch.joinable()) {
    g_pad_watch.request_stop();
    g_pad_watch.join();
  }
}

std::shared_mutex& InputGate() {
  static std::shared_mutex gate;
  return gate;
}

}  // namespace thaw
