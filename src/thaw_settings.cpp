// thaw - the port's own settings

#include "thaw_settings.h"

namespace thaw {

PortSettings& GetPortSettings() {
  static PortSettings settings;
  return settings;
}

}  // namespace thaw
