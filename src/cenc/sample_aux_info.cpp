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

#include <av2_cenc/sample_aux_info.h>

#include <algorithm>
#include <set>

namespace av2_obu {
namespace {

constexpr size_t kMaxV0Subsamples = 0xFFFF;

// Keys (0-based, ascending) whose bytes the sample encrypts.
std::vector<size_t> used_keys(const SampleEncryption& s) {
  std::set<size_t> keys;
  for (const Subsample& sub : s.subsamples) {
    if (sub.bytes_of_protected_data > 0)
      keys.insert(sub.key_index - 1);
  }
  return {keys.begin(), keys.end()};
}

size_t position_of(const std::vector<size_t>& keys, size_t key) {
  const auto it = std::find(keys.begin(), keys.end(), key);
  return it == keys.end() ? 0 : static_cast<size_t>(it - keys.begin()) + 1;
}

const AesBlock* iv_of(const SampleEncryption& s, size_t key) {
  for (const SampleIv& v : s.ivs) {
    if (v.key_index - 1 == key)
      return &v.iv;
  }
  return nullptr;
}

}  // namespace

std::optional<SaiPlan> plan_sample_aux_info(const ProtectionStrategy& protection,
                                            const EncryptionSettings& track_default,
                                            const std::vector<SampleEncryption>& samples,
                                            std::string* error) {
  SaiPlan plan;
  const size_t n = samples.size();
  std::vector<std::vector<size_t>> keys(n);
  bool any_multi = false;
  bool any_unprotected = false;
  bool large = false;
  for (size_t i = 0; i < n; ++i) {
    keys[i] = used_keys(samples[i]);
    any_multi |= keys[i].size() > 1;
    any_unprotected |= keys[i].empty();
    large |= samples[i].subsamples.size() > kMaxV0Subsamples;
  }

  // One senc box codes a single IV size, so keys with different IV sizes need the multi layout.
  std::set<uint8_t> iv_sizes;
  for (size_t i = 0; i < n; ++i) {
    if (!keys[i].empty())
      iv_sizes.insert(protection.key_at(keys[i][0]).per_sample_iv_size);
  }
  const bool multi_layout = any_multi || large || iv_sizes.size() > 1;
  if (multi_layout) {
    plan.layout = SaiLayout::kV1Multi;
  } else if (any_unprotected) {
    plan.layout = SaiLayout::kV2;
  } else {
    plan.layout = SaiLayout::kV0;
  }

  const size_t default_key =
    track_default.is_protected && track_default.key ? protection.key_index(track_default.key) : 0;

  plan.entries.resize(n);
  plan.sizes.assign(n, 0);
  plan.group_of_sample.assign(n, 0);
  for (size_t i = 0; i < n; ++i) {
    const SampleEncryption& s = samples[i];
    const std::vector<size_t>& k = keys[i];

    // The sample group: needed when the sample's protection differs from 'tenc', and for every
    // sample of a track where some sample uses several keys.
    SeigGroup group;
    group.multi_key = k.size() > 1;
    group.is_protected = !k.empty();
    group.keys = k;
    const bool matches_default =
      k.empty() ? !track_default.is_protected
                : (track_default.is_protected && k.size() == 1 && k[0] == default_key);
    if (any_multi || !matches_default) {
      auto it = std::find(plan.groups.begin(), plan.groups.end(), group);
      if (it == plan.groups.end()) {
        plan.groups.push_back(group);
        it = plan.groups.end() - 1;
      }
      plan.group_of_sample[i] = static_cast<uint32_t>(it - plan.groups.begin()) + 1;
    }

    if (k.empty() && plan.layout != SaiLayout::kV0)
      continue;  // no SAI for an unprotected sample

    SaiEntry e;
    const size_t base_key = k.empty() ? default_key : k[0];
    if (plan.layout == SaiLayout::kV1Multi) {
      for (size_t key : k) {
        const Key& kk = protection.key_at(key);
        if (kk.constant_iv)
          continue;
        const AesBlock* iv = iv_of(s, key);
        if (!iv) {
          if (error)
            *error = "sample uses a per-sample IV key without an IV";
          return std::nullopt;
        }
        e.multi_ivs.push_back({static_cast<uint32_t>(position_of(k, key)), *iv});
      }
    } else {
      const Key& kk = protection.key_at(base_key);
      if (!kk.constant_iv) {
        const AesBlock* iv = iv_of(s, base_key);
        const AesBlock zero{};
        const AesBlock& use = iv ? *iv : zero;
        e.iv.assign(use.begin(), use.begin() + kk.per_sample_iv_size);
      }
    }
    for (const Subsample& sub : s.subsamples) {
      SaiEntry::Sub out;
      out.clear = sub.bytes_of_clear_data;
      out.protected_bytes = sub.bytes_of_protected_data;
      out.key_pos = sub.bytes_of_protected_data > 0
                      ? static_cast<uint32_t>(position_of(k, sub.key_index - 1))
                      : 1;  // CENC does not say what a clear-only subsample refers to
      e.subsamples.push_back(out);
    }

    size_t size;
    if (plan.layout == SaiLayout::kV1Multi) {
      size = 2;
      for (const auto& m : e.multi_ivs)
        size += 2 + (protection.key_at(k[m.key_pos - 1]).per_sample_iv_size);
      size += 4 + 8 * e.subsamples.size();
    } else {
      size = e.iv.size() + 2 + 6 * e.subsamples.size();
    }
    plan.sizes[i] = static_cast<uint32_t>(size);
    plan.entries[i] = std::move(e);
  }
  return plan;
}

}  // namespace av2_obu
