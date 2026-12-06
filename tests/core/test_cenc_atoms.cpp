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

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

// MP4LinkedList.h has no extern "C" guards.
extern "C" {
#include "MP4Atoms.h"
}

namespace {

// Serializes an atom and returns its bytes; the atom is left alive for the caller.
std::vector<uint8_t> serialize_atom(MP4AtomPtr atom) {
  EXPECT_EQ(atom->calculateSize(atom), MP4NoErr);
  std::vector<uint8_t> buf(atom->size);
  EXPECT_EQ(atom->serialize(atom, reinterpret_cast<char*>(buf.data())), MP4NoErr);
  return buf;
}

MP4AtomPtr parse_atom(const std::vector<uint8_t>& bytes) {
  MP4Handle h = nullptr;
  EXPECT_EQ(MP4NewHandle(static_cast<u32>(bytes.size()), &h), MP4NoErr);
  std::copy(bytes.begin(), bytes.end(), reinterpret_cast<uint8_t*>(*h));
  MP4AtomPtr atom = nullptr;
  EXPECT_EQ(MP4ParseAtomFromHandle(h, &atom), MP4NoErr);
  MP4DisposeHandle(h);
  return atom;
}

}  // namespace

// Harness check on an existing atom: proves the serialize/parse helpers work before new atoms land.
TEST(CencAtomsHarness, SchmRoundTrip) {
  MP4AtomPtr atom = nullptr;
  ASSERT_EQ(MP4CreateAtom(MP4SchemeTypeAtomType, &atom), MP4NoErr);
  auto* schm = reinterpret_cast<MP4SchemeTypeAtomPtr>(atom);
  schm->scheme_type = MP4_FOUR_CHAR_CODE('c', 'b', 'c', 's');
  schm->scheme_version = 0x00010000;

  const std::vector<uint8_t> bytes = serialize_atom(atom);
  const std::vector<uint8_t> expected = {0, 0, 0,   20,  's', 'c', 'h', 'm', 0, 0,
                                         0, 0, 'c', 'b', 'c', 's', 0,   1,   0, 0};
  EXPECT_EQ(bytes, expected);

  MP4AtomPtr parsed = parse_atom(bytes);
  ASSERT_NE(parsed, nullptr);
  auto* out = reinterpret_cast<MP4SchemeTypeAtomPtr>(parsed);
  EXPECT_EQ(out->scheme_type, schm->scheme_type);
  EXPECT_EQ(out->scheme_version, schm->scheme_version);

  atom->destroy(atom);
  parsed->destroy(parsed);
}

namespace {

constexpr uint8_t kKid[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
constexpr uint8_t kIv[16] = {0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7,
                             0xA8, 0xA9, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF};

MP4TrackEncryptionAtomPtr new_tenc(uint32_t version) {
  MP4AtomPtr atom = nullptr;
  EXPECT_EQ(MP4CreateAtom(MP4TrackEncryptionAtomType, &atom), MP4NoErr);
  auto* tenc = reinterpret_cast<MP4TrackEncryptionAtomPtr>(atom);
  tenc->version = version;
  std::copy(kKid, kKid + 16, tenc->default_KID);
  return tenc;
}

std::vector<uint8_t> tenc_header(uint32_t size, uint8_t version) {
  return {0,
          0,
          static_cast<uint8_t>(size >> 8),
          static_cast<uint8_t>(size),
          't',
          'e',
          'n',
          'c',
          version,
          0,
          0,
          0};
}

}  // namespace

TEST(CencAtomsTenc, CbcsConstantIv) {
  auto* tenc = new_tenc(1);
  tenc->default_crypt_byte_block = 1;
  tenc->default_skip_byte_block = 9;
  tenc->default_isProtected = 1;
  tenc->default_Per_Sample_IV_Size = 0;
  tenc->default_constant_IV_size = 16;
  std::copy(kIv, kIv + 16, tenc->default_constant_IV);

  std::vector<uint8_t> expected = tenc_header(49, 1);
  expected.insert(expected.end(), {0x00, 0x19, 0x01, 0x00});
  expected.insert(expected.end(), kKid, kKid + 16);
  expected.push_back(16);
  expected.insert(expected.end(), kIv, kIv + 16);

  const auto bytes = serialize_atom(reinterpret_cast<MP4AtomPtr>(tenc));
  EXPECT_EQ(bytes, expected);

  auto* out = reinterpret_cast<MP4TrackEncryptionAtomPtr>(parse_atom(bytes));
  ASSERT_NE(out, nullptr);
  EXPECT_EQ(out->version, 1u);
  EXPECT_EQ(out->default_crypt_byte_block, 1u);
  EXPECT_EQ(out->default_skip_byte_block, 9u);
  EXPECT_EQ(out->default_isProtected, 1u);
  EXPECT_EQ(out->default_Per_Sample_IV_Size, 0u);
  EXPECT_EQ(out->default_constant_IV_size, 16u);
  EXPECT_TRUE(std::equal(kKid, kKid + 16, out->default_KID));
  EXPECT_TRUE(std::equal(kIv, kIv + 16, out->default_constant_IV));

  tenc->destroy(reinterpret_cast<MP4AtomPtr>(tenc));
  out->destroy(reinterpret_cast<MP4AtomPtr>(out));
}

TEST(CencAtomsTenc, Version0PerSampleIv) {
  auto* tenc = new_tenc(0);
  tenc->default_isProtected = 1;
  tenc->default_Per_Sample_IV_Size = 8;

  std::vector<uint8_t> expected = tenc_header(32, 0);
  expected.insert(expected.end(), {0x00, 0x00, 0x01, 0x08});
  expected.insert(expected.end(), kKid, kKid + 16);

  const auto bytes = serialize_atom(reinterpret_cast<MP4AtomPtr>(tenc));
  EXPECT_EQ(bytes, expected);

  auto* out = reinterpret_cast<MP4TrackEncryptionAtomPtr>(parse_atom(bytes));
  ASSERT_NE(out, nullptr);
  EXPECT_EQ(out->default_Per_Sample_IV_Size, 8u);
  EXPECT_EQ(out->default_constant_IV_size, 0u);

  tenc->destroy(reinterpret_cast<MP4AtomPtr>(tenc));
  out->destroy(reinterpret_cast<MP4AtomPtr>(out));
}

TEST(CencAtomsTenc, UnprotectedHasNoConstantIv) {
  auto* tenc = new_tenc(1);
  tenc->default_isProtected = 0;
  const auto bytes = serialize_atom(reinterpret_cast<MP4AtomPtr>(tenc));
  EXPECT_EQ(bytes.size(), 32u);
  tenc->destroy(reinterpret_cast<MP4AtomPtr>(tenc));
}

TEST(CencAtomsTenc, SerializeRejectsInvalidFields) {
  auto* v0_pattern = new_tenc(0);
  v0_pattern->default_crypt_byte_block = 1;
  MP4AtomPtr a = reinterpret_cast<MP4AtomPtr>(v0_pattern);
  ASSERT_EQ(a->calculateSize(a), MP4NoErr);
  std::vector<uint8_t> buf(a->size);
  EXPECT_NE(a->serialize(a, reinterpret_cast<char*>(buf.data())), MP4NoErr);
  a->destroy(a);

  auto* bad_iv = new_tenc(1);
  bad_iv->default_isProtected = 1;
  bad_iv->default_Per_Sample_IV_Size = 4;
  a = reinterpret_cast<MP4AtomPtr>(bad_iv);
  ASSERT_EQ(a->calculateSize(a), MP4NoErr);
  buf.assign(a->size, 0);
  EXPECT_NE(a->serialize(a, reinterpret_cast<char*>(buf.data())), MP4NoErr);
  a->destroy(a);
}

TEST(CencAtomsTenc, ParseRejectsMalformed) {
  MP4AtomPtr out = nullptr;
  auto parse = [&](const std::vector<uint8_t>& bytes) {
    MP4Handle h = nullptr;
    EXPECT_EQ(MP4NewHandle(static_cast<u32>(bytes.size()), &h), MP4NoErr);
    std::copy(bytes.begin(), bytes.end(), reinterpret_cast<uint8_t*>(*h));
    MP4Err err = MP4ParseAtomFromHandle(h, &out);
    MP4DisposeHandle(h);
    return err;
  };

  // Version 0 with a non-zero second reserved byte.
  std::vector<uint8_t> v0_pattern = tenc_header(32, 0);
  v0_pattern.insert(v0_pattern.end(), {0x00, 0x19, 0x01, 0x08});
  v0_pattern.insert(v0_pattern.end(), kKid, kKid + 16);
  EXPECT_NE(parse(v0_pattern), MP4NoErr);

  // Per_Sample_IV_Size of 4.
  std::vector<uint8_t> bad_iv = tenc_header(32, 1);
  bad_iv.insert(bad_iv.end(), {0x00, 0x19, 0x01, 0x04});
  bad_iv.insert(bad_iv.end(), kKid, kKid + 16);
  EXPECT_NE(parse(bad_iv), MP4NoErr);

  // Constant IV size of 17.
  std::vector<uint8_t> big_const = tenc_header(50, 1);
  big_const.insert(big_const.end(), {0x00, 0x19, 0x01, 0x00});
  big_const.insert(big_const.end(), kKid, kKid + 16);
  big_const.push_back(17);
  big_const.insert(big_const.end(), 17, 0xEE);
  EXPECT_NE(parse(big_const), MP4NoErr);

  // Constant IV declared but truncated.
  std::vector<uint8_t> truncated = tenc_header(40, 1);
  truncated.insert(truncated.end(), {0x00, 0x19, 0x01, 0x00});
  truncated.insert(truncated.end(), kKid, kKid + 16);
  truncated.push_back(16);
  truncated.insert(truncated.end(), 8, 0xEE);
  EXPECT_NE(parse(truncated), MP4NoErr);
}

TEST(CencAtomsTenc, ParsesAsSchiChild) {
  MP4AtomPtr schi_atom = nullptr;
  ASSERT_EQ(MP4CreateAtom(MP4SchemeInfoAtomType, &schi_atom), MP4NoErr);
  auto* schi = reinterpret_cast<MP4SchemeInfoAtomPtr>(schi_atom);
  auto* tenc = new_tenc(1);
  tenc->default_crypt_byte_block = 1;
  tenc->default_skip_byte_block = 9;
  tenc->default_isProtected = 1;
  tenc->default_Per_Sample_IV_Size = 8;
  ASSERT_EQ(schi->addAtom(schi, reinterpret_cast<MP4AtomPtr>(tenc)), MP4NoErr);

  const auto bytes = serialize_atom(schi_atom);
  EXPECT_EQ(bytes.size(), 8u + 32u);

  MP4AtomPtr parsed = parse_atom(bytes);
  ASSERT_NE(parsed, nullptr);
  auto* out = reinterpret_cast<MP4SchemeInfoAtomPtr>(parsed);
  u32 count = 0;
  ASSERT_EQ(MP4GetListEntryCount(out->atomList, &count), MP4NoErr);
  ASSERT_EQ(count, 1u);
  char* item = nullptr;
  ASSERT_EQ(MP4GetListEntry(out->atomList, 0, &item), MP4NoErr);
  auto* child = reinterpret_cast<MP4TrackEncryptionAtomPtr>(item);
  EXPECT_EQ(child->type, MP4TrackEncryptionAtomType);
  EXPECT_EQ(child->default_skip_byte_block, 9u);
  EXPECT_EQ(child->default_Per_Sample_IV_Size, 8u);

  schi_atom->destroy(schi_atom);
  parsed->destroy(parsed);
}

namespace {

constexpr uint8_t kSystemId[16] = {0xED, 0xEF, 0x8B, 0xA9, 0x79, 0xD6, 0x4A, 0xCE,
                                   0xA3, 0xC8, 0x27, 0xDC, 0xD5, 0x1D, 0x21, 0xED};

MP4ProtectionSystemSpecificHeaderAtomPtr new_pssh(uint32_t version) {
  MP4AtomPtr atom = nullptr;
  EXPECT_EQ(MP4CreateAtom(MP4ProtectionSystemSpecificHeaderAtomType, &atom), MP4NoErr);
  auto* pssh = reinterpret_cast<MP4ProtectionSystemSpecificHeaderAtomPtr>(atom);
  pssh->version = version;
  std::copy(kSystemId, kSystemId + 16, pssh->SystemID);
  return pssh;
}

void set_data(MP4ProtectionSystemSpecificHeaderAtomPtr pssh, const std::vector<uint8_t>& data) {
  pssh->DataSize = static_cast<u32>(data.size());
  pssh->Data = static_cast<u8*>(malloc(data.size()));
  std::copy(data.begin(), data.end(), pssh->Data);
}

void set_kids(MP4ProtectionSystemSpecificHeaderAtomPtr pssh, uint32_t count) {
  pssh->KID_count = count;
  pssh->KIDs = static_cast<u8*>(malloc(count * 16));
  for (uint32_t k = 0; k < count; ++k) {
    std::fill(pssh->KIDs + k * 16, pssh->KIDs + (k + 1) * 16, static_cast<u8>(0x10 * (k + 1)));
  }
}

std::vector<uint8_t> pssh_header(uint32_t size, uint8_t version) {
  return {0, 0, 0, static_cast<uint8_t>(size), 'p', 's', 's', 'h', version, 0, 0, 0};
}

MP4Err try_parse(const std::vector<uint8_t>& bytes) {
  MP4Handle h = nullptr;
  EXPECT_EQ(MP4NewHandle(static_cast<u32>(bytes.size()), &h), MP4NoErr);
  std::copy(bytes.begin(), bytes.end(), reinterpret_cast<uint8_t*>(*h));
  MP4AtomPtr out = nullptr;
  MP4Err err = MP4ParseAtomFromHandle(h, &out);
  MP4DisposeHandle(h);
  if (out)
    out->destroy(out);
  return err;
}

}  // namespace

TEST(CencAtomsPssh, Version0) {
  auto* pssh = new_pssh(0);
  set_data(pssh, {0xDE, 0xAD, 0xBE, 0xEF});

  std::vector<uint8_t> expected = pssh_header(12 + 16 + 4 + 4, 0);
  expected.insert(expected.end(), kSystemId, kSystemId + 16);
  expected.insert(expected.end(), {0, 0, 0, 4, 0xDE, 0xAD, 0xBE, 0xEF});

  const auto bytes = serialize_atom(reinterpret_cast<MP4AtomPtr>(pssh));
  EXPECT_EQ(bytes, expected);

  auto* out = reinterpret_cast<MP4ProtectionSystemSpecificHeaderAtomPtr>(parse_atom(bytes));
  ASSERT_NE(out, nullptr);
  EXPECT_TRUE(std::equal(kSystemId, kSystemId + 16, out->SystemID));
  EXPECT_EQ(out->KID_count, 0u);
  ASSERT_EQ(out->DataSize, 4u);
  EXPECT_EQ(out->Data[0], 0xDE);
  EXPECT_EQ(out->Data[3], 0xEF);

  pssh->destroy(reinterpret_cast<MP4AtomPtr>(pssh));
  out->destroy(reinterpret_cast<MP4AtomPtr>(out));
}

TEST(CencAtomsPssh, Version1WithKids) {
  auto* pssh = new_pssh(1);
  set_kids(pssh, 2);
  set_data(pssh, {0x01, 0x02, 0x03});

  std::vector<uint8_t> expected = pssh_header(12 + 16 + 4 + 32 + 4 + 3, 1);
  expected.insert(expected.end(), kSystemId, kSystemId + 16);
  expected.insert(expected.end(), {0, 0, 0, 2});
  expected.insert(expected.end(), 16, 0x10);
  expected.insert(expected.end(), 16, 0x20);
  expected.insert(expected.end(), {0, 0, 0, 3, 0x01, 0x02, 0x03});

  const auto bytes = serialize_atom(reinterpret_cast<MP4AtomPtr>(pssh));
  EXPECT_EQ(bytes, expected);

  auto* out = reinterpret_cast<MP4ProtectionSystemSpecificHeaderAtomPtr>(parse_atom(bytes));
  ASSERT_NE(out, nullptr);
  ASSERT_EQ(out->KID_count, 2u);
  EXPECT_EQ(out->KIDs[0], 0x10);
  EXPECT_EQ(out->KIDs[16], 0x20);
  EXPECT_EQ(out->DataSize, 3u);

  pssh->destroy(reinterpret_cast<MP4AtomPtr>(pssh));
  out->destroy(reinterpret_cast<MP4AtomPtr>(out));
}

TEST(CencAtomsPssh, Version1EmptyKidListAndData) {
  auto* pssh = new_pssh(1);
  const auto bytes = serialize_atom(reinterpret_cast<MP4AtomPtr>(pssh));
  EXPECT_EQ(bytes.size(), 12u + 16u + 4u + 4u);

  auto* out = reinterpret_cast<MP4ProtectionSystemSpecificHeaderAtomPtr>(parse_atom(bytes));
  ASSERT_NE(out, nullptr);
  EXPECT_EQ(out->KID_count, 0u);
  EXPECT_EQ(out->DataSize, 0u);

  pssh->destroy(reinterpret_cast<MP4AtomPtr>(pssh));
  out->destroy(reinterpret_cast<MP4AtomPtr>(out));
}

TEST(CencAtomsPssh, SerializeRejectsKidsInVersion0) {
  auto* pssh = new_pssh(0);
  set_kids(pssh, 1);
  MP4AtomPtr a = reinterpret_cast<MP4AtomPtr>(pssh);
  ASSERT_EQ(a->calculateSize(a), MP4NoErr);
  std::vector<uint8_t> buf(a->size);
  EXPECT_NE(a->serialize(a, reinterpret_cast<char*>(buf.data())), MP4NoErr);
  a->destroy(a);
}

TEST(CencAtomsPssh, ParseRejectsMalformed) {
  // Version 2 is not defined.
  std::vector<uint8_t> v2 = pssh_header(32, 2);
  v2.insert(v2.end(), kSystemId, kSystemId + 16);
  v2.insert(v2.end(), {0, 0, 0, 0});
  EXPECT_NE(try_parse(v2), MP4NoErr);

  // KID_count claims more KIDs than the box holds.
  std::vector<uint8_t> big_count = pssh_header(36, 1);
  big_count.insert(big_count.end(), kSystemId, kSystemId + 16);
  big_count.insert(big_count.end(), {0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0});
  EXPECT_NE(try_parse(big_count), MP4NoErr);

  // DataSize larger than the remaining payload.
  std::vector<uint8_t> big_data = pssh_header(36, 0);
  big_data.insert(big_data.end(), kSystemId, kSystemId + 16);
  big_data.insert(big_data.end(), {0, 0, 0, 8, 1, 2, 3, 4});
  EXPECT_NE(try_parse(big_data), MP4NoErr);

  // Trailing bytes after Data.
  std::vector<uint8_t> trailing = pssh_header(38, 0);
  trailing.insert(trailing.end(), kSystemId, kSystemId + 16);
  trailing.insert(trailing.end(), {0, 0, 0, 2, 1, 2, 3, 4});
  EXPECT_NE(try_parse(trailing), MP4NoErr);
}
