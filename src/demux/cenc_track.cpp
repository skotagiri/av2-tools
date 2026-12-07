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

#include <cstring>

#include <ISOMovies.h>

namespace av2_obu {
namespace {

constexpr uint32_t kEncv = MP4_FOUR_CHAR_CODE('e', 'n', 'c', 'v');
constexpr uint32_t kSinf = MP4_FOUR_CHAR_CODE('s', 'i', 'n', 'f');
constexpr uint32_t kFrma = MP4_FOUR_CHAR_CODE('f', 'r', 'm', 'a');
constexpr uint32_t kSchm = MP4_FOUR_CHAR_CODE('s', 'c', 'h', 'm');
constexpr uint32_t kSchi = MP4_FOUR_CHAR_CODE('s', 'c', 'h', 'i');
constexpr uint32_t kTenc = MP4_FOUR_CHAR_CODE('t', 'e', 'n', 'c');
constexpr uint32_t kCbcs = MP4_FOUR_CHAR_CODE('c', 'b', 'c', 's');
constexpr uint32_t kSeig = MP4_FOUR_CHAR_CODE('s', 'e', 'i', 'g');
constexpr size_t kVisualSampleEntrySize = 8 + 78;  // box header and the fixed fields

uint32_t be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

struct Span {
  const uint8_t* data = nullptr;
  size_t size = 0;
};

// The payload of the first child box of type `type` in [p, p + n), or an empty span.
Span find_child(const uint8_t* p, size_t n, uint32_t type) {
  size_t cursor = 0;
  while (cursor + 8 <= n) {
    const uint32_t size = be32(p + cursor);
    if (size < 8 || cursor + size > n)
      return {};
    if (be32(p + cursor + 4) == type)
      return {p + cursor + 8, size - 8};
    cursor += size;
  }
  return {};
}

bool read_entry(MP4Media media, uint32_t desc_idx, std::vector<uint8_t>& bytes) {
  MP4Handle h = nullptr;
  if (MP4NewHandle(0, &h) != MP4NoErr || !h)
    return false;
  bool ok = MP4GetMediaSampleDescription(media, desc_idx, h, nullptr) == MP4NoErr;
  if (ok) {
    uint32_t size = 0;
    MP4GetHandleSize(h, &size);
    bytes.assign(reinterpret_cast<uint8_t*>(*h), reinterpret_cast<uint8_t*>(*h) + size);
  }
  MP4DisposeHandle(h);
  return ok;
}

// The sinf of an entry, or an empty span.
Span entry_sinf(const std::vector<uint8_t>& entry) {
  if (entry.size() <= kVisualSampleEntrySize)
    return {};
  return find_child(entry.data() + kVisualSampleEntrySize, entry.size() - kVisualSampleEntrySize,
                    kSinf);
}

bool parse_tenc(Span tenc, SampleProtection& out, std::string* error) {
  auto fail = [&](const char* msg) {
    if (error)
      *error = msg;
    return false;
  };
  if (tenc.size < 24)
    return fail("tenc too short");
  const uint8_t* p = tenc.data;
  const uint32_t version = p[0];
  if (version > 1)
    return fail("unsupported tenc version");
  out.is_protected = p[6] != 0;
  if (version >= 1) {
    out.pattern.crypt_byte_block = p[5] >> 4;
    out.pattern.skip_byte_block = p[5] & 0xF;
  }
  SampleKeyInfo key;
  key.per_sample_iv_size = p[7];
  std::copy(p + 8, p + 24, key.kid.begin());
  if (out.is_protected && key.per_sample_iv_size == 0) {
    if (tenc.size < 25 || p[24] != 16 || tenc.size < 25u + 16)
      return fail("tenc constant IV is not 16 bytes");
    AesBlock iv;
    std::copy(p + 25, p + 41, iv.begin());
    key.constant_iv = iv;
  }
  out.keys = {key};
  return true;
}

constexpr uint32_t kSaiz = MP4_FOUR_CHAR_CODE('s', 'a', 'i', 'z');
constexpr uint32_t kSenc = MP4_FOUR_CHAR_CODE('s', 'e', 'n', 'c');

// The sample auxiliary information of one stbl/traf: the 'senc' entries split by 'saiz' sizes.
bool split_sai(Span saiz, Span senc, std::vector<std::vector<uint8_t>>& out, uint32_t& param,
               std::string* error) {
  auto fail = [&](const char* msg) {
    if (error)
      *error = msg;
    return false;
  };
  if (!saiz.data || saiz.size < 9)
    return fail("senc without a valid saiz");
  const uint8_t* p = saiz.data;
  const uint32_t version = p[0];
  size_t pos = 4;
  param = 0;
  if (p[3] & 1) {
    if (saiz.size < pos + 8)
      return fail("saiz too short");
    param = be32(p + pos + 4);
    pos += 8;
  }
  const size_t width = version == 0 ? 1 : version == 1 ? 2 : 4;
  if (version > 2 || saiz.size < pos + width + 4)
    return fail("unsupported or truncated saiz");
  auto read = [&](size_t at) {
    uint32_t v = 0;
    for (size_t i = 0; i < width; ++i)
      v = (v << 8) | p[at + i];
    return v;
  };
  const uint32_t default_size = read(pos);
  const uint32_t count = be32(p + pos + width);
  pos += width + 4;
  if (default_size == 0 && saiz.size < pos + size_t(count) * width)
    return fail("saiz sizes are truncated");
  if (senc.size < 8)
    return fail("senc too short");
  size_t at = 8;  // version/flags and sample_count
  for (uint32_t i = 0; i < count; ++i) {
    const size_t n = default_size ? default_size : read(pos + size_t(i) * width);
    if (at + n > senc.size)
      return fail("senc is shorter than the saiz sizes");
    out.emplace_back(senc.data + at, senc.data + at + n);
    at += n;
  }
  return true;
}

bool scan_sai(const uint8_t* p, size_t n, std::vector<std::vector<uint8_t>>& out, uint32_t& param,
              std::string* error) {
  size_t cursor = 0;
  while (cursor + 8 <= n) {
    const uint32_t size = be32(p + cursor);
    if (size < 8 || cursor + size > n)
      return true;
    const uint32_t type = be32(p + cursor + 4);
    const uint8_t* body = p + cursor + 8;
    const size_t body_size = size - 8;
    if (type == MP4_FOUR_CHAR_CODE('m', 'o', 'o', 'v') ||
        type == MP4_FOUR_CHAR_CODE('t', 'r', 'a', 'k') ||
        type == MP4_FOUR_CHAR_CODE('m', 'd', 'i', 'a') ||
        type == MP4_FOUR_CHAR_CODE('m', 'i', 'n', 'f') ||
        type == MP4_FOUR_CHAR_CODE('m', 'o', 'o', 'f')) {
      if (!scan_sai(body, body_size, out, param, error))
        return false;
    } else if (type == MP4_FOUR_CHAR_CODE('s', 't', 'b', 'l') ||
               type == MP4_FOUR_CHAR_CODE('t', 'r', 'a', 'f')) {
      const Span senc = find_child(body, body_size, kSenc);
      if (senc.data && !split_sai(find_child(body, body_size, kSaiz), senc, out, param, error))
        return false;
    }
    cursor += size;
  }
  return true;
}

}  // namespace

uint32_t original_format_of_entry(MP4Media media, uint32_t desc_idx) {
  std::vector<uint8_t> entry;
  if (!read_entry(media, desc_idx, entry))
    return 0;
  const Span sinf = entry_sinf(entry);
  const Span frma = find_child(sinf.data, sinf.size, kFrma);
  return frma.size >= 4 ? be32(frma.data) : 0;
}

bool CencTrackReader::open(MP4Media media, const std::vector<uint8_t>& file, std::string* error) {
  auto fail = [&](const std::string& msg) {
    if (error)
      *error = msg;
    return false;
  };
  entries_.clear();
  groups_.clear();
  sai_.clear();
  sai_param_ = 0;

  for (uint32_t desc_idx = 1;; ++desc_idx) {
    std::vector<uint8_t> entry;
    if (!read_entry(media, desc_idx, entry))
      break;
    if (entry.size() < 8 || be32(entry.data() + 4) != kEncv)
      continue;
    const Span sinf = entry_sinf(entry);
    const Span schm = find_child(sinf.data, sinf.size, kSchm);
    if (schm.size < 8 || be32(schm.data + 4) != kCbcs)
      return fail("only the cbcs protection scheme is supported");
    const Span schi = find_child(sinf.data, sinf.size, kSchi);
    const Span tenc = find_child(schi.data, schi.size, kTenc);
    if (!tenc.data)
      return fail("protected sample entry without tenc");
    SampleProtection prot;
    std::string err;
    if (!parse_tenc(tenc, prot, &err))
      return fail(err);
    entries_[desc_idx] = prot;
  }
  if (entries_.empty())
    return true;

  u32 group_count = 0;
  if (ISOGetGroupDescriptionEntryCount(media, kSeig, &group_count) != MP4NoErr)
    group_count = 0;
  for (u32 i = 1; i <= group_count; ++i) {
    MP4Handle h = nullptr;
    if (MP4NewHandle(0, &h) != MP4NoErr)
      return fail("out of memory");
    ISOCencGroupEntry e{};
    const MP4Err err = ISOGetGroupDescription(media, kSeig, i, h) == MP4NoErr
                         ? ISOParseCencGroupEntry(h, &e)
                         : MP4BadDataErr;
    MP4DisposeHandle(h);
    if (err != MP4NoErr)
      return fail("malformed seig sample group description");
    SampleProtection prot;
    prot.is_protected = e.isProtected != 0;
    prot.pattern.crypt_byte_block = static_cast<uint8_t>(e.crypt_byte_block);
    prot.pattern.skip_byte_block = static_cast<uint8_t>(e.skip_byte_block);
    for (u32 k = 0; k < e.key_count; ++k) {
      SampleKeyInfo key;
      key.per_sample_iv_size = static_cast<uint8_t>(e.keys[k].Per_Sample_IV_Size);
      std::memcpy(key.kid.data(), e.keys[k].KID, 16);
      if (key.per_sample_iv_size == 0 && e.keys[k].constant_IV_size == 16) {
        AesBlock iv;
        std::memcpy(iv.data(), e.keys[k].constant_IV, 16);
        key.constant_iv = iv;
      }
      prot.keys.push_back(key);
    }
    ISOFreeCencGroupEntry(&e);
    groups_[i] = prot;
  }

  // libisomedia reads SAI only from mdat, so the senc entries are read from the file bytes.
  return scan_sai(file.data(), file.size(), sai_, sai_param_, error);
}

bool CencTrackReader::sample_info(MP4Media media, uint32_t sample_nr, uint32_t desc_idx,
                                  SampleDecryptionInfo& out, std::string* error) const {
  const auto entry = entries_.find(desc_idx);
  if (entry == entries_.end()) {
    if (error)
      *error = "sample entry is not protected";
    return false;
  }
  SampleProtection prot = entry->second;
  u32 group = 0;
  // Only ask when the track has seig groups: libisomedia does not cope with a missing sbgp.
  if (!groups_.empty() && ISOGetSampletoGroupMap(media, kSeig, sample_nr, &group) == MP4NoErr &&
      group != 0) {
    const auto g = groups_.find(group);
    if (g == groups_.end()) {
      if (error)
        *error = "sample refers to an unknown seig group";
      return false;
    }
    prot = g->second;
  }

  std::vector<uint8_t> sai;
  if (prot.is_protected && sample_nr >= 1 && sample_nr <= sai_.size())
    sai = sai_[sample_nr - 1];
  const auto info = parse_sai_entry(sai, sai_param_, prot, error);
  if (!info)
    return false;
  out = *info;
  return true;
}

}  // namespace av2_obu
