#pragma once

#include "AppSettings.h"
#include "NeuUi.h"

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

// Run the centered halftoned Settings modal. Persists any changes to
// <appDir>/settings.ini and returns true if any setting was modified.
bool runSettingsModal(const dsn_device_info& dev, AppSettings& settings,
                      neu::ModalBounds& bounds);

}  // namespace eenk_dsn
