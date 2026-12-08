// thaw - the port's own settings, saved with the runtime's in thaw.toml under [thaw]

#pragma once

#include <rex/setting.h>

namespace thaw {

class PortSettings final : public rex::SettingOwner {
 public:
  PortSettings() : SettingOwner("thaw") {}

  REX_SETTING(bool, skip_intro, true, "Skip the publisher and studio videos when the game starts");
  REX_SETTING(bool, perf_log, true,
              "Write a performance log, hitch records and freeze dumps under the logs folder");
};

/** The port's settings. Registered by the app in OnConfigure. */
PortSettings& GetPortSettings();

}  // namespace thaw
