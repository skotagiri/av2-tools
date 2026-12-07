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

// A sample of 20 clear bytes, a run of key 1, 6 clear bytes, a run of key 2 and 3 clear bytes,
// encrypted, with the decryption info the container reader would produce for it.
struct Fixture {
  std::vector<uint8_t> clear;
  std::vector<uint8_t> encrypted;
  SampleDecryptionInfo info;
};

Fixture multi_key_fixture(const ProtectionStrategy& p) {
  Fixture f;
  f.clear = pattern_bytes(20 + 48 + 6 + 64 + 3);
  f.encrypted = f.clear;
  std::vector<Subsample> subs = {{0, 20, 48, 1}, {68, 6, 64, 2}, {138, 3, 0, 0}};
  AesBlock iv2{};
  iv2[15] = 9;

  std::vector<KeyIv> keys(2);
  keys[0] = {p.key_at(0).cek, *p.key_at(0).constant_iv};
  keys[1] = {p.key_at(1).cek, iv2};
  EXPECT_TRUE(cbcs_crypt_sample(keys, {1, 9}, subs, f.encrypted, true));

  f.info.protection.is_protected = true;
  f.info.protection.pattern = {1, 9};
  f.info.protection.keys = {key_info(p.key_at(0)), key_info(p.key_at(1))};
  f.info.ivs = {std::nullopt, iv2};
  f.info.subsamples = subs;
  return f;
}

TEST(SampleDecryptor, MultiKeySampleRoundTrips) {
  const ProtectionStrategy p = load();
  const Fixture f = multi_key_fixture(p);
  ASSERT_NE(f.encrypted, f.clear);

  std::vector<uint8_t> sample = f.encrypted;
  std::string error;
  ASSERT_TRUE(decrypt_sample(p, f.info, sample, &error)) << error;
  EXPECT_EQ(sample, f.clear);
}

TEST(SampleDecryptor, SingleKeyWithClearBytesRoundTrips) {
  const ProtectionStrategy p = load();
  std::vector<uint8_t> clear = pattern_bytes(10 + 40 + 7);
  std::vector<uint8_t> sample = clear;
  std::vector<Subsample> subs = {{0, 10, 40, 1}, {50, 7, 0, 0}};
  ASSERT_TRUE(
    cbcs_crypt_sample(p.key_at(0).cek, *p.key_at(0).constant_iv, {1, 9}, subs, sample, true));

  SampleDecryptionInfo info;
  info.protection.is_protected = true;
  info.protection.keys.push_back(key_info(p.key_at(0)));
  info.ivs.resize(1);
  info.subsamples = subs;
  std::string error;
  ASSERT_TRUE(decrypt_sample(p, info, sample, &error)) << error;
  EXPECT_EQ(sample, clear);
}

TEST(SampleDecryptor, WholeSampleIsProtectedWithoutASubsampleTable) {
  const ProtectionStrategy p = load();
  AesBlock iv{};
  iv[0] = 0xAB;
  const std::vector<uint8_t> clear = pattern_bytes(70);
  std::vector<uint8_t> sample = clear;
  ASSERT_TRUE(cbcs_crypt_range(p.key_at(1).cek, iv, {1, 9}, sample.data(), sample.size(), true));

  SampleDecryptionInfo info;
  info.protection.is_protected = true;
  info.protection.keys.push_back(key_info(p.key_at(1)));
  info.ivs = {iv};
  std::string error;
  ASSERT_TRUE(decrypt_sample(p, info, sample, &error)) << error;
  EXPECT_EQ(sample, clear);
}

TEST(SampleDecryptor, UnprotectedSamplesPassThrough) {
  const ProtectionStrategy p = load();
  const SampleDecryptionInfo info;  // is_protected is false
  std::vector<uint8_t> sample = pattern_bytes(30);
  const auto before = sample;
  std::string error;
  ASSERT_TRUE(decrypt_sample(p, info, sample, &error)) << error;
  EXPECT_EQ(sample, before);
}

TEST(SampleDecryptor, RejectsBrokenInput) {
  const ProtectionStrategy p = load();
  const Fixture f = multi_key_fixture(p);
  std::string error;

  std::vector<uint8_t> truncated(f.encrypted.begin(), f.encrypted.end() - 2);
  EXPECT_FALSE(decrypt_sample(p, f.info, truncated, &error));
  EXPECT_NE(error.find("does not cover"), std::string::npos) << error;

  // a subsample that refers to a key outside the list
  SampleDecryptionInfo bad_index = f.info;
  bad_index.subsamples[1].key_index = 3;
  std::vector<uint8_t> sample = f.encrypted;
  EXPECT_FALSE(decrypt_sample(p, bad_index, sample, &error));
  EXPECT_NE(error.find("outside the key list"), std::string::npos) << error;

  // a per-sample IV key without an IV
  SampleDecryptionInfo no_iv = f.info;
  no_iv.ivs[1].reset();
  sample = f.encrypted;
  EXPECT_FALSE(decrypt_sample(p, no_iv, sample, &error));
  EXPECT_NE(error.find("no IV"), std::string::npos) << error;

  // a keyspec that lacks the KID of key 2
  const ProtectionStrategy only_first = load(R"({
    "scheme": "cbcs",
    "keys": [{"kid": "00000000000000000000000000000001",
              "cek": "000102030405060708090a0b0c0d0e0f",
              "constant_iv": "00000000000000000000000000000004"}],
    "layer_key_association": [{"protected": true, "kid": "00000000000000000000000000000001"}]
  })");
  sample = f.encrypted;
  EXPECT_FALSE(decrypt_sample(only_first, f.info, sample, &error));
  EXPECT_NE(error.find("no key"), std::string::npos) << error;
}

}  // namespace
}  // namespace av2_obu
