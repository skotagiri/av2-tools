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

#include <av2_cenc/sample_encryptor.h>

#include <set>

namespace av2_obu {
namespace {

// Big-endian increment, so consecutive samples get consecutive IVs.
void increment(AesBlock& iv) {
  for (size_t i = iv.size(); i-- > 0;) {
    if (++iv[i] != 0)
      break;
  }
}

}  // namespace

SampleEncryptor::SampleEncryptor(const ProtectionStrategy& protection, const AV2SequenceHeader& sh)
  : protection_(protection),
    spans_(sh, [this, &protection](uint32_t x, uint32_t m, uint32_t t, uint32_t tg,
                                   std::optional<uint32_t>& key_index, std::string& error) {
      EncryptionSettings settings;
      if (!protection.get_protection_info(sample_index_, static_cast<uint8_t>(x),
                                          static_cast<uint8_t>(m), static_cast<uint8_t>(t),
                                          static_cast<uint8_t>(tg), settings, error))
        return false;
      if (settings.is_protected)
        key_index = static_cast<uint32_t>(protection.key_index(settings.key)) + 1;
      return true;
    }) {
  for (size_t i = 0; i < protection.key_count(); ++i)
    next_iv_.push_back(protection.key_at(i).iv);
}

bool SampleEncryptor::encrypt(std::vector<uint8_t>& sample, SampleEncryption& out,
                              std::string* error) {
  out = SampleEncryption{};
  std::vector<ObuSpan> spans;
  const bool built = spans_.build(sample, spans, error);
  ++sample_index_;  // the key period follows the samples written, whether or not this one is clear
  if (!built)
    return false;
  auto subsamples = map_subsamples_cbcs(spans, error);
  if (!subsamples)
    return false;

  std::set<uint32_t> used;
  for (const Subsample& s : *subsamples) {
    if (s.bytes_of_protected_data > 0)
      used.insert(s.key_index);
  }

  std::vector<KeyIv> keys;
  uint32_t highest = used.empty() ? 0 : *used.rbegin();
  keys.resize(highest);
  for (uint32_t index : used) {
    const Key& key = protection_.key_at(index - 1);
    KeyIv& k = keys[index - 1];
    k.key = key.cek;
    if (key.constant_iv) {
      k.iv = *key.constant_iv;
      continue;
    }
    if (key.per_sample_iv_size != 16) {
      if (error)
        *error = "cbcs needs a constant IV or a 16-byte per-sample IV";
      return false;
    }
    AesBlock& next = next_iv_[index - 1];
    k.iv = next;
    increment(next);
    out.ivs.push_back({index, k.iv});
  }

  const CbcsPattern pattern{protection_.crypt_blocks(), protection_.skip_blocks()};
  if (!cbcs_crypt_sample(keys, pattern, *subsamples, sample, true, error))
    return false;
  out.subsamples = std::move(*subsamples);
  return true;
}

}  // namespace av2_obu
