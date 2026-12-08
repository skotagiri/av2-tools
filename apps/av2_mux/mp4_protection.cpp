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

// Adapter between the AV2 encryption policy and libisomedia's CENC API. The container side
// (sinf/tenc, seig groups, senc/saiz/saio and their offsets) lives in the library.

#include <algorithm>
#include <cstring>
#include <set>

#include <ISOMovies.h>

#include "mp4_writer.h"
#include "mux_log.h"

namespace av2_obu {

namespace {

constexpr uint32_t kSchemeVersion = 0x00010000;

bool is_cenc_scheme(uint32_t t) {
  return t == MP4_FOUR_CHAR_CODE('c', 'e', 'n', 'c') ||
         t == MP4_FOUR_CHAR_CODE('c', 'e', 'n', 's') ||
         t == MP4_FOUR_CHAR_CODE('c', 'b', 'c', '1') || t == MP4_FOUR_CHAR_CODE('c', 'b', 'c', 's');
}

ISOCencKeyInfo key_info(const Key& key, const AesBlock* iv) {
  ISOCencKeyInfo k{};
  std::memcpy(k.KID, key.kid.data(), 16);
  k.perSampleIVSize = key.per_sample_iv_size;
  if (key.constant_iv) {
    k.constantIVSize = 16;
    std::memcpy(k.constantIV, key.constant_iv->data(), 16);
  } else if (iv) {
    std::memcpy(k.IV, iv->data(), 16);
  }
  return k;
}

}  // namespace

bool Mp4Writer::add_protection(const TrackEncryption& enc, uint32_t desc_idx) {
  auto it = sample_entries_.find(desc_idx);
  if (it == sample_entries_.end() || !it->second)
    return false;

  if (!is_cenc_scheme(enc.scheme_type)) {
    MUX_ERROR("Unsupported protection scheme 0x{:08x}", enc.scheme_type);
    return false;
  }

  ISOCencTrackDefaults d{};
  d.isProtected = enc.is_protected ? 1 : 0;
  d.perSampleIVSize = enc.per_sample_iv_size;
  d.cryptByteBlock = enc.crypt_byte_block;
  d.skipByteBlock = enc.skip_byte_block;
  std::memcpy(d.KID, enc.kid.data(), enc.kid.size());
  if (enc.constant_iv.size() > sizeof(d.constantIV)) {
    MUX_ERROR("Constant IV of {} bytes does not fit", enc.constant_iv.size());
    return false;
  }
  d.constantIVSize = static_cast<u32>(enc.constant_iv.size());
  if (!enc.constant_iv.empty())
    std::memcpy(d.constantIV, enc.constant_iv.data(), enc.constant_iv.size());

  const MP4Err err =
    ISOProtectSampleEntry(it->second, MP4VisualHandlerType, enc.scheme_type, kSchemeVersion, &d);
  if (err != MP4NoErr) {
    MUX_ERROR("Cannot protect sample entry {} (err={})", desc_idx, err);
    return false;
  }
  MUX_DEBUG("Protected sample entry {} (scheme=0x{:08x})", desc_idx, enc.scheme_type);
  return true;
}

bool Mp4Writer::set_encryption(const ProtectionStrategy& protection) {
  if (!media_ || !pending_sizes_.empty() || protection_)
    return false;
  protection_ = &protection;
  return true;
}

bool Mp4Writer::add_pssh(const PsshSpec& pssh) {
  if (!movie_)
    return false;
  std::vector<uint8_t> kids;
  for (const Bytes16& kid : pssh.kids)
    kids.insert(kids.end(), kid.begin(), kid.end());
  MP4Handle data = nullptr;
  if (!pssh.data.empty()) {
    if (MP4NewHandle(static_cast<u32>(pssh.data.size()), &data) != MP4NoErr)
      return false;
    std::memcpy(*data, pssh.data.data(), pssh.data.size());
  }
  const MP4Err err = ISOAddPSSH(movie_, pssh.system_id.data(), static_cast<u32>(pssh.kids.size()),
                                kids.data(), data);
  if (data)
    MP4DisposeHandle(data);
  if (err != MP4NoErr) {
    MUX_ERROR("Cannot add the pssh box to the movie (err={})", err);
    return false;
  }
  return true;
}

// The one conversion from the AV2 mapping result to the library's per-sample metadata. Keys are
// listed in ascending keyspec order, which is the order of the sample's 'seig' entry.
bool Mp4Writer::add_sample_encryption(const SampleEncryption& s) {
  std::set<size_t> used;
  for (const Subsample& sub : s.subsamples) {
    if (sub.bytes_of_protected_data > 0)
      used.insert(sub.key_index - 1);
  }
  const std::vector<size_t> order(used.begin(), used.end());

  std::vector<ISOCencKeyInfo> keys;
  for (size_t idx : order) {
    const Key& key = protection_->key_at(idx);
    const AesBlock* iv = nullptr;
    for (const SampleIv& v : s.ivs) {
      if (v.key_index - 1 == idx)
        iv = &v.iv;
    }
    if (!key.constant_iv && !iv) {
      MUX_ERROR("A sample uses key {} without an IV", idx);
      return false;
    }
    keys.push_back(key_info(key, iv));
  }

  std::vector<ISOCencSubsample> subs;
  for (const Subsample& sub : s.subsamples) {
    ISOCencSubsample out{};
    out.clearBytes = sub.bytes_of_clear_data;
    out.protectedBytes = sub.bytes_of_protected_data;
    // CENC does not say what a clear-only subsample refers to; the library ignores it.
    out.keyIndex = sub.bytes_of_protected_data > 0
                     ? static_cast<u32>(std::find(order.begin(), order.end(), sub.key_index - 1) -
                                        order.begin()) + 1
                     : 1;
    subs.push_back(out);
  }

  ISOCencSampleInfo info{};
  info.isProtected = keys.empty() ? 0 : 1;
  info.keyCount = static_cast<u32>(keys.size());
  info.keys = keys.empty() ? nullptr : keys.data();
  info.subsampleCount = keys.empty() ? 0 : static_cast<u32>(subs.size());
  info.subsamples = keys.empty() ? nullptr : subs.data();
  const MP4Err err = ISOAddSampleEncryption(media_, &info);
  if (err != MP4NoErr) {
    MUX_ERROR("ISOAddSampleEncryption failed (err={})", err);
    return false;
  }
  return true;
}

}  // namespace av2_obu
