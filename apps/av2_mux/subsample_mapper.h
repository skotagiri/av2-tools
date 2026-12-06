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
#include <optional>
#include <string>
#include <vector>

namespace av2_obu {

// Protected bytes of one tile (the decode_tile() structure), relative to the first byte of the OBU.
struct ProtectedRange {
  size_t off = 0;
  size_t len = 0;
};

// One OBU of a sample: total size (num_bytes_in_obu field + header + payload) and its protected
// ranges in ascending order. `layer` is empty for OBUs that belong to no layer.
struct ObuSpan {
  size_t size = 0;
  std::optional<uint32_t> layer;
  uint32_t key_index = 0;  // 1-based key of the protected ranges, as in multi_subindex
  std::vector<ProtectedRange> protected_ranges;
};

// One subsample table entry. The protected bytes start at offset + bytes_of_clear_data.
struct Subsample {
  size_t offset = 0;
  uint32_t bytes_of_clear_data = 0;
  uint32_t bytes_of_protected_data = 0;
  uint32_t key_index = 0;  // 0 when there are no protected bytes

  bool operator==(const Subsample& o) const {
    return offset == o.offset && bytes_of_clear_data == o.bytes_of_clear_data &&
           bytes_of_protected_data == o.bytes_of_protected_data && key_index == o.key_index;
  }
};

// cbcs mapping: one subsample per protected range, preceded by the clear bytes since the previous
// one. Clear runs over 65535 bytes get extra clear-only subsamples, and a subsample never holds
// bytes of two layers. Returns nullopt, with `error` set, if a range does not fit its OBU.
std::optional<std::vector<Subsample>> map_subsamples_cbcs(const std::vector<ObuSpan>& obus,
                                                          std::string* error = nullptr);

}  // namespace av2_obu
