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

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "subsample_mapper.h"
#include <av2_obu/core/av2_sequence_header.h>
#include <av2_obu/core/tile_group_layout.h>

namespace av2_obu {

// Layer of an OBU as used by ObuSpan::layer: xlayer_id and mlayer_id packed together.
inline uint32_t pack_layer(uint32_t xlayer_id, uint32_t mlayer_id) {
  return (xlayer_id << 3) | mlayer_id;
}

// 1-based key index for the tile data of a layer (multi_subindex). The default uses key 1.
using LayerKeyPolicy = std::function<uint32_t(uint32_t xlayer_id, uint32_t mlayer_id)>;

// Turns the length-delimited OBUs of samples (leb128 num_bytes_in_obu, OBU header, payload) into
// the ObuSpans the subsample mapper needs: every tile of a tile group OBU is a protected range.
// Samples must be passed in decoding order, because frame headers depend on the earlier frames.
class SampleSpanBuilder {
public:
  explicit SampleSpanBuilder(const AV2SequenceHeader& sh, LayerKeyPolicy key_policy = nullptr)
    : parser_(sh), key_policy_(std::move(key_policy)) {}

  void set_sequence_header(const AV2SequenceHeader& sh) { parser_.set_sequence_header(sh); }

  // Appends one ObuSpan per OBU of the sample. Returns false, with `error` set, for malformed
  // framing or a frame the layout parser cannot follow (switch, bridge and TIP frames).
  bool build(const std::vector<uint8_t>& sample, std::vector<ObuSpan>& spans,
             std::string* error = nullptr);

private:
  TileGroupParser parser_;
  LayerKeyPolicy key_policy_;
};

}  // namespace av2_obu
