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

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <av2_cenc/subsample_mapper.h>

namespace av2_obu {

using AesBlock = std::array<uint8_t, 16>;

// Pattern of the cbcs scheme: crypt_byte_block encrypted blocks then skip_byte_block clear ones.
struct CbcsPattern {
  uint8_t crypt_byte_block = 1;
  uint8_t skip_byte_block = 9;
};

// AES-128-CBC with a block pattern over one protected range, in place. The chain starts at `iv`
// and continues across the encrypted runs; a trailing partial block stays clear. Used for both
// directions, so a range encrypted with this call is decrypted by the same call with
// `encrypt` false. Returns false for a zero crypt_byte_block or an OpenSSL failure.
bool cbcs_crypt_range(const AesBlock& key, const AesBlock& iv, const CbcsPattern& pattern,
                      uint8_t* data, size_t len, bool encrypt);

// Applies cbcs to the protected range of every subsample of a sample, restarting at `iv` for
// each one. `subsamples` offsets are relative to the start of `sample`. Returns false, with
// `error` set, if a subsample does not fit in the sample.
bool cbcs_crypt_sample(const AesBlock& key, const AesBlock& iv, const CbcsPattern& pattern,
                       const std::vector<Subsample>& subsamples, std::vector<uint8_t>& sample,
                       bool encrypt, std::string* error = nullptr);

// Key and IV of one multi_subindex entry.
struct KeyIv {
  AesBlock key{};
  AesBlock iv{};
};

// Multi-key variant: a subsample is encrypted with keys[key_index - 1].
bool cbcs_crypt_sample(const std::vector<KeyIv>& keys, const CbcsPattern& pattern,
                       const std::vector<Subsample>& subsamples, std::vector<uint8_t>& sample,
                       bool encrypt, std::string* error = nullptr);

}  // namespace av2_obu
