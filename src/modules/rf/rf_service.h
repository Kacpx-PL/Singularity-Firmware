#pragma once
#include <cstdint>

enum RfBand : uint8_t {
    RF_BAND_315 = 0,
    RF_BAND_433,
    RF_BAND_868_915,
};

struct RfSample {
    uint32_t frequency_hz;
    float rssi_dbm;
    uint32_t index;
    uint32_t count;
};

struct RfPulse {
    uint32_t frequency_hz;
    float rssi_dbm;
    uint32_t duration_us;
    bool level;
};

bool rf_service_available();
bool rf_service_start(RfBand band, uint32_t step_hz, uint16_t dwell_ms,
                      uint32_t start_hz, uint32_t end_hz, const char** err);
// Returns false with err unset when the next sample is not ready yet.
bool rf_service_poll(RfSample& out, const char** err);
void rf_service_stop();

bool rf_service_start_pulse(RfBand band, uint32_t frequency_hz,
                            uint32_t bandwidth_hz, const char** err);
bool rf_service_poll_pulse(RfPulse& out, const char** err);
