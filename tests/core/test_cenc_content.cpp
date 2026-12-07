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

// Mux/demux of real streams with cbcs keyspecs. The streams come from the directory in
// AV2_CONTENT_DIR; a test is skipped when its stream is missing.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <unistd.h>
#include <optional>
#include <string>
#include <vector>

#include <av2_cenc/cbcs_cipher.h>
#include <av2_cenc/protection.h>
#include <av2_cenc/sample_spans.h>
#include <av2_demux/av2_demuxer.h>
#include <av2_obu/core/obu_parser.h>
#include <av2_obu/obus/sequence_header_obu.h>

#include "av2_muxer.h"
#include "mux_strategy.h"

using namespace av2_obu;

namespace {

namespace fs = std::filesystem;

constexpr const char* kKid[3] = {"00000000000000000000000000000201",
                                 "00000000000000000000000000000202",
                                 "00000000000000000000000000000203"};
constexpr const char* kCek[3] = {"00000000000000000000000000000300",
                                 "00000000000000000000000000000302",
                                 "00000000000000000000000000000303"};
constexpr const char* kIv = "000102030405060708090a0b0c0d0e0f";

AesBlock hex16(const char* s) {
  AesBlock b{};
  for (size_t i = 0; i < 16; ++i)
    b[i] = static_cast<uint8_t>(std::stoi(std::string(s + 2 * i, 2), nullptr, 16));
  return b;
}

std::string key_json(int i) {
  return std::string("{\"kid\":\"") + kKid[i] + "\",\"cek\":\"" + kCek[i] +
         "\",\"constant_iv\":\"" + kIv + "\"}";
}

std::string rule_json(std::optional<int> xlayer, std::optional<int> key) {
  std::string r = "{";
  if (xlayer)
    r += "\"xlayer_id\":" + std::to_string(*xlayer) + ",";
  r += key ? std::string("\"protected\":true,\"kid\":\"") + kKid[*key] + "\"}"
           : std::string("\"protected\":false}");
  return r;
}

// What a keyspec does to each xlayer: the 0-based key, or none for clear.
struct Scenario {
  std::string name;
  std::string json;
  std::function<std::optional<int>(uint32_t xlayer)> key_of;
  std::vector<int> keys_needed;  // keys a demuxer must have
};

Scenario make_scenario(const std::string& name, std::optional<int> catch_all,
                       std::vector<std::pair<int, std::optional<int>>> per_xlayer) {
  std::string json = "{\"scheme\":\"cbcs\",\"pattern\":{\"crypt\":1,\"skip\":9},\"keys\":[" +
                     key_json(0) + "," + key_json(1) + "," + key_json(2) +
                     "],\"layer_key_association\":[" + rule_json(std::nullopt, catch_all);
  for (const auto& [x, k] : per_xlayer)
    json += "," + rule_json(x, k);
  json += "]}";
  Scenario s;
  s.name = name;
  s.json = json;
  s.key_of = [catch_all, per_xlayer](uint32_t x) {
    for (const auto& [lx, k] : per_xlayer) {
      if (static_cast<uint32_t>(lx) == x)
        return k;
    }
    return catch_all;
  };
  return s;
}

std::string content_path(const std::string& file) {
  const char* dir = std::getenv("AV2_CONTENT_DIR");
  if (!dir)
    return {};
  const fs::path p = fs::path(dir) / file;
  return fs::exists(p) ? p.string() : std::string();
}

std::vector<uint8_t> read_file(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
}

uint32_t be32(const std::vector<uint8_t>& b, size_t at) {
  return (uint32_t(b[at]) << 24) | (uint32_t(b[at + 1]) << 16) | (uint32_t(b[at + 2]) << 8) |
         b[at + 3];
}

// Payload of the only top-level 'mdat' of a non-fragmented file.
std::vector<uint8_t> mdat_payload(const std::vector<uint8_t>& mp4) {
  std::vector<uint8_t> out;
  size_t at = 0;
  int count = 0;
  while (at + 8 <= mp4.size()) {
    uint64_t size = be32(mp4, at);
    size_t header = 8;
    if (size == 1) {
      size = (uint64_t(be32(mp4, at + 8)) << 32) | be32(mp4, at + 12);
      header = 16;
    }
    if (size < header || at + size > mp4.size())
      return {};
    if (be32(mp4, at + 4) == 0x6d646174) {  // 'mdat'
      out.assign(mp4.begin() + at + header, mp4.begin() + at + size);
      ++count;
    }
    at += size;
  }
  return count == 1 ? out : std::vector<uint8_t>();
}

class CencContent : public ::testing::Test {
protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() / ("av2_cenc_content_" + std::to_string(::getpid()));
    fs::create_directories(dir_);
  }
  void TearDown() override { fs::remove_all(dir_); }

  std::string tmp(const std::string& name) const { return (dir_ / name).string(); }

  std::optional<ProtectionStrategy> keyspec(const Scenario& s) {
    const std::string path = tmp(s.name + ".json");
    std::ofstream(path) << s.json;
    return load_keyspec(path);
  }

  bool mux(const std::string& in_obu, std::optional<ProtectionStrategy> ks, bool inband,
           bool fragmented, const std::string& out_mp4) {
    OBUParser parser;
    if (!parser.parse_file(in_obu))
      return false;
    UserOptions opts;
    opts.frame_rate = 30.0;
    opts.inband_config = inband;
    opts.fragmented = fragmented;
    opts.keyspec = std::move(ks);
    MuxStrategy strategy = determine_strategy(parser.get_statistics(), opts);
    Av2Muxer muxer(in_obu, strategy);
    return muxer.package(parser, out_mp4);
  }

  bool demux(const std::string& mp4, const ProtectionStrategy* keys, const std::string& out) {
    Av2Demuxer d;
    d.set_keys(keys);
    return d.demux(mp4, out);
  }

  // Muxes `stream` clear and with `s`, and checks the cases that apply to every scenario.
  void validate(const std::string& file, const Scenario& s, bool inband, bool fragmented,
                bool per_obu_check) {
    const std::string in_obu = content_path(file);
    if (in_obu.empty())
      GTEST_SKIP() << file << " not found (set AV2_CONTENT_DIR)";
    const std::string tag = s.name + (inband ? "_ib" : "_oob") + (fragmented ? "_frag" : "");
    auto ks = keyspec(s);
    ASSERT_TRUE(ks.has_value());

    const std::string clear_mp4 = tmp(tag + "_clear.mp4");
    const std::string enc_mp4 = tmp(tag + "_enc.mp4");
    ASSERT_TRUE(mux(in_obu, std::nullopt, inband, fragmented, clear_mp4));
    ASSERT_TRUE(mux(in_obu, ks, inband, fragmented, enc_mp4)) << "encrypting mux failed";

    const std::string clear_out = tmp(tag + "_clear.obu");
    const std::string dec_out = tmp(tag + "_dec.obu");
    ASSERT_TRUE(demux(clear_mp4, nullptr, clear_out));
    ASSERT_TRUE(demux(enc_mp4, &*ks, dec_out)) << "decrypting demux failed";
    EXPECT_EQ(read_file(clear_out), read_file(dec_out)) << "round trip differs";

    EXPECT_FALSE(demux(enc_mp4, nullptr, tmp(tag + "_nokeys.obu"))) << "demux without keys";

    if (per_obu_check)
      check_per_obu(in_obu, s, read_file(clear_mp4), read_file(enc_mp4));
  }

  // Compares the mdat of the clear and encrypted in-band files OBU by OBU: only the tile data of
  // protected layers may differ, and the first range of each such OBU must be the cbcs
  // encryption of the clear bytes under the key the scenario assigns to its layer.
  void check_per_obu(const std::string& in_obu, const Scenario& s,
                     const std::vector<uint8_t>& clear_mp4, const std::vector<uint8_t>& enc_mp4) {
    const auto clear = mdat_payload(clear_mp4);
    const auto enc = mdat_payload(enc_mp4);
    ASSERT_FALSE(clear.empty());
    ASSERT_EQ(clear.size(), enc.size());

    OBUParser parser;
    ASSERT_TRUE(parser.parse_file(in_obu));
    const SequenceHeaderOBU* sh = nullptr;
    for (const auto& obu : parser.obus()) {
      sh = dynamic_cast<const SequenceHeaderOBU*>(obu.get());
      if (sh)
        break;
    }
    ASSERT_NE(sh, nullptr);

    SampleSpanBuilder builder(sh->sequence_header());
    std::vector<ObuSpan> spans;
    std::string error;
    ASSERT_TRUE(builder.build(clear, spans, &error)) << error;

    const CbcsPattern pattern{1, 9};
    size_t at = 0;
    size_t protected_obus = 0;
    std::vector<size_t> per_key(3, 0);
    for (const ObuSpan& span : spans) {
      std::vector<bool> in_range(span.size, false);
      for (const ProtectedRange& r : span.protected_ranges) {
        for (size_t i = 0; i < r.len; ++i)
          in_range[r.off + i] = true;
      }
      for (size_t i = 0; i < span.size; ++i) {
        if (!in_range[i])
          ASSERT_EQ(clear[at + i], enc[at + i]) << "byte outside the tile data changed at " << at + i;
      }
      if (!span.protected_ranges.empty()) {
        ASSERT_TRUE(span.layer.has_value());
        const uint32_t xlayer = *span.layer >> 3;
        const auto key = s.key_of(xlayer);
        const ProtectedRange& r = span.protected_ranges.front();
        if (!key) {
          for (const ProtectedRange& range : span.protected_ranges)
            ASSERT_TRUE(std::equal(clear.begin() + at + range.off,
                                   clear.begin() + at + range.off + range.len,
                                   enc.begin() + at + range.off))
              << "tile data of clear xlayer " << xlayer << " was changed";
        } else {
          if (r.len >= 16) {
            std::vector<uint8_t> expect(clear.begin() + at + r.off,
                                        clear.begin() + at + r.off + r.len);
            ASSERT_TRUE(cbcs_crypt_range(hex16(kCek[*key]), hex16(kIv), pattern, expect.data(),
                                         expect.size(), true));
            ASSERT_TRUE(std::equal(expect.begin(), expect.end(), enc.begin() + at + r.off))
              << "xlayer " << xlayer << " tile data is not encrypted with key " << *key + 1;
          }
          ++protected_obus;
          ++per_key[*key];
        }
      }
      at += span.size;
    }
    EXPECT_EQ(at, clear.size());
    for (int k : s.keys_needed)
      EXPECT_GT(per_key[k], 0u) << "no OBU was encrypted with key " << k + 1;
    EXPECT_GT(protected_obus, 0u);
  }

  fs::path dir_;
};

const Scenario kSingleKey = [] {
  Scenario s = make_scenario("single_key", 0, {});
  s.keys_needed = {0};
  return s;
}();

// Key per xlayer: x0 -> K1, x1 -> K2, x2 -> K3, catch-all K3.
const Scenario kKeyPerXlayer = [] {
  Scenario s = make_scenario("key_per_xlayer", 2, {{0, 0}, {1, 1}, {2, 2}});
  s.keys_needed = {0, 1};
  return s;
}();

// x0 -> K1, x1 clear, x2 -> K2, catch-all clear.
const Scenario kMixedClear = [] {
  Scenario s = make_scenario("mixed_clear", std::nullopt, {{0, 0}, {1, std::nullopt}, {2, 1}});
  s.keys_needed = {0};
  return s;
}();

// Only x0 protected.
const Scenario kOnlyBase = [] {
  Scenario s = make_scenario("only_base", std::nullopt, {{0, 0}});
  s.keys_needed = {0};
  return s;
}();

}  // namespace

// Goal 1: single layer, single key.
TEST_F(CencContent, SingleLayerSingleKeyQcif) {
  for (const bool inband : {false, true})
    validate("qcif.obu", kSingleKey, inband, false, inband);
}

TEST_F(CencContent, SingleLayerSingleKeyTraffic) {
  for (const bool inband : {false, true})
    validate("traffic.obu", kSingleKey, inband, false, inband);
  validate("traffic.obu", kSingleKey, false, true, false);
}

// Goal 3: multi-layer, single key.
TEST_F(CencContent, MultiLayerSingleKey) {
  for (const char* f : {"av2-89-ml-alpha-720p.obu", "AV2_OverlayAlpha.obu"}) {
    for (const bool inband : {false, true})
      validate(f, kSingleKey, inband, false, inband);
  }
}

// Goal 4: multi-layer, a key per layer.
TEST_F(CencContent, MultiLayerKeyPerXlayer) {
  for (const char* f : {"av2-89-ml-alpha-720p.obu", "AV2_OverlayAlpha.obu"}) {
    for (const bool inband : {false, true})
      validate(f, kKeyPerXlayer, inband, false, inband);
  }
}

// Goal 5: multi-layer, some layers clear.
TEST_F(CencContent, MultiLayerMixedClearAndEncrypted) {
  for (const char* f : {"av2-89-ml-alpha-720p.obu", "AV2_OverlayAlpha.obu"}) {
    for (const bool inband : {false, true}) {
      validate(f, kMixedClear, inband, false, inband);
      validate(f, kOnlyBase, inband, false, inband);
    }
  }
}
