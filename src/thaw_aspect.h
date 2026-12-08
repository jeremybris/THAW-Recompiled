// thaw - picture shapes other than the game's own 16:9

#pragma once

namespace thaw {

/**
 * Reads the picture shape from the setting gpu.xenos.present_aspect, such as "16:10". Call once
 * the settings are loaded and after each change to that setting.
 */
void RefreshAspect();

/** Width over height the game should draw for, or 0 to leave the game's own value alone. */
float ForcedAspect();

/** Starts keeping the game's 2D layer in shape while a ratio is forced. Call from OnInit. */
void StartAspect();

/** Stops that. Call before the systems shut down. */
void StopAspect();

}  // namespace thaw
