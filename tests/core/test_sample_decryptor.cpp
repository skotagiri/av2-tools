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

#include <av2_cenc/sample_decryptor.h>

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
    {"protected": true, "kid": "00000000000000000000000000000001"}
  ]
})";

ProtectionStrategy load(const std::string& spec = kSpec) {
  const std::string path = testing::TempDir() + "sample_decryptor_keyspec.json";
  std::ofstream(path) << spec;
  ProtectionStrategy p;
  EXPECT_FALSE(p.parse_specification(path).has_value());
  return p;
}

SampleKeyInfo key_info(const Key& k) {
  SampleKeyInfo i;
  i.kid = k.kid;
  i.per_sample_iv_size = k.per_sample_iv_size;
  i.constant_iv = k.constant_iv;
  return i;
}

std::vector<uint8_t> pattern_bytes(size_t n) {
  std::vector<uint8_t> v(n);
  for (size_t i = 0; i < n; ++i)
    v[i] = static_cast<uint8_t>(i * 5 + 3);
  return v;
}

// Encrypts a sample of 20 clear bytes, a run of key 1, 6 clear bytes, a run of key 2 and 3 clear
// bytes, and returns the SAI planned for it.
struct Fixture {
  std::vector<uint8_t> clear;
  std::vector<uint8_t> encrypted;
  SaiPlan plan;
  SampleProtection protection;
};

Fixture multi_key_fixture(const ProtectionStrategy& p) {
  Fixture f;
  f.clear = pattern_bytes(20 + 48 + 6 + 64 + 3);
  f.encrypted = f.clear;
  SampleEncryption se;
  se.subsamples = {{0, 20, 48, 1}, {68, 6, 64, 2}, {138, 3, 0, 0}};
  AesBlock iv2{};
  iv2[15] = 9;
  se.ivs.push_back({2, iv2});

  std::vector<KeyIv> keys(2);
  keys[0] = {p.key_at(0).cek, *p.key_at(0).constant_iv};
  keys[1] = {p.key_at(1).cek, iv2};
  EXPECT_TRUE(cbcs_crypt_sample(keys, {1, 9}, se.subsamples, f.encrypted, true));

  EncryptionSettings def;
  def.is_protected = true;
  def.key = &p.key_at(0);
  auto plan = plan_sample_aux_info(p, def, {se});
  EXPECT_TRUE(plan.has_value());
  f.plan = *plan;
  f.protection.is_protected = true;
  f.protection.pattern = {1, 9};
  for (size_t k : f.plan.groups.at(0).keys)
    f.protection.keys.push_back(key_info(p.key_at(k)));
  return f;
}

TEST(SampleDecryptor, MultiKeySampleRoundTrips) {
  const ProtectionStrategy p = load();
  const Fixture f = multi_key_fixture(p);
  ASSERT_EQ(f.plan.layout, SaiLayout::kV1Multi);
  ASSERT_NE(f.encrypted, f.clear);

  const std::vector<uint8_t> sai = serialize_sai_entry(*f.plan.entries[0], f.plan.layout);
  EXPECT_EQ(sai.size(), f.plan.sizes[0]);
  std::string error;
  const auto info = parse_sai_entry(sai, f.plan.aux_info_type_parameter(), f.protection, &error);
  ASSERT_TRUE(info.has_value()) << error;
  ASSERT_EQ(info->subsamples.size(), 3u);
  EXPECT_EQ(info->subsamples[1].key_index, 2u);
  ASSERT_TRUE(info->ivs[1].has_value());
  EXPECT_EQ((*info->ivs[1])[15], 9);

  std::vector<uint8_t> sample = f.encrypted;
  ASSERT_TRUE(decrypt_sample(p, *info, sample, &error)) << error;
  EXPECT_EQ(sample, f.clear);
}

TEST(SampleDecryptor, SingleKeyLayoutsRoundTrip) {
  const ProtectionStrategy p = load();
  // One key-1 run with clear bytes around it, as version 0 SAI with a constant IV.
  std::vector<uint8_t> clear = pattern_bytes(10 + 40 + 7);
  std::vector<uint8_t> sample = clear;
  SampleEncryption se;
  se.subsamples = {{0, 10, 40, 1}, {50, 7, 0, 0}};
  ASSERT_TRUE(cbcs_crypt_sample(p.key_at(0).cek, *p.key_at(0).constant_iv, {1, 9}, se.subsamples,
                                sample, true));
  EncryptionSettings def;
  def.is_protected = true;
  def.key = &p.key_at(0);
  const auto plan = plan_sample_aux_info(p, def, {se});
  ASSERT_TRUE(plan.has_value());
  ASSERT_EQ(plan->layout, SaiLayout::kV0);

  SampleProtection prot;
  prot.is_protected = true;
  prot.keys.push_back(key_info(p.key_at(0)));
  std::string error;
  const auto info =
    parse_sai_entry(serialize_sai_entry(*plan->entries[0], plan->layout), 0, prot, &error);
  ASSERT_TRUE(info.has_value()) << error;
  ASSERT_TRUE(decrypt_sample(p, *info, sample, &error)) << error;
  EXPECT_EQ(sample, clear);
}

TEST(SampleDecryptor, WholeSampleIsProtectedWithoutASubsampleTable) {
  const ProtectionStrategy p = load();
  AesBlock iv{};
  iv[0] = 0xAB;
  const std::vector<uint8_t> clear = pattern_bytes(70);
  std::vector<uint8_t> sample = clear;
  ASSERT_TRUE(cbcs_crypt_range(p.key_at(1).cek, iv, {1, 9}, sample.data(), sample.size(), true));

  SampleProtection prot;
  prot.is_protected = true;
  prot.keys.push_back(key_info(p.key_at(1)));
  const std::vector<uint8_t> sai(iv.begin(), iv.end());  // only the IV
  std::string error;
  const auto info = parse_sai_entry(sai, 0, prot, &error);
  ASSERT_TRUE(info.has_value()) << error;
  EXPECT_TRUE(info->subsamples.empty());
  ASSERT_TRUE(decrypt_sample(p, *info, sample, &error)) << error;
  EXPECT_EQ(sample, clear);
}

TEST(SampleDecryptor, UnprotectedSamplesPassThrough) {
  const ProtectionStrategy p = load();
  SampleProtection prot;  // is_protected is false
  std::string error;
  const auto info = parse_sai_entry({}, 0, prot, &error);
  ASSERT_TRUE(info.has_value()) << error;
  std::vector<uint8_t> sample = pattern_bytes(30);
  const auto before = sample;
  ASSERT_TRUE(decrypt_sample(p, *info, sample, &error)) << error;
  EXPECT_EQ(sample, before);
}

TEST(SampleDecryptor, RejectsBrokenInput) {
  const ProtectionStrategy p = load();
  const Fixture f = multi_key_fixture(p);
  std::string error;

  std::vector<uint8_t> sai = serialize_sai_entry(*f.plan.entries[0], f.plan.layout);
  std::vector<uint8_t> shorter(sai.begin(), sai.end() - 1);
  EXPECT_FALSE(parse_sai_entry(shorter, 1, f.protection, &error).has_value());
  std::vector<uint8_t> longer = sai;
  longer.push_back(0);
  EXPECT_FALSE(parse_sai_entry(longer, 1, f.protection, &error).has_value());
  EXPECT_FALSE(parse_sai_entry(sai, 2, f.protection, &error).has_value());

  const auto info = parse_sai_entry(sai, 1, f.protection, &error);
  ASSERT_TRUE(info.has_value()) << error;
  std::vector<uint8_t> truncated(f.encrypted.begin(), f.encrypted.end() - 2);
  EXPECT_FALSE(decrypt_sample(p, *info, truncated, &error));
  EXPECT_NE(error.find("does not cover"), std::string::npos) << error;

  // a keyspec that lacks the KID of key 2
  const ProtectionStrategy only_first = load(R"({
    "scheme": "cbcs",
    "keys": [{"kid": "00000000000000000000000000000001",
              "cek": "000102030405060708090a0b0c0d0e0f",
              "constant_iv": "00000000000000000000000000000004"}],
    "layer_key_association": [{"protected": true, "kid": "00000000000000000000000000000001"}]
  })");
  std::vector<uint8_t> sample = f.encrypted;
  EXPECT_FALSE(decrypt_sample(only_first, *info, sample, &error));
  EXPECT_NE(error.find("no key"), std::string::npos) << error;
}

}  // namespace
}  // namespace av2_obu
