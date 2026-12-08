// thaw - performance log, hitch records and a freeze watchdog

#include "thaw_perf.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <dbghelp.h>
#include <psapi.h>

#include <rex/settings_registry.h>

#include "thaw_settings.h"

namespace thaw {
namespace {

using Clock = std::chrono::steady_clock;

// A frame this long is recorded by itself. The game runs at 60 or 30 frames a second.
constexpr double kHitchMs = 50.0;
// The UI thread or the game silent for this long counts as a freeze.
constexpr double kStallSeconds = 8.0;
constexpr int kMaxDumps = 4;

std::jthread g_writer;
std::atomic<bool> g_on{false};
std::filesystem::path g_folder;
std::string g_stamp;

// Frame times since the last row, filled by the game's render thread.
std::mutex g_frames_mutex;
std::vector<float> g_frames_ms;
std::atomic<long long> g_last_frame_ns{0};
std::atomic<long long> g_total_frames{0};

std::mutex g_events_mutex;
std::FILE* g_events = nullptr;
Clock::time_point g_start;
std::atomic<int> g_dumps{0};

long long NowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch())
      .count();
}

std::string WallClock(const char* format) {
  const std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_s(&local, &now);
  char text[40];
  std::strftime(text, sizeof(text), format, &local);
  return text;
}

double Elapsed() {
  return std::chrono::duration<double>(Clock::now() - g_start).count();
}

void Event(const char* format, ...) {
  std::scoped_lock lock(g_events_mutex);
  if (!g_events) {
    return;
  }
  std::fprintf(g_events, "%s t=%.1f ", WallClock("%H:%M:%S").c_str(), Elapsed());
  va_list args;
  va_start(args, format);
  std::vfprintf(g_events, format, args);
  va_end(args);
  std::fputc('\n', g_events);
  std::fflush(g_events);
}

/** Saves every thread's stack and registers. Opens in lldb, WinDbg or Visual Studio. */
bool WriteDump(const char* kind, EXCEPTION_POINTERS* exception) {
  if (g_dumps.fetch_add(1) >= kMaxDumps) {
    return false;
  }
  const std::filesystem::path file =
      g_folder / (std::string(kind) + "_" + WallClock("%Y%m%d_%H%M%S") + ".dmp");
  const HANDLE out = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
  if (out == INVALID_HANDLE_VALUE) {
    return false;
  }
  MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(), exception, FALSE};
  const BOOL ok = MiniDumpWriteDump(
      GetCurrentProcess(), GetCurrentProcessId(), out,
      static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo |
                                 MiniDumpWithUnloadedModules),
      exception ? &info : nullptr, nullptr, nullptr);
  CloseHandle(out);
  Event("%s dump %s: %s", kind, ok ? "saved" : "FAILED", file.filename().string().c_str());
  return ok != FALSE;
}

LPTOP_LEVEL_EXCEPTION_FILTER g_previous_filter = nullptr;

LONG WINAPI OnCrash(EXCEPTION_POINTERS* exception) {
  Event("unhandled exception 0x%08lX at %p", exception->ExceptionRecord->ExceptionCode,
        exception->ExceptionRecord->ExceptionAddress);
  WriteDump("crash", exception);
  return g_previous_filter ? g_previous_filter(exception) : EXCEPTION_CONTINUE_SEARCH;
}

unsigned long long FileTime(const FILETIME& time) {
  return (static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}

void Write(std::stop_token stop, rex::ui::IUISystem* ui) {
  const std::filesystem::path csv_file = g_folder / ("perf_" + g_stamp + ".csv");
  std::FILE* csv = _wfopen(csv_file.c_str(), L"w");
  if (!csv) {
    return;
  }
  std::fputs("time,seconds,fps,frame_avg_ms,frame_p99_ms,frame_max_ms,frames_over_33ms,"
             "frames_over_50ms,cpu_percent_of_one_core,working_set_mb,private_mb,handles,"
             "ui_delay_ms\n",
             csv);

  SYSTEM_INFO system{};
  GetSystemInfo(&system);
  Event("session start, %lu logical processors", system.dwNumberOfProcessors);

  FILETIME created, exited, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
  unsigned long long cpu_before = FileTime(kernel) + FileTime(user);
  auto row_before = Clock::now();

  // The UI thread answers a task posted each second. How late it answers is the UI delay.
  static std::atomic<long long> beat_posted_ns{0};
  static std::atomic<long long> beat_delay_ns{0};
  bool ui_stalled = false;
  bool game_stalled = false;
  std::vector<float> frames;

  while (!stop.stop_requested()) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    const auto now = Clock::now();
    const double span = std::chrono::duration<double>(now - row_before).count();
    row_before = now;

    {
      std::scoped_lock lock(g_frames_mutex);
      frames.swap(g_frames_ms);
      g_frames_ms.clear();
    }
    double sum = 0.0;
    int over33 = 0;
    int over50 = 0;
    for (float ms : frames) {
      sum += ms;
      over33 += ms > 33.4f;
      over50 += ms > kHitchMs;
    }
    std::sort(frames.begin(), frames.end());
    const double avg = frames.empty() ? 0.0 : sum / frames.size();
    const double p99 = frames.empty() ? 0.0 : frames[(frames.size() - 1) * 99 / 100];
    const double max = frames.empty() ? 0.0 : frames.back();
    const double fps = frames.size() / span;

    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const unsigned long long cpu_now = FileTime(kernel) + FileTime(user);
    const double cpu = (cpu_now - cpu_before) / 1e7 / span * 100.0;
    cpu_before = cpu_now;

    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                         sizeof(memory));
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    // UI heartbeat.
    const long long posted = beat_posted_ns.load();
    double ui_delay_ms = beat_delay_ns.load() / 1e6;
    if (posted != 0) {
      const double waiting = (NowNs() - posted) / 1e9;
      ui_delay_ms = waiting * 1000.0;
      if (waiting >= kStallSeconds && !ui_stalled) {
        ui_stalled = true;
        Event("UI thread has not answered for %.0f s", waiting);
        WriteDump("hang", nullptr);
      }
    } else {
      if (ui_stalled) {
        Event("UI thread answers again");
        ui_stalled = false;
      }
      beat_posted_ns.store(NowNs());
      ui->PostTask([] {
        beat_delay_ns.store(NowNs() - beat_posted_ns.load());
        beat_posted_ns.store(0);
      });
    }

    // The game showing no frame for seconds, once it has shown some.
    const long long last_frame = g_last_frame_ns.load();
    if (last_frame != 0) {
      const double silent = (NowNs() - last_frame) / 1e9;
      if (silent >= kStallSeconds && !game_stalled) {
        game_stalled = true;
        Event("game has shown no frame for %.0f s (a long load, or frozen)", silent);
        if (!ui_stalled) {
          WriteDump("hang", nullptr);
        }
      } else if (silent < 1.0 && game_stalled) {
        game_stalled = false;
        Event("game shows frames again");
      }
    }

    std::fprintf(csv, "%s,%.0f,%.1f,%.2f,%.2f,%.2f,%d,%d,%.0f,%.0f,%.0f,%lu,%.1f\n",
                 WallClock("%H:%M:%S").c_str(), Elapsed(), fps, avg, p99, max, over33, over50, cpu,
                 memory.WorkingSetSize / 1048576.0, memory.PrivateUsage / 1048576.0, handles,
                 ui_delay_ms);
    std::fflush(csv);
  }

  Event("session end, %lld frames", g_total_frames.load());
  std::fclose(csv);
}

}  // namespace

namespace {
std::atomic<bool> g_stopping{false};
}  // namespace

void NoteStopping() {
  g_stopping.store(true);
}

bool Stopping() {
  return g_stopping.load(std::memory_order_relaxed);
}

void NoteFrame() {
  if (!g_on.load(std::memory_order_relaxed)) {
    return;
  }
  const long long now = NowNs();
  const long long before = g_last_frame_ns.exchange(now);
  g_total_frames.fetch_add(1, std::memory_order_relaxed);
  if (before == 0) {
    return;
  }
  const float ms = static_cast<float>((now - before) / 1e6);
  {
    std::scoped_lock lock(g_frames_mutex);
    g_frames_ms.push_back(ms);
  }
  if (ms > kHitchMs) {
    Event("hitch %.0f ms", ms);
  }
}

void StartPerfLog(rex::ui::IUISystem& ui) {
  if (!GetPortSettings().perf_log.Get()) {
    return;
  }
  auto root = rex::GetSettingsRegistry().Find("app.root");
  if (!root || !*root) {
    return;
  }
  g_folder = std::filesystem::path((*root)->GetText()) / "logs";
  std::error_code error;
  std::filesystem::create_directories(g_folder, error);
  g_stamp = WallClock("%Y%m%d_%H%M%S");
  g_start = Clock::now();
  g_events = _wfopen((g_folder / ("events_" + g_stamp + ".log")).c_str(), L"w");
  g_previous_filter = SetUnhandledExceptionFilter(&OnCrash);
  g_on.store(true);
  g_writer = std::jthread(Write, &ui);
}

void StopPerfLog() {
  g_on.store(false);
  g_writer = {};
  std::scoped_lock lock(g_events_mutex);
  if (g_events) {
    std::fclose(g_events);
    g_events = nullptr;
  }
}

}  // namespace thaw
