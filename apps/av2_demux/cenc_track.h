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

#include <MP4Movies.h>
#include <av2_cenc/sample_decryptor.h>

namespace av2_obu {

// The CENC description of a protected track, read through libisomedia: the original format and
// 'tenc' pattern of each sample entry, and the effective protection of each sample.
class CencTrackReader {
public:
  // Reads the sample entries of `media`. Returns false, with `error` set, for a scheme other than
  // cbcs.
  bool open(MP4Media media, std::string* error);

  bool is_protected_entry(uint32_t desc_idx) const { return entries_.count(desc_idx) != 0; }

  // The original format ('av2E' or 'av2e') of a protected entry, or 0 for a clear one.
  uint32_t original_format(uint32_t desc_idx) const;

  // The decryption description of sample `sample_nr` (1-based) of sample entry `desc_idx`.
  bool sample_info(MP4Media media, uint32_t sample_nr, uint32_t desc_idx, SampleDecryptionInfo& out,
                   std::string* error) const;

private:
  struct Entry {
    uint32_t original_format = 0;
    CbcsPattern pattern;
  };
  std::map<uint32_t, Entry> entries_;  // protected sample entries by index
};

// The original format of sample entry `desc_idx` of `media` if it is protected, else 0.
uint32_t protected_original_format(MP4Media media, uint32_t desc_idx);

}  // namespace av2_obu
