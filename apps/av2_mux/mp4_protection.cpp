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

#include <cstring>

#include "mp4_writer.h"
#include "mux_log.h"

extern "C" {
#include "MP4Atoms.h"
}

namespace av2_obu {

namespace {

constexpr uint32_t kSampleEntryTypeAv2E = MP4_FOUR_CHAR_CODE('a', 'v', '2', 'E');
constexpr uint32_t kSampleEntryTypeAv2e = MP4_FOUR_CHAR_CODE('a', 'v', '2', 'e');
constexpr uint32_t kSampleEntryTypeEncv = MP4_FOUR_CHAR_CODE('e', 'n', 'c', 'v');
constexpr uint32_t kAtomTypeSinf = MP4_FOUR_CHAR_CODE('s', 'i', 'n', 'f');
constexpr uint32_t kSchemeVersion = 0x00010000;

bool is_cenc_scheme(uint32_t t) {
  return t == MP4_FOUR_CHAR_CODE('c', 'e', 'n', 'c') ||
         t == MP4_FOUR_CHAR_CODE('c', 'e', 'n', 's') ||
         t == MP4_FOUR_CHAR_CODE('c', 'b', 'c', '1') || t == MP4_FOUR_CHAR_CODE('c', 'b', 'c', 's');
}

bool uses_pattern(uint32_t t) {
  return t == MP4_FOUR_CHAR_CODE('c', 'e', 'n', 's') || t == MP4_FOUR_CHAR_CODE('c', 'b', 'c', 's');
}

// Serializes and destroys `atom`, appending its bytes to `out`.
bool append_atom(std::vector<uint8_t>& out, MP4AtomPtr atom) {
  MP4Err err = atom->calculateSize(atom);
  if (err == MP4NoErr) {
    const size_t at = out.size();
    out.resize(at + atom->size);
    err = atom->serialize(atom, reinterpret_cast<char*>(out.data() + at));
  }
  atom->destroy(atom);
  return err == MP4NoErr;
}

bool build_sinf_payload(uint32_t original_format, const TrackEncryption& enc,
                        std::vector<uint8_t>& out) {
  MP4OriginalFormatAtomPtr frma = nullptr;
  if (MP4CreateOriginalFormatAtom(&frma) != MP4NoErr)
    return false;
  frma->original_format = original_format;
  if (!append_atom(out, reinterpret_cast<MP4AtomPtr>(frma)))
    return false;

  MP4SchemeTypeAtomPtr schm = nullptr;
  if (MP4CreateSchemeTypeAtom(&schm) != MP4NoErr)
    return false;
  schm->scheme_type = enc.scheme_type;
  schm->scheme_version = kSchemeVersion;
  if (!append_atom(out, reinterpret_cast<MP4AtomPtr>(schm)))
    return false;

  MP4TrackEncryptionAtomPtr tenc = nullptr;
  if (MP4CreateTrackEncryptionAtom(&tenc) != MP4NoErr)
    return false;
  tenc->version = uses_pattern(enc.scheme_type) ? 1 : 0;
  tenc->default_crypt_byte_block = enc.crypt_byte_block;
  tenc->default_skip_byte_block = enc.skip_byte_block;
  tenc->default_isProtected = enc.is_protected ? 1 : 0;
  tenc->default_Per_Sample_IV_Size = enc.per_sample_iv_size;
  std::memcpy(tenc->default_KID, enc.kid.data(), enc.kid.size());
  tenc->default_constant_IV_size = static_cast<u32>(enc.constant_iv.size());
  if (!enc.constant_iv.empty() && enc.constant_iv.size() <= sizeof(tenc->default_constant_IV)) {
    std::memcpy(tenc->default_constant_IV, enc.constant_iv.data(), enc.constant_iv.size());
  }

  MP4SchemeInfoAtomPtr schi = nullptr;
  if (MP4CreateSchemeInfoAtom(&schi) != MP4NoErr) {
    reinterpret_cast<MP4AtomPtr>(tenc)->destroy(reinterpret_cast<MP4AtomPtr>(tenc));
    return false;
  }
  if (schi->addAtom(schi, reinterpret_cast<MP4AtomPtr>(tenc)) != MP4NoErr) {
    reinterpret_cast<MP4AtomPtr>(tenc)->destroy(reinterpret_cast<MP4AtomPtr>(tenc));
    reinterpret_cast<MP4AtomPtr>(schi)->destroy(reinterpret_cast<MP4AtomPtr>(schi));
    return false;
  }
  return append_atom(out, reinterpret_cast<MP4AtomPtr>(schi));
}

}  // namespace

bool Mp4Writer::add_protection(const TrackEncryption& enc, uint32_t desc_idx) {
  auto it = sample_entries_.find(desc_idx);
  if (it == sample_entries_.end() || !it->second)
    return false;
  MP4Handle entry = it->second;

  if (!is_cenc_scheme(enc.scheme_type)) {
    MUX_ERROR("Unsupported protection scheme 0x{:08x}", enc.scheme_type);
    return false;
  }

  u32 original_format = 0;
  if (ISOGetSampleDescriptionType(entry, &original_format) != MP4NoErr ||
      (original_format != kSampleEntryTypeAv2E && original_format != kSampleEntryTypeAv2e)) {
    MUX_ERROR("Sample entry {} is not an unprotected av2E/av2e entry", desc_idx);
    return false;
  }

  std::vector<uint8_t> payload;
  if (!build_sinf_payload(original_format, enc, payload)) {
    MUX_ERROR("Failed to build sinf for sample entry {}", desc_idx);
    return false;
  }

  MP4Handle h = nullptr;
  if (MP4NewHandle(static_cast<u32>(payload.size()), &h) != MP4NoErr || !h) {
    MUX_ERROR("MP4NewHandle(sinf payload) failed");
    return false;
  }
  std::memcpy(*h, payload.data(), payload.size());

  MP4GenericAtom sinf = nullptr;
  MP4Err err = MP4NewForeignAtom(&sinf, kAtomTypeSinf, h);
  if (err != MP4NoErr || !sinf) {
    MUX_ERROR("MP4NewForeignAtom('sinf') failed (err={})", err);
    MP4DisposeHandle(h);
    return false;
  }

  err = ISOAddAtomToSampleDescription(entry, sinf);
  if (err != MP4NoErr) {
    MUX_ERROR("ISOAddAtomToSampleDescription('sinf') failed (err={})", err);
    return false;
  }
  err = ISOSetSampleDescriptionType(entry, kSampleEntryTypeEncv);
  if (err != MP4NoErr) {
    MUX_ERROR("ISOSetSampleDescriptionType('encv') failed (err={})", err);
    return false;
  }

  MUX_DEBUG("Protected sample entry {} (scheme=0x{:08x}, original format 0x{:08x})", desc_idx,
            enc.scheme_type, original_format);
  return true;
}

}  // namespace av2_obu
