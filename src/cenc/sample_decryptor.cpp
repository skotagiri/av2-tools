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

#include <av2_cenc/sample_decryptor.h>

namespace av2_obu {
namespace {

void put16(std::vector<uint8_t>& out, uint32_t v) {
  out.push_back(static_cast<uint8_t>(v >> 8));
  out.push_back(static_cast<uint8_t>(v));
}

void put32(std::vector<uint8_t>& out, uint32_t v) {
  put16(out, v >> 16);
  put16(out, v & 0xFFFF);
}

struct Reader {
  const std::vector<uint8_t>& data;
  size_t pos = 0;
  bool ok = true;

  size_t left() const { return data.size() - pos; }
  uint32_t u16() {
    if (left() < 2) {
      ok = false;
      return 0;
    }
    const uint32_t v = (uint32_t(data[pos]) << 8) | data[pos + 1];
    pos += 2;
    return v;
  }
  uint32_t u32() {
    const uint32_t hi = u16();
    return (hi << 16) | u16();
  }
  bool bytes(size_t n, uint8_t* out) {
    if (left() < n) {
      ok = false;
      return false;
    }
    std::copy(data.begin() + pos, data.begin() + pos + n, out);
    pos += n;
    return true;
  }
};

}  // namespace

std::vector<uint8_t> serialize_sai_entry(const SaiEntry& e, SaiLayout layout) {
  std::vector<uint8_t> out;
  if (layout == SaiLayout::kV1Multi) {
    put16(out, static_cast<uint32_t>(e.multi_ivs.size()));
    for (const auto& m : e.multi_ivs) {
      put16(out, m.key_pos);
      out.insert(out.end(), m.iv.begin(), m.iv.end());
    }
    put32(out, static_cast<uint32_t>(e.subsamples.size()));
    for (const auto& s : e.subsamples) {
      put16(out, s.key_pos);
      put16(out, s.clear);
      put32(out, s.protected_bytes);
    }
    return out;
  }
  out.insert(out.end(), e.iv.begin(), e.iv.end());
  put16(out, static_cast<uint32_t>(e.subsamples.size()));
  for (const auto& s : e.subsamples) {
    put16(out, s.clear);
    put32(out, s.protected_bytes);
  }
  return out;
}

std::optional<SampleDecryptionInfo> parse_sai_entry(const std::vector<uint8_t>& sai,
                                                    uint32_t aux_info_type_parameter,
                                                    const SampleProtection& protection,
                                                    std::string* error) {
  auto fail = [&](const char* msg) -> std::optional<SampleDecryptionInfo> {
    if (error)
      *error = msg;
    return std::nullopt;
  };
  SampleDecryptionInfo info;
  info.protection = protection;
  info.ivs.resize(protection.keys.size());
  if (!protection.is_protected)
    return info;
  if (protection.keys.empty())
    return fail("protected sample without a key");

  Reader r{sai};
  if (aux_info_type_parameter == 0) {
    const SampleKeyInfo& key = protection.keys[0];
    if (!key.constant_iv) {
      AesBlock iv{};
      if (key.per_sample_iv_size > iv.size() || !r.bytes(key.per_sample_iv_size, iv.data()))
        return fail("SAI shorter than the IV");
      info.ivs[0] = iv;
    }
    if (r.left() > 0) {
      const uint32_t n = r.u16();
      for (uint32_t i = 0; i < n && r.ok; ++i) {
        Subsample s;
        s.bytes_of_clear_data = r.u16();
        s.bytes_of_protected_data = r.u32();
        s.key_index = 1;
        info.subsamples.push_back(s);
      }
    }
  } else if (aux_info_type_parameter == 1) {
    const uint32_t iv_count = r.u16();
    for (uint32_t i = 0; i < iv_count && r.ok; ++i) {
      const uint32_t pos = r.u16();
      if (pos == 0 || pos > protection.keys.size())
        return fail("multi_subindex_IV outside the key list");
      const SampleKeyInfo& key = protection.keys[pos - 1];
      AesBlock iv{};
      if (key.constant_iv || key.per_sample_iv_size == 0 || key.per_sample_iv_size > iv.size())
        return fail("IV listed for a key without a per-sample IV");
      r.bytes(key.per_sample_iv_size, iv.data());
      info.ivs[pos - 1] = iv;
    }
    const uint32_t n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; ++i) {
      Subsample s;
      s.key_index = r.u16();
      s.bytes_of_clear_data = r.u16();
      s.bytes_of_protected_data = r.u32();
      info.subsamples.push_back(s);
    }
  } else {
    return fail("unknown aux_info_type_parameter");
  }
  if (!r.ok)
    return fail("SAI shorter than its tables");
  if (r.left() != 0)
    return fail("SAI longer than its tables");
  return info;
}

bool decrypt_sample(const ProtectionStrategy& keys, const SampleDecryptionInfo& info,
                    std::vector<uint8_t>& sample, std::string* error) {
  auto fail = [&](const std::string& msg) {
    if (error)
      *error = msg;
    return false;
  };
  if (!info.protection.is_protected)
    return true;

  auto decrypt_range = [&](uint32_t key_pos, size_t start, size_t len) {
    if (key_pos == 0 || key_pos > info.protection.keys.size())
      return fail("subsample refers to a key outside the key list");
    if (start > sample.size() || len > sample.size() - start)
      return fail("subsample runs past the end of the sample");
    const SampleKeyInfo& k = info.protection.keys[key_pos - 1];
    const Key* key = keys.get_decryption_info(k.kid);
    if (!key)
      return fail("no key for the KID of the sample");
    AesBlock iv{};
    if (k.constant_iv) {
      iv = *k.constant_iv;
    } else if (info.ivs[key_pos - 1]) {
      iv = *info.ivs[key_pos - 1];
    } else {
      return fail("no IV for the key of the subsample");
    }
    if (!cbcs_crypt_range(key->cek, iv, info.protection.pattern, sample.data() + start, len, false))
      return fail("AES-CBC failed");
    return true;
  };

  if (info.subsamples.empty())
    return decrypt_range(1, 0, sample.size());

  size_t offset = 0;
  for (const Subsample& s : info.subsamples) {
    const size_t start = offset + s.bytes_of_clear_data;
    if (s.bytes_of_protected_data > 0 &&
        !decrypt_range(s.key_index, start, s.bytes_of_protected_data))
      return false;
    offset = start + s.bytes_of_protected_data;
  }
  if (offset != sample.size())
    return fail("subsample table does not cover the sample");
  return true;
}

}  // namespace av2_obu
