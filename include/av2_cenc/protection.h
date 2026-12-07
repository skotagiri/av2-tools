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

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace av2_obu {

using Bytes16 = std::array<uint8_t, 16>;

// A 'pssh' box to write into the movie, from the optional "pssh" array of the keyspec.
struct PsshSpec {
  Bytes16 system_id{};
  std::vector<Bytes16> kids;  // listed in a version 1 box when not empty
  std::vector<uint8_t> data;
};

struct Key {
  Bytes16 kid{};
  Bytes16 cek{};
  // Set for constant-IV mode; otherwise per_sample_iv_size is 8 or 16 and iv is the initial IV.
  std::optional<Bytes16> constant_iv;
  uint8_t per_sample_iv_size = 0;
  Bytes16 iv{};
};

// Unset layer fields are wildcards; m/t/tg may only be set when x is set.
struct LayerRule {
  std::optional<uint8_t> xlayer_id;
  std::optional<uint8_t> mlayer_id;
  std::optional<uint8_t> tlayer_id;
  std::optional<uint8_t> tile_group_idx;
  bool is_protected = false;
  size_t key_idx = 0;  // valid only when is_protected
  uint8_t mask = 0;    // x=8, m=4, t=2, tg=1
  uint8_t specificity = 0;
};

struct EncryptionSettings {
  bool is_protected = false;
  const Key* key = nullptr;  // owned by ProtectionStrategy; null when clear
};

class ProtectionStrategy {
 public:
  // Returns an error message, or nullopt on success.
  std::optional<std::string> parse_specification(const std::string& spec_path);

  // Mux side: best (specificity, then x>m>t>tg) rule for the quad. False with err set if none match.
  bool get_protection_info(uint8_t xlayer_id, uint8_t mlayer_id, uint8_t tlayer_id,
                           uint8_t tile_group_idx, EncryptionSettings& out,
                           std::string& err) const;

  // Entry-level default (tenc): the rule with no layer fields. False with err set if absent.
  bool get_default_protection(EncryptionSettings& out, std::string& err) const;

  // Demux side: key lookup by KID read from the container.
  const Key* get_decryption_info(const Bytes16& kid) const;

  // 0-based position of a key returned by this strategy.
  size_t key_index(const Key* key) const { return static_cast<size_t>(key - keys_.data()); }
  const Key& key_at(size_t i) const { return keys_[i]; }
  size_t key_count() const { return keys_.size(); }

  const std::vector<PsshSpec>& pssh() const { return pssh_; }

  uint8_t crypt_blocks() const { return crypt_; }
  uint8_t skip_blocks() const { return skip_; }

 private:
  std::vector<Key> keys_;
  std::vector<LayerRule> rules_;
  std::vector<PsshSpec> pssh_;
  uint8_t crypt_ = 1;
  uint8_t skip_ = 9;
};

// Parses and logs any error through the av2_obu logger; nullopt on failure.
std::optional<ProtectionStrategy> load_keyspec(const std::string& spec_path);

}  // namespace av2_obu
