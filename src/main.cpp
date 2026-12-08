// thaw - ReXGlue Recompiled Project

#include <filesystem>
#include <system_error>

#include <rex/app/title_app.h>
#include <rex/ui/ui_system.h>

#include "generated/default/thaw_init.h"
#include "thaw_debug.h"
#include "thaw_aspect.h"
#include "thaw_menu.h"
#include "thaw_perf.h"
#include "thaw_settings.h"

namespace {

/**
 * Finds the extracted disc: a folder named game holding default.xex, beside the executable or
 * beside one of the folders above it, so the build output inside the project finds the project's.
 *
 * @return The folder, or an empty path when there is none.
 */
std::filesystem::path FindGameFolder() {
  wchar_t exe[32768];
  const DWORD length = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
  if (length == 0 || length >= std::size(exe)) {
    return {};
  }
  std::error_code ignored;
  std::filesystem::path folder = std::filesystem::path(exe).parent_path();
  for (int depth = 0; depth < 6 && !folder.empty(); ++depth) {
    const std::filesystem::path game = folder / "game";
    if (std::filesystem::exists(game / "default.xex", ignored)) {
      return game;
    }
    if (folder == folder.root_path()) {
      break;
    }
    folder = folder.parent_path();
  }
  return {};
}

}  // namespace

class ThawApp : public rex::app::TitleApp {
 public:
  ThawApp() : TitleApp("thaw", kPPCImageConfig) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    REX_TRY_VOID(settings.Register(thaw::GetPortSettings()));
    // The port's defaults. The player's config file and the command line still win.
    (void)settings.SetText(rex::SettingLayer::kTitle, "ui.title", "Tony Hawk's American Wasteland");
    // The game's worker threads never exit by themselves, and the default wait of two seconds for
    // each made quitting or restarting freeze for about eight seconds.
    (void)settings.SetText(rex::SettingLayer::kTitle, "runtime.terminate_timeout_ms", "50");
    // The game files are found without --game_data_root, which still wins when given.
    if (const std::filesystem::path game = FindGameFolder(); !game.empty()) {
      const std::u8string utf8 = game.generic_u8string();
      (void)settings.SetText(rex::SettingLayer::kTitle, "title.game_root",
                             std::string(utf8.begin(), utf8.end()));
    }
    return TitleApp::OnConfigure(settings);
  }

  rex::Result<void> OnInit() override {
    if (auto base = TitleApp::OnInit(); !base) {
      return base;
    }
    thaw::StartAspect();
    thaw::StartDebugAids(GetUI());
    thaw::StartPerfLog(GetUI());
    return thaw::AddSettingsMenu(GetUI(), GetInput());
  }

  void OnStop() override {
    thaw::NoteStopping();
    thaw::StopPerfLog();
    thaw::StopDebugAids();
    thaw::StopAspect();
    thaw::StopSettingsMenu();
    TitleApp::OnStop();
  }
};

REX_TITLE_APP(ThawApp)
