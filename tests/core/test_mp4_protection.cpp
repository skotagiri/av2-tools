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
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "av2_codec_config.h"
#include "mp4_writer.h"
#include <ISOMovies.h>
#include <av2_cenc/protection.h>

namespace {

using av2_obu::Mp4Writer;
using av2_obu::OutOfBandAV2CodecConfigurationBox;
using av2_obu::TrackEncryption;
using Bytes = std::vector<uint8_t>;

constexpr uint32_t fourcc(char a, char b, char c, char d) {
  return (uint32_t(uint8_t(a)) << 24) | (uint32_t(uint8_t(b)) << 16) | (uint32_t(uint8_t(c)) << 8) |
         uint32_t(uint8_t(d));
}

struct Box {
  uint32_t type = 0;
  size_t start = 0;
  size_t payload = 0;
  size_t end = 0;
};

uint32_t be32(const Bytes& b, size_t at) {
  return (uint32_t(b[at]) << 24) | (uint32_t(b[at + 1]) << 16) | (uint32_t(b[at + 2]) << 8) |
         b[at + 3];
}

std::vector<Box> boxes_in(const Bytes& b, size_t begin, size_t end) {
  std::vector<Box> out;
  while (begin + 8 <= end) {
    const uint32_t size = be32(b, begin);
    if (size < 8 || begin + size > end)
      break;
    out.push_back({be32(b, begin + 4), begin, begin + 8, begin + size});
    begin += size;
  }
  return out;
}

std::optional<Box> find(const Bytes& b, const std::vector<Box>& boxes, uint32_t type) {
  for (const auto& box : boxes) {
    if (box.type == type)
      return box;
  }
  return std::nullopt;
}

// Returns the children of the first sample entry in the file's stsd.
struct EntryView {
  Box entry;
  std::vector<Box> children;
};

std::optional<EntryView> first_sample_entry(const Bytes& file) {
  std::vector<Box> level = boxes_in(file, 0, file.size());
  for (uint32_t type :
       {fourcc('m', 'o', 'o', 'v'), fourcc('t', 'r', 'a', 'k'), fourcc('m', 'd', 'i', 'a'),
        fourcc('m', 'i', 'n', 'f'), fourcc('s', 't', 'b', 'l')}) {
    auto box = find(file, level, type);
    if (!box)
      return std::nullopt;
    level = boxes_in(file, box->payload, box->end);
  }
  auto stsd = find(file, level, fourcc('s', 't', 's', 'd'));
  if (!stsd)
    return std::nullopt;
  // FullBox header (4) + entry_count (4), then the entries.
  auto entries = boxes_in(file, stsd->payload + 8, stsd->end);
  if (entries.empty())
    return std::nullopt;
  // VisualSampleEntry: 6 reserved + dref idx (2) + 70 bytes of visual fields.
  const Box e = entries[0];
  return EntryView{e, boxes_in(file, e.payload + 78, e.end)};
}

Bytes write_file(const std::optional<TrackEncryption>& enc) {
  OutOfBandAV2CodecConfigurationBox av2c;
  OutOfBandAV2CodecConfigurationBox::ConfigEntry config;
  config.bytes = {0x02, 0x08, 0x00};
  av2c.config_obus.push_back(config);

  Mp4Writer writer;
  EXPECT_TRUE(writer.add_video_track_outofband(30000, 64, 64, av2c));
  if (enc)
    EXPECT_TRUE(writer.add_protection(*enc));
  EXPECT_TRUE(writer.add_sample({1, 2, 3}, 1000, true));

  const auto path = std::filesystem::temp_directory_path() / "av2_mp4_protection_test.mp4";
  EXPECT_TRUE(writer.finalize(path.string()));
  std::ifstream in(path, std::ios::binary);
  Bytes bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::filesystem::remove(path);
  return bytes;
}

Bytes payload_of(const Bytes& file, const Box& box) {
  return Bytes(file.begin() + box.payload, file.begin() + box.end);
}

}  // namespace

TEST(Mp4Protection, ClearEntryIsUnchanged) {
  const Bytes file = write_file(std::nullopt);
  auto view = first_sample_entry(file);
  ASSERT_TRUE(view.has_value());
  EXPECT_EQ(view->entry.type, fourcc('a', 'v', '2', 'E'));
  EXPECT_FALSE(find(file, view->children, fourcc('s', 'i', 'n', 'f')).has_value());
}

TEST(Mp4Protection, CbcsConstantIvEntry) {
  TrackEncryption enc;
  enc.kid.fill(0x11);
  enc.constant_iv.assign(16, 0xA0);

  const Bytes file = write_file(enc);
  auto view = first_sample_entry(file);
  ASSERT_TRUE(view.has_value());
  EXPECT_EQ(view->entry.type, fourcc('e', 'n', 'c', 'v'));

  auto av2c = find(file, view->children, fourcc('a', 'v', '2', 'C'));
  EXPECT_TRUE(av2c.has_value());
  auto sinf = find(file, view->children, fourcc('s', 'i', 'n', 'f'));
  ASSERT_TRUE(sinf.has_value());
  EXPECT_EQ(view->children.back().type, fourcc('s', 'i', 'n', 'f'));

  const auto parts = boxes_in(file, sinf->payload, sinf->end);
  ASSERT_EQ(parts.size(), 3u);
  EXPECT_EQ(parts[0].type, fourcc('f', 'r', 'm', 'a'));
  EXPECT_EQ(payload_of(file, parts[0]), (Bytes{'a', 'v', '2', 'E'}));
  EXPECT_EQ(parts[1].type, fourcc('s', 'c', 'h', 'm'));
  EXPECT_EQ(payload_of(file, parts[1]), (Bytes{0, 0, 0, 0, 'c', 'b', 'c', 's', 0, 1, 0, 0}));
  EXPECT_EQ(parts[2].type, fourcc('s', 'c', 'h', 'i'));

  const auto schi = boxes_in(file, parts[2].payload, parts[2].end);
  ASSERT_EQ(schi.size(), 1u);
  EXPECT_EQ(schi[0].type, fourcc('t', 'e', 'n', 'c'));
  Bytes expected = {1, 0, 0, 0, 0x00, 0x19, 0x01, 0x00};
  expected.insert(expected.end(), 16, 0x11);
  expected.push_back(16);
  expected.insert(expected.end(), 16, 0xA0);
  EXPECT_EQ(payload_of(file, schi[0]), expected);
}

TEST(Mp4Protection, InBandEntryKeepsOriginalFormat) {
  av2_obu::InBandAV2CodecConfigurationBox av2c;
  Mp4Writer writer;
  ASSERT_TRUE(writer.add_video_track_inband(30000, 64, 64, av2c));
  TrackEncryption enc;
  enc.per_sample_iv_size = 8;
  ASSERT_TRUE(writer.add_protection(enc));
  ASSERT_TRUE(writer.add_sample({1, 2, 3}, 1000, true));

  const auto path = std::filesystem::temp_directory_path() / "av2_mp4_protection_inband.mp4";
  ASSERT_TRUE(writer.finalize(path.string()));
  std::ifstream in(path, std::ios::binary);
  Bytes file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::filesystem::remove(path);

  auto view = first_sample_entry(file);
  ASSERT_TRUE(view.has_value());
  EXPECT_EQ(view->entry.type, fourcc('e', 'n', 'c', 'v'));
  auto sinf = find(file, view->children, fourcc('s', 'i', 'n', 'f'));
  ASSERT_TRUE(sinf.has_value());
  const auto parts = boxes_in(file, sinf->payload, sinf->end);
  ASSERT_GE(parts.size(), 1u);
  EXPECT_EQ(payload_of(file, parts[0]), (Bytes{'a', 'v', '2', 'e'}));
}

TEST(Mp4Protection, RejectsInvalidRequests) {
  OutOfBandAV2CodecConfigurationBox av2c;
  OutOfBandAV2CodecConfigurationBox::ConfigEntry config;
  config.bytes = {0x02, 0x08, 0x00};
  av2c.config_obus.push_back(config);

  Mp4Writer writer;
  ASSERT_TRUE(writer.add_video_track_outofband(30000, 64, 64, av2c));

  TrackEncryption bad_scheme;
  bad_scheme.scheme_type = fourcc('x', 'x', 'x', 'x');
  EXPECT_FALSE(writer.add_protection(bad_scheme));

  TrackEncryption bad_iv;
  bad_iv.per_sample_iv_size = 4;
  EXPECT_FALSE(writer.add_protection(bad_iv));

  TrackEncryption good;
  EXPECT_FALSE(writer.add_protection(good, /*desc_idx=*/7));

  // A second call must not wrap an already protected entry.
  good.constant_iv.assign(16, 0);
  ASSERT_TRUE(writer.add_protection(good));
  EXPECT_FALSE(writer.add_protection(good));
}

namespace {

using av2_obu::AesBlock;
using av2_obu::ProtectionStrategy;
using av2_obu::SampleEncryption;
using av2_obu::SampleIv;
using av2_obu::Subsample;

// Keys of tests/data/keyspec.json: 0 and 1 use a constant IV, 2 a per-sample 16-byte IV.
ProtectionStrategy keyspec() {
  ProtectionStrategy p;
  const auto err = p.parse_specification(std::string(AV2_TEST_DATA_DIR) + "/keyspec.json");
  EXPECT_FALSE(err.has_value());
  return p;
}

Subsample sub(uint32_t clear, uint32_t prot, uint32_t key_index) {
  Subsample s;
  s.bytes_of_clear_data = clear;
  s.bytes_of_protected_data = prot;
  s.key_index = prot ? key_index : 0;
  return s;
}

SampleEncryption enc_of(std::vector<Subsample> subs, std::vector<SampleIv> ivs = {}) {
  SampleEncryption e;
  e.subsamples = std::move(subs);
  e.ivs = std::move(ivs);
  return e;
}

SampleIv iv_of(uint32_t key_index, uint8_t fill) {
  SampleIv v;
  v.key_index = key_index;
  v.iv.fill(fill);
  return v;
}

struct Written {
  std::string path;
  std::vector<SampleEncryption> samples;
};

// A track whose default key is key 2 (per-sample IV): a single-key sample, a two-key sample, and a
// sample with no protected bytes.
Written write_protected(bool fragmented) {
  const ProtectionStrategy protection = keyspec();
  OutOfBandAV2CodecConfigurationBox av2c;
  OutOfBandAV2CodecConfigurationBox::ConfigEntry config;
  config.bytes = {0x02, 0x08, 0x00};
  av2c.config_obus.push_back(config);

  Written w;
  w.path = (std::filesystem::temp_directory_path() /
            (fragmented ? "av2_mp4_enc_frag.mp4" : "av2_mp4_enc_flat.mp4"))
             .string();
  w.samples = {enc_of({sub(4, 32, 3)}, {iv_of(3, 0x11)}),
               enc_of({sub(2, 16, 1), sub(0, 32, 3)}, {iv_of(3, 0x22)}), enc_of({sub(8, 0, 0)}),
               enc_of({sub(1, 48, 3)}, {iv_of(3, 0x33)})};

  Mp4Writer writer;
  EXPECT_TRUE(writer.add_video_track_outofband(30000, 64, 64, av2c));
  TrackEncryption enc;
  enc.per_sample_iv_size = 16;
  const auto& key = protection.key_at(2);
  enc.kid = key.kid;
  EXPECT_TRUE(writer.add_protection(enc));
  EXPECT_TRUE(writer.set_encryption(protection));
  // The sample entries are registered when fragmentation starts, so protect them first.
  if (fragmented)
    EXPECT_TRUE(writer.enable_fragmentation(1000));
  for (size_t i = 0; i < w.samples.size(); ++i) {
    // sync samples start the fragments: {0, 1, 2} then {3}
    EXPECT_TRUE(writer.add_sample({1, 2, 3, 4}, 1000, i == 0 || i == 3, 0, 1, &w.samples[i]));
  }
  EXPECT_TRUE(writer.finalize(w.path));
  return w;
}

void expect_round_trip(const Written& w) {
  MP4Movie moov = nullptr;
  MP4Track trak = nullptr;
  MP4Media media = nullptr;
  ASSERT_EQ(MP4OpenMovieFile(&moov, w.path.c_str(), MP4OpenMovieNormal), MP4NoErr);
  ASSERT_EQ(MP4GetMovieIndTrack(moov, 1, &trak), MP4NoErr);
  ASSERT_EQ(MP4GetTrackMedia(trak, &media), MP4NoErr);

  const ProtectionStrategy protection = keyspec();
  // Sample 1: key 2 only.
  ISOCencSampleInfo info{};
  ASSERT_EQ(ISOGetSampleEncryption(media, 1, &info), MP4NoErr);
  EXPECT_EQ(info.isProtected, 1u);
  ASSERT_EQ(info.keyCount, 1u);
  EXPECT_EQ(std::memcmp(info.keys[0].KID, protection.key_at(2).kid.data(), 16), 0);
  EXPECT_EQ(info.keys[0].perSampleIVSize, 16u);
  EXPECT_EQ(info.keys[0].IV[0], 0x11);
  ASSERT_EQ(info.subsampleCount, 1u);
  EXPECT_EQ(info.subsamples[0].clearBytes, 4u);
  EXPECT_EQ(info.subsamples[0].protectedBytes, 32u);
  ISOFreeCencSampleInfo(&info);

  // Sample 2: keys 0 (constant IV) and 2, in keyspec order.
  ASSERT_EQ(ISOGetSampleEncryption(media, 2, &info), MP4NoErr);
  ASSERT_EQ(info.keyCount, 2u);
  EXPECT_EQ(std::memcmp(info.keys[0].KID, protection.key_at(0).kid.data(), 16), 0);
  EXPECT_EQ(info.keys[0].perSampleIVSize, 0u);
  EXPECT_EQ(info.keys[0].constantIVSize, 16u);
  EXPECT_EQ(std::memcmp(info.keys[1].KID, protection.key_at(2).kid.data(), 16), 0);
  EXPECT_EQ(info.keys[1].IV[0], 0x22);
  ASSERT_EQ(info.subsampleCount, 2u);
  EXPECT_EQ(info.subsamples[0].keyIndex, 1u);
  EXPECT_EQ(info.subsamples[1].keyIndex, 2u);
  EXPECT_EQ(info.subsamples[1].protectedBytes, 32u);
  ISOFreeCencSampleInfo(&info);

  // Sample 3: no protected bytes.
  ASSERT_EQ(ISOGetSampleEncryption(media, 3, &info), MP4NoErr);
  EXPECT_EQ(info.isProtected, 0u);
  ISOFreeCencSampleInfo(&info);

  // Sample 4: back to the default key.
  ASSERT_EQ(ISOGetSampleEncryption(media, 4, &info), MP4NoErr);
  ASSERT_EQ(info.keyCount, 1u);
  EXPECT_EQ(info.keys[0].IV[0], 0x33);
  EXPECT_EQ(info.subsamples[0].protectedBytes, 48u);
  ISOFreeCencSampleInfo(&info);

  MP4DisposeMovie(moov);
}

}  // namespace

TEST(Mp4Protection, WritesSampleEncryptionIntoFlatFile) {
  const Written w = write_protected(/*fragmented=*/false);
  expect_round_trip(w);
  std::filesystem::remove(w.path);
}

TEST(Mp4Protection, WritesSampleEncryptionIntoFragments) {
  const Written w = write_protected(/*fragmented=*/true);
  expect_round_trip(w);
  std::filesystem::remove(w.path);
}

TEST(Mp4Protection, RejectsAPerSampleIvKeyWithoutAnIv) {
  const ProtectionStrategy protection = keyspec();
  OutOfBandAV2CodecConfigurationBox av2c;
  OutOfBandAV2CodecConfigurationBox::ConfigEntry config;
  config.bytes = {0x02, 0x08, 0x00};
  av2c.config_obus.push_back(config);
  Mp4Writer writer;
  ASSERT_TRUE(writer.add_video_track_outofband(30000, 64, 64, av2c));
  TrackEncryption enc;
  enc.per_sample_iv_size = 16;
  enc.kid = protection.key_at(2).kid;
  ASSERT_TRUE(writer.add_protection(enc));
  ASSERT_TRUE(writer.set_encryption(protection));
  const SampleEncryption missing = enc_of({sub(4, 32, 3)});  // key 2 needs an IV
  ASSERT_TRUE(writer.add_sample({1, 2, 3, 4}, 1000, true, 0, 1, &missing));
  EXPECT_FALSE(writer.flush_chunk());
}
