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

#include <CLI/CLI.hpp>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <fstream>
#include <iterator>

#include "av2_muxer.h"
#include "mux_log.h"
#include "mux_strategy.h"
#include <av2_cenc/mp4_cenc_edit.h>
#include <av2_obu/av2_obu.h>
#include <av2_obu/version.h>

using namespace av2_obu;

// -v flips only the named "av2_mux" logger to debug; the default logger
// (used by libav2_obu's per-bit-field tracing) stays at info to keep the packaging-step trace readable.
static void setup_logging(bool verbose) {
  auto console = spdlog::stdout_color_mt("console");
  spdlog::set_default_logger(console);
  spdlog::set_level(spdlog::level::info);
  av2_obu::set_log_level(spdlog::level::info);

  mux_log().set_level(verbose ? spdlog::level::debug : spdlog::level::info);

  spdlog::set_pattern("[%H:%M:%S.%e] [%^%l%$] %v");
  mux_log().set_pattern("[%H:%M:%S.%e] [%^%l%$] %v");
}

static bool parse_hex16(const std::string& hex, std::vector<uint8_t>& out) {
  if (hex.size() != 32) return false;
  out.clear();
  for (size_t i = 0; i < 32; i += 2) {
    char* end = nullptr;
    const std::string byte = hex.substr(i, 2);
    const long v = std::strtol(byte.c_str(), &end, 16);
    if (end != byte.c_str() + 2) return false;
    out.push_back(static_cast<uint8_t>(v));
  }
  return true;
}

static bool parse_pattern(const std::string& spec, uint32_t& crypt, uint32_t& skip) {
  const auto colon = spec.find(':');
  if (colon == std::string::npos) return false;
  try {
    crypt = static_cast<uint32_t>(std::stoul(spec.substr(0, colon)));
    skip = static_cast<uint32_t>(std::stoul(spec.substr(colon + 1)));
  } catch (...) {
    return false;
  }
  return true;
}

int main(int argc, char** argv) {
  CLI::App app{"av2_mux — mux AV2 elementary bitstreams into MP4/ISOBMFF containers"};
  app.set_version_flag("--version", av2_obu::build_version());

  std::string input;
  std::string output;
  UserOptions opts;
  bool verbose = false;

  app.add_option("input", input, "Input AV2 bitstream (.bin, .obu, .av2)")->required();
  app.add_option("-o,--output", output, "Output MP4 file")->required();
  CLI::Option* fps_opt =
    app.add_option("--fps", opts.frame_rate,
                   "Frame rate override (precedence: --fps > CI timing_info > default 30)");
  app.add_option("--samples-per-chunk", opts.samples_per_chunk,
                 "Samples per chunk in stsc (default: 30)");
  app.add_option("--start-tu", opts.start_tu,
                 "Start packaging at this TU index (0-based; should be a sync sample)");
  app.add_option("--num-samples", opts.num_samples,
                 "Maximum samples to write (0 = all from start)");
  bool keep_td = false;
  app.add_flag(
    "--keep-td", keep_td,
    "Keep Temporal Delimiter OBUs inside samples. NOT RECOMMENDED — av2-isobmff says TDs "
    "SHALL NOT appear in samples; the sample boundary is the TU boundary.");
  app.add_flag(
    "--inband", opts.inband_config,
    "Use InBandAV2SampleEntry ('av2e') with InBandAV2CodecConfigurationBox ('av2c') and keep "
    "configuration OBUs in-band inside samples.");
  const std::string colr_help =
    "Force CICP color metadata (per ITU-T H.273 / ISO/IEC 23091-2) into the colr/nclx box. "
    "Accepts either a profile name [" + supported_colr_profile_names() + "] or a raw "
    "'cp:tc:mc:fr' tuple where cp=ColourPrimaries, tc=TransferCharacteristics, "
    "mc=MatrixCoefficients, fr=VideoFullRangeFlag (0=video range, 1=full range).";
  app.add_option("--colr-override", opts.colr_override, colr_help);
  app.add_flag("--fragmented", opts.fragmented,
               "Emit fragmented MP4 (empty moov + moof/mdat fragments split at sync samples)");
  app.add_option("--fragment-duration", opts.fragment_duration_ms,
                 "Target fragment duration in ms (implies --fragmented; 0 = split at sync samples)");
  app.add_option("--encrypt", opts.encrypt_scheme,
                 "Protect samples with Common Encryption; only 'cbcs' is supported")
    ->check(CLI::IsMember({"cbcs"}));
  app.add_option("--key", opts.key_hex, "AES-128 key, 32 hex digits");
  app.add_option("--kid", opts.kid_hex, "Key ID, 32 hex digits");
  app.add_option("--iv", opts.iv_hex, "cbcs constant IV, 32 hex digits");
  app.add_option("--pattern", opts.pattern, "cbcs crypt:skip block pattern: 1:9, 5:5 or 10:0");
  app.add_option("--tile-layout", opts.tile_sidecar_path,
                 "Tile layout sidecar (JSON lines from the AVM tile dump), required with --encrypt");
  app.add_flag("-v,--verbose", verbose, "Enable verbose/debug logging");

  CLI11_PARSE(app, argc, argv);
  setup_logging(verbose);
  opts.frame_rate_explicit = (fps_opt->count() > 0);
  if (opts.fragment_duration_ms > 0) opts.fragmented = true;
  opts.drop_temporal_delimiters = !keep_td;
  if (keep_td) {
    MUX_WARN(
      "--keep-td set: each sample will start with a Temporal Delimiter OBU. The output is still "
      "decodable, but av2-isobmff recommends against this — the TU boundary is meant to be the "
      "sample boundary.");
  }
  if (!opts.colr_override.empty() && !parse_colr_override(opts.colr_override)) {
    return 2;  // parse_colr_override already logged the diagnostic
  }

  MUX_DEBUG("Muxing {} -> {}", input, output);
  OBUParser parser;
  parser.set_include_temporal_delimiters(!opts.drop_temporal_delimiters);
  if (!parser.parse_file(input)) {
    MUX_ERROR("Failed to parse bitstream: {}", input);
    return 1;
  }

  MuxStrategy strategy = determine_strategy(parser.get_statistics(), opts);
  if (strategy.encryption.enabled) {
    if (!parse_hex16(opts.key_hex, strategy.encryption.key) ||
        !parse_hex16(opts.kid_hex, strategy.encryption.kid) ||
        !parse_hex16(opts.iv_hex, strategy.encryption.iv)) {
      MUX_ERROR("--key, --kid and --iv must each be 32 hex digits");
      return 2;
    }
    if (!parse_pattern(opts.pattern, strategy.encryption.pattern_crypt_block_count,
                       strategy.encryption.pattern_skip_block_count)) {
      MUX_ERROR("--pattern must look like 1:9");
      return 2;
    }
    if (opts.fragmented || opts.fragment_duration_ms > 0) {
      MUX_ERROR("encryption of fragmented output is not implemented yet");
      return 2;
    }
  }
  log_stream_summary(parser);

  if (parser.temporal_units().empty()) {
    MUX_ERROR("No temporal units; nothing to package");
    return 1;
  }

  Av2Muxer muxer(input, strategy);
  if (!muxer.package(parser, output)) {
    MUX_ERROR("Muxing failed");
    return 1;
  }
  if (strategy.encryption.enabled) {
    std::ifstream in(output, std::ios::binary);
    std::vector<uint8_t> clear((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    av2_cenc::CbcsConfig cfg;
    std::copy(strategy.encryption.kid.begin(), strategy.encryption.kid.end(), cfg.kid.begin());
    cfg.pattern = {static_cast<uint8_t>(strategy.encryption.pattern_crypt_block_count),
                   static_cast<uint8_t>(strategy.encryption.pattern_skip_block_count)};
    std::copy(strategy.encryption.iv.begin(), strategy.encryption.iv.end(), cfg.constant_iv.begin());
    std::vector<uint8_t> protected_file;
    std::string err;
    if (!av2_cenc::protect_mp4(clear, av2_cenc::kSchemeCbcs, av2_cenc::make_cbcs_tenc(cfg),
                               muxer.sample_sai(), protected_file, err)) {
      MUX_ERROR("Failed to write CENC boxes: {}", err);
      return 1;
    }
    std::ofstream outf(output, std::ios::binary | std::ios::trunc);
    outf.write(reinterpret_cast<const char*>(protected_file.data()),
               static_cast<std::streamsize>(protected_file.size()));
    MUX_INFO("Protected {} samples with cbcs ({}:{})", muxer.sample_sai().size(),
             strategy.encryption.pattern_crypt_block_count,
             strategy.encryption.pattern_skip_block_count);
  }
  return 0;
}
