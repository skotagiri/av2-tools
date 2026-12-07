/*
 * Copyright (c) 2025, Alliance for Open Media. All rights reserved
 *
 * This source code is subject to the terms of the BSD 3-Clause Clear License and the Alliance for
 * Open Media Patent License 1.0. If the BSD 3-Clause Clear License was not distributed with this
 * source code in the LICENSE file, you can obtain it at
 * aomedia.org/license/software-license/bsd-3-c-c/. If the Alliance for Open Media Patent
 * License 1.0 was not distributed with this source code in the PATENTS file, you can obtain it at
 * aomedia.org/license/patent-license/.
 */

#include <av2_cenc/cbcs_cipher.h>

#include <algorithm>
#include <memory>

#include <openssl/evp.h>

namespace av2_obu {
namespace {

constexpr size_t kBlock = 16;

struct CtxDeleter {
  void operator()(EVP_CIPHER_CTX* c) const { EVP_CIPHER_CTX_free(c); }
};

}  // namespace

bool cbcs_crypt_range(const AesBlock& key, const AesBlock& iv, const CbcsPattern& pattern,
                      uint8_t* data, size_t len, bool encrypt) {
  if (pattern.crypt_byte_block == 0)
    return false;
  std::unique_ptr<EVP_CIPHER_CTX, CtxDeleter> ctx(EVP_CIPHER_CTX_new());
  if (!ctx || EVP_CipherInit_ex(ctx.get(), EVP_aes_128_cbc(), nullptr, key.data(), iv.data(),
                                encrypt ? 1 : 0) != 1)
    return false;
  EVP_CIPHER_CTX_set_padding(ctx.get(), 0);

  const size_t crypt = pattern.crypt_byte_block * kBlock;
  const size_t skip = pattern.skip_byte_block * kBlock;
  size_t off = 0;
  while (len - off >= kBlock) {
    const size_t run = std::min(crypt, (len - off) / kBlock * kBlock);
    int out_len = 0;
    if (EVP_CipherUpdate(ctx.get(), data + off, &out_len, data + off, static_cast<int>(run)) != 1 ||
        static_cast<size_t>(out_len) != run)
      return false;
    if (run < crypt || skip > len - off - run)
      break;
    off += run + skip;
  }
  return true;
}

bool cbcs_crypt_sample(const AesBlock& key, const AesBlock& iv, const CbcsPattern& pattern,
                       const std::vector<Subsample>& subsamples, std::vector<uint8_t>& sample,
                       bool encrypt, std::string* error) {
  for (const Subsample& s : subsamples) {
    const size_t start = s.offset + s.bytes_of_clear_data;
    if (start > sample.size() || s.bytes_of_protected_data > sample.size() - start) {
      if (error)
        *error = "subsample runs past the end of the sample";
      return false;
    }
    if (s.bytes_of_protected_data == 0)
      continue;
    if (!cbcs_crypt_range(key, iv, pattern, sample.data() + start, s.bytes_of_protected_data,
                          encrypt)) {
      if (error)
        *error = "AES-CBC failed";
      return false;
    }
  }
  return true;
}

bool cbcs_crypt_sample(const std::vector<KeyIv>& keys, const CbcsPattern& pattern,
                       const std::vector<Subsample>& subsamples, std::vector<uint8_t>& sample,
                       bool encrypt, std::string* error) {
  for (const Subsample& s : subsamples) {
    if (s.bytes_of_protected_data == 0)
      continue;
    if (s.key_index == 0 || s.key_index > keys.size()) {
      if (error)
        *error = "subsample refers to an unknown key";
      return false;
    }
    const KeyIv& k = keys[s.key_index - 1];
    if (!cbcs_crypt_sample(k.key, k.iv, pattern, {s}, sample, encrypt, error))
      return false;
  }
  return true;
}

}  // namespace av2_obu
