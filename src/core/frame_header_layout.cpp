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

#include <algorithm>
#include <exception>
#include <stdexcept>

#include <av2_obu/core/av2_math.h>
#include <av2_obu/core/av2_sequence_header.h>
#include <av2_obu/core/av2_tables.h>
#include <av2_obu/core/bitstream_reader.h>
#include <av2_obu/core/frame_header_layout.h>

namespace av2_obu {
namespace {

constexpr uint32_t kGdfMinSize = 128;
constexpr uint32_t kMiSize = 4;
constexpr uint32_t kWienerNsShortCoeffs = 6;
constexpr uint32_t kWienerNsLumaCoeffs = 16;
constexpr uint32_t kWienerNsChromaCoeffs = 18;

// Wiener_Ns_Taps_K[ plane != 0 ][ j ]
constexpr uint32_t kTapsK[2][18] = {{6, 6, 5, 5, 5, 5, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4},
                                    {6, 6, 5, 5, 5, 5, 5, 5, 5, 5, 4, 4, 4, 4, 4, 4, 4, 4}};

// Wiener_Ns_Taps_Present[ plane != 0 ][ subset ][ j ]
constexpr uint8_t kTapsPresent[2][4][18] = {
  {{1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
   {1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0},
   {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0},
   {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0}},
  {{1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
   {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0},
   {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1},
   {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}}};

constexpr uint32_t kDecodeNumFilterClasses[8] = {1, 2, 3, 4, 6, 8, 12, 16};

// ccso_quant_idx / ccso_scale_idx -> CCSO_Quant_Sz
constexpr uint32_t kCcsoQuantSz[4][4] = {
  {16, 8, 32, 0}, {56, 40, 64, 128}, {48, 24, 96, 192}, {80, 112, 160, 256}};
constexpr uint32_t kCcsoInputInterval = 3;

uint32_t block_width(BlockSize sb) {
  return Num_4x4_Blocks_Wide[sb] * kMiSize;
}

// Per-frame SbSize: a 256x256 sequence superblock only applies to non-intra frames.
BlockSize frame_sb_size(const AV2SequenceHeader& sh, bool frame_is_intra) {
  const auto& p = sh.partition_config;
  if (p.use_256x256_superblock)
    return frame_is_intra ? BLOCK_128X128 : BLOCK_256X256;
  if (p.use_128x128_superblock)
    return BLOCK_128X128;
  return BLOCK_64X64;
}

// decode_subexp( numSyms, k ): only the bits are consumed, the value is not needed to find the
// end of the header.
void skip_subexp(BitstreamReader& br, uint32_t num_syms, uint32_t k) {
  uint32_t i = 0;
  uint32_t mk = 0;
  for (;;) {
    const uint32_t b2 = i ? k + i - 1 : k;
    const uint32_t a = 1u << b2;
    if (num_syms <= mk + 3 * a) {
      br.read_ns(num_syms - mk);
      return;
    }
    if (br.read_bit()) {
      ++i;
      mk += a;
    } else {
      br.read_bits(b2);
      return;
    }
  }
}

uint32_t predict_group(const uint32_t counts[3]) {
  uint32_t pred = 0;
  for (uint32_t i = 1; i <= 2; ++i) {
    if (counts[i] > counts[pred])
      pred = i;
  }
  return pred;
}

// read_wienerns_filter( plane, 0, 0, 1 ) for an intra frame: no reference filters exist, so
// numRefFilters is 0. None of the coded values change how many bits follow, so they are skipped.
void skip_frame_wienerns_filter(BitstreamReader& br, const AV2SequenceHeader& sh, uint32_t plane,
                                uint32_t num_filter_classes) {
  const uint32_t num_classes = plane == 0 ? num_filter_classes : 1;
  const bool nopcw = sh.filter_config.lr_tools_disable[0][RESTORE_PC_WIENER] != 0;
  uint32_t group_counts[3] = {num_classes, 0, (plane > 0 || nopcw) ? 0 : 64 - num_classes};
  uint32_t group_hits[3] = {0, 0, 0};
  uint32_t group_base[3] = {0, 0, 0};
  for (uint32_t i = 1; i < 3; ++i)
    group_base[i] = group_base[i - 1] + group_counts[i - 1];

  for (uint32_t c = 0; c < num_classes; ++c) {
    group_counts[0] = c + 1;
    const uint32_t pred =
      c == 0 ? (group_counts[1] > 2 ? 1 : predict_group(group_counts)) : predict_group(group_hits);
    uint32_t num_zeros = 0;
    uint32_t alt_group = 0;
    for (uint32_t i = 0; i < 3; ++i) {
      if (i == pred)
        continue;
      if (group_counts[i] == 0) {
        ++num_zeros;
      } else {
        alt_group = i;
      }
    }
    uint32_t group = pred;
    if (num_zeros != 2 && br.read_bit()) {
      if (num_zeros == 1) {
        group = alt_group;
      } else {
        const uint32_t group_bit = br.read_bit();
        group = pred <= group_bit ? group_bit + 1 : group_bit;
      }
    }
    const uint32_t n = group_counts[group];
    if (n != 1)
      skip_subexp(br, n, 4);
    ++group_hits[group];
  }

  bool merged[16] = {};
  for (uint32_t c = 0; c < num_classes; ++c)
    merged[c] = br.read_bit() != 0;

  const uint32_t chroma = plane != 0;
  const uint32_t n_coeffs = plane > 0 ? kWienerNsChromaCoeffs : kWienerNsLumaCoeffs;
  for (uint32_t c = 0; c < num_classes; ++c) {
    if (merged[c])
      continue;
    const uint32_t num_subsets = plane == 0 ? 4 : 3;
    uint32_t subset = 0;
    for (; subset < num_subsets - 1; ++subset) {
      if (br.read_bit() == 0)
        break;
    }
    const bool uv_sym = plane > 0 && subset > 0 && br.read_bit();
    for (uint32_t j = 0; j < n_coeffs; ++j) {
      if (kTapsPresent[chroma][subset][j]) {
        const uint32_t k = kTapsK[chroma][j];
        skip_subexp(br, 1u << k, k - 3);
      }
      if (plane > 0 && j >= kWienerNsShortCoeffs && uv_sym)
        ++j;
    }
  }
}

struct Parser {
  BitstreamReader& br;
  const AV2SequenceHeader& sh;
  FrameHeaderLayout& out;

  void screen_content_and_intrabc() {
    const auto& scc = sh.scc_config;
    uint32_t allow_sct = scc.seq_force_screen_content_tools;
    if (allow_sct == SELECT_SCREEN_CONTENT_TOOLS)
      allow_sct = br.read_bit();
    if (allow_sct && scc.seq_force_integer_mv == SELECT_INTEGER_MV)
      br.read_bit();

    if (!br.read_bit())
      return;  // allow_intrabc
    if (br.read_bit())
      br.read_bit();  // allow_global_intrabc, allow_local_intrabc
    if (sh.inter_config.allow_frame_max_bvp_drl_bits && br.read_bit())
      br.read_ns(2);
  }

  int32_t read_delta_q() { return br.read_bit() ? br.read_su(7) : 0; }

  struct Quant {
    uint32_t base_q_idx = 0;
    int32_t dc_y = 0, dc_u = 0, ac_u = 0, dc_v = 0, ac_v = 0;
  };

  Quant quantization_params() {
    const auto& t = sh.tqe_config;
    Quant q;
    q.base_q_idx = static_cast<uint32_t>(br.read_bits(sh.BitDepth == 8 ? 8 : 9));
    if (t.y_dc_delta_q_enabled)
      q.dc_y = read_delta_q();
    if (sh.NumPlanes > 1 && (t.uv_ac_delta_q_enabled || t.uv_dc_delta_q_enabled)) {
      const bool diff_uv_delta = t.separate_uv_delta_q ? br.read_bit() != 0 : false;
      if (t.uv_dc_delta_q_enabled)
        q.dc_u = read_delta_q();
      if (t.uv_ac_delta_q_enabled)
        q.ac_u = read_delta_q();
      if (t.equal_ac_dc_q)
        q.dc_u = q.ac_u;
      if (diff_uv_delta) {
        if (t.uv_dc_delta_q_enabled)
          q.dc_v = read_delta_q();
        if (t.uv_ac_delta_q_enabled)
          q.ac_v = read_delta_q();
        if (t.equal_ac_dc_q)
          q.dc_v = q.ac_v;
      } else {
        q.dc_v = q.dc_u;
        q.ac_v = q.ac_u;
      }
    }
    return q;
  }

  // segmentation_params() of a frame with no primary reference (DerivedPrimaryRefFrame is NONE).
  SegFeatures segmentation_params(bool& enabled) {
    SegFeatures f;
    enabled = br.read_bit() != 0;
    if (!enabled)
      return f;
    const auto& sc = sh.segment_config;
    const bool have = sc.seq_seg_info_present_flag != 0;
    const bool allow_change = have && sc.seq_allow_seg_info_change;
    const bool reuse = allow_change ? br.read_bit() != 0 : have;
    if (reuse) {
      f = sc.seq_features;
    } else {
      parse_seg_info(br, sc.MaxSegments, f);
    }
    return f;
  }

  // setup_qm_params(); returns the number of quantizer matrix sets, or 0 when not in use.
  uint32_t setup_qm_params(bool segmentation_enabled) {
    if (!br.read_bit())
      return 0;  // using_qmatrix
    const uint32_t qm_num = (segmentation_enabled ? br.read_bits(2) : 0) + 1;
    for (uint32_t i = 0; i < qm_num; ++i) {
      br.read_bits(4);  // qm_y
      if (sh.NumPlanes > 1) {
        if (!br.read_bit()) {  // qm_uv_same_as_y
          br.read_bits(4);     // qm_u
          if (sh.tqe_config.separate_uv_delta_q)
            br.read_bits(4);
        }
      }
    }
    return qm_num;
  }

  bool deblocking_filter_params(bool coded_lossless) {
    if (coded_lossless)
      return true;
    bool any = false;
    bool apply[4] = {};
    apply[0] = br.read_bit() != 0;
    apply[1] = br.read_bit() != 0;
    any = apply[0] || apply[1];
    if (sh.NumPlanes > 1 && any) {
      apply[2] = br.read_bit() != 0;
      apply[3] = br.read_bit() != 0;
    }
    const uint32_t par_bits = sh.filter_config.df_par_bits_minus_2 + 2;
    for (bool on : apply) {
      if (on && br.read_bit())
        br.read_bits(par_bits);  // df_delta_q_present, df_delta_q
    }
    return true;
  }

  void gdf_params(bool coded_lossless, BlockSize sb_size) {
    const auto& fc = sh.filter_config;
    if (coded_lossless || !fc.enable_gdf)
      return;
    if (!sh.single_picture_header_flag && !br.read_bit())
      return;  // gdf_frame_enable
    uint32_t blk = std::max(block_width(sb_size), kGdfMinSize);
    if (fc.gdf_unit_matches_sb_size) {
      blk = block_width(sb_size);
    } else if (sb_size == BLOCK_64X64) {
      if (tile_starts_or() & 16)
        blk = 64;
    }
    const bool across = fc.disable_loopfilters_across_tiles &&
                        (out.tile_info.grid.tile_rows > 1 || out.tile_info.grid.tile_cols > 1);
    if (out.mi_cols * kMiSize > blk || out.mi_rows * kMiSize > blk || across)
      br.read_bit();
    br.read_bits(2);  // gdf_pic_qc_idx
    br.read_bits(2);  // gdf_pic_scale_idx
  }

  uint32_t tile_starts_or() const {
    uint32_t a = 0;
    const auto& t = out.tile_info;
    for (uint32_t i = 0; i < t.grid.tile_cols; ++i)
      a |= t.mi_col_starts[i];
    for (uint32_t i = 0; i < t.grid.tile_rows; ++i)
      a |= t.mi_row_starts[i];
    return a;
  }

  void cdef_params(bool coded_lossless) {
    const auto& fc = sh.filter_config;
    if (coded_lossless || !fc.enable_cdef)
      return;
    if (!sh.single_picture_header_flag && !br.read_bit())
      return;         // cdef_frame_enable
    br.read_bits(2);  // cdef_damping_minus_3
    const uint32_t strengths = br.read_bits(3) + 1;
    if (fc.CdefOnSkipTxfm == CDEF_ON_SKIP_TXFM_ADAPTIVE)
      br.read_bit();
    for (uint32_t i = 0; i < strengths; ++i) {
      if (!br.read_bit())
        br.read_bits(4);  // cdef_y_pri_zero, cdef_y_pri_strength
      br.read_bits(2);    // cdef_y_sec_strength
      if (sh.NumPlanes > 1) {
        if (!br.read_bit())
          br.read_bits(4);
        br.read_bits(2);
      }
    }
  }

  void lr_params(bool coded_lossless, uint32_t base_q_idx, BlockSize sb_size) {
    (void)base_q_idx;
    const auto& fc = sh.filter_config;
    if (coded_lossless || !fc.enable_restoration)
      return;
    bool uses_luma = false;
    bool uses_chroma = false;
    bool frame_filters_on[3] = {};
    uint32_t num_filter_classes = 1;
    for (uint32_t plane = 0; plane < sh.NumPlanes; ++plane) {
      uint32_t index_to_tool[4] = {RESTORE_NONE};
      uint32_t tools_count = 1;
      for (uint32_t i = 1; i < RESTORE_SWITCHABLE; ++i) {
        if (!fc.lr_tools_disable[plane > 0][i])
          index_to_tool[tools_count++] = i;
      }
      index_to_tool[tools_count] = RESTORE_SWITCHABLE;
      const bool allow_switchable = tools_count > 2;
      const uint32_t type = index_to_tool[br.read_ns(tools_count + (allow_switchable ? 1 : 0))];
      if (type != RESTORE_NONE)
        (plane == 0 ? uses_luma : uses_chroma) = true;
      if (type == RESTORE_WIENER_NONSEP || type == RESTORE_SWITCHABLE) {
        frame_filters_on[plane] = br.read_bit() != 0;
        if (plane == 0 && frame_filters_on[0]) {
          num_filter_classes = kDecodeNumFilterClasses[br.read_bits(3)];
        }
      }
    }
    for (const bool uses : {uses_luma, uses_chroma}) {
      if (!uses)
        continue;
      if (br.read_bit())
        continue;  // use_half_size
      if (sb_size == BLOCK_256X256)
        continue;
      if (br.read_bit())
        continue;  // use_max_size
      if (sb_size != BLOCK_128X128)
        br.read_bit();  // use_quarter_size
    }
    for (uint32_t plane = 0; plane < sh.NumPlanes; ++plane) {
      if (frame_filters_on[plane])
        skip_frame_wienerns_filter(br, sh, plane, num_filter_classes);
    }
  }

  void ccso_params(bool coded_lossless) {
    if (coded_lossless || !sh.filter_config.enable_ccso)
      return;
    if (!sh.single_picture_header_flag && !br.read_bit())
      return;  // ccso_frame_flag
    for (uint32_t plane = 0; plane < sh.NumPlanes; ++plane) {
      if (!br.read_bit())
        continue;  // ccso_planes
      const bool bo_only = br.read_bit() != 0;
      const uint32_t scale_idx = br.read_bits(2);
      uint32_t edge_clf = 0;
      if (!bo_only) {
        const uint32_t quant_idx = br.read_bits(2);
        br.read_bits(3);  // ccso_ext_filter
        if (kCcsoQuantSz[scale_idx][quant_idx] != 0)
          edge_clf = br.read_bit();
      }
      const uint32_t max_band_log2 = br.read_bits(2 + (bo_only ? 1 : 0));
      const uint32_t max_edge = bo_only ? 1 : kCcsoInputInterval - edge_clf;
      const uint64_t offsets = static_cast<uint64_t>(max_edge) * max_edge << max_band_log2;
      for (uint64_t i = 0; i < offsets; ++i)
        br.read_tu(7);
    }
  }

  void run() {
    FrameHeaderInfo& info = out.info;
    screen_content_and_intrabc();
    br.read_bit();  // disable_cdf_update

    out.mi_cols = 2 * ((info.FrameWidth + 7) >> 3);
    out.mi_rows = 2 * ((info.FrameHeight + 7) >> 3);
    out.sb_size = frame_sb_size(sh, true);

    SeqTileInfo seq_tile;
    seq_tile.seq_tile_info_present_flag = sh.tile_config.seq_tile_info_present_flag != 0;
    seq_tile.allow_tile_info_change = sh.tile_config.allow_tile_info_change != 0;
    seq_tile.grid = sh.tile_config.grid;
    TileInfoContext tc;
    tc.mi_cols = out.mi_cols;
    tc.mi_rows = out.mi_rows;
    tc.frame_width = info.FrameWidth;
    tc.frame_height = info.FrameHeight;
    tc.sb_size = out.sb_size;
    tc.seq_sb_size = sh.get_seq_sb_size();
    tc.enable_avg_cdf = sh.tqe_config.enable_avg_cdf != 0;
    tc.avg_cdf_type = sh.tqe_config.avg_cdf_type != 0;
    tc.limits.seq_level_idx = sh.seq_level_idx;
    tc.limits.seq_tier = sh.seq_tier;
    if (!parse_tile_info(br, seq_tile, tc, out.tile_info)) {
      throw std::runtime_error("tile_info() describes a grid the spec does not allow");
    }

    const Quant q = quantization_params();
    out.base_q_idx = q.base_q_idx;
    bool seg_enabled = false;
    const SegFeatures seg = segmentation_params(seg_enabled);
    const uint32_t qm_num = setup_qm_params(seg_enabled);

    uint32_t delta_q_present = 0;
    if (q.base_q_idx > 0)
      delta_q_present = br.read_bit();
    if (delta_q_present)
      br.read_bits(2);  // delta_q_res

    const auto& t = sh.tqe_config;
    bool coded_lossless = true;
    for (uint32_t s = 0; s < sh.segment_config.MaxSegments; ++s) {
      int32_t qindex = static_cast<int32_t>(q.base_q_idx);
      if (seg_enabled && seg.enabled[s][SEG_LVL_ALT_Q]) {
        qindex = Clip3(0, static_cast<int32_t>(sh.MaxQ), qindex + seg.data[s][SEG_LVL_ALT_Q]);
      }
      const bool lossless = qindex == 0 && delta_q_present == 0 && q.dc_y + t.BaseYDcDeltaQ <= 0 &&
                            q.dc_u + t.BaseUVDcDeltaQ <= 0 && q.dc_v + t.BaseUVDcDeltaQ <= 0 &&
                            q.ac_u + t.BaseUVAcDeltaQ <= 0 && q.ac_v + t.BaseUVAcDeltaQ <= 0;
      if (!lossless)
        coded_lossless = false;
      if (qm_num > 0 && !lossless)
        br.read_bits(CeilLog2(qm_num));  // qm_index
    }
    out.coded_lossless = coded_lossless;

    bool allow_tcq = false;
    if (coded_lossless) {
      allow_tcq = false;
    } else if (t.choose_tcq_per_frame) {
      allow_tcq = br.read_bit() != 0;
    } else {
      allow_tcq = t.enable_tcq != 0;
    }
    if (!(coded_lossless || !t.enable_parity_hiding || allow_tcq))
      br.read_bit();

    deblocking_filter_params(coded_lossless);
    gdf_params(coded_lossless, out.sb_size);
    cdef_params(coded_lossless);
    lr_params(coded_lossless, q.base_q_idx, out.sb_size);
    ccso_params(coded_lossless);
    if (!coded_lossless)
      br.read_bit();  // tx_mode_select
    br.read_bits(2);  // reduced_tx_set
    parse_film_grain_config(br, sh, info);
    out.end_bit = br.bits_read();
  }
};

}  // namespace

bool parse_intra_frame_header_layout(BitstreamReader& br, OBUType obu_type,
                                     const AV2SequenceHeader& sh, FrameHeaderLayout& out,
                                     std::string* error) {
  auto fail = [&](const char* msg) {
    if (error)
      *error = msg;
    return false;
  };
  try {
    out = FrameHeaderLayout{};
    if (!out.info.parse_lightweight(br, obu_type, sh))
      return fail("frame header not parsable");
    if (out.info.ShowExistingFrame)
      return fail("show_existing_frame has no tile data");
    if (!out.info.FrameIsIntra)
      return fail("not an intra frame");
    if (out.info.cur_mfh_id != 0)
      return fail("multi-frame header id above 0 is not supported");
    Parser{br, sh, out}.run();
    return true;
  } catch (const std::exception& e) {
    if (error)
      *error = e.what();
    return false;
  }
}

}  // namespace av2_obu
