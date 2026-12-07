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
#include <string>
#include <vector>

#include <av2_cenc/cbcs_cipher.h>

namespace av2_obu {
namespace {

std::vector<uint8_t> hex(const std::string& s) {
  std::vector<uint8_t> out;
  for (size_t i = 0; i + 1 < s.size(); i += 2)
    out.push_back(static_cast<uint8_t>(std::stoul(s.substr(i, 2), nullptr, 16)));
  return out;
}

AesBlock block(const std::string& s) {
  AesBlock b;
  const auto v = hex(s);
  std::copy(v.begin(), v.end(), b.begin());
  return b;
}

// NIST SP 800-38A F.2.1, CBC-AES128.Encrypt
const AesBlock kKey = block("2b7e151628aed2a6abf7158809cf4f3c");
const AesBlock kIv = block("000102030405060708090a0b0c0d0e0f");
const char* kPlain[4] = {"6bc1bee22e409f96e93d7e117393172a", "ae2d8a571e03ac9c9eb76fac45af8e51",
                         "30c81c46a35ce411e5fbc1191a0a52ef", "f69f2445df4f9b17ad2b417be66c3710"};
const char* kCipher[4] = {"7649abac8119b246cee98e9b12e9197d", "5086cb9b507219ee95db113a917678b2",
                          "73bed6b8e3c1743b7116e69e22229516", "3ff1caa1681fac09120eca307586e1a7"};

std::vector<uint8_t> concat(std::initializer_list<std::string> parts) {
  std::vector<uint8_t> out;
  for (const auto& p : parts) {
    const auto v = hex(p);
    out.insert(out.end(), v.begin(), v.end());
  }
  return out;
}

TEST(CbcsCipher, FullPatternMatchesTheNistCbcVector) {
  auto data = concat({kPlain[0], kPlain[1], kPlain[2], kPlain[3]});
  ASSERT_TRUE(cbcs_crypt_range(kKey, kIv, {10, 0}, data.data(), data.size(), true));
  EXPECT_EQ(data, concat({kCipher[0], kCipher[1], kCipher[2], kCipher[3]}));
  ASSERT_TRUE(cbcs_crypt_range(kKey, kIv, {10, 0}, data.data(), data.size(), false));
  EXPECT_EQ(data, concat({kPlain[0], kPlain[1], kPlain[2], kPlain[3]}));
}

TEST(CbcsCipher, OneNineEncryptsOnlyTheFirstBlockOfAShortRange) {
  auto data = concat({kPlain[0], kPlain[1], kPlain[2], kPlain[3]});
  ASSERT_TRUE(cbcs_crypt_range(kKey, kIv, {1, 9}, data.data(), data.size(), true));
  EXPECT_EQ(data, concat({kCipher[0], kPlain[1], kPlain[2], kPlain[3]}));
}

TEST(CbcsCipher, ChainContinuesAcrossSkippedBlocks) {
  auto patterned = concat({kPlain[0], kPlain[1], kPlain[2], kPlain[3]});
  ASSERT_TRUE(cbcs_crypt_range(kKey, kIv, {1, 1}, patterned.data(), patterned.size(), true));
  // Blocks 0 and 2 are encrypted, as if P0 || P2 were one CBC message.
  auto joined = concat({kPlain[0], kPlain[2]});
  ASSERT_TRUE(cbcs_crypt_range(kKey, kIv, {10, 0}, joined.data(), joined.size(), true));
  std::vector<uint8_t> expected(patterned.size());
  const auto p1 = hex(kPlain[1]);
  const auto p3 = hex(kPlain[3]);
  std::copy(joined.begin(), joined.begin() + 16, expected.begin());
  std::copy(p1.begin(), p1.end(), expected.begin() + 16);
  std::copy(joined.begin() + 16, joined.end(), expected.begin() + 32);
  std::copy(p3.begin(), p3.end(), expected.begin() + 48);
  EXPECT_EQ(patterned, expected);
}

TEST(CbcsCipher, PartialTrailingBlockStaysClear) {
  auto data = concat({kPlain[0], kPlain[1], "0102030405060708"});
  ASSERT_TRUE(cbcs_crypt_range(kKey, kIv, {10, 0}, data.data(), data.size(), true));
  EXPECT_EQ(data, concat({kCipher[0], kCipher[1], "0102030405060708"}));
  std::vector<uint8_t> tiny = {1, 2, 3};  // shorter than a block: untouched
  ASSERT_TRUE(cbcs_crypt_range(kKey, kIv, {1, 9}, tiny.data(), tiny.size(), true));
  EXPECT_EQ(tiny, (std::vector<uint8_t>{1, 2, 3}));
}

TEST(CbcsCipher, FiveFiveRoundTripsAnUnalignedRange) {
  std::vector<uint8_t> original(203);
  for (size_t i = 0; i < original.size(); ++i)
    original[i] = static_cast<uint8_t>(i * 7 + 1);
  auto data = original;
  ASSERT_TRUE(cbcs_crypt_range(kKey, kIv, {5, 5}, data.data(), data.size(), true));
  EXPECT_NE(data, original);
  // blocks 5..9 are skipped, and so is the 11-byte tail
  EXPECT_TRUE(std::equal(original.begin() + 80, original.begin() + 160, data.begin() + 80));
  EXPECT_TRUE(std::equal(original.end() - 11, original.end(), data.end() - 11));
  ASSERT_TRUE(cbcs_crypt_range(kKey, kIv, {5, 5}, data.data(), data.size(), false));
  EXPECT_EQ(data, original);
}

TEST(CbcsCipher, EverySubsampleRestartsAtTheIv) {
  auto sample = concat({"aabbcc", kPlain[0], kPlain[1], "ddee", kPlain[0], kPlain[1]});
  const std::vector<Subsample> subs = {{0, 3, 32, 1}, {35, 2, 32, 1}};
  std::string error;
  ASSERT_TRUE(cbcs_crypt_sample(kKey, kIv, {10, 0}, subs, sample, true, &error)) << error;
  EXPECT_EQ(sample, concat({"aabbcc", kCipher[0], kCipher[1], "ddee", kCipher[0], kCipher[1]}));
  ASSERT_TRUE(cbcs_crypt_sample(kKey, kIv, {10, 0}, subs, sample, false, &error)) << error;
  EXPECT_EQ(sample, concat({"aabbcc", kPlain[0], kPlain[1], "ddee", kPlain[0], kPlain[1]}));
}

TEST(CbcsCipher, RejectsBadInput) {
  std::vector<uint8_t> data(32);
  EXPECT_FALSE(cbcs_crypt_range(kKey, kIv, {0, 9}, data.data(), data.size(), true));
  std::string error;
  EXPECT_FALSE(cbcs_crypt_sample(kKey, kIv, {1, 9}, {{0, 4, 40, 1}}, data, true, &error));
  EXPECT_NE(error.find("past the end"), std::string::npos) << error;
}

}  // namespace
}  // namespace av2_obu
