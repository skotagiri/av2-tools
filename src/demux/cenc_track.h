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

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <MP4Movies.h>
#include <av2_cenc/sample_decryptor.h>

namespace av2_obu {

// Reads the CENC description of a protected track: the 'tenc' default of every 'encv' sample
// entry and the 'seig' groups (libisomedia), and the 'saiz'/'senc' SAI of each sample (file bytes).
class CencTrackReader {
public:
  // Reads the sample entries and groups of `media` and the SAI found in `file`. Returns false, with
  // `error` set, for a scheme other than cbcs or malformed boxes.
  bool open(MP4Media media, const std::vector<uint8_t>& file, std::string* error);

  bool is_protected_entry(uint32_t desc_idx) const { return entries_.count(desc_idx) != 0; }

  // The decryption description of sample `sample_nr` (1-based) of sample entry `desc_idx`.
  bool sample_info(MP4Media media, uint32_t sample_nr, uint32_t desc_idx, SampleDecryptionInfo& out,
                   std::string* error) const;

private:
  std::map<uint32_t, SampleProtection> entries_;  // desc_idx -> 'tenc' defaults
  std::map<uint32_t, SampleProtection> groups_;   // 'seig' group index -> protection
  std::vector<std::vector<uint8_t>> sai_;         // SAI of each sample, in file order
  uint32_t sai_param_ = 0;                        // aux_info_type_parameter of the saiz
};

// The original format ('av2E' or 'av2e') of a protected sample entry (its 'frma'), or 0.
uint32_t original_format_of_entry(MP4Media media, uint32_t desc_idx);

}  // namespace av2_obu
