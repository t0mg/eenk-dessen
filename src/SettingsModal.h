#pragma once

#include <functional>

#include "AppSettings.h"
#include "NeuUi.h"

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

// Run the centered halftoned Settings modal. Users can freely rotate through
// all options while the modal stays open. On exit (Back or backdrop tap), any
// net changes are persisted to <appDir>/settings.ini; when `onApply` is
// non-null (e.g. inside StoryPlayer), a "Loading font..." message is shown
// inside the modal while `onApply()` runs, and true is returned so the caller
// can dismiss the parent menu and show the updated story right away.
bool runSettingsModal(const dsn_device_info& dev, AppSettings& settings,
                      neu::ModalBounds& bounds,
                      const std::function<void()>& onApply = nullptr);

}  // namespace eenk_dsn
