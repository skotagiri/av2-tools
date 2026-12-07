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

#include "cenc_track.h"

#include <algorithm>
#include <cstring>

#include <ISOMovies.h>

namespace av2_obu {
namespace {

constexpr uint32_t kSchemeCbcs = MP4_FOUR_CHAR_CODE('c', 'b', 'c', 's');

struct Handle {
  MP4Handle h = nullptr;
  Handle() { MP4NewHandle(0, &h); }
  ~Handle() {
    if (h)
      MP4DisposeHandle(h);
  }
};

}  // namespace

uint32_t protected_original_format(MP4Media media, uint32_t desc_idx) {
  Handle entry;
  if (!entry.h || MP4GetMediaSampleDescription(media, desc_idx, entry.h, nullptr) != MP4NoErr)
    return 0;
  uint32_t orig = 0;
  if (ISOGetProtectionInfo(entry.h, &orig, nullptr, nullptr, nullptr) != MP4NoErr)
    return 0;
  return orig;
}

bool CencTrackReader::open(MP4Media media, std::string* error) {
  entries_.clear();
  // Sample entries are numbered from 1; MP4GetMediaSampleDescription fails past the last one.
  for (uint32_t idx = 1;; ++idx) {
    Handle entry;
    if (!entry.h || MP4GetMediaSampleDescription(media, idx, entry.h, nullptr) != MP4NoErr)
      break;
    Entry e;
    uint32_t scheme = 0;
    ISOCencTrackDefaults def{};
    const MP4Err err = ISOGetProtectionInfo(entry.h, &e.original_format, &scheme, nullptr, &def);
    if (err == MP4NotFoundErr)
      continue;  // a clear entry
    if (err != MP4NoErr) {
      if (error)
        *error = "cannot read the protection of sample entry " + std::to_string(idx);
      return false;
    }
    if (scheme != kSchemeCbcs) {
      if (error)
        *error = "only the cbcs scheme is supported";
      return false;
    }
    e.pattern = {static_cast<uint8_t>(def.cryptByteBlock), static_cast<uint8_t>(def.skipByteBlock)};
    entries_[idx] = e;
  }
  return true;
}

uint32_t CencTrackReader::original_format(uint32_t desc_idx) const {
  const auto it = entries_.find(desc_idx);
  return it == entries_.end() ? 0 : it->second.original_format;
}

bool CencTrackReader::sample_info(MP4Media media, uint32_t sample_nr, uint32_t desc_idx,
                                  SampleDecryptionInfo& out, std::string* error) const {
  const auto it = entries_.find(desc_idx);
  if (it == entries_.end()) {
    if (error)
      *error = "sample entry is not protected";
    return false;
  }
  ISOCencSampleInfo info{};
  const MP4Err err = ISOGetSampleEncryption(media, sample_nr, &info);
  if (err != MP4NoErr) {
    if (error)
      *error = "cannot read the sample encryption (err=" + std::to_string(err) + ")";
    return false;
  }

  out = SampleDecryptionInfo{};
  out.protection.is_protected = info.isProtected != 0;
  out.protection.pattern = it->second.pattern;
  out.ivs.resize(info.keyCount);
  for (uint32_t i = 0; i < info.keyCount; ++i) {
    const ISOCencKeyInfo& k = info.keys[i];
    SampleKeyInfo key;
    std::memcpy(key.kid.data(), k.KID, 16);
    key.per_sample_iv_size = static_cast<uint8_t>(k.perSampleIVSize);
    if (k.perSampleIVSize == 0) {
      AesBlock iv{};
      std::memcpy(iv.data(), k.constantIV, std::min<size_t>(k.constantIVSize, iv.size()));
      key.constant_iv = iv;
    } else {
      AesBlock iv{};
      std::memcpy(iv.data(), k.IV, k.perSampleIVSize);
      out.ivs[i] = iv;
    }
    out.protection.keys.push_back(key);
  }
  for (uint32_t i = 0; i < info.subsampleCount; ++i) {
    Subsample s;
    s.bytes_of_clear_data = info.subsamples[i].clearBytes;
    s.bytes_of_protected_data = info.subsamples[i].protectedBytes;
    s.key_index = info.subsamples[i].keyIndex;
    out.subsamples.push_back(s);
  }
  ISOFreeCencSampleInfo(&info);
  return true;
}

}  // namespace av2_obu
