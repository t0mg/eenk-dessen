#pragma once

#include "NeuUi.h"

extern "C" {
#include "dessen.h"
}

namespace eenk_dsn {

// Run the centered halftoned Help & About modal explaining eenk and showing
// a scannable QR code + link to the eenk project website.
void runHelpModal(const dsn_device_info& dev, neu::ModalBounds& bounds);

}  // namespace eenk_dsn
