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
#include <av2_cenc/sample_encryptor.h>

namespace av2_obu {

// CENC SAI of one sample, as stored in a 'senc' entry.
struct SaiEntry {
  struct MultiIv {
    uint32_t key_pos = 0;  // 1-based position in the sample's group entry (multi_subindex_IV)
    AesBlock iv{};
  };
  struct Sub {
    uint32_t key_pos = 0;  // multi_subindex; only coded by the multi-key layout
    uint32_t clear = 0;
    uint32_t protected_bytes = 0;
  };
  std::vector<uint8_t> iv;         // version 0 and 2: Per_Sample_IV_Size bytes, possibly none
  std::vector<MultiIv> multi_ivs;  // version 1
  std::vector<Sub> subsamples;
};

// How the SAI is laid out in 'senc' (and therefore in saiz/saio).
enum class SaiLayout {
  kV0,       // every sample has an entry; aux_info_type_parameter 0
  kV2,       // only protected samples have an entry; aux_info_type_parameter 0
  kV1Multi,  // multi-key layout, only protected samples; aux_info_type_parameter 1
};

// One 'seig' entry: the protection of the samples mapped to it.
struct SeigGroup {
  bool multi_key = false;
  bool is_protected = false;
  std::vector<size_t> keys;  // 0-based keyspec key indices, in multi_subindex order
  bool operator==(const SeigGroup& o) const {
    return multi_key == o.multi_key && is_protected == o.is_protected && keys == o.keys;
  }
};

struct SaiPlan {
  SaiLayout layout = SaiLayout::kV0;
  std::vector<std::optional<SaiEntry>> entries;  // per sample; empty for a sample without SAI
  std::vector<uint32_t> sizes;                   // saiz sample_info_size per sample
  std::vector<SeigGroup> groups;
  std::vector<uint32_t> group_of_sample;  // 1-based index into groups, 0 for the tenc default
  uint32_t aux_info_type_parameter() const { return layout == SaiLayout::kV1Multi ? 1 : 0; }
};

// Plans the SAI, the 'seig' groups and the sample-to-group mapping of a run of samples.
// `track_default` is the protection written to 'tenc'. Returns nullopt, with `error` set, if a
// key cannot be described.
std::optional<SaiPlan> plan_sample_aux_info(const ProtectionStrategy& protection,
                                            const EncryptionSettings& track_default,
                                            const std::vector<SampleEncryption>& samples,
                                            std::string* error = nullptr);

}  // namespace av2_obu
