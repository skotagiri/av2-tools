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

#include <fstream>
#include <string>

#include <av2_cenc/sample_aux_info.h>

namespace av2_obu {
namespace {

// Key 1 uses a constant IV, key 2 a 16-byte per-sample IV.
const char* kSpec = R"({
  "scheme": "cbcs", "pattern": {"crypt": 1, "skip": 9},
  "keys": [
    {"kid": "00000000000000000000000000000001", "cek": "000102030405060708090a0b0c0d0e0f",
     "constant_iv": "00000000000000000000000000000004"},
    {"kid": "00000000000000000000000000000002", "cek": "101112131415161718191a1b1c1d1e1f",
     "per_sample_iv_size": 16, "iv": "000000000000000000000000000000ff"}
  ],
  "layer_key_association": [
    {"protected": true, "kid": "00000000000000000000000000000001"},
    {"xlayer_id": 0, "mlayer_id": 1, "protected": true, "kid": "00000000000000000000000000000002"}
  ]
})";

ProtectionStrategy load() {
  const std::string path = testing::TempDir() + "sample_aux_info_keyspec.json";
  std::ofstream(path) << kSpec;
  ProtectionStrategy p;
  EXPECT_FALSE(p.parse_specification(path).has_value());
  return p;
}

EncryptionSettings default_settings(const ProtectionStrategy& p, bool protect, size_t key = 0) {
  EncryptionSettings s;
  s.is_protected = protect;
  s.key = protect ? &p.key_at(key) : nullptr;
  return s;
}

// A sample with a clear prefix and one protected run per listed key (1-based).
SampleEncryption sample(std::initializer_list<uint32_t> protected_keys,
                        bool with_iv_for_key2 = false) {
  SampleEncryption s;
  size_t off = 0;
  uint32_t clear = 10;
  for (uint32_t k : protected_keys) {
    s.subsamples.push_back({off, clear, 32, k});
    off += clear + 32;
    clear = 4;
  }
  if (protected_keys.size() == 0)
    s.subsamples.push_back({0, 50, 0, 0});
  if (with_iv_for_key2) {
    AesBlock iv{};
    iv[15] = 7;
    s.ivs.push_back({2, iv});
  }
  return s;
}

TEST(SampleAuxInfo, SingleKeyTrackUsesVersionZeroAndNoGroups) {
  const ProtectionStrategy p = load();
  std::string error;
  const auto plan =
    plan_sample_aux_info(p, default_settings(p, true), {sample({1}), sample({1, 1})}, &error);
  ASSERT_TRUE(plan.has_value()) << error;
  EXPECT_EQ(plan->layout, SaiLayout::kV0);
  EXPECT_EQ(plan->aux_info_type_parameter(), 0u);
  EXPECT_TRUE(plan->groups.empty());
  // constant IV: no IV bytes, subsample_count (2) and 6 bytes per subsample
  EXPECT_EQ(plan->sizes, (std::vector<uint32_t>{2 + 6, 2 + 12}));
  ASSERT_TRUE(plan->entries[0].has_value());
  EXPECT_TRUE(plan->entries[0]->iv.empty());
  EXPECT_EQ(plan->entries[0]->subsamples[0].clear, 10u);
}

TEST(SampleAuxInfo, ClearSampleSwitchesToVersionTwoWithAnUnprotectedGroup) {
  const ProtectionStrategy p = load();
  std::string error;
  const auto plan = plan_sample_aux_info(p, default_settings(p, true),
                                         {sample({1}), sample({}), sample({1})}, &error);
  ASSERT_TRUE(plan.has_value()) << error;
  EXPECT_EQ(plan->layout, SaiLayout::kV2);
  EXPECT_FALSE(plan->entries[1].has_value());
  EXPECT_EQ(plan->sizes[1], 0u);
  ASSERT_EQ(plan->groups.size(), 1u);
  EXPECT_FALSE(plan->groups[0].is_protected);
  EXPECT_EQ(plan->group_of_sample, (std::vector<uint32_t>{0, 1, 0}));
}

TEST(SampleAuxInfo, PerSampleIvIsStoredInTheEntry) {
  const ProtectionStrategy p = load();
  std::string error;
  const auto plan =
    plan_sample_aux_info(p, default_settings(p, true, 1), {sample({2}, true)}, &error);
  ASSERT_TRUE(plan.has_value()) << error;
  EXPECT_EQ(plan->layout, SaiLayout::kV0);
  ASSERT_EQ(plan->entries[0]->iv.size(), 16u);
  EXPECT_EQ(plan->entries[0]->iv[15], 7);
  EXPECT_EQ(plan->sizes[0], 16u + 2 + 6);
}

TEST(SampleAuxInfo, SeveralKeysInOneSampleUseTheMultiKeyLayout) {
  const ProtectionStrategy p = load();
  std::string error;
  const auto plan = plan_sample_aux_info(p, default_settings(p, true),
                                         {sample({1, 2}, true), sample({1}), sample({})}, &error);
  ASSERT_TRUE(plan.has_value()) << error;
  EXPECT_EQ(plan->layout, SaiLayout::kV1Multi);
  EXPECT_EQ(plan->aux_info_type_parameter(), 1u);

  // every sample is mapped to a group, in order of first use
  ASSERT_EQ(plan->groups.size(), 3u);
  EXPECT_TRUE(plan->groups[0].multi_key);
  EXPECT_EQ(plan->groups[0].keys, (std::vector<size_t>{0, 1}));
  EXPECT_FALSE(plan->groups[1].multi_key);
  EXPECT_EQ(plan->groups[1].keys, (std::vector<size_t>{0}));
  EXPECT_FALSE(plan->groups[2].is_protected);
  EXPECT_EQ(plan->group_of_sample, (std::vector<uint32_t>{1, 2, 3}));

  // sample 0: one IV entry for key 2 (position 2), then 2 subsamples of 8 bytes
  ASSERT_EQ(plan->entries[0]->multi_ivs.size(), 1u);
  EXPECT_EQ(plan->entries[0]->multi_ivs[0].key_pos, 2u);
  EXPECT_EQ(plan->entries[0]->subsamples[0].key_pos, 1u);
  EXPECT_EQ(plan->entries[0]->subsamples[1].key_pos, 2u);
  EXPECT_EQ(plan->sizes[0], 2u + (2 + 16) + 4 + 16);
  // sample 1: constant IV key only
  EXPECT_EQ(plan->sizes[1], 2u + 4 + 8);
  // the unprotected sample has no SAI
  EXPECT_FALSE(plan->entries[2].has_value());
  EXPECT_EQ(plan->sizes[2], 0u);
}

TEST(SampleAuxInfo, SamplesThatDifferFromAClearDefaultGetTheirOwnGroup) {
  const ProtectionStrategy p = load();
  std::string error;
  const auto plan = plan_sample_aux_info(p, default_settings(p, false),
                                         {sample({1}), sample({1}), sample({2}, true)}, &error);
  ASSERT_TRUE(plan.has_value()) << error;
  EXPECT_EQ(plan->layout, SaiLayout::kV1Multi);  // the keys use different IV sizes
  ASSERT_EQ(plan->groups.size(), 2u);
  EXPECT_EQ(plan->group_of_sample, (std::vector<uint32_t>{1, 1, 2}));
  EXPECT_TRUE(plan->groups[0].is_protected);
  EXPECT_EQ(plan->groups[1].keys, (std::vector<size_t>{1}));
}

}  // namespace
}  // namespace av2_obu
