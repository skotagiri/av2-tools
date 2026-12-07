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

#include <av2_cenc/subsample_mapper.h>

namespace av2_obu {

namespace {

constexpr size_t kMaxClearBytes = 0xFFFF;

bool check_ranges(const ObuSpan& obu, size_t index, std::string* error) {
  size_t cursor = 0;
  for (const ProtectedRange& r : obu.protected_ranges) {
    if (r.len == 0 || r.off < cursor || r.off > obu.size || r.len > obu.size - r.off) {
      if (error) {
        *error = "OBU " + std::to_string(index) + ": protected range [" + std::to_string(r.off) +
                 ", +" + std::to_string(r.len) + ") is empty, out of order or outside the OBU (" +
                 std::to_string(obu.size) + " bytes)";
      }
      return false;
    }
    cursor = r.off + r.len;
  }
  return true;
}

// Accumulates the clear bytes since the last protected range.
class ClearRun {
public:
  explicit ClearRun(std::vector<Subsample>& out) : out_(out) {}

  void add(size_t pos, size_t n, std::optional<uint32_t> layer) {
    if (n == 0)
      return;
    if (layer && layer_ && *layer != *layer_)
      close();
    if (len_ == 0)
      start_ = pos;
    if (layer && !layer_)
      layer_ = layer;
    len_ += n;
  }

  // Ends the run with a protected range of `protected_len` bytes.
  void close_with_protected(size_t pos, size_t protected_len, uint32_t key_index) {
    if (len_ == 0)
      start_ = pos;
    spill();
    out_.push_back(
      {start_, static_cast<uint32_t>(len_), static_cast<uint32_t>(protected_len), key_index});
    reset();
  }

  // Ends the run as clear-only subsamples.
  void close() {
    spill();
    if (len_ > 0)
      out_.push_back({start_, static_cast<uint32_t>(len_), 0, 0});
    reset();
  }

private:
  // Emits clear-only subsamples until the rest fits one BytesOfClearData field.
  void spill() {
    while (len_ > kMaxClearBytes) {
      out_.push_back({start_, static_cast<uint32_t>(kMaxClearBytes), 0, 0});
      start_ += kMaxClearBytes;
      len_ -= kMaxClearBytes;
    }
  }

  void reset() {
    len_ = 0;
    layer_.reset();
  }

  std::vector<Subsample>& out_;
  size_t start_ = 0;
  size_t len_ = 0;
  std::optional<uint32_t> layer_;
};

}  // namespace

std::optional<std::vector<Subsample>> map_subsamples_cbcs(const std::vector<ObuSpan>& obus,
                                                          std::string* error) {
  for (size_t i = 0; i < obus.size(); ++i) {
    if (!check_ranges(obus[i], i, error))
      return std::nullopt;
  }

  std::vector<Subsample> out;
  ClearRun run(out);
  size_t pos = 0;
  for (const ObuSpan& obu : obus) {
    size_t cursor = 0;
    for (const ProtectedRange& r : obu.protected_ranges) {
      run.add(pos + cursor, r.off - cursor, obu.layer);
      run.close_with_protected(pos + r.off, r.len, obu.key_index);
      cursor = r.off + r.len;
    }
    run.add(pos + cursor, obu.size - cursor, obu.layer);
    pos += obu.size;
  }
  run.close();
  return out;
}

}  // namespace av2_obu
