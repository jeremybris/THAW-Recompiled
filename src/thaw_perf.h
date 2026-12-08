// thaw - performance log, hitch records and a freeze watchdog

#pragma once

#include <rex/ui/ui_system.h>

namespace thaw {

/**
 * Starts the session log when the setting thaw.perf_log is on. Under the app's logs folder it
 * writes, for each run:
 *   perf_<start time>.csv     one row a second: frame rate and frame times, CPU, memory
 *   events_<start time>.log   hitches, stalls and where a dump was saved
 *   hang_<time>.dmp           every thread's stack when the UI thread or the game stops for seconds
 *   crash_<time>.dmp          the same on an unhandled exception
 * Call on the UI thread from OnInit.
 */
void StartPerfLog(rex::ui::IUISystem& ui);

/** Stops it. Call before the systems shut down. */
void StopPerfLog();

/** Notes one frame shown by the game. Called from the hook on the game's swap. Any thread. */
void NoteFrame();

/** Notes that the app is closing. Call first in OnStop. */
void NoteStopping();

/** Whether the app is closing. Any thread. */
bool Stopping();

}  // namespace thaw
