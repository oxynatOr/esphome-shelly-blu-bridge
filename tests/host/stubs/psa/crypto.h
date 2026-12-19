// Host-test stub for psa/crypto.h.
//
// Implements just enough of the PSA Crypto API for bthome_parser.h: importing one AES-128 key and
// CCM authenticated decryption (ciphertext and tag in one buffer). Self-contained so the parser
// test needs no mbedTLS checkout on the host.
//
// This is TEST-ONLY code. On the device the real PSA Crypto from ESP-IDF is used.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace bthome_test_aes {

inline const uint8_t *sbox() {
  static uint8_t s[256];
  static bool init = false;
  if (!init) {
    uint8_t p = 1, q = 1;
    do {
      p = (uint8_t) (p ^ (uint8_t) (p << 1) ^ (p & 0x80 ? 0x1B : 0));
      q ^= (uint8_t) (q << 1);
      q ^= (uint8_t) (q << 2);
      q ^= (uint8_t) (q << 4);
      if (q & 0x80) q ^= 0x09;
      uint8_t x = (uint8_t) (q ^ (uint8_t) ((q << 1) | (q >> 7)) ^
                             (uint8_t) ((q << 2) | (q >> 6)) ^
                             (uint8_t) ((q << 3) | (q >> 5)) ^
                             (uint8_t) ((q << 4) | (q >> 4)));
      s[p] = (uint8_t) (x ^ 0x63);
    } while (p != 1);
    s[0] = 0x63;
    init = true;
  }
  return s;
}

inline uint8_t xtime(uint8_t a) { return (uint8_t) ((a << 1) ^ ((a & 0x80) ? 0x1B : 0)); }

struct Aes128 {
  uint8_t round_key[176] = {};

  void set_key(const uint8_t *key) {
    const uint8_t *s = sbox();
    static const uint8_t RCON[10] = {0x01, 0x02, 0x04, 0x08, 0x10,
                                     0x20, 0x40, 0x80, 0x1B, 0x36};
    std::memcpy(round_key, key, 16);
    for (int i = 4; i < 44; i++) {
      uint8_t t[4];
      std::memcpy(t, round_key + (i - 1) * 4, 4);
      if (i % 4 == 0) {
        uint8_t tmp = t[0];
        t[0] = (uint8_t) (s[t[1]] ^ RCON[i / 4 - 1]);
        t[1] = s[t[2]];
        t[2] = s[t[3]];
        t[3] = s[tmp];
      }
      for (int j = 0; j < 4; j++)
        round_key[i * 4 + j] = (uint8_t) (round_key[(i - 4) * 4 + j] ^ t[j]);
    }
  }

  void encrypt_block(const uint8_t in[16], uint8_t out[16]) const {
    const uint8_t *s = sbox();
    uint8_t st[16];
    for (int i = 0; i < 16; i++) st[i] = (uint8_t) (in[i] ^ round_key[i]);

    for (int round = 1; round <= 10; round++) {
      for (int i = 0; i < 16; i++) st[i] = s[st[i]];
      // ShiftRows (column-major state: byte index = 4*col + row)
      uint8_t t[16];
      for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++) t[4 * c + r] = st[4 * ((c + r) % 4) + r];
      std::memcpy(st, t, 16);
      if (round != 10) {
        for (int c = 0; c < 4; c++) {
          uint8_t *col = st + 4 * c;
          uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
          uint8_t all = (uint8_t) (a0 ^ a1 ^ a2 ^ a3);
          col[0] = (uint8_t) (a0 ^ all ^ xtime((uint8_t) (a0 ^ a1)));
          col[1] = (uint8_t) (a1 ^ all ^ xtime((uint8_t) (a1 ^ a2)));
          col[2] = (uint8_t) (a2 ^ all ^ xtime((uint8_t) (a2 ^ a3)));
          col[3] = (uint8_t) (a3 ^ all ^ xtime((uint8_t) (a3 ^ a0)));
        }
      }
      for (int i = 0; i < 16; i++) st[i] ^= round_key[round * 16 + i];
    }
    std::memcpy(out, st, 16);
  }
};

}  // namespace bthome_test_aes

using psa_status_t = int32_t;
using psa_algorithm_t = uint32_t;
using psa_key_id_t = uint32_t;

#define PSA_SUCCESS 0
#define PSA_ERROR_INVALID_ARGUMENT -135
#define PSA_ERROR_INVALID_SIGNATURE -149
#define PSA_KEY_TYPE_AES 0x2400
#define PSA_KEY_USAGE_DECRYPT 0x0200
#define PSA_ALG_CCM 0x05500100
#define PSA_ALG_AEAD_WITH_SHORTENED_TAG(alg, tag_len) (((alg) & ~0x003f0000u) | (((tag_len) & 0x3f) << 16))
#define PSA_KEY_ATTRIBUTES_INIT {}

struct psa_key_attributes_t {
  uint16_t type;
  size_t bits;
  uint32_t usage;
  psa_algorithm_t alg;
};

inline psa_status_t psa_crypto_init() { return PSA_SUCCESS; }
inline void psa_set_key_type(psa_key_attributes_t *a, uint16_t type) { a->type = type; }
inline void psa_set_key_bits(psa_key_attributes_t *a, size_t bits) { a->bits = bits; }
inline void psa_set_key_usage_flags(psa_key_attributes_t *a, uint32_t usage) { a->usage = usage; }
inline void psa_set_key_algorithm(psa_key_attributes_t *a, psa_algorithm_t alg) { a->alg = alg; }

// One key slot: the parser imports, decrypts and destroys before it imports the next one.
inline bthome_test_aes::Aes128 &psa_stub_key() {
  static bthome_test_aes::Aes128 aes;
  return aes;
}

inline psa_status_t psa_import_key(const psa_key_attributes_t *a, const uint8_t *key, size_t len, psa_key_id_t *id) {
  if (a->type != PSA_KEY_TYPE_AES || a->bits != 128 || len != 16) return PSA_ERROR_INVALID_ARGUMENT;
  psa_stub_key().set_key(key);
  *id = 1;
  return PSA_SUCCESS;
}

inline psa_status_t psa_destroy_key(psa_key_id_t) { return PSA_SUCCESS; }

inline psa_status_t psa_aead_decrypt(psa_key_id_t, psa_algorithm_t alg, const uint8_t *iv, size_t iv_len,
                                     const uint8_t *add, size_t add_len, const uint8_t *input, size_t input_len,
                                     uint8_t *output, size_t output_size, size_t *output_len) {
  const size_t tag_len = (alg >> 16) & 0x3f;
  if (iv_len < 7 || iv_len > 13) return PSA_ERROR_INVALID_ARGUMENT;
  if (tag_len < 4 || tag_len > 16 || (tag_len % 2) != 0 || input_len < tag_len) return PSA_ERROR_INVALID_ARGUMENT;
  const size_t length = input_len - tag_len;
  if (length > output_size) return PSA_ERROR_INVALID_ARGUMENT;
  const uint8_t *tag = input + length;
  const bthome_test_aes::Aes128 &aes = psa_stub_key();

  const size_t q = 15 - iv_len;  // length field size (L)
  uint8_t blk[16], y[16], ctr[16], s[16];

  // --- B0 ---
  std::memset(blk, 0, 16);
  blk[0] = (uint8_t) ((add_len > 0 ? 0x40 : 0x00) | (((tag_len - 2) / 2) << 3) | (q - 1));
  std::memcpy(blk + 1, iv, iv_len);
  for (size_t i = 0; i < q; i++)
    blk[15 - i] = (uint8_t) ((length >> (8 * i)) & 0xFF);
  aes.encrypt_block(blk, y);

  // --- associated data ---
  if (add_len > 0) {
    if (add_len >= 0xFF00) return PSA_ERROR_INVALID_ARGUMENT;
    uint8_t hdr[2] = {(uint8_t) (add_len >> 8), (uint8_t) (add_len & 0xFF)};
    size_t off = 0;
    std::memset(blk, 0, 16);
    std::memcpy(blk, hdr, 2);
    size_t take = add_len < 14 ? add_len : 14;
    std::memcpy(blk + 2, add, take);
    off = take;
    for (int i = 0; i < 16; i++) blk[i] ^= y[i];
    aes.encrypt_block(blk, y);
    while (off < add_len) {
      std::memset(blk, 0, 16);
      take = (add_len - off) < 16 ? (add_len - off) : 16;
      std::memcpy(blk, add + off, take);
      off += take;
      for (int i = 0; i < 16; i++) blk[i] ^= y[i];
      aes.encrypt_block(blk, y);
    }
  }

  // --- counter block A0 and keystream ---
  std::memset(ctr, 0, 16);
  ctr[0] = (uint8_t) (q - 1);
  std::memcpy(ctr + 1, iv, iv_len);

  aes.encrypt_block(ctr, s);  // S0, used to mask the tag
  uint8_t s0[16];
  std::memcpy(s0, s, 16);

  for (size_t off = 0; off < length; off += 16) {
    for (size_t i = 0; i < q; i++) {
      size_t idx = 15 - i;
      uint64_t block_no = (off / 16) + 1;
      ctr[idx] = (uint8_t) ((block_no >> (8 * i)) & 0xFF);
    }
    aes.encrypt_block(ctr, s);
    size_t take = (length - off) < 16 ? (length - off) : 16;
    for (size_t i = 0; i < take; i++) output[off + i] = (uint8_t) (input[off + i] ^ s[i]);
  }

  // --- CBC-MAC over the recovered plaintext ---
  for (size_t off = 0; off < length; off += 16) {
    std::memset(blk, 0, 16);
    size_t take = (length - off) < 16 ? (length - off) : 16;
    std::memcpy(blk, output + off, take);
    for (int i = 0; i < 16; i++) blk[i] ^= y[i];
    aes.encrypt_block(blk, y);
  }

  int diff = 0;
  for (size_t i = 0; i < tag_len; i++) diff |= (uint8_t) (y[i] ^ s0[i]) ^ tag[i];
  if (diff != 0) {
    std::memset(output, 0, length);
    return PSA_ERROR_INVALID_SIGNATURE;
  }
  *output_len = length;
  return PSA_SUCCESS;
}
