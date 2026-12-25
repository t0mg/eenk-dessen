#pragma once

#include <functional>

#include "AppSettings.h"
#include "NeuUi.h"

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

// Run the centered halftoned Settings modal. Persists any changes to
// <appDir>/settings.ini and returns true if any setting was modified.
// When `onApply` is non-null (e.g. inside StoryPlayer), toggling a font
// setting immediately displays a "Loading font..." status message inside the
// modal, runs `onApply()`, and auto-dismisses so the updated story is visible
// right away.
bool runSettingsModal(const dsn_device_info& dev, AppSettings& settings,
                      neu::ModalBounds& bounds,
                      const std::function<void()>& onApply = nullptr);

}  // namespace eenk_dsn
