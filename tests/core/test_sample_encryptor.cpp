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
