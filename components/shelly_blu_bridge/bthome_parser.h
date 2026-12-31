#pragma once

#include <cstdint>
#include <cmath>
#include <cstring>

#include <psa/crypto.h>
#include "esphome/core/log.h"

namespace esphome {
namespace shelly_blu_bridge {

struct BtHomeData {
  bool valid = false;
  // True when the payload was encrypted but no key/nonce combination produced a
  // valid MIC. Distinguishes "wrong key / foreign device" from "not a BTHome frame".
  bool mic_failed = false;
  // True when the frame carried the encryption flag (decrypted or not). A plain frame is only to be
  // trusted from a device without a key, see bthome_is_trusted().
  bool encrypted = false;
  // BTHome 0x00. A frame without it has no id to dedupe on: has_packet_id stays false.
  bool has_packet_id = false;
  uint8_t packet_id = 0;
  float battery = NAN;
  float target_temp = NAN;
  float current_temp = NAN;
  // First temperature object of the frame (0x45 or 0x02). The TRV reads two of them as
  // target/current, a plain sensor such as the H&T has just this one.
  float temperature = NAN;
  // Relative humidity in %: 0x2E (uint8, whole percent) or 0x03 (uint16, factor 0.01)
  float humidity = NAN;
  // Encryption counter (BTHome 4-byte LE header field). NOT monotonic: it restarts
  // at 0 after every reboot/battery change, so it must never be used for replay checks.
  bool     has_counter = false;
  uint32_t counter     = 0;
  // Button
  bool    has_button_event = false;
  uint8_t button_event     = 0x00;
  static const uint8_t MAX_BUTTON_EVENTS = 4;
  uint8_t button_event_count = 0;
  uint8_t button_events[MAX_BUTTON_EVENTS] = {0, 0, 0, 0};
  // Dimmer / scroll wheel (BTHome 0x3C): byte0 = direction (1=left/CCW, 2=right/CW), byte1 = steps
  bool    has_dimmer       = false;
  uint8_t dimmer_direction = 0;
  uint8_t dimmer_steps     = 0;
  // Rotation / magic wand (BTHome 0x3F): sint16, factor 0.1; may repeat (3 axes per frame)
  static const uint8_t MAX_ROTATION = 3;
  uint8_t rotation_count = 0;
  float   rotation[MAX_ROTATION] = {NAN, NAN, NAN};
  // Active channel (BTHome 0x60): uint8
  bool    has_channel    = false;
  uint8_t active_channel = 0;
  // Window / opening state (BTHome 0x2D): 0 = closed, 1 = open
  bool    has_window  = false;
  bool    window_open = false;
  // Motion (BTHome 0x21): 0 = clear, 1 = motion detected
  bool    has_motion = false;
  bool    motion     = false;
  // Light level (BTHome 0x64): 0 = dark, 1 = twilight, 2 = bright (the SBMO-103Z sends this instead of lux)
  bool    has_light_level = false;
  uint8_t light_level     = 0;
  // Illuminance (BTHome 0x05): uint24, factor 0.01 lx
  float   illuminance = NAN;
  // Device type id (BTHome 0xF0): uint16. Shelly BLU Door/Window = 0x0002.
  bool     has_device_type = false;
  uint16_t device_type_id  = 0;
  // Firmware version (BTHome 0xF1): uint32 whose BYTES in big-endian order are
  // major.minor.patch.rc — not a number. 0x01001700 -> 1.0.23.0
  bool    has_firmware = false;
  uint8_t firmware[4]  = {0, 0, 0, 0};
  // True when the version came as the 3-byte object 0xF2 (major.minor.patch, no rc part).
  bool    firmware_three_part = false;
};

// BTHome 0x3A button event codes. Shelly encodes "hold" as 0x80 from FW 1.0.20 on and
// as 0xFE on older firmware — a decoder must accept both or devices on old firmware
// fall through the cracks (SBDW-002C SPEC section 4, confirmed in the capture).
inline bool bthome_is_hold_event(uint8_t event) { return event == 0x80 || event == 0xFE; }

// With a key configured only encrypted frames count. A plain one can be sent by anyone who imitates
// the device's address, so it must not move a sensor or press a button.
inline bool bthome_is_trusted(const BtHomeData &data, bool has_key) { return !has_key || data.encrypted; }

// BTHome packet-id dedupe. A device repeats the identical advertisement in a burst for
// every event, so only a change in packet id marks a new event. Gaps and the 0xFF->0x00
// wrap are normal and must NOT be treated as out of order.
inline bool bthome_is_new_packet_id(bool has_last, uint8_t last, uint8_t current) {
  return !has_last || current != last;
}

class BtHomeParser {
 public:
  // Parse a BTHome v2 advertisement payload (after UUID bytes have been stripped).
  //
  // mac : 6-byte device address in little-endian order (peer_addr_ layout).
  //       Required for encrypted advertisements; ignored for unencrypted ones.
  // key : 16-byte AES-128 encryption key.
  //       Pass nullptr (or omit) for unencrypted packets.
  static BtHomeData parse(const uint8_t *data, uint16_t length,
                          const uint8_t *mac = nullptr,
                          const uint8_t *key = nullptr) {
    BtHomeData result;
    if (length < 2) return result;

    uint8_t dev_info  = data[0];
    uint8_t version   = (dev_info >> 5) & 0x07;
    bool    encrypted = (dev_info & 0x01) != 0;

    if (version != 2) return result;

    if (encrypted) {
      // Minimum: dev_info(1) + counter(4) + MIC(4) = 9 bytes
      if (length < 9 || !key || !mac) return result;
      return decrypt_and_parse_(data, length, mac, key);
    }

    // Unencrypted: objects start at byte 1
    parse_objects_(data + 1, length - 1, result);
    result.valid = true;
    return result;
  }

 private:
  // Data length of a BTHome v2 object id, used to skip objects this parser does not
  // decode. 0 = unknown or variable-length: parsing must stop there, because guessing
  // the size desynchronises every object after it.
  static uint8_t object_data_len_(uint8_t obj_id) {
    static const uint8_t LEN[0x61] = {
      /* 0x00 */ 1, 1, 2, 2, 3, 3, 2, 2,
      /* 0x08 */ 2, 1, 3, 3, 2, 2, 2, 1,
      /* 0x10 */ 1, 1, 2, 2, 2, 1, 1, 1,
      /* 0x18 */ 1, 1, 1, 1, 1, 1, 1, 1,
      /* 0x20 */ 1, 1, 1, 1, 1, 1, 1, 1,
      /* 0x28 */ 1, 1, 1, 1, 1, 1, 1, 1,
      /* 0x30 */ 0, 0, 0, 0, 0, 0, 0, 0,
      /* 0x38 */ 0, 0, 1, 0, 2, 2, 4, 2,
      /* 0x40 */ 2, 2, 3, 2, 2, 2, 1, 2,
      /* 0x48 */ 2, 2, 2, 3, 4, 4, 4, 4,
      /* 0x50 */ 4, 2, 2, 0, 0, 4, 2, 1,
      /* 0x58 */ 1, 1, 2, 4, 4, 2, 2, 2,
      /* 0x60 */ 1,
    };
    if (obj_id < 0x61) return LEN[obj_id];
    switch (obj_id) {
      case 0xF0: return 2;  // device type id
      case 0xF1: return 4;  // firmware version (4 bytes)
      case 0xF2: return 3;  // firmware version (3 bytes)
      default:   return 0;
    }
  }

  // Parse the flat BTHome object list into result.
  // Does NOT set result.valid — caller is responsible.
  static void parse_objects_(const uint8_t *data, uint16_t length, BtHomeData &result) {
    uint16_t pos       = 0;
    int      temp_idx  = 0;

    while (pos < length) {
      uint8_t obj_id = data[pos++];

      switch (obj_id) {
        case 0x00:  // packet_id (uint8)
          if (pos >= length) return;
          result.packet_id = data[pos++];
          result.has_packet_id = true;
          break;
        case 0x01:  // battery (uint8, %)
          if (pos >= length) return;
          result.battery = data[pos++];
          break;
        case 0x05:  // illuminance (uint24 LE, factor 0.01 lx)
          if (pos + 2 < length) {
            uint32_t raw = (uint32_t) data[pos] | ((uint32_t) data[pos + 1] << 8) |
                           ((uint32_t) data[pos + 2] << 16);
            result.illuminance = raw * 0.01f;
            pos += 3;
          } else {
            return;
          }
          break;
        case 0x21:  // motion (uint8): 0 = clear, 1 = detected
          if (pos >= length) return;
          result.has_motion = true;
          result.motion     = data[pos++] != 0;
          break;
        case 0x64:  // light level (uint8): 0 = dark, 1 = twilight, 2 = bright
          if (pos >= length) return;
          result.has_light_level = true;
          result.light_level     = data[pos++];
          break;
        case 0x2D:  // window / opening (uint8): 0 = closed, 1 = open
          if (pos >= length) return;
          result.has_window  = true;
          result.window_open = data[pos++] != 0;
          break;
        case 0x45:  // temperature (sint16, factor 0.1 °C)
          if (pos + 1 >= length) return;
          {
            int16_t raw = (int16_t)(data[pos] | (data[pos + 1] << 8));
            float   t   = raw * 0.1f;
            pos += 2;
            if (temp_idx == 0) result.temperature = t;
            if (temp_idx == 0) result.target_temp  = t;
            else if (temp_idx == 1) result.current_temp = t;
            temp_idx++;
          }
          break;
        case 0x02:  // temperature (sint16, factor 0.01 °C)
          if (pos + 1 >= length) return;
          {
            int16_t raw = (int16_t)(data[pos] | (data[pos + 1] << 8));
            float   t   = raw * 0.01f;
            pos += 2;
            if (temp_idx == 0) result.temperature = t;
            if (temp_idx == 0) result.target_temp  = t;
            else if (temp_idx == 1) result.current_temp = t;
            temp_idx++;
          }
          break;
        case 0x03:  // humidity (uint16 LE, factor 0.01 %)
          if (pos + 1 < length) {
            result.humidity = (uint16_t)(data[pos] | (data[pos + 1] << 8)) * 0.01f;
            pos += 2;
          } else {
            return;
          }
          break;
        case 0x2E:  // humidity (uint8, whole %) — what the SBHT-203C sends
          if (pos >= length) return;
          result.humidity = data[pos++];
          break;
        case 0x3A:  // button event (uint8): 0x01=press 0x02=double 0x03=triple 0x04=long
                    //                       0x80=hold (FW >= 1.0.20), 0xFE=hold (older FW)
          if (pos < length) {
            const uint8_t event = data[pos++];
            if (event != 0x00 && !result.has_button_event) {
              result.button_event = event;
              result.has_button_event = true;
            }
            if (result.button_event_count < BtHomeData::MAX_BUTTON_EVENTS) {
              result.button_events[result.button_event_count] = event;
            }
            result.button_event_count++;
          }
          break;
        case 0x3C:  // dimmer / scroll wheel: byte0 = direction (1=left, 2=right), byte1 = steps
          if (pos + 1 >= length) return;
          result.has_dimmer       = true;
          result.dimmer_direction = data[pos];
          result.dimmer_steps     = data[pos + 1];
          pos += 2;
          break;
        case 0x3F:  // rotation angle (sint16, factor 0.1) — repeats for multi-axis magic wand
          if (pos + 1 >= length) return;
          {
            int16_t raw = (int16_t)(data[pos] | (data[pos + 1] << 8));
            if (result.rotation_count < BtHomeData::MAX_ROTATION)
              result.rotation[result.rotation_count] = raw * 0.1f;
            result.rotation_count++;
            pos += 2;
          }
          break;
        case 0x60:  // active channel (uint8)
          if (pos >= length) return;
          result.active_channel = data[pos++];
          result.has_channel    = true;
          break;
        case 0x54:  // raw: a length byte, then that many bytes (the TRV sends four). Nothing reads them.
          if (pos >= length || pos + 1 + data[pos] > length) return;
          pos += 1 + data[pos];
          break;
        case 0xF0:  // device type id (uint16 LE)
          if (pos + 1 < length) {
            result.has_device_type = true;
            result.device_type_id  = (uint16_t)(data[pos] | (data[pos + 1] << 8));
            pos += 2;
          } else {
            return;
          }
          break;
        case 0xF1:  // firmware version: uint32 LE whose big-endian bytes are major.minor.patch.rc
          if (pos + 3 < length) {
            result.has_firmware = true;
            result.firmware[0]  = data[pos + 3];
            result.firmware[1]  = data[pos + 2];
            result.firmware[2]  = data[pos + 1];
            result.firmware[3]  = data[pos];
            pos += 4;
          } else {
            return;
          }
          break;
        case 0xF2:  // firmware version: uint24 LE, bytes patch/minor/major (0x01020C -> 1.2.12)
          if (pos + 2 < length) {
            result.has_firmware = true;
            result.firmware[0]  = data[pos + 2];
            result.firmware[1]  = data[pos + 1];
            result.firmware[2]  = data[pos];
            result.firmware[3]  = 0;
            result.firmware_three_part = true;
            pos += 3;
          } else {
            return;
          }
          break;
        default: {
          // Unknown object — skip it using the BTHome length table. A zero length means
          // unknown or variable size, and guessing would desynchronise everything after it.
          uint8_t skip = object_data_len_(obj_id);
          if (skip == 0 || pos + skip > length) return;
          pos += skip;
          break;
        }
      }
    }
  }

  // AES-128-CCM with a 13-byte nonce and a 4-byte MIC through PSA Crypto (ESP-IDF 6 has no public
  // mbedtls/ccm.h any more). ct_len must be <= 64. Returns false when the MIC does not match.
  static bool ccm_auth_decrypt_(const uint8_t *key, const uint8_t *nonce, const uint8_t *aad, size_t aad_len,
                                const uint8_t *ciphertext, size_t ct_len, const uint8_t *mic, uint8_t *plaintext) {
    if (psa_crypto_init() != PSA_SUCCESS) return false;  // returns at once when already initialised

    // PSA takes ciphertext and MIC as one buffer.
    uint8_t sealed[64 + 4];
    memcpy(sealed, ciphertext, ct_len);
    memcpy(sealed + ct_len, mic, 4);

    const psa_algorithm_t alg = PSA_ALG_AEAD_WITH_SHORTENED_TAG(PSA_ALG_CCM, 4);
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attributes, 128);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attributes, alg);

    psa_key_id_t key_id;
    if (psa_import_key(&attributes, key, 16, &key_id) != PSA_SUCCESS) return false;
    size_t out_len = 0;
    const psa_status_t status = psa_aead_decrypt(key_id, alg, nonce, 13, aad, aad_len, sealed, ct_len + 4,
                                                 plaintext, ct_len, &out_len);
    psa_destroy_key(key_id);
    return status == PSA_SUCCESS && out_len == ct_len;
  }

  // Decrypt AES-128-CCM payload, then parse the resulting object list.
  //
  // Advertisement layout (data[0..length-1], UUID already stripped):
  //   [dev_info : 1]  [ciphertext : length-9]  [counter : 4]  [MIC : 4]
  //
  // BTHome v2 nonce (13 bytes):
  //   MAC[0..5] (display order)  |  0xD2 0xFC (UUID)  |  dev_info  |  counter[0..3]
  // AAD is empty. MiBeacon/Xiaomi decoders pass 0x11 as AAD — that always fails here.
  static BtHomeData decrypt_and_parse_(const uint8_t *data, uint16_t length,
                                        const uint8_t *mac, const uint8_t *key) {
    BtHomeData result;
    result.encrypted = true;

    uint8_t         dev_info   = data[0];
    uint16_t        ct_len     = length - 9;         // ciphertext length
    const uint8_t  *ciphertext = data + 1;
    const uint8_t  *counter    = data + 1 + ct_len;  // = data + length - 8
    const uint8_t  *mic        = data + length - 4;

    if (ct_len > 64) return result;  // sanity guard — BTHome payloads are tiny

    uint32_t cnt = (uint32_t) counter[0] | ((uint32_t) counter[1] << 8) |
                   ((uint32_t) counter[2] << 16) | ((uint32_t) counter[3] << 24);

    // Nonce with the MAC in display order (big endian) — the BTHome v2 layout, verified
    // against 11 real encrypted SBDW-002C packets. get_mac() returns little endian.
    uint8_t nonce_be[13];
    for (int i = 0; i < 6; i++) nonce_be[i] = mac[5 - i];
    nonce_be[6] = 0xD2;  // BTHome UUID low byte
    nonce_be[7] = 0xFC;  // BTHome UUID high byte
    nonce_be[8] = dev_info;
    memcpy(nonce_be + 9, counter, 4);

    // Fallback variants, kept only for devices that deviate from the spec.
    uint8_t nonce_le[13];
    memcpy(nonce_le, mac, 6);
    memcpy(nonce_le + 6, nonce_be + 6, 7);
    uint8_t key_rev[16];
    for (int i = 0; i < 16; i++) key_rev[i] = key[15 - i];
    uint8_t aad[3] = {0xD2, 0xFC, dev_info};

    struct Try {
      const uint8_t *k;
      const uint8_t *n;
      const uint8_t *a;
      uint8_t alen;
      const char *label;
    };
    const Try tries[] = {
      { key,     nonce_be, nullptr, 0, "key=norm mac=BE aad=no"  },  // BTHome v2, verified
      { key,     nonce_le, nullptr, 0, "key=norm mac=LE aad=no"  },
      { key_rev, nonce_be, nullptr, 0, "key=rev  mac=BE aad=no"  },
      { key_rev, nonce_le, nullptr, 0, "key=rev  mac=LE aad=no"  },
      { key,     nonce_be, aad,     3, "key=norm mac=BE aad=yes" },
      { key,     nonce_le, aad,     3, "key=norm mac=LE aad=yes" },
      { key_rev, nonce_be, aad,     3, "key=rev  mac=BE aad=yes" },
      { key_rev, nonce_le, aad,     3, "key=rev  mac=LE aad=yes" },
    };
    const uint8_t n_tries = (uint8_t) (sizeof(tries) / sizeof(tries[0]));

    // Remember which variant last worked so the fallback sweep runs at most once.
    static uint8_t preferred = 0;

    uint8_t plaintext[64];
    for (uint8_t i = 0; i < n_tries; i++) {
      // Try `preferred` first, then every other variant in order.
      uint8_t idx = (i == 0) ? preferred : ((i <= preferred) ? (uint8_t) (i - 1) : i);
      const Try &t = tries[idx];
      if (ccm_auth_decrypt_(t.k, t.n, t.a, t.alen, ciphertext, ct_len, mic, plaintext)) {
        if (idx != 0) {
          ESP_LOGV("bthome", "CCM decrypt OK with non-standard variant %s", t.label);
        }
        preferred = idx;
        parse_objects_(plaintext, ct_len, result);
        result.has_counter = true;
        result.counter     = cnt;
        result.valid       = true;
        return result;
      }
    }

    // All combinations failed — wrong key or a foreign device. Never log key material.
    static uint32_t last_logged_counter = 0xFFFFFFFF;
    if (cnt != last_logged_counter) {
      last_logged_counter = cnt;
      ESP_LOGW("bthome", "CCM decrypt failed (MIC mismatch) ct_len=%u counter=%u",
               (unsigned) ct_len, (unsigned) cnt);
    }
    result.mic_failed  = true;
    result.has_counter = true;
    result.counter     = cnt;
    return result;
  }
};

}  // namespace shelly_blu_bridge
}  // namespace esphome
