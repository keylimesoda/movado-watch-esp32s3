#pragma once

#include <stdbool.h>

// One-shot Wi-Fi + SNTP time sync (reads credentials from NVS "gpuck", syncs UTC,
// updates system clock & PCF85063 RTC, then completely powers down Wi-Fi!)
bool watch_ntp_sync_once(int timeout_ms);
