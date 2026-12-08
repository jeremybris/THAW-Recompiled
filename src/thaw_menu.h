// thaw - the port's settings menu

#pragma once

#include <memory>
#include <shared_mutex>

#include <rex/hid/input_system.h>
#include <rex/ui/ui_system.h>

namespace thaw {

/** Name of the menu overlay. F1 or Back + Start toggles it. */
inline constexpr std::string_view kMenuOverlay = "menu";

/**
 * Adds the settings menu overlay and starts watching the pad for Back + Start, which toggles it.
 * Call on the UI thread from OnInit.
 */
rex::Result<void> AddSettingsMenu(rex::ui::IUISystem& ui, rex::hid::IInputSystem& input);

/**
 * Held shared by the game's input calls into the runtime, and exclusively, without waiting, by the
 * UI thread while it opens or closes the menu.
 */
std::shared_mutex& InputGate();

/** Stops watching the pad. Call before the systems shut down. */
void StopSettingsMenu();

}  // namespace thaw
