#pragma once

#include <cstdint>

namespace esphome::shelly_blu_bridge {

// ==================== Shelly manufacturer data ====================

// Advertising/scan-response manufacturer data of a Shelly BLU device:
//   A9 0B                 MFID 0x0BA9 (Allterco), little endian
//   01 <flags u16 le>     block 0x01: bit0 discoverable … bit4 pairing mode
//   0B <model u16 le>     block 0x0B: model id
//   0A <mac[6]>           block 0x0A: MAC, little endian
// The blocks carry no length byte, so unknown block ids end the walk.
inline constexpr uint8_t SHELLY_MFG_ID_LO = 0xA9;
inline constexpr uint8_t SHELLY_MFG_ID_HI = 0x0B;

inline bool is_shelly_mfg_data(const uint8_t *data, uint8_t len) {
  return data != nullptr && len >= 2 && data[0] == SHELLY_MFG_ID_LO &&
         data[1] == SHELLY_MFG_ID_HI;
}

inline uint8_t shelly_mfg_block_len(uint8_t block_id) {
  switch (block_id) {
    case 0x01: return 2;  // flags
    case 0x0A: return 6;  // MAC
    case 0x0B: return 2;  // model id
    default:   return 0;  // unknown: length is not derivable, stop here
  }
}

// Walks the blocks once and hands back whichever of them are present. The flags and the
// model id sit in the same payload, so reading them separately would walk it twice.
struct ShellyMfgInfo {
  bool     has_flags = false;
  uint16_t flags     = 0;
  bool     has_model = false;
  uint16_t model_id  = 0;
};

inline bool shelly_mfg_parse(const uint8_t *data, uint8_t len, ShellyMfgInfo *out) {
  if (!is_shelly_mfg_data(data, len))
    return false;
  for (uint8_t i = 2; i < len;) {
    const uint8_t block_id = data[i];
    const uint8_t block_len = shelly_mfg_block_len(block_id);
    if (block_len == 0 || i + 1 + block_len > len)
      break;  // unknown block: the rest is unparsable, but what we have is still good
    const uint16_t le16 = (uint16_t) data[i + 1] | ((uint16_t) data[i + 2] << 8);
    if (block_id == 0x01) {
      out->has_flags = true;
      out->flags = le16;
    } else if (block_id == 0x0B) {
      out->has_model = true;
      out->model_id = le16;
    }
    i += 1 + block_len;
  }
  return out->has_flags || out->has_model;
}

}  // namespace esphome::shelly_blu_bridge
