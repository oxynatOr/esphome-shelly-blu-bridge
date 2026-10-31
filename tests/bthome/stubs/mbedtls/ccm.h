// Host-test stub for mbedtls/ccm.h.
//
// Implements just enough of the mbedTLS CCM API for bthome_parser.h: AES-128 key
// schedule + block encryption and CCM authenticated decryption (L=2, arbitrary tag
// length). Self-contained so the parser test needs no mbedTLS checkout on the host.
//
// This is TEST-ONLY code. On the device the real mbedTLS from ESP-IDF is used.
#pragma once

#include <cstdint>
#include <cstring>

#define MBEDTLS_CIPHER_ID_AES 2
#define MBEDTLS_ERR_CCM_AUTH_FAILED -0x000F
#define MBEDTLS_ERR_CCM_BAD_INPUT -0x000D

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

struct mbedtls_ccm_context {
  bthome_test_aes::Aes128 aes;
  bool ready;
};

inline void mbedtls_ccm_init(mbedtls_ccm_context *ctx) { ctx->ready = false; }
inline void mbedtls_ccm_free(mbedtls_ccm_context *ctx) { ctx->ready = false; }

inline int mbedtls_ccm_setkey(mbedtls_ccm_context *ctx, int cipher, const uint8_t *key,
                              unsigned int keybits) {
  if (cipher != MBEDTLS_CIPHER_ID_AES || keybits != 128) return MBEDTLS_ERR_CCM_BAD_INPUT;
  ctx->aes.set_key(key);
  ctx->ready = true;
  return 0;
}

inline int mbedtls_ccm_auth_decrypt(mbedtls_ccm_context *ctx, size_t length,
                                    const uint8_t *iv, size_t iv_len, const uint8_t *add,
                                    size_t add_len, const uint8_t *input, uint8_t *output,
                                    const uint8_t *tag, size_t tag_len) {
  if (!ctx->ready) return MBEDTLS_ERR_CCM_BAD_INPUT;
  if (iv_len < 7 || iv_len > 13) return MBEDTLS_ERR_CCM_BAD_INPUT;
  if (tag_len < 4 || tag_len > 16 || (tag_len % 2) != 0) return MBEDTLS_ERR_CCM_BAD_INPUT;

  const size_t q = 15 - iv_len;  // length field size (L)
  uint8_t blk[16], y[16], ctr[16], s[16];

  // --- B0 ---
  std::memset(blk, 0, 16);
  blk[0] = (uint8_t) ((add_len > 0 ? 0x40 : 0x00) | (((tag_len - 2) / 2) << 3) | (q - 1));
  std::memcpy(blk + 1, iv, iv_len);
  for (size_t i = 0; i < q; i++)
    blk[15 - i] = (uint8_t) ((length >> (8 * i)) & 0xFF);
  ctx->aes.encrypt_block(blk, y);

  // --- associated data ---
  if (add_len > 0) {
    if (add_len >= 0xFF00) return MBEDTLS_ERR_CCM_BAD_INPUT;
    uint8_t hdr[2] = {(uint8_t) (add_len >> 8), (uint8_t) (add_len & 0xFF)};
    size_t off = 0;
    std::memset(blk, 0, 16);
    std::memcpy(blk, hdr, 2);
    size_t take = add_len < 14 ? add_len : 14;
    std::memcpy(blk + 2, add, take);
    off = take;
    for (int i = 0; i < 16; i++) blk[i] ^= y[i];
    ctx->aes.encrypt_block(blk, y);
    while (off < add_len) {
      std::memset(blk, 0, 16);
      take = (add_len - off) < 16 ? (add_len - off) : 16;
      std::memcpy(blk, add + off, take);
      off += take;
      for (int i = 0; i < 16; i++) blk[i] ^= y[i];
      ctx->aes.encrypt_block(blk, y);
    }
  }

  // --- counter block A0 and keystream ---
  std::memset(ctr, 0, 16);
  ctr[0] = (uint8_t) (q - 1);
  std::memcpy(ctr + 1, iv, iv_len);

  ctx->aes.encrypt_block(ctr, s);  // S0, used to mask the tag
  uint8_t s0[16];
  std::memcpy(s0, s, 16);

  for (size_t off = 0; off < length; off += 16) {
    for (size_t i = 0; i < q; i++) {
      size_t idx = 15 - i;
      uint64_t block_no = (off / 16) + 1;
      ctr[idx] = (uint8_t) ((block_no >> (8 * i)) & 0xFF);
    }
    ctx->aes.encrypt_block(ctr, s);
    size_t take = (length - off) < 16 ? (length - off) : 16;
    for (size_t i = 0; i < take; i++) output[off + i] = (uint8_t) (input[off + i] ^ s[i]);
  }

  // --- CBC-MAC over the recovered plaintext ---
  for (size_t off = 0; off < length; off += 16) {
    std::memset(blk, 0, 16);
    size_t take = (length - off) < 16 ? (length - off) : 16;
    std::memcpy(blk, output + off, take);
    for (int i = 0; i < 16; i++) blk[i] ^= y[i];
    ctx->aes.encrypt_block(blk, y);
  }

  int diff = 0;
  for (size_t i = 0; i < tag_len; i++) diff |= (uint8_t) (y[i] ^ s0[i]) ^ tag[i];
  if (diff != 0) {
    std::memset(output, 0, length);
    return MBEDTLS_ERR_CCM_AUTH_FAILED;
  }
  return 0;
}
