// thaw - development aids, off unless their environment variables are set
//
//   THAW_DUMP_MEM=<file>      writes the loaded image (0x82000000 to 0x82780000) to the file
//   THAW_DUMP_AT=<seconds>    when to write it, 25 by default
//   THAW_RESTART_AT=<seconds>  asks for a restart then, as the menu's Restart now does
//   THAW_STALL_AT=<seconds>    blocks the UI thread for 12 s then, to test the freeze watchdog
//   THAW_POKE=<hex>=<float>,...   keeps writing big endian floats at guest addresses

#include "thaw_debug.h"

#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <rex/app/app.h>
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>

namespace thaw {
namespace {

std::jthread g_debug;
rex::ui::IUISystem* g_ui = nullptr;

struct Poke {
  rex::u32 address;
  float value;
};

std::vector<Poke> ParsePokes(const char* text) {
  std::vector<Poke> pokes;
  std::string rest = text ? text : "";
  while (!rest.empty()) {
    const size_t comma = rest.find(',');
    const std::string item = rest.substr(0, comma);
    rest = comma == std::string::npos ? "" : rest.substr(comma + 1);
    const size_t equals = item.find('=');
    if (equals == std::string::npos) {
      continue;
    }
    pokes.push_back({static_cast<rex::u32>(std::strtoul(item.substr(0, equals).c_str(), nullptr, 16)),
                     static_cast<float>(std::atof(item.substr(equals + 1).c_str()))});
  }
  return pokes;
}

void Dump(rex::kernel::GuestMemory& memory, const char* file) {
  constexpr rex::u32 kBase = 0x82000000, kEnd = 0x82780000, kPage = 0x10000;
  FILE* out = std::fopen(file, "wb");
  if (!out) {
    return;
  }
  std::vector<std::byte> page(kPage);
  for (rex::u32 address = kBase; address < kEnd; address += kPage) {
    if (!memory.CopyFrom(address, page)) {
      std::memset(page.data(), 0, page.size());
    }
    std::fwrite(page.data(), 1, page.size(), out);
  }
  std::fclose(out);
}

}  // namespace

void StartDebugAids(rex::ui::IUISystem& ui) {
  g_ui = &ui;
  const char* dump = std::getenv("THAW_DUMP_MEM");
  const std::vector<Poke> pokes = ParsePokes(std::getenv("THAW_POKE"));
  if (const char* restart = std::getenv("THAW_RESTART_AT")) {
    static std::jthread restarter([after = std::atof(restart)](std::stop_token stop) {
      const auto start = std::chrono::steady_clock::now();
      while (!stop.stop_requested()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() >=
            after) {
          rex::app::RequestRestart();
          return;
        }
      }
    });
  }
  if (const char* stall = std::getenv("THAW_STALL_AT")) {
    static std::jthread staller([after = std::atof(stall)](std::stop_token) {
      std::this_thread::sleep_for(std::chrono::duration<double>(after));
      if (g_ui) {
        g_ui->PostTask([] { std::this_thread::sleep_for(std::chrono::seconds(12)); });
      }
    });
  }
  if (!dump && pokes.empty()) {
    return;
  }
  const char* at = std::getenv("THAW_DUMP_AT");
  const double dump_at = at ? std::atof(at) : 25.0;
  g_debug = std::jthread([dump = std::string(dump ? dump : ""), pokes, dump_at](std::stop_token stop) {
    const auto start = std::chrono::steady_clock::now();
    bool dumped = dump.empty();
    while (!stop.stop_requested()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      rex::kernel::TitleRuntime* runtime = rex::kernel::GetProcessRuntime();
      if (!runtime || !runtime->IsRunning()) {
        continue;
      }
      rex::kernel::GuestMemory& memory = runtime->GetGuestMemory();
      for (const Poke& poke : pokes) {
        const rex::u32 bits = std::byteswap(std::bit_cast<rex::u32>(poke.value));
        (void)memory.Store(poke.address, bits);
      }
      const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
      if (!dumped && elapsed.count() >= dump_at) {
        Dump(memory, dump.c_str());
        dumped = true;
      }
    }
  });
}

void StopDebugAids() {
  if (g_debug.joinable()) {
    g_debug.request_stop();
    g_debug.join();
  }
}

}  // namespace thaw
