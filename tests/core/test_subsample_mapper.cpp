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

#include <string>
#include <vector>

#include <av2_cenc/subsample_mapper.h>

namespace av2_obu {
namespace {

using Subsamples = std::vector<Subsample>;

ObuSpan clear_obu(size_t size, std::optional<uint32_t> layer = std::nullopt) {
  ObuSpan obu;
  obu.size = size;
  obu.layer = layer;
  return obu;
}

ObuSpan tile_obu(size_t size, std::vector<ProtectedRange> ranges, uint32_t layer = 0,
                 uint32_t key = 1) {
  ObuSpan obu;
  obu.size = size;
  obu.layer = layer;
  obu.key_index = key;
  obu.protected_ranges = std::move(ranges);
  return obu;
}

// The subsamples must exactly span the sample, in order, within the CENC field limits.
void expect_valid(const std::vector<ObuSpan>& obus, const Subsamples& subs) {
  size_t total = 0;
  for (const ObuSpan& obu : obus)
    total += obu.size;
  size_t pos = 0;
  for (const Subsample& s : subs) {
    EXPECT_EQ(s.offset, pos);
    EXPECT_LE(s.bytes_of_clear_data, 0xFFFFu);
    EXPECT_TRUE(s.bytes_of_clear_data != 0 || s.bytes_of_protected_data != 0);
    pos += s.bytes_of_clear_data + s.bytes_of_protected_data;
  }
  EXPECT_EQ(pos, total);
}

Subsamples map_ok(const std::vector<ObuSpan>& obus) {
  std::string error;
  auto result = map_subsamples_cbcs(obus, &error);
  EXPECT_TRUE(result.has_value()) << error;
  if (!result)
    return {};
  expect_valid(obus, *result);
  return *result;
}

}  // namespace

TEST(SubsampleMapper, EmptySampleHasNoSubsamples) {
  EXPECT_TRUE(map_ok({}).empty());
}

TEST(SubsampleMapper, SingleTile) {
  // leb128 + header + tile group header = 8 clear bytes, then one 92 byte tile.
  EXPECT_EQ(map_ok({tile_obu(100, {{8, 92}})}), (Subsamples{{0, 8, 92, 1}}));
}

TEST(SubsampleMapper, EachTileGetsASubsampleWithItsSizeFieldInTheClearBytes) {
  // Header (8), tile 0 (30), size field (2), tile 1 (40), size field (2), tile 2 (3, under 16).
  const auto subs = map_ok({tile_obu(85, {{8, 30}, {40, 40}, {82, 3}})});
  EXPECT_EQ(subs, (Subsamples{{0, 8, 30, 1}, {38, 2, 40, 1}, {80, 2, 3, 1}}));
}

TEST(SubsampleMapper, LastTileWithoutSizeFieldHasZeroClearBytes) {
  const auto subs = map_ok({tile_obu(60, {{8, 20}, {28, 32}})});
  EXPECT_EQ(subs, (Subsamples{{0, 8, 20, 1}, {28, 0, 32, 1}}));
}

TEST(SubsampleMapper, ClearObusBeforeATileFoldIntoItsFirstSubsample) {
  // Temporal delimiter (2), sequence header (20), then the tile group.
  const auto subs = map_ok({clear_obu(2), clear_obu(20), tile_obu(100, {{8, 92}})});
  EXPECT_EQ(subs, (Subsamples{{0, 30, 92, 1}}));
}

TEST(SubsampleMapper, ClearObusBetweenTileGroupsFoldIntoTheNextSubsample) {
  const auto subs = map_ok({tile_obu(50, {{6, 44}}), clear_obu(10), tile_obu(50, {{6, 44}})});
  EXPECT_EQ(subs, (Subsamples{{0, 6, 44, 1}, {50, 16, 44, 1}}));
}

TEST(SubsampleMapper, TrailingClearBytesGetAClearOnlySubsample) {
  const auto subs = map_ok({tile_obu(50, {{6, 44}}), clear_obu(12), clear_obu(3)});
  EXPECT_EQ(subs, (Subsamples{{0, 6, 44, 1}, {50, 15, 0, 0}}));
}

TEST(SubsampleMapper, SampleWithoutProtectedRangesIsOneClearSubsample) {
  EXPECT_EQ(map_ok({clear_obu(2), clear_obu(100)}), (Subsamples{{0, 102, 0, 0}}));
}

TEST(SubsampleMapper, TileGroupWithoutTileDataStaysClear) {
  // bru_inactive: a tile group OBU with no protected range, followed by a real one.
  const auto subs = map_ok({tile_obu(40, {}), tile_obu(50, {{6, 44}})});
  EXPECT_EQ(subs, (Subsamples{{0, 46, 44, 1}}));
}

TEST(SubsampleMapper, LongClearRunsAreSplitAt65535Bytes) {
  struct Case {
    size_t clear;
    Subsamples expected;
  };
  const Case cases[] = {
    {65535, {{0, 65535, 10, 1}}},
    {65536, {{0, 65535, 0, 0}, {65535, 1, 10, 1}}},
    {131070, {{0, 65535, 0, 0}, {65535, 65535, 10, 1}}},
    {131071, {{0, 65535, 0, 0}, {65535, 65535, 0, 0}, {131070, 1, 10, 1}}},
  };
  for (const Case& c : cases) {
    SCOPED_TRACE(c.clear);
    EXPECT_EQ(map_ok({tile_obu(c.clear + 10, {{c.clear, 10}})}), c.expected);
  }
}

TEST(SubsampleMapper, LongTrailingClearRunIsSplitIntoClearOnlySubsamples) {
  EXPECT_EQ(map_ok({tile_obu(10, {{0, 10}}), clear_obu(65536)}),
            (Subsamples{{0, 0, 10, 1}, {10, 65535, 0, 0}, {65545, 1, 0, 0}}));
  EXPECT_EQ(map_ok({clear_obu(65535)}), (Subsamples{{0, 65535, 0, 0}}));
}

TEST(SubsampleMapper, GlobalObuBetweenLayersFoldsIntoTheNextLayersSubsample) {
  const auto subs = map_ok({tile_obu(50, {{6, 44}}, /*layer=*/0), clear_obu(10),
                            tile_obu(60, {{6, 54}}, /*layer=*/1, /*key=*/2)});
  EXPECT_EQ(subs, (Subsamples{{0, 6, 44, 1}, {50, 16, 54, 2}}));
}

TEST(SubsampleMapper, ClearLayerGetsItsOwnClearOnlySubsample) {
  // Layer 0 tile group, a fully clear layer 1 OBU, then layer 0 again.
  const auto subs =
    map_ok({tile_obu(50, {{6, 44}}, 0), clear_obu(30, 1), tile_obu(50, {{6, 44}}, 0)});
  EXPECT_EQ(subs, (Subsamples{{0, 6, 44, 1}, {50, 30, 0, 0}, {80, 6, 44, 1}}));
}

TEST(SubsampleMapper, ClearBytesOfOneLayerDoNotJoinTheNextLayersTile) {
  const auto subs = map_ok({clear_obu(5, 0), tile_obu(50, {{6, 44}}, 1, 2)});
  EXPECT_EQ(subs, (Subsamples{{0, 5, 0, 0}, {5, 6, 44, 2}}));
}

TEST(SubsampleMapper, GlobalBytesBeforeAClearLayerFoldBackwardIntoItsRun) {
  // Global OBU, then layer 1 clear, then layer 0 tile: the global bytes stay with layer 1.
  const auto subs = map_ok({clear_obu(4), clear_obu(30, 1), tile_obu(50, {{6, 44}}, 0)});
  EXPECT_EQ(subs, (Subsamples{{0, 34, 0, 0}, {34, 6, 44, 1}}));
}

TEST(SubsampleMapper, ProtectedRangeKeyFollowsItsObu) {
  const auto subs = map_ok({tile_obu(20, {{4, 16}}, 0, 1), tile_obu(20, {{4, 16}}, 0, 3)});
  ASSERT_EQ(subs.size(), 2u);
  EXPECT_EQ(subs[0].key_index, 1u);
  EXPECT_EQ(subs[1].key_index, 3u);
}

TEST(SubsampleMapper, RejectsRangesThatDoNotFitTheirObu) {
  const std::vector<std::vector<ObuSpan>> bad = {
    {tile_obu(20, {{10, 11}})},          // runs past the end
    {tile_obu(20, {{21, 1}})},           // starts past the end
    {tile_obu(20, {{4, 0}})},            // empty range
    {tile_obu(30, {{10, 10}, {5, 5}})},  // out of order
    {tile_obu(30, {{4, 10}, {10, 5}})},  // overlapping
  };
  for (const auto& obus : bad) {
    std::string error;
    EXPECT_FALSE(map_subsamples_cbcs(obus, &error).has_value());
    EXPECT_NE(error.find("OBU 0"), std::string::npos);
  }
}

}  // namespace av2_obu
