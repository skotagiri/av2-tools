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

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <av2_cenc/cbcs_cipher.h>
#include <av2_cenc/protection.h>
#include <av2_cenc/sample_aux_info.h>
#include <av2_cenc/subsample_mapper.h>

namespace av2_obu {

// One key of the protection that applies to a sample: from the 'seig' entry mapped to the sample,
// or from 'tenc' when there is none. The position in `keys` is the multi_subindex.
struct SampleKeyInfo {
  Bytes16 kid{};
  uint8_t per_sample_iv_size = 0;  // 0 means constant_iv is used
  std::optional<AesBlock> constant_iv;
};

// The protection of one sample, before its SAI is read.
struct SampleProtection {
  bool is_protected = false;
  CbcsPattern pattern;
  std::vector<SampleKeyInfo> keys;
};

// Everything needed to decrypt one sample.
struct SampleDecryptionInfo {
  SampleProtection protection;
  // Per-sample IV of each key, in the order of protection.keys; empty for constant-IV keys.
  std::vector<std::optional<AesBlock>> ivs;
  // Subsample table; key_index is the multi_subindex (1-based). Empty means that the whole
  // sample is protected.
  std::vector<Subsample> subsamples;
};

// Serializes the CENC SAI of one sample as stored in a 'senc' entry: the layout of saiz/saio with
// aux_info_type_parameter 0 (kV0, kV2) or 1 (kV1Multi).
std::vector<uint8_t> serialize_sai_entry(const SaiEntry& entry, SaiLayout layout);

// Reads the CENC SAI of one sample. `aux_info_type_parameter` is that of the saiz/saio pair. An
// empty `sai` is a sample without SAI. Returns nullopt, with `error` set, for malformed data.
std::optional<SampleDecryptionInfo> parse_sai_entry(const std::vector<uint8_t>& sai,
                                                    uint32_t aux_info_type_parameter,
                                                    const SampleProtection& protection,
                                                    std::string* error = nullptr);

// Decrypts `sample` in place, looking the keys up by KID in `keys`. A sample that is not
// protected is left alone. Returns false, with `error` set, for an unknown KID or a table that
// does not fit the sample.
bool decrypt_sample(const ProtectionStrategy& keys, const SampleDecryptionInfo& info,
                    std::vector<uint8_t>& sample, std::string* error = nullptr);

}  // namespace av2_obu
