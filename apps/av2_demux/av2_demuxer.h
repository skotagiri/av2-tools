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

#include <cstdint>
#include <string>
#include <vector>

namespace av2_obu {

// Av2Demuxer reads an MP4/ISOBMFF file containing an AV2 video track and reconstructs the AV2 elementary bitstream:
// TDs are stripped on the way in by av2_mux, so we re-prepend TD at every sample boundary
class Av2Demuxer {
 public:
  bool demux(const std::string& input_mp4, const std::string& output_obu);

  // AES-128 key for CENC protected input (16 bytes).
  void set_key(std::vector<uint8_t> key) { key_ = std::move(key); }

 private:
  std::vector<uint8_t> key_;
};

}  // namespace av2_obu
