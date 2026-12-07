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

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>

#include "mp4_writer.h"
#include "mux_log.h"
#include <av2_cenc/sample_aux_info.h>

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

// ---- CENC sample auxiliary information ----

namespace {

constexpr uint32_t kSchemeCbcs = MP4_FOUR_CHAR_CODE('c', 'b', 'c', 's');
constexpr uint32_t kGroupSeig = MP4_FOUR_CHAR_CODE('s', 'e', 'i', 'g');
constexpr uint32_t kBrandSaie = MP4_FOUR_CHAR_CODE('s', 'a', 'i', 'e');
// saio offsets are patched once the file layout is known; this keeps the box in its 64-bit form.
constexpr uint64_t kSaioPlaceholder = 1ull << 32;

struct SaiAtoms {
  MP4SampleEncryptionAtomPtr senc = nullptr;
  MP4SampleAuxiliaryInformationSizesAtomPtr saiz = nullptr;
  MP4SampleAuxiliaryInformationOffsetsAtomPtr saio = nullptr;
};

bool build_sai_atoms(const ProtectionStrategy& protection, const SaiPlan& plan, SaiAtoms& out) {
  MP4SampleEncryptionAtomPtr senc = nullptr;
  if (MP4CreateSampleEncryptionAtom(&senc) != MP4NoErr)
    return false;
  switch (plan.layout) {
    case SaiLayout::kV0:
      senc->version = 0;
      senc->flags = 2;  // senc_use_subsamples
      break;
    case SaiLayout::kV2:
      senc->version = 2;
      break;
    case SaiLayout::kV1Multi:
      senc->version = 1;
      break;
  }
  senc->use_subsamples = 1;
  uint32_t iv_size = 0;
  for (const auto& e : plan.entries) {
    if (!e)
      continue;
    if (plan.layout == SaiLayout::kV1Multi) {
      if (!e->multi_ivs.empty())
        iv_size = 16;
    } else {
      iv_size = static_cast<uint32_t>(e->iv.size());
    }
  }
  senc->Per_Sample_IV_Size = iv_size;

  for (const auto& e : plan.entries) {
    if (!e)
      continue;
    MP4SencSample smp{};
    if (plan.layout == SaiLayout::kV1Multi) {
      smp.multi_IV_count = static_cast<u32>(e->multi_ivs.size());
      if (!e->multi_ivs.empty()) {
        smp.multi_IVs =
          static_cast<MP4SencMultiIV*>(calloc(e->multi_ivs.size(), sizeof(MP4SencMultiIV)));
        for (size_t i = 0; i < e->multi_ivs.size(); ++i) {
          smp.multi_IVs[i].key_index = e->multi_ivs[i].key_pos;
          std::memcpy(smp.multi_IVs[i].IV, e->multi_ivs[i].iv.data(), 16);
        }
      }
    } else if (!e->iv.empty()) {
      std::memcpy(smp.IV, e->iv.data(), e->iv.size());
    }
    smp.subsample_count = static_cast<u32>(e->subsamples.size());
    smp.subsamples =
      static_cast<MP4SencSubsample*>(calloc(e->subsamples.size(), sizeof(MP4SencSubsample)));
    for (size_t i = 0; i < e->subsamples.size(); ++i) {
      smp.subsamples[i].BytesOfClearData = e->subsamples[i].clear;
      smp.subsamples[i].BytesOfProtectedData = e->subsamples[i].protected_bytes;
      smp.subsamples[i].key_index = e->subsamples[i].key_pos;
    }
    if (senc->addSample(senc, &smp) != MP4NoErr)
      return false;
  }
  (void)protection;

  const bool typed = plan.aux_info_type_parameter() != 0;
  MP4SampleAuxiliaryInformationSizesAtomPtr saiz = nullptr;
  if (MP4CreateSampleAuxiliaryInformationSizesAtom(&saiz) != MP4NoErr)
    return false;
  saiz->flags = typed ? 1 : 0;
  saiz->aux_info_type = kSchemeCbcs;
  saiz->aux_info_type_parameter = plan.aux_info_type_parameter();
  const bool same_size = !plan.sizes.empty() && plan.sizes.front() != 0 &&
                         std::all_of(plan.sizes.begin(), plan.sizes.end(),
                                     [&](uint32_t v) { return v == plan.sizes.front(); });
  if (same_size) {
    saiz->default_sample_info_size = plan.sizes.front();
    saiz->sample_count = static_cast<u32>(plan.sizes.size());
  } else {
    MP4Handle sizes = nullptr;
    if (MP4NewHandle(static_cast<u32>(plan.sizes.size() * sizeof(u32)), &sizes) != MP4NoErr)
      return false;
    std::memcpy(*sizes, plan.sizes.data(), plan.sizes.size() * sizeof(u32));
    const MP4Err sizes_err = saiz->addSizes(reinterpret_cast<MP4AtomPtr>(saiz),
                                            static_cast<u32>(plan.sizes.size()), sizes);
    MP4DisposeHandle(sizes);
    if (sizes_err != MP4NoErr)
      return false;
  }

  MP4SampleAuxiliaryInformationOffsetsAtomPtr saio = nullptr;
  if (MP4CreateSampleAuxiliaryInformationOffsetsAtom(&saio) != MP4NoErr)
    return false;
  saio->flags = typed ? 1 : 0;
  saio->aux_info_type = kSchemeCbcs;
  saio->aux_info_type_parameter = plan.aux_info_type_parameter();
  MP4Handle one = nullptr;
  if (MP4NewHandle(sizeof(u32), &one) != MP4NoErr)
    return false;
  *reinterpret_cast<u32*>(*one) = 0;
  const MP4Err off_err = saio->addOffsets(reinterpret_cast<MP4AtomPtr>(saio), 1, one);
  MP4DisposeHandle(one);
  if (off_err != MP4NoErr)
    return false;
  saio->offsets[0] = kSaioPlaceholder;

  out = {senc, saiz, saio};
  return true;
}

// Writes the 'seig' entries of `plan` and maps the samples of the media (or of the current
// fragment) to them. Sample indices are 0-based offsets, as libisomedia expects.
bool write_seig_groups(MP4Media media, const ProtectionStrategy& protection, const SaiPlan& plan) {
  std::vector<uint32_t> index(plan.groups.size(), 0);
  for (size_t g = 0; g < plan.groups.size(); ++g) {
    const SeigGroup& grp = plan.groups[g];
    std::vector<ISOCencKeyEntry> keys;
    if (!grp.is_protected) {
      keys.assign(1, ISOCencKeyEntry{});
    } else {
      for (size_t k : grp.keys) {
        const Key& key = protection.key_at(k);
        ISOCencKeyEntry e{};
        e.Per_Sample_IV_Size = key.per_sample_iv_size;
        std::memcpy(e.KID, key.kid.data(), 16);
        if (key.constant_iv) {
          e.constant_IV_size = 16;
          std::memcpy(e.constant_IV, key.constant_iv->data(), 16);
        }
        keys.push_back(e);
      }
    }
    ISOCencGroupEntry entry{};
    entry.multi_key_flag = grp.multi_key ? 1 : 0;
    entry.crypt_byte_block = protection.crypt_blocks();
    entry.skip_byte_block = protection.skip_blocks();
    entry.isProtected = grp.is_protected ? 1 : 0;
    entry.key_count = static_cast<u32>(keys.size());
    entry.keys = keys.data();
    MP4Handle h = nullptr;
    if (MP4NewHandle(0, &h) != MP4NoErr)
      return false;
    MP4Err err = ISOSerializeCencGroupEntry(&entry, h);
    if (err == MP4NoErr)
      err = ISOAddGroupDescription(media, kGroupSeig, h, &index[g]);
    MP4DisposeHandle(h);
    if (err != MP4NoErr) {
      MUX_ERROR("Cannot add the seig group description (err={})", err);
      return false;
    }
  }
  for (size_t i = 0; i < plan.group_of_sample.size();) {
    const uint32_t g = plan.group_of_sample[i];
    size_t j = i;
    while (j < plan.group_of_sample.size() && plan.group_of_sample[j] == g)
      ++j;
    if (g != 0) {
      const MP4Err err = ISOMapSamplestoGroup(media, kGroupSeig, index[g - 1], static_cast<s32>(i),
                                              static_cast<u32>(j - i));
      if (err != MP4NoErr) {
        MUX_ERROR("Cannot map samples {}..{} to seig group {} (err={})", i, j - 1, index[g - 1],
                  err);
        return false;
      }
    }
    i = j;
  }
  return true;
}

bool has_sai(const SaiPlan& plan) {
  return std::any_of(plan.entries.begin(), plan.entries.end(),
                     [](const auto& e) { return e.has_value(); });
}

// ---- patching the saio offsets in the written file ----

struct Box {
  uint64_t start = 0;
  uint64_t end = 0;
  uint32_t header = 0;
  uint32_t type = 0;
};

bool read_boxes(std::fstream& f, uint64_t start, uint64_t end, std::vector<Box>& out) {
  out.clear();
  while (start + 8 <= end) {
    uint8_t h[16];
    f.clear();
    f.seekg(static_cast<std::streamoff>(start));
    if (!f.read(reinterpret_cast<char*>(h), 8))
      return false;
    uint64_t size = (uint64_t(h[0]) << 24) | (uint64_t(h[1]) << 16) | (uint64_t(h[2]) << 8) | h[3];
    Box b;
    b.start = start;
    b.type = (uint32_t(h[4]) << 24) | (uint32_t(h[5]) << 16) | (uint32_t(h[6]) << 8) | h[7];
    b.header = 8;
    if (size == 1) {
      if (!f.read(reinterpret_cast<char*>(h + 8), 8))
        return false;
      size = 0;
      for (int i = 8; i < 16; ++i)
        size = (size << 8) | h[i];
      b.header = 16;
    } else if (size == 0) {
      size = end - start;
    }
    if (size < b.header || start + size > end)
      return false;
    b.end = start + size;
    out.push_back(b);
    start = b.end;
  }
  return true;
}

const Box* find_box(const std::vector<Box>& boxes, const char* type, size_t nth = 0) {
  const uint32_t t = MP4_FOUR_CHAR_CODE(type[0], type[1], type[2], type[3]);
  for (const Box& b : boxes) {
    if (b.type == t && nth-- == 0)
      return &b;
  }
  return nullptr;
}

// Sets the single offset of the saio box in `parent` to point at the first entry of its senc.
// `base` is subtracted from the absolute position (0, or the start of the moof).
bool patch_saio(std::fstream& f, const Box& parent, uint64_t base) {
  std::vector<Box> kids;
  if (!read_boxes(f, parent.start + parent.header, parent.end, kids))
    return false;
  const Box* senc = find_box(kids, "senc");
  const Box* saio = find_box(kids, "saio");
  if (!senc || !saio)
    return true;  // this track or fragment has no SAI

  const uint64_t value = senc->start + senc->header + 4 + 4 - base;
  uint8_t vf[4];
  f.clear();
  f.seekg(static_cast<std::streamoff>(saio->start + saio->header));
  if (!f.read(reinterpret_cast<char*>(vf), 4))
    return false;
  const uint32_t version = vf[0];
  const bool typed = vf[3] & 1;
  if (version != 1)
    return false;
  uint64_t pos = saio->start + saio->header + 4 + (typed ? 8 : 0);
  uint8_t cnt[4];
  f.seekg(static_cast<std::streamoff>(pos));
  if (!f.read(reinterpret_cast<char*>(cnt), 4))
    return false;
  if (cnt[0] || cnt[1] || cnt[2] || cnt[3] != 1)
    return false;
  uint8_t be[8];
  for (int i = 0; i < 8; ++i)
    be[i] = static_cast<uint8_t>(value >> (8 * (7 - i)));
  f.clear();
  f.seekp(static_cast<std::streamoff>(pos + 4));
  f.write(reinterpret_cast<const char*>(be), 8);
  return static_cast<bool>(f);
}

}  // namespace

bool Mp4Writer::set_encryption(const ProtectionStrategy& protection,
                               const EncryptionSettings& track_default) {
  if (!media_ || !pending_sizes_.empty() || protection_)
    return false;
  protection_ = &protection;
  track_default_ = track_default;
  return true;
}

bool Mp4Writer::add_pssh(const PsshSpec& pssh) {
  if (!movie_)
    return false;
  MP4ProtectionSystemSpecificHeaderAtomPtr atom = nullptr;
  if (MP4CreateProtectionSystemSpecificHeaderAtom(&atom) != MP4NoErr)
    return false;
  atom->version = pssh.kids.empty() ? 0 : 1;
  std::memcpy(atom->SystemID, pssh.system_id.data(), 16);
  atom->KID_count = static_cast<u32>(pssh.kids.size());
  if (!pssh.kids.empty()) {
    atom->KIDs = static_cast<u8*>(malloc(pssh.kids.size() * 16));
    for (size_t i = 0; i < pssh.kids.size(); ++i)
      std::memcpy(atom->KIDs + 16 * i, pssh.kids[i].data(), 16);
  }
  atom->DataSize = static_cast<u32>(pssh.data.size());
  if (!pssh.data.empty()) {
    atom->Data = static_cast<u8*>(malloc(pssh.data.size()));
    std::memcpy(atom->Data, pssh.data.data(), pssh.data.size());
  }
  if (MP4AddAtomToMovie(movie_, reinterpret_cast<MP4GenericAtom>(atom)) != MP4NoErr) {
    MUX_ERROR("Cannot add the pssh box to the movie");
    return false;
  }
  return true;
}

bool Mp4Writer::write_fragment_sai() {
  std::string error;
  const auto plan = plan_sample_aux_info(*protection_, track_default_, pending_encryption_, &error);
  if (!plan) {
    MUX_ERROR("Cannot describe the sample encryption: {}", error);
    return false;
  }
  auto* mdia = reinterpret_cast<MP4MediaAtomPtr>(media_);
  auto* traf = reinterpret_cast<MP4TrackFragmentAtomPtr>(mdia->information);
  if (has_sai(*plan)) {
    SaiAtoms atoms;
    if (!build_sai_atoms(*protection_, *plan, atoms)) {
      MUX_ERROR("Cannot build the CENC sample auxiliary information");
      return false;
    }
    if (atoms.saiz->requiredVersion(reinterpret_cast<MP4AtomPtr>(atoms.saiz)) > 0)
      ISOSetMovieCompatibleBrand(movie_, kBrandSaie);
    if (traf->addAtom(traf, reinterpret_cast<MP4AtomPtr>(atoms.saiz)) != MP4NoErr ||
        traf->addAtom(traf, reinterpret_cast<MP4AtomPtr>(atoms.saio)) != MP4NoErr ||
        traf->addAtom(traf, reinterpret_cast<MP4AtomPtr>(atoms.senc)) != MP4NoErr)
      return false;
    sai_written_ = true;
  }
  if (!write_seig_groups(media_, *protection_, *plan)) {
    MUX_ERROR("Cannot write the seig sample groups");
    return false;
  }
  return true;
}

bool Mp4Writer::write_track_sai() {
  std::string error;
  const auto plan = plan_sample_aux_info(*protection_, track_default_, track_encryption_, &error);
  if (!plan) {
    MUX_ERROR("Cannot describe the sample encryption: {}", error);
    return false;
  }
  if (has_sai(*plan)) {
    SaiAtoms atoms;
    if (!build_sai_atoms(*protection_, *plan, atoms)) {
      MUX_ERROR("Cannot build the CENC sample auxiliary information");
      return false;
    }
    if (atoms.saiz->requiredVersion(reinterpret_cast<MP4AtomPtr>(atoms.saiz)) > 0)
      ISOSetMovieCompatibleBrand(movie_, kBrandSaie);
    auto* mdia = reinterpret_cast<MP4MediaAtomPtr>(media_);
    auto* minf = reinterpret_cast<MP4MediaInformationAtomPtr>(mdia->information);
    MP4SampleTableAtomPtr stbl = reinterpret_cast<MP4SampleTableAtomPtr>(minf->sampleTable);
    // addAtom() would also put saiz/saio in the generic child list, so they would be written
    // twice; they only go in their own lists.
    if (MP4AddListEntry(atoms.saiz, stbl->SampleAuxiliaryInformationSizes) != MP4NoErr ||
        MP4AddListEntry(atoms.saio, stbl->SampleAuxiliaryInformationOffsets) != MP4NoErr ||
        stbl->addAtom(stbl, reinterpret_cast<MP4AtomPtr>(atoms.senc)) != MP4NoErr)
      return false;
    sai_written_ = true;
  }
  if (!write_seig_groups(media_, *protection_, *plan)) {
    MUX_ERROR("Cannot write the seig sample groups");
    return false;
  }
  return true;
}

bool Mp4Writer::patch_sai_offsets(const std::string& path) {
  std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
  if (!f)
    return false;
  f.seekg(0, std::ios::end);
  const uint64_t file_size = static_cast<uint64_t>(f.tellg());
  std::vector<Box> top;
  if (!read_boxes(f, 0, file_size, top))
    return false;

  bool ok = true;
  if (fragmented_) {
    for (const Box& b : top) {
      if (b.type != MP4_FOUR_CHAR_CODE('m', 'o', 'o', 'f'))
        continue;
      std::vector<Box> kids;
      ok &= read_boxes(f, b.start + b.header, b.end, kids);
      for (const Box& k : kids) {
        if (k.type == MP4_FOUR_CHAR_CODE('t', 'r', 'a', 'f'))
          ok &= patch_saio(f, k, b.start);
      }
    }
  } else {
    const Box* moov = find_box(top, "moov");
    if (!moov)
      return false;
    Box cur = *moov;
    for (const char* name : {"trak", "mdia", "minf", "stbl"}) {
      std::vector<Box> kids;
      if (!read_boxes(f, cur.start + cur.header, cur.end, kids))
        return false;
      const Box* next = find_box(kids, name);
      if (!next)
        return false;
      cur = *next;
    }
    const Box stbl = cur;
    ok = patch_saio(f, stbl, 0);
  }
  if (!ok)
    MUX_ERROR("Cannot update the saio offsets in {}", path);
  return ok;
}

}  // namespace av2_obu
