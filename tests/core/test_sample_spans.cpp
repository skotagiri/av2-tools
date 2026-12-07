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

#include <av2_cenc/sample_spans.h>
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

// Payload of a single-tile CLK frame (64x64, all tools off) followed by `tile_bytes` of tile data.
// `header_bytes` receives the size of the part before the tile data.
std::vector<uint8_t> clk_payload(size_t tile_bytes, size_t* header_bytes) {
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
  *header_bytes = w.bytes().size();
  for (size_t i = 0; i < tile_bytes; ++i)
    w.write_bits(0xA0 + (i & 0xF), 8);
  return w.bytes();
}

void append_obu(std::vector<uint8_t>& sample, uint8_t type, const std::vector<uint8_t>& payload,
                bool extension = false, uint8_t mlayer = 0, uint8_t xlayer = 0) {
  const size_t header_len = extension ? 2 : 1;
  const size_t size = header_len + payload.size();
  ASSERT_LT(size, 128u);  // one-byte leb128 is enough for the tests
  sample.push_back(static_cast<uint8_t>(size));
  sample.push_back(static_cast<uint8_t>((extension ? 0x80 : 0) | (type << 2)));
  if (extension)
    sample.push_back(static_cast<uint8_t>((mlayer << 5) | xlayer));
  sample.insert(sample.end(), payload.begin(), payload.end());
}

TEST(SampleSpans, TileDataOfAKeyFrameIsTheOnlyProtectedRange) {
  size_t header_bytes = 0;
  std::vector<uint8_t> sample;
  append_obu(sample, static_cast<uint8_t>(OBUType::TEMPORAL_DELIMITER), {});
  append_obu(sample, static_cast<uint8_t>(OBUType::CLK), clk_payload(10, &header_bytes));

  SampleSpanBuilder builder(sequence());
  std::vector<ObuSpan> spans;
  std::string error;
  ASSERT_TRUE(builder.build(sample, spans, &error)) << error;
  ASSERT_EQ(spans.size(), 2u);
  EXPECT_EQ(spans[0].size, 2u);
  EXPECT_FALSE(spans[0].layer.has_value());
  EXPECT_TRUE(spans[0].protected_ranges.empty());

  EXPECT_EQ(spans[1].size, 1u + 1u + header_bytes + 10u);
  ASSERT_EQ(spans[1].protected_ranges.size(), 1u);
  EXPECT_EQ(spans[1].protected_ranges[0].off, 1u + 1u + header_bytes);  // size field + header
  EXPECT_EQ(spans[1].protected_ranges[0].len, 10u);
  EXPECT_EQ(spans[1].key_index, 1u);
  EXPECT_EQ(spans[1].layer, pack_layer(0, 0));

  // The spans feed the mapper: the clear bytes of both OBUs fold into the one subsample.
  auto mapped = map_subsamples_cbcs(spans, &error);
  ASSERT_TRUE(mapped.has_value()) << error;
  ASSERT_EQ(mapped->size(), 1u);
  EXPECT_EQ((*mapped)[0].bytes_of_clear_data, 2u + 1u + 1u + header_bytes);
  EXPECT_EQ((*mapped)[0].bytes_of_protected_data, 10u);
}

TEST(SampleSpans, LayersGetTheirOwnKeyFromThePolicy) {
  size_t header_bytes = 0;
  std::vector<uint8_t> sample;
  append_obu(sample, static_cast<uint8_t>(OBUType::CLK), clk_payload(8, &header_bytes), true, 0, 0);
  append_obu(sample, static_cast<uint8_t>(OBUType::CLK), clk_payload(6, &header_bytes), true, 1, 0);

  SampleSpanBuilder builder(sequence(), [](uint32_t, uint32_t mlayer, uint32_t, uint32_t,
                                           std::optional<uint32_t>& key, std::string&) {
    key = mlayer == 0 ? 1u : 2u;
    return true;
  });
  std::vector<ObuSpan> spans;
  std::string error;
  ASSERT_TRUE(builder.build(sample, spans, &error)) << error;
  ASSERT_EQ(spans.size(), 2u);
  EXPECT_EQ(spans[0].layer, pack_layer(0, 0));
  EXPECT_EQ(spans[0].key_index, 1u);
  EXPECT_EQ(spans[1].layer, pack_layer(0, 1));
  EXPECT_EQ(spans[1].key_index, 2u);
  EXPECT_EQ(spans[1].protected_ranges[0].off, 1u + 2u + header_bytes);  // two-byte OBU header
  EXPECT_EQ(spans[1].protected_ranges[0].len, 6u);
}

TEST(SampleSpans, EachExtendedLayerNeedsItsOwnSequenceHeader) {
  size_t header_bytes = 0;
  std::vector<uint8_t> sample;
  append_obu(sample, static_cast<uint8_t>(OBUType::CLK), clk_payload(8, &header_bytes), true, 0, 0);
  append_obu(sample, static_cast<uint8_t>(OBUType::CLK), clk_payload(6, &header_bytes), true, 0, 1);

  std::vector<uint32_t> tile_group_idx_of_xlayer(2, 99);
  SampleSpanBuilder builder(sequence(), [&](uint32_t xlayer, uint32_t, uint32_t, uint32_t tg,
                                            std::optional<uint32_t>& key, std::string&) {
    tile_group_idx_of_xlayer[xlayer] = tg;
    key = xlayer + 1;
    return true;
  });
  std::vector<ObuSpan> spans;
  std::string error;
  EXPECT_FALSE(builder.build(sample, spans, &error));  // xlayer 1 has no sequence header yet
  EXPECT_NE(error.find("sequence header"), std::string::npos) << error;

  SampleSpanBuilder both(sequence(), nullptr);
  both.set_sequence_header(1, sequence());
  spans.clear();
  ASSERT_TRUE(both.build(sample, spans, &error)) << error;
  ASSERT_EQ(spans.size(), 2u);
  EXPECT_EQ(spans[0].layer, pack_layer(0, 0));
  EXPECT_EQ(spans[1].layer, pack_layer(1, 0));
}

TEST(SampleSpans, RejectsBrokenFramingAndUntrackedFrames) {
  SampleSpanBuilder builder(sequence());
  std::vector<ObuSpan> spans;
  std::string error;
  {
    std::vector<uint8_t> sample = {0x09, 0x10};  // size says 9, one byte follows
    EXPECT_FALSE(builder.build(sample, spans, &error));
    EXPECT_NE(error.find("past the sample"), std::string::npos) << error;
  }
  {
    std::vector<uint8_t> sample;
    append_obu(sample, static_cast<uint8_t>(OBUType::BRIDGE_FRAME), {0x80});
    EXPECT_FALSE(builder.build(sample, spans, &error));
    EXPECT_NE(error.find("not supported"), std::string::npos) << error;
  }
}

}  // namespace
}  // namespace av2_obu
