#pragma once
#include "Arduino.h"
namespace mock { extern uint64_t lastWdtUs, maxWdtGapUs; extern uint32_t wdtTimeoutSec; extern bool wdtAdded; }
inline int esp_task_wdt_init(uint32_t sec, bool) { mock::wdtTimeoutSec = sec; return 0; }
inline int esp_task_wdt_add(void*) { mock::wdtAdded = true; mock::lastWdtUs = mock::nowUs; return 0; }
inline int esp_task_wdt_reset() {
    mock::maxWdtGapUs = std::max(mock::maxWdtGapUs, mock::nowUs - mock::lastWdtUs);
    mock::lastWdtUs = mock::nowUs;
    return 0;
}
