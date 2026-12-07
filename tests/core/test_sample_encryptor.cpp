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
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include <av2_cenc/sample_encryptor.h>
#include <av2_obu/core/av2_sequence_header.h>
#include <av2_obu/core/bitstream_writer.h>

namespace av2_obu {
namespace {

AV2SequenceHeader sequence() {
  AV2SequenceHeader sh;
  sh.BitDepth = 10;
  sh.MaxQ = MAXQ_10_BITS;
  sh.NumPlanes = 3;
  sh.seq_level_idx = 31;
  sh.max_frame_width_minus_1 = 63;
  sh.max_frame_height_minus_1 = 63;
  sh.frame_width_bits_minus_1 = 15;
  sh.frame_height_bits_minus_1 = 15;
  sh.inter_config.NumRefFrames = 8;
  sh.inter_config.ActiveNumRefFrames = 7;
  sh.inter_config.OrderHintBits = 7;
  sh.inter_config.seq_enabled_motion_modes.assign(MOTION_MODES, 0);
  sh.segment_config.MaxSegments = 8;
  sh.TLayerDependencyMap[0][0][0] = 1;
  sh.MLayerDependencyMap[0][0] = 1;
  return sh;
}

// A sample of a temporal delimiter and a single-tile CLK frame with `tile_bytes` of tile data.
// `tile_off` receives the offset of the tile data within the sample.
std::vector<uint8_t> key_frame_sample(size_t tile_bytes, size_t* tile_off) {
  BitstreamWriter w;
  w.write_bit(1);        // is_first_tile_group
  w.write_bit(1);        // cur_mfh_id
  w.write_bit(1);        // seq_header_id_in_frame_header
  w.write_bit(1);        // immediate_output_frame
  w.write_bit(0);        // frame_size_override_flag
  w.write_bits(5, 7);    // order_hint
  w.write_bit(0);        // allow_intrabc
  w.write_bit(0);        // disable_cdf_update
  w.write_bit(1);        // uniform_tile_spacing_flag
  w.write_bits(100, 9);  // base_q_idx
  w.write_bit(0);        // segmentation_enabled
  w.write_bit(0);        // using_qmatrix
  w.write_bit(0);        // delta_q_present
  w.write_bits(0, 2);    // deblocking off
  w.write_bit(1);        // tx_mode_select
  w.write_bits(0, 2);    // reduced_tx_set
  w.byte_align();
  const size_t header = w.bytes().size();
  for (size_t i = 0; i < tile_bytes; ++i)
    w.write_bits(static_cast<uint32_t>(i * 3 + 1), 8);
  const std::vector<uint8_t> payload = w.bytes();

  std::vector<uint8_t> sample = {0x01, static_cast<uint8_t>(2 << 2)};  // temporal delimiter
  sample.push_back(static_cast<uint8_t>(1 + payload.size()));
  sample.push_back(static_cast<uint8_t>(4 << 2));  // CLK
  *tile_off = sample.size() + header;
  sample.insert(sample.end(), payload.begin(), payload.end());
  return sample;
}

ProtectionStrategy load(const std::string& json) {
  const std::string path = testing::TempDir() + "sample_encryptor_keyspec.json";
  std::ofstream(path) << json;
  ProtectionStrategy p;
  const auto err = p.parse_specification(path);
  EXPECT_FALSE(err.has_value()) << err.value_or("");
  return p;
}

const char* kKid = "00000000000000000000000000000201";
const char* kCek = "000102030405060708090a0b0c0d0e0f";

std::string keyspec(const std::string& key_fields, const std::string& rules) {
  return std::string(
           "{\"scheme\":\"cbcs\",\"pattern\":{\"crypt\":1,\"skip\":9},\"keys\":[{\"kid\":\"") +
         kKid + "\",\"cek\":\"" + kCek + "\"," + key_fields + "}],\"layer_key_association\":[" +
         rules + "]}";
}

const std::string kProtectAll = std::string("{\"protected\":true,\"kid\":\"") + kKid + "\"}";
const std::string kConstantIv = "\"constant_iv\":\"00000000000000000000000000000004\"";
const std::string kPerSampleIv =
  "\"per_sample_iv_size\":16,\"iv\":\"000000000000000000000000000000ff\"";

TEST(SampleEncryptor, OnlyTheTileDataIsEncryptedAndDecryptsBack) {
  const ProtectionStrategy p = load(keyspec(kConstantIv, kProtectAll));
  SampleEncryptor enc(p, sequence());
  size_t tile_off = 0;
  const std::vector<uint8_t> original = key_frame_sample(40, &tile_off);
  std::vector<uint8_t> sample = original;
  SampleEncryption se;
  std::string error;
  ASSERT_TRUE(enc.encrypt(sample, se, &error)) << error;

  // 1:9 over 40 bytes: the first block changes, the rest stays.
  EXPECT_TRUE(std::equal(original.begin(), original.begin() + tile_off, sample.begin()));
  EXPECT_NE(std::vector<uint8_t>(original.begin() + tile_off, original.begin() + tile_off + 16),
            std::vector<uint8_t>(sample.begin() + tile_off, sample.begin() + tile_off + 16));
  EXPECT_TRUE(
    std::equal(original.begin() + tile_off + 16, original.end(), sample.begin() + tile_off + 16));

  EXPECT_TRUE(se.ivs.empty());  // constant IV
  ASSERT_EQ(se.subsamples.size(), 1u);
  EXPECT_EQ(se.subsamples[0].bytes_of_clear_data, tile_off);
  EXPECT_EQ(se.subsamples[0].bytes_of_protected_data, 40u);
  EXPECT_EQ(se.subsamples[0].key_index, 1u);

  const Key& key = p.key_at(0);
  ASSERT_TRUE(
    cbcs_crypt_sample(key.cek, *key.constant_iv, {1, 9}, se.subsamples, sample, false, &error))
    << error;
  EXPECT_EQ(sample, original);
}

TEST(SampleEncryptor, PerSampleIvsCountUp) {
  const ProtectionStrategy p = load(keyspec(kPerSampleIv, kProtectAll));
  SampleEncryptor enc(p, sequence());
  size_t tile_off = 0;
  std::string error;
  AesBlock previous{};
  for (int i = 0; i < 3; ++i) {
    std::vector<uint8_t> sample = key_frame_sample(32, &tile_off);
    SampleEncryption se;
    ASSERT_TRUE(enc.encrypt(sample, se, &error)) << error;
    ASSERT_EQ(se.ivs.size(), 1u);
    EXPECT_EQ(se.ivs[0].key_index, 1u);
    EXPECT_EQ(se.ivs[0].iv[15], static_cast<uint8_t>(0xFF + i));
    EXPECT_EQ(se.ivs[0].iv[14], i == 0 ? 0 : 1);  // carries into the next byte
    EXPECT_NE(se.ivs[0].iv, previous);
    previous = se.ivs[0].iv;
  }
}

TEST(SampleEncryptor, ClearRulesLeaveTheSampleAlone) {
  const ProtectionStrategy p = load(keyspec(kConstantIv, "{\"protected\":false}"));
  SampleEncryptor enc(p, sequence());
  size_t tile_off = 0;
  const std::vector<uint8_t> original = key_frame_sample(40, &tile_off);
  std::vector<uint8_t> sample = original;
  SampleEncryption se;
  std::string error;
  ASSERT_TRUE(enc.encrypt(sample, se, &error)) << error;
  EXPECT_EQ(sample, original);
  for (const Subsample& s : se.subsamples)
    EXPECT_EQ(s.bytes_of_protected_data, 0u);
}

// Two keys, three associations: 0 -> K1, 1 -> K2, 2 -> clear. `rotation` is the key_rotation array.
std::string rotation_keyspec(const std::string& rotation) {
  const std::string kid2 = "00000000000000000000000000000202";
  auto assoc = [](int id, const std::string& rule) {
    return "{\"id\":" + std::to_string(id) + ",\"rules\":[" + rule + "]}";
  };
  return std::string("{\"scheme\":\"cbcs\",\"keys\":[{\"kid\":\"") + kKid + "\",\"cek\":\"" + kCek +
         "\"," + kConstantIv + "},{\"kid\":\"" + kid2 +
         "\",\"cek\":\"101112131415161718191a1b1c1d1e1f\"," + kConstantIv +
         "}],\"layer_key_associations\":[" + assoc(0, kProtectAll) + "," +
         assoc(1, "{\"protected\":true,\"kid\":\"" + kid2 + "\"}") + "," +
         assoc(2, "{\"protected\":false}") + "],\"key_rotation\":" + rotation + "}";
}

std::optional<std::string> parse_error(const std::string& json) {
  const std::string path = testing::TempDir() + "sample_encryptor_rotation.json";
  std::ofstream(path) << json;
  ProtectionStrategy p;
  return p.parse_specification(path);
}

std::string range(const std::string& from, const std::string& to, int id) {
  return "{\"samples\":{\"from\":" + from + (to.empty() ? "" : ",\"to\":" + to) +
         "},\"layer_key_association_id\":" + std::to_string(id) + "}";
}

TEST(SampleEncryptor, KeyRotationFollowsTheSampleIndex) {
  const ProtectionStrategy p = load(rotation_keyspec(
    "[" + range("0", "0", 0) + "," + range("1", "1", 1) + "," + range("2", "", 2) + "]"));
  SampleEncryptor enc(p, sequence());
  size_t tile_off = 0;
  const std::vector<uint8_t> original = key_frame_sample(40, &tile_off);
  std::vector<std::vector<uint8_t>> out;
  std::vector<uint32_t> keys;
  for (int i = 0; i < 3; ++i) {
    std::vector<uint8_t> sample = original;
    SampleEncryption se;
    std::string error;
    ASSERT_TRUE(enc.encrypt(sample, se, &error)) << error;
    keys.push_back(se.subsamples.empty() ? 0 : se.subsamples[0].key_index);
    out.push_back(sample);
  }
  EXPECT_NE(out[0], original);
  EXPECT_NE(out[1], original);
  EXPECT_NE(out[0], out[1]);  // different keys, same plaintext
  EXPECT_EQ(out[2], original);
  EXPECT_EQ(keys[0], 1u);
  EXPECT_EQ(keys[1], 2u);
  EXPECT_EQ(keys[2], 0u);
}

TEST(SampleEncryptor, OneAssociationNeedsNoRotationBlockButSeveralDo) {
  const std::string one = "{\"scheme\":\"cbcs\",\"keys\":[{\"kid\":\"" + std::string(kKid) +
                          "\",\"cek\":\"" + kCek + "\"," + kConstantIv +
                          "}],\"layer_key_associations\":[{\"id\":5,\"rules\":[" + kProtectAll +
                          "]}]}";
  EXPECT_FALSE(parse_error(one).has_value());

  const std::string two_no_rotation = rotation_keyspec("[]");
  const auto err = parse_error(two_no_rotation);
  ASSERT_TRUE(err.has_value());  // an empty block is not a rotation
  EXPECT_NE(err->find("non-empty"), std::string::npos) << *err;
}

TEST(SampleEncryptor, RotationBlockIsValidated) {
  auto bad = [](const std::string& rotation, const char* what) {
    const auto err = parse_error(rotation_keyspec(rotation));
    ASSERT_TRUE(err.has_value()) << what;
    EXPECT_NE(err->find(what), std::string::npos) << *err;
  };
  bad("[" + range("1", "", 0) + "]", "contiguous");                               // not from 0
  bad("[" + range("0", "4", 0) + "," + range("6", "", 1) + "]", "contiguous");    // gap
  bad("[" + range("0", "4", 0) + "," + range("4", "", 1) + "]", "contiguous");    // overlap
  bad("[" + range("0", "", 0) + "," + range("5", "", 1) + "]", "only the last");  // open middle
  bad("[" + range("5", "2", 0) + "]", "below samples.from");
  bad("[" + range("0", "", 7) + "]", "unknown layer_key_association_id");
  const std::string dup = "{\"scheme\":\"cbcs\",\"keys\":[{\"kid\":\"" + std::string(kKid) +
                          "\",\"cek\":\"" + kCek + "\"," + kConstantIv +
                          "}],\"layer_key_associations\":[{\"id\":0,\"rules\":[" + kProtectAll +
                          "]},{\"id\":0,\"rules\":[" + kProtectAll + "]}]}";
  const auto err = parse_error(dup);
  ASSERT_TRUE(err.has_value());
  EXPECT_NE(err->find("duplicate association id"), std::string::npos) << *err;
}

TEST(SampleEncryptor, LegacyAndNewFormsAreExclusive) {
  const std::string both =
    "{\"scheme\":\"cbcs\",\"keys\":[{\"kid\":\"" + std::string(kKid) + "\",\"cek\":\"" + kCek +
    "\"," + kConstantIv + "}],\"layer_key_association\":[" + kProtectAll +
    "],\"layer_key_associations\":[{\"id\":0,\"rules\":[" + kProtectAll + "]}]}";
  EXPECT_TRUE(parse_error(both).has_value());
  const std::string legacy_rotation = keyspec(kConstantIv, kProtectAll);
  EXPECT_FALSE(parse_error(legacy_rotation).has_value());
}

TEST(SampleEncryptor, SamplePastTheLastBoundedRangeFails) {
  const ProtectionStrategy p = load(rotation_keyspec("[" + range("0", "0", 0) + "]"));
  SampleEncryptor enc(p, sequence());
  size_t tile_off = 0;
  std::string error;
  for (int i = 0; i < 2; ++i) {
    std::vector<uint8_t> sample = key_frame_sample(40, &tile_off);
    SampleEncryption se;
    const bool ok = enc.encrypt(sample, se, &error);
    EXPECT_EQ(ok, i == 0);
  }
  EXPECT_NE(error.find("no key_rotation range covers sample 1"), std::string::npos) << error;
}

TEST(SampleEncryptor, FailsWhenNoRuleMatchesTheLayer) {
  const ProtectionStrategy p = load(keyspec(
    kConstantIv, std::string("{\"xlayer_id\":3,\"protected\":true,\"kid\":\"") + kKid + "\"}"));
  SampleEncryptor enc(p, sequence());
  size_t tile_off = 0;
  std::vector<uint8_t> sample = key_frame_sample(40, &tile_off);
  SampleEncryption se;
  std::string error;
  EXPECT_FALSE(enc.encrypt(sample, se, &error));
  EXPECT_NE(error.find("no keyspec rule"), std::string::npos) << error;
}

}  // namespace
}  // namespace av2_obu
