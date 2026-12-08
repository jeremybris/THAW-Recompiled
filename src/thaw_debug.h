// thaw - development aids, off unless their environment variables are set

#pragma once

#include <rex/ui/ui_system.h>

namespace thaw {

/** Starts the memory dump and poke aids that THAW_DUMP_MEM and THAW_POKE ask for, if any. */
void StartDebugAids(rex::ui::IUISystem& ui);

void StopDebugAids();

}  // namespace thaw
