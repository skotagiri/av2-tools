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

#include <av2_cenc/sample_decryptor.h>

namespace av2_obu {
bool decrypt_sample(const ProtectionStrategy& keys, const SampleDecryptionInfo& info,
                    std::vector<uint8_t>& sample, std::string* error) {
  auto fail = [&](const std::string& msg) {
    if (error)
      *error = msg;
    return false;
  };
  if (!info.protection.is_protected)
    return true;

  auto decrypt_range = [&](uint32_t key_pos, size_t start, size_t len) {
    if (key_pos == 0 || key_pos > info.protection.keys.size())
      return fail("subsample refers to a key outside the key list");
    if (start > sample.size() || len > sample.size() - start)
      return fail("subsample runs past the end of the sample");
    const SampleKeyInfo& k = info.protection.keys[key_pos - 1];
    const Key* key = keys.get_decryption_info(k.kid);
    if (!key)
      return fail("no key for the KID of the sample");
    AesBlock iv{};
    if (k.constant_iv) {
      iv = *k.constant_iv;
    } else if (info.ivs[key_pos - 1]) {
      iv = *info.ivs[key_pos - 1];
    } else {
      return fail("no IV for the key of the subsample");
    }
    if (!cbcs_crypt_range(key->cek, iv, info.protection.pattern, sample.data() + start, len, false))
      return fail("AES-CBC failed");
    return true;
  };

  if (info.subsamples.empty())
    return decrypt_range(1, 0, sample.size());

  size_t offset = 0;
  for (const Subsample& s : info.subsamples) {
    const size_t start = offset + s.bytes_of_clear_data;
    if (s.bytes_of_protected_data > 0 &&
        !decrypt_range(s.key_index, start, s.bytes_of_protected_data))
      return false;
    offset = start + s.bytes_of_protected_data;
  }
  if (offset != sample.size())
    return fail("subsample table does not cover the sample");
  return true;
}

}  // namespace av2_obu
