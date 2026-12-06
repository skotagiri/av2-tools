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
#include <string>

#include <av2_obu/core/av2_types.h>
#include <av2_obu/core/frame_header_info.h>
#include <av2_obu/core/tile_grid.h>

namespace av2_obu {

class BitstreamReader;
struct AV2SequenceHeader;

// Where a frame header ends and the tile layout it declares. Only the fields needed to locate the
// tile data are kept, not the full decoder state.
struct FrameHeaderLayout {
  FrameHeaderInfo info;
  uint32_t mi_cols = 0;
  uint32_t mi_rows = 0;
  BlockSize sb_size = BLOCK_64X64;  // per-frame SbSize
  TileInfo tile_info;
  uint32_t base_q_idx = 0;
  bool coded_lossless = false;
  size_t end_bit = 0;  // reader position after the last frame_header_info() field
};

// Parses frame_header_info() of a KEY or INTRA_ONLY frame through film_grain_config(). `br` must
// be at the start of the frame header. Returns false, with `error` set, for a malformed header or
// a feature this parser does not cover (multi-frame headers with an id above 0).
bool parse_intra_frame_header_layout(BitstreamReader& br, OBUType obu_type,
                                     const AV2SequenceHeader& sh, FrameHeaderLayout& out,
                                     std::string* error = nullptr);

}  // namespace av2_obu
