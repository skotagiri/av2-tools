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

#include "MP4Atoms.h"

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
