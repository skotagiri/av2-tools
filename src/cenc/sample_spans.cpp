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

#include <av2_cenc/sample_spans.h>

#include <av2_obu/core/av2_types.h>
#include <av2_obu/core/bitstream_reader.h>

namespace av2_obu {
namespace {

bool read_leb128(const std::vector<uint8_t>& data, size_t& pos, uint64_t& value) {
  value = 0;
  for (uint32_t i = 0; i < 8; ++i) {
    if (pos >= data.size())
      return false;
    const uint8_t b = data[pos++];
    value |= static_cast<uint64_t>(b & 0x7F) << (7 * i);
    if (!(b & 0x80))
      return true;
  }
  return false;
}

// OBUs whose parse state the layout parser does not track. Passing one would leave the
// reference state wrong for every later frame.
bool changes_untracked_state(OBUType t) {
  return t == OBUType::BRIDGE_FRAME || t == OBUType::SWITCH || t == OBUType::RAS_FRAME;
}

// The OBUs the spec marks as not layer-specific.
bool is_layer_specific(OBUType t) {
  switch (t) {
    case OBUType::SEQUENCE_HEADER:
    case OBUType::TEMPORAL_DELIMITER:
    case OBUType::LAYER_CONFIGURATION_RECORD:
    case OBUType::ATLAS_SEGMENT:
    case OBUType::OPERATING_POINT_SET:
    case OBUType::MSDO:
    case OBUType::PADDING:
    case OBUType::METADATA:
    case OBUType::METADATA_GROUP:
      return false;
    default:
      return true;
  }
}

}  // namespace

void SampleSpanBuilder::set_sequence_header(uint32_t xlayer_id, const AV2SequenceHeader& sh) {
  auto it = layers_.find(xlayer_id);
  if (it == layers_.end())
    layers_.emplace(xlayer_id, XLayerState{TileGroupParser(sh), 0});
  else
    it->second.parser.set_sequence_header(sh);
}

bool SampleSpanBuilder::build(const std::vector<uint8_t>& sample, std::vector<ObuSpan>& spans,
                              std::string* error) {
  auto fail = [&](const char* msg) {
    if (error)
      *error = msg;
    return false;
  };
  size_t pos = 0;
  while (pos < sample.size()) {
    const size_t obu_start = pos;
    uint64_t obu_size = 0;
    if (!read_leb128(sample, pos, obu_size))
      return fail("truncated num_bytes_in_obu");
    const size_t size_field_len = pos - obu_start;
    if (obu_size == 0 || obu_size > sample.size() - pos)
      return fail("OBU size runs past the sample");

    const uint8_t b1 = sample[pos];
    const bool extension = (b1 >> 7) & 1;
    const OBUType type = to_obu_type((b1 >> 2) & 0x1F);
    const uint32_t tlayer = b1 & 0x3;
    uint32_t mlayer = 0;
    uint32_t xlayer = 0;
    size_t header_len = 1;
    if (extension) {
      if (obu_size < 2)
        return fail("OBU header extension runs past the OBU");
      const uint8_t b2 = sample[pos + 1];
      mlayer = (b2 >> 5) & 0x7;
      xlayer = b2 & 0x1F;
      header_len = 2;
    } else if (type == OBUType::TEMPORAL_DELIMITER || type == OBUType::MSDO) {
      xlayer = GLOBAL_XLAYER_ID;
    }
    if (header_len > obu_size)
      return fail("OBU header runs past the OBU");

    ObuSpan span;
    span.size = size_field_len + static_cast<size_t>(obu_size);
    if (is_layer_specific(type))
      span.layer = pack_layer(xlayer, mlayer);
    const size_t payload_off = size_field_len + header_len;
    const std::vector<uint8_t> payload(sample.begin() + pos + header_len,
                                       sample.begin() + pos + obu_size);

    if (type == OBUType::SEQUENCE_HEADER) {
      try {
        AV2SequenceHeader sh;
        BitstreamReader br(payload);
        if (!sh.parse(br))
          return fail("sequence header not parsable");
        set_sequence_header(xlayer, sh);
      } catch (const std::exception& e) {
        if (error)
          *error = e.what();
        return false;
      }
    } else if (changes_untracked_state(type)) {
      return fail("switch, bridge and RAS frames are not supported");
    } else if (is_tip_frame(type) || is_tile_group(type)) {
      auto layer = layers_.find(xlayer);
      if (layer == layers_.end())
        return fail("no sequence header for the extended layer");
      XLayerState& state = layer->second;
      if (is_tip_frame(type)) {
        if (!state.parser.parse_tip(payload, type, FrameHeaderContext{mlayer, tlayer}, error))
          return false;
        spans.push_back(std::move(span));
        pos += static_cast<size_t>(obu_size);
        continue;
      }
      TileGroupLayout tg;
      if (!state.parser.parse(payload, type, FrameHeaderContext{mlayer, tlayer}, tg, error))
        return false;
      const uint32_t tg_idx = tg.is_first_tile_group ? 0 : state.tile_group_idx + 1;
      state.tile_group_idx = tg_idx;
      std::optional<uint32_t> key = 1;
      if (key_policy_) {
        std::string policy_error;
        key.reset();
        if (!key_policy_(xlayer, mlayer, tlayer, tg_idx, key, policy_error)) {
          if (error)
            *error = policy_error;
          return false;
        }
      }
      for (const TileRange& t : tg.tiles) {
        if (t.len == 0 || !key)
          continue;
        span.protected_ranges.push_back({payload_off + t.off, t.len});
      }
      if (!span.protected_ranges.empty())
        span.key_index = *key;
    }
    spans.push_back(std::move(span));
    pos += static_cast<size_t>(obu_size);
  }
  return true;
}

}  // namespace av2_obu
