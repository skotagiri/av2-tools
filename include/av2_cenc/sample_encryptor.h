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

#include <av2_cenc/cbcs_cipher.h>
#include <av2_cenc/protection.h>
#include <av2_cenc/sample_spans.h>
#include <av2_cenc/subsample_mapper.h>
#include <av2_obu/core/av2_sequence_header.h>

namespace av2_obu {

// Per-sample IV of a key that has no constant IV.
struct SampleIv {
  uint32_t key_index = 0;  // 1-based, as in multi_subindex
  AesBlock iv{};
};

// What the encryption boxes (senc, saiz, saio) need to describe one encrypted sample.
struct SampleEncryption {
  std::vector<SampleIv> ivs;  // keys used by the sample that carry a per-sample IV
  std::vector<Subsample> subsamples;
};

// Encrypts samples in place with the cbcs scheme according to a keyspec. Samples must be passed
// in decoding order.
class SampleEncryptor {
public:
  SampleEncryptor(const ProtectionStrategy& protection, const AV2SequenceHeader& sh);
  SampleEncryptor(const SampleEncryptor&) = delete;  // the key policy captures `this`
  SampleEncryptor& operator=(const SampleEncryptor&) = delete;

  void set_sequence_header(const AV2SequenceHeader& sh) { spans_.set_sequence_header(sh); }
  void set_sequence_header(uint32_t xlayer_id, const AV2SequenceHeader& sh) {
    spans_.set_sequence_header(xlayer_id, sh);
  }

  // Encrypts `sample` and fills `out`. Returns false, with `error` set, if the sample cannot be
  // followed or a key does not fit the cbcs scheme.
  bool encrypt(std::vector<uint8_t>& sample, SampleEncryption& out, std::string* error = nullptr);

private:
  const ProtectionStrategy& protection_;
  SampleSpanBuilder spans_;
  uint64_t sample_index_ = 0;      // index of the sample being encrypted, for key rotation
  std::vector<AesBlock> next_iv_;  // per key: the IV the next sample using it gets
};

}  // namespace av2_obu
