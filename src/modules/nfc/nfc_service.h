#pragma once
#include <cstdint>

// NFC reader on the CC1101 + NFC cap (ST25R3916 on the shared SPI bus, CS = G6, IRQ = G4),
// built on M5Stack's M5Unit-NFC library.
//
// Nothing here runs at boot and no RAM is used until an app first calls nfc.scan(): the library
// objects are created lazily, and only if spi_bus detected the CC1101 cap. On the LoRa cap G6 is
// the SX1262's BUSY output, so the library (which drives G6) must never be started there.
//
// All SPI access is wrapped in a SpiBusGuard. Only NFC-A is supported (MIFARE, NTAG, most access
// cards, ISO-DEP cards); B/F/V need the same flow with their own layer objects.
//
// Block access (nfc_service_read_block / write_block) works on the card found by the last scan:
//   MIFARE Classic        block = 16 bytes, every sector needs a key (default FFFFFFFFFFFF)
//   Ultralight / NTAG     block = one 4-byte page, no key
// Other card types (DESFire, ISO-DEP, ...) are identified but have no block memory.

struct NfcCardInfo {
    char tech[4];        // "A"
    char type[40];       // "MIFARE Classic 1K", "NTAG 215", ...
    char uid[32];        // "04:A2:B3:C4"
    uint8_t uid_len;     // 4, 7 or 10
    uint16_t atqa;
    uint8_t sak;
    uint16_t user_size;  // user memory in bytes (0 if unknown)
    uint16_t total_size; // total memory in bytes (0 if unknown)
    bool iso14443_4;
    bool identified;     // false: the type is only a guess from the SAK byte

    // Block access
    bool readable;       // nfc_service_read_block / write_block work for this card
    bool needs_key;      // MIFARE Classic: every sector needs a key
    uint8_t unit;        // bytes per block: 16 (Classic) or 4 (Ultralight/NTAG page), 0 if none
    uint16_t blocks;     // number of blocks/pages
    uint16_t first_user; // first user block/page
    uint16_t last_user;  // last user block/page
};

// How to access a block.
struct NfcAccess {
    bool has_key;        // false: the default key FFFFFFFFFFFF
    uint8_t key[6];
    bool key_b;          // authenticate with key B instead of key A (Classic only)
    bool force;          // writes only: allow protected blocks (block 0, sector trailers,
                         // NTAG config/lock pages) and skip the read-back check. Can brick a card.
};

enum NfcScanStatus : uint8_t {
    NFC_SCAN_NONE = 0,   // no card in the field
    NFC_SCAN_FOUND,      // `out` is filled
    NFC_SCAN_ERROR,      // `*err` says why (NFC unavailable / init failed)
};

// True if the CC1101 + NFC cap was found at boot (spi_bus_cap_type() == SPI_CAP_CC1101).
bool nfc_service_available();

// One polling round: looks for a card for up to timeout_ms, identifies it (once) and halts it
// again. Initializes the NFC chip on the first call (takes ~100-300 ms once). Turns the RF field on.
// A card that stays on the cap keeps being reported; NFC_SCAN_NONE once it is taken away.
NfcScanStatus nfc_service_scan(NfcCardInfo& out, uint32_t timeout_ms, const char** err);

// Reads one block/page of the card found by the last scan. `out` must hold 16 bytes, *out_len is
// set to the card's unit (16 or 4). On failure returns false and sets *err.
bool nfc_service_read_block(uint16_t block, const NfcAccess& acc, uint8_t* out, uint8_t* out_len,
                            const char** err);

// Writes exactly one block/page (len must equal the card's unit). Unless acc.force is set,
// protected blocks are refused and the data is read back and compared.
bool nfc_service_write_block(uint16_t block, const uint8_t* data, uint8_t len, const NfcAccess& acc,
                             const char** err);

// RF field off. Safe to call at any time (does nothing if NFC was never started). Called when an
// app closes so a field is never left on. A later scan re-enables it. Forgets the current card.
void nfc_service_stop();
