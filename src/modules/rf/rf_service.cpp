#include "rf_service.h"
#include "../spi_bus/spi_bus.h"
#include "../../core/pins.h"

#include <Arduino.h>
#include <RadioLib.h>
#include <SPI.h>

#include <new>

namespace {

struct BandRange {
    uint32_t start_hz;
    uint32_t end_hz;
    bool rf_sw0;
    bool rf_sw1;
};

constexpr BandRange BAND_315 = { 300000000UL, 348000000UL, false, true };
constexpr BandRange BAND_433 = { 387000000UL, 464000000UL, true, false };
constexpr BandRange BAND_868_915 = { 779000000UL, 928000000UL, true, true };
constexpr uint32_t DEFAULT_FREQUENCY_STEP_HZ = 200000UL;
constexpr uint16_t DEFAULT_DWELL_MS = 8;
constexpr uint32_t MIN_FREQUENCY_STEP_HZ = 400UL;
constexpr uint32_t MAX_FREQUENCY_STEP_HZ = 1000000UL;
constexpr uint32_t MIN_RX_BANDWIDTH_HZ = 58000UL;
constexpr uint32_t MAX_RX_BANDWIDTH_HZ = 812000UL;
constexpr uint16_t MIN_DWELL_MS = 3;
constexpr uint16_t MAX_DWELL_MS = 1000;
constexpr uint32_t PULSE_BUFFER_SIZE = 128;

struct PulseBufferEntry {
    uint32_t duration_us;
    bool level;
};

Module* g_module = nullptr;
CC1101* g_radio = nullptr;
bool g_initialized = false;
bool g_scanning = false;
RfBand g_band = RF_BAND_315;
BandRange g_range = BAND_315;
uint32_t g_frequency_hz = 0;
uint32_t g_step_hz = DEFAULT_FREQUENCY_STEP_HZ;
uint16_t g_dwell_ms = DEFAULT_DWELL_MS;
uint32_t g_sample_index = 0;
uint32_t g_sample_count = 0;
uint32_t g_sample_due_ms = 0;
bool g_pulsing = false;
uint32_t g_pulse_frequency_hz = 0;
PulseBufferEntry g_pulse_buffer[PULSE_BUFFER_SIZE];
volatile uint32_t g_pulse_head = 0;
volatile uint32_t g_pulse_tail = 0;
volatile uint32_t g_pulse_last_edge_us = 0;
volatile bool g_pulse_last_level = false;

void IRAM_ATTR gdo0_pulse_isr() {
    const uint32_t now_us = micros();
    const bool level = digitalRead(SG_PIN_CC_GDO0);
    if (g_pulse_last_edge_us != 0) {
        const uint32_t duration_us = now_us - g_pulse_last_edge_us;
        if (duration_us >= 1 && duration_us <= 10000000) {
            const uint32_t next_tail = (g_pulse_tail + 1) % PULSE_BUFFER_SIZE;
            if (next_tail != g_pulse_head) {
                g_pulse_buffer[g_pulse_tail] = {
                    duration_us,
                    g_pulse_last_level,
                };
                g_pulse_tail = next_tail;
            }
        }
    }
    g_pulse_last_edge_us = now_us;
    g_pulse_last_level = level;
}

void set_error(const char** err, const char* message) {
    if (err) {
        *err = message;
    }
}

bool get_band_range(RfBand band, BandRange& out) {
    switch (band) {
        case RF_BAND_315:
            out = BAND_315;
            return true;
        case RF_BAND_433:
            out = BAND_433;
            return true;
        case RF_BAND_868_915:
            out = BAND_868_915;
            return true;
        default:
            return false;
    }
}

bool set_rf_path(RfBand band, const char** err) {
    const BandRange* range = nullptr;
    switch (band) {
        case RF_BAND_315:
            range = &BAND_315;
            break;
        case RF_BAND_433:
            range = &BAND_433;
            break;
        case RF_BAND_868_915:
            range = &BAND_868_915;
            break;
        default:
            set_error(err, "unsupported RF band");
            return false;
    }

    pinMode(SG_PIN_CC_RF_SW0, OUTPUT);
    digitalWrite(SG_PIN_CC_RF_SW0, range->rf_sw0 ? HIGH : LOW);

    const uint8_t gdo2_config = RADIOLIB_CC1101_GDOX_HW_TO_0 |
        (range->rf_sw1 ? RADIOLIB_CC1101_GDO2_INV : RADIOLIB_CC1101_GDO2_NORM);
    const int16_t state = g_radio->setDIOMapping(2, gdo2_config);
    if (state != RADIOLIB_ERR_NONE) {
        set_error(err, "CC1101 RF switch configuration failed");
        return false;
    }
    return true;
}

bool ensure_radio(const char** err) {
    if (g_initialized) {
        return true;
    }
    if (!rf_service_available()) {
        set_error(err, "no CC1101 cap detected");
        return false;
    }

    if (!g_module) {
        g_module = new (std::nothrow) Module(SG_PIN_CC_CS,
                                              SG_PIN_CC_GDO0,
                                              RADIOLIB_NC,
                                              RADIOLIB_NC,
                                              SPI,
                                              SPISettings(4000000, MSBFIRST, SPI_MODE0));
    }
    if (!g_module) {
        set_error(err, "out of memory for CC1101 module");
        return false;
    }
    if (!g_radio) {
        g_radio = new (std::nothrow) CC1101(g_module);
    }
    if (!g_radio) {
        set_error(err, "out of memory for CC1101 driver");
        return false;
    }

    ConfigFSK_t config;
    config.frequency = BAND_315.start_hz;
    config.bitRate = 4800;
    config.frequencyDeviation = 5000;
    config.receiverBandwidth = 812000;
    config.power = -30;
    config.preambleLength = 16;

    SpiBusGuard bus;
    const int16_t state = g_radio->begin(config);
    if (state != RADIOLIB_ERR_NONE) {
        Serial.printf("[RF] CC1101 init failed (%d)\n", state);
        set_error(err, "CC1101 initialization failed");
        return false;
    }
    if (!set_rf_path(RF_BAND_315, err)) {
        g_radio->standby();
        return false;
    }
    if (g_radio->standby() != RADIOLIB_ERR_NONE) {
        set_error(err, "CC1101 failed to enter standby");
        return false;
    }

    g_initialized = true;
    Serial.println("[RF] CC1101 ready (receive-only RSSI scanner)");
    return true;
}

bool tune_for_scan(uint32_t frequency_hz, RfBand band, const char** err) {
    int16_t state = g_radio->standby();
    if (state != RADIOLIB_ERR_NONE) {
        set_error(err, "CC1101 failed to enter standby while tuning");
        return false;
    }
    state = g_radio->setFrequency(frequency_hz);
    if (state != RADIOLIB_ERR_NONE) {
        set_error(err, "CC1101 rejected scan frequency");
        return false;
    }
    state = g_radio->receiveDirectAsync();
    if (state != RADIOLIB_ERR_NONE) {
        set_error(err, "CC1101 failed to enter receive mode");
        return false;
    }
    if (!set_rf_path(band, err)) {
        return false;
    }
    return true;
}

void stop_locked() {
    g_scanning = false;
    g_pulsing = false;
    detachInterrupt(digitalPinToInterrupt(SG_PIN_CC_GDO0));
    if (!g_initialized) {
        return;
    }

    const int16_t state = g_radio->standby();
    if (state != RADIOLIB_ERR_NONE) {
        Serial.printf("[RF] CC1101 standby failed while stopping (%d)\n", state);
    }
    const char* err = nullptr;
    if (!set_rf_path(RF_BAND_315, &err)) {
        Serial.printf("[RF] %s\n", err ? err : "could not set idle RF path");
    }
}

} // namespace

bool rf_service_available() {
    return spi_bus_cap_type() == SPI_CAP_CC1101;
}

bool rf_service_start(RfBand band, uint32_t step_hz, uint16_t dwell_ms,
                      uint32_t start_hz, uint32_t end_hz, const char** err) {
    if (err) {
        *err = nullptr;
    }
    if (!rf_service_available()) {
        set_error(err, "no CC1101 cap detected");
        return false;
    }
    if (step_hz < MIN_FREQUENCY_STEP_HZ || step_hz > MAX_FREQUENCY_STEP_HZ) {
        set_error(err, "frequency step must be 400..1000000 Hz");
        return false;
    }
    if (dwell_ms < MIN_DWELL_MS || dwell_ms > MAX_DWELL_MS) {
        set_error(err, "dwell must be 3..1000 ms");
        return false;
    }
    BandRange band_range;
    if (!get_band_range(band, band_range)) {
        set_error(err, "unsupported RF band");
        return false;
    }
    if (start_hz == 0 && end_hz == 0) {
        start_hz = band_range.start_hz;
        end_hz = band_range.end_hz;
    } else if (start_hz < band_range.start_hz || end_hz > band_range.end_hz ||
               start_hz >= end_hz) {
        set_error(err, "scan range must stay within the selected RF band");
        return false;
    }

    if (!ensure_radio(err)) {
        return false;
    }

    SpiBusGuard bus;
    const int16_t standby_state = g_radio->standby();
    if (standby_state != RADIOLIB_ERR_NONE) {
        set_error(err, "CC1101 failed to enter standby before band change");
        stop_locked();
        return false;
    }
    if (!set_rf_path(band, err)) {
        stop_locked();
        return false;
    }
    const uint32_t requested_bandwidth = step_hz > MAX_RX_BANDWIDTH_HZ / 2
        ? MAX_RX_BANDWIDTH_HZ
        : max(MIN_RX_BANDWIDTH_HZ, step_hz * 2);
    const int16_t bandwidth_state = g_radio->setRxBandwidth(requested_bandwidth);
    if (bandwidth_state != RADIOLIB_ERR_NONE) {
        set_error(err, "CC1101 rejected scan receiver bandwidth");
        stop_locked();
        return false;
    }

    g_band = band;
    g_range = { start_hz, end_hz, band_range.rf_sw0, band_range.rf_sw1 };
    g_step_hz = step_hz;
    g_dwell_ms = dwell_ms;
    g_frequency_hz = g_range.start_hz;
    g_sample_index = 0;
    g_sample_count = ((g_range.end_hz - g_range.start_hz) / g_step_hz) + 1;
    if (!tune_for_scan(g_frequency_hz, g_band, err)) {
        stop_locked();
        return false;
    }

    g_sample_due_ms = millis() + g_dwell_ms;
    g_scanning = true;
    return true;
}

bool rf_service_start_pulse(RfBand band, uint32_t frequency_hz,
                            uint32_t bandwidth_hz, const char** err) {
    if (err) {
        *err = nullptr;
    }
    if (!rf_service_available()) {
        set_error(err, "no CC1101 cap detected");
        return false;
    }
    BandRange band_range;
    if (!get_band_range(band, band_range)) {
        set_error(err, "unsupported RF band");
        return false;
    }
    if (frequency_hz < band_range.start_hz || frequency_hz > band_range.end_hz) {
        set_error(err, "pulse frequency must stay within the selected RF band");
        return false;
    }
    if (bandwidth_hz < MIN_RX_BANDWIDTH_HZ || bandwidth_hz > MAX_RX_BANDWIDTH_HZ) {
        set_error(err, "pulse bandwidth must be 58000..812000 Hz");
        return false;
    }
    if (!ensure_radio(err)) {
        return false;
    }

    g_scanning = false;
    g_pulsing = false;
    detachInterrupt(digitalPinToInterrupt(SG_PIN_CC_GDO0));
    SpiBusGuard bus;
    const int16_t standby_state = g_radio->standby();
    if (standby_state != RADIOLIB_ERR_NONE) {
        set_error(err, "CC1101 failed to enter standby before pulse receive");
        return false;
    }
    if (!set_rf_path(band, err)) {
        stop_locked();
        return false;
    }
    if (g_radio->setRxBandwidth(bandwidth_hz) != RADIOLIB_ERR_NONE) {
        set_error(err, "CC1101 rejected pulse receiver bandwidth");
        stop_locked();
        return false;
    }
    if (g_radio->setFrequency(frequency_hz) != RADIOLIB_ERR_NONE) {
        set_error(err, "CC1101 rejected pulse frequency");
        stop_locked();
        return false;
    }
    if (g_radio->receiveDirectAsync() != RADIOLIB_ERR_NONE) {
        set_error(err, "CC1101 failed to enter pulse receive mode");
        stop_locked();
        return false;
    }

    g_band = band;
    g_pulse_frequency_hz = frequency_hz;
    g_pulse_head = 0;
    g_pulse_tail = 0;
    g_pulse_last_edge_us = 0;
    g_pulse_last_level = digitalRead(SG_PIN_CC_GDO0);
    pinMode(SG_PIN_CC_GDO0, INPUT);
    attachInterrupt(digitalPinToInterrupt(SG_PIN_CC_GDO0),
                    gdo0_pulse_isr, CHANGE);
    g_pulsing = true;
    return true;
}

bool rf_service_poll(RfSample& out, const char** err) {
    if (err) {
        *err = nullptr;
    }
    if (!g_scanning) {
        set_error(err, "RF scan is not active");
        return false;
    }

    const uint32_t now = millis();
    if ((int32_t)(now - g_sample_due_ms) < 0) {
        return false;
    }

    SpiBusGuard bus;
    out.frequency_hz = g_frequency_hz;
    out.rssi_dbm = g_radio->getRSSI();
    out.index = g_sample_index + 1;
    out.count = g_sample_count;
    g_sample_index++;

    uint32_t next_frequency = g_frequency_hz + g_step_hz;
    if (next_frequency > g_range.end_hz) {
        next_frequency = g_range.start_hz;
        g_sample_index = 0;
    }

    const char* tune_error = nullptr;
    if (!tune_for_scan(next_frequency, g_band, &tune_error)) {
        Serial.printf("[RF] scan stopped: %s\n", tune_error ? tune_error : "tuning failed");
        stop_locked();
        set_error(err, tune_error ? tune_error : "CC1101 tuning failed");
        return false;
    }
    g_frequency_hz = next_frequency;
    g_sample_due_ms = millis() + g_dwell_ms;
    return true;
}

bool rf_service_poll_pulse(RfPulse& out, const char** err) {
    if (err) {
        *err = nullptr;
    }
    if (!g_pulsing) {
        set_error(err, "RF pulse receive is not active");
        return false;
    }
    if (g_pulse_head == g_pulse_tail) {
        return false;
    }

    const PulseBufferEntry pulse = g_pulse_buffer[g_pulse_head];
    g_pulse_head = (g_pulse_head + 1) % PULSE_BUFFER_SIZE;
    out.frequency_hz = g_pulse_frequency_hz;
    {
        SpiBusGuard bus;
        out.rssi_dbm = g_radio->getRSSI();
    }
    out.duration_us = pulse.duration_us;
    out.level = pulse.level;
    return true;
}

void rf_service_stop() {
    if (!g_initialized || !rf_service_available()) {
        g_scanning = false;
        return;
    }
    SpiBusGuard bus;
    stop_locked();
}
