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

#include <av2_cenc/protection.h>

#include <fstream>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include <av2_obu/core/logging.h>

namespace av2_obu {

namespace {

using json = nlohmann::json;

struct ParseError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Exactly 32 hex digits; dashes are ignored so UUID-style KIDs are accepted.
Bytes16 parse_hex16(const json& j, const std::string& field) {
  if (!j.is_string()) throw ParseError(field + " must be a hex string");
  Bytes16 out{};
  size_t nibbles = 0;
  for (char c : j.get<std::string>()) {
    if (c == '-') continue;
    int v = hex_val(c);
    if (v < 0 || nibbles >= 32) throw ParseError(field + " must be exactly 32 hex digits");
    out[nibbles / 2] = static_cast<uint8_t>(out[nibbles / 2] << 4 | v);
    ++nibbles;
  }
  if (nibbles != 32) throw ParseError(field + " must be exactly 32 hex digits");
  return out;
}

std::vector<uint8_t> parse_hex_bytes(const json& j, const char* name) {
  if (!j.is_string()) throw ParseError(std::string(name) + " must be a hex string");
  const std::string s = j.get<std::string>();
  if (s.size() % 2 != 0) throw ParseError(std::string(name) + " must have an even number of digits");
  std::vector<uint8_t> out;
  for (size_t i = 0; i < s.size(); i += 2) {
    try {
      size_t used = 0;
      out.push_back(static_cast<uint8_t>(std::stoul(s.substr(i, 2), &used, 16)));
      if (used != 2) throw std::invalid_argument("");
    } catch (const std::exception&) {
      throw ParseError(std::string(name) + " is not hex");
    }
  }
  return out;
}

std::optional<uint8_t> opt_layer(const json& j, const char* name) {
  auto it = j.find(name);
  if (it == j.end()) return std::nullopt;
  if (!it->is_number_unsigned() || it->get<uint64_t>() > 255)
    throw ParseError(std::string(name) + " must be an integer in [0,255]");
  return static_cast<uint8_t>(it->get<uint64_t>());
}

std::string quad_str(uint8_t x, uint8_t m, uint8_t t, uint8_t tg) {
  return std::to_string(x) + ":" + std::to_string(m) + ":" + std::to_string(t) + ":" +
         std::to_string(tg);
}

}  // namespace

std::optional<std::string> ProtectionStrategy::parse_specification(const std::string& spec_path) {
  keys_.clear();
  rules_.clear();
  pssh_.clear();
  try {
    std::ifstream f(spec_path);
    if (!f) throw ParseError("cannot open keyspec '" + spec_path + "'");
    json doc = json::parse(f, nullptr, /*allow_exceptions=*/true);

    if (doc.value("scheme", "cbcs") != "cbcs") throw ParseError("only scheme 'cbcs' is supported");
    if (doc.contains("pattern")) {
      const json& p = doc["pattern"];
      auto crypt = p.value("crypt", 1);
      auto skip = p.value("skip", 9);
      if (crypt < 0 || crypt > 15 || skip < 0 || skip > 15)
        throw ParseError("pattern crypt/skip must be in [0,15]");
      crypt_ = static_cast<uint8_t>(crypt);
      skip_ = static_cast<uint8_t>(skip);
    }

    if (!doc.contains("keys") || !doc["keys"].is_array() || doc["keys"].empty())
      throw ParseError("'keys' must be a non-empty array");
    for (const json& jk : doc["keys"]) {
      Key k;
      if (!jk.contains("kid") || !jk.contains("cek")) throw ParseError("key needs kid and cek");
      k.kid = parse_hex16(jk["kid"], "kid");
      k.cek = parse_hex16(jk["cek"], "cek");
      const bool has_const = jk.contains("constant_iv");
      const bool has_iv = jk.contains("iv") || jk.contains("per_sample_iv_size");
      if (has_const == has_iv)
        throw ParseError("key must set either constant_iv, or per_sample_iv_size with iv");
      if (has_const) {
        k.constant_iv = parse_hex16(jk["constant_iv"], "constant_iv");
      } else {
        if (!jk.contains("iv") || !jk.contains("per_sample_iv_size"))
          throw ParseError("per-sample IV needs both per_sample_iv_size and iv");
        auto sz = jk["per_sample_iv_size"].get<int>();
        if (sz != 8 && sz != 16) throw ParseError("per_sample_iv_size must be 8 or 16");
        k.per_sample_iv_size = static_cast<uint8_t>(sz);
        k.iv = parse_hex16(jk["iv"], "iv");
      }
      if (get_decryption_info(k.kid)) throw ParseError("duplicate kid in keys");
      keys_.push_back(k);
    }

    if (!doc.contains("layer_key_association") || !doc["layer_key_association"].is_array())
      throw ParseError("'layer_key_association' must be an array");
    for (const json& jr : doc["layer_key_association"]) {
      LayerRule r;
      r.xlayer_id = opt_layer(jr, "xlayer_id");
      r.mlayer_id = opt_layer(jr, "mlayer_id");
      r.tlayer_id = opt_layer(jr, "tlayer_id");
      r.tile_group_idx = opt_layer(jr, "tile_group_idx");
      if (!r.xlayer_id && (r.mlayer_id || r.tlayer_id || r.tile_group_idx))
        throw ParseError("mlayer_id/tlayer_id/tile_group_idx require xlayer_id");
      r.mask = static_cast<uint8_t>((r.xlayer_id ? 8 : 0) | (r.mlayer_id ? 4 : 0) |
                                    (r.tlayer_id ? 2 : 0) | (r.tile_group_idx ? 1 : 0));
      for (uint8_t b = r.mask; b; b &= b - 1) ++r.specificity;

      if (!jr.contains("protected") || !jr["protected"].is_boolean())
        throw ParseError("rule needs boolean 'protected'");
      r.is_protected = jr["protected"].get<bool>();
      if (r.is_protected) {
        if (!jr.contains("kid")) throw ParseError("protected rule needs kid");
        Bytes16 kid = parse_hex16(jr["kid"], "rule kid");
        const Key* k = get_decryption_info(kid);
        if (!k) throw ParseError("rule references unknown kid");
        r.key_idx = static_cast<size_t>(k - keys_.data());
      } else if (jr.contains("kid")) {
        throw ParseError("rule with protected=false must not set kid");
      }

      for (const LayerRule& o : rules_)
        if (o.mask == r.mask && o.xlayer_id == r.xlayer_id && o.mlayer_id == r.mlayer_id &&
            o.tlayer_id == r.tlayer_id && o.tile_group_idx == r.tile_group_idx)
          throw ParseError("duplicate layer_key_association pattern");
      rules_.push_back(r);
    }

    if (doc.contains("pssh")) {
      if (!doc["pssh"].is_array()) throw ParseError("'pssh' must be an array");
      for (const json& jp : doc["pssh"]) {
        PsshSpec p;
        if (!jp.contains("system_id")) throw ParseError("pssh entry needs system_id");
        p.system_id = parse_hex16(jp["system_id"], "system_id");
        if (jp.contains("kids")) {
          if (!jp["kids"].is_array()) throw ParseError("pssh kids must be an array");
          for (const json& jk : jp["kids"]) p.kids.push_back(parse_hex16(jk, "pssh kid"));
        }
        if (jp.contains("data")) p.data = parse_hex_bytes(jp["data"], "pssh data");
        pssh_.push_back(std::move(p));
      }
    }
  } catch (const json::exception& e) {
    keys_.clear();
    rules_.clear();
    pssh_.clear();
    return std::string("keyspec JSON error: ") + e.what();
  } catch (const ParseError& e) {
    keys_.clear();
    rules_.clear();
    pssh_.clear();
    return std::string("keyspec error: ") + e.what();
  }
  return std::nullopt;
}

bool ProtectionStrategy::get_protection_info(uint8_t x, uint8_t m, uint8_t t, uint8_t tg,
                                             EncryptionSettings& out, std::string& err) const {
  const LayerRule* best = nullptr;
  for (const LayerRule& r : rules_) {
    if (r.xlayer_id && *r.xlayer_id != x) continue;
    if (r.mlayer_id && *r.mlayer_id != m) continue;
    if (r.tlayer_id && *r.tlayer_id != t) continue;
    if (r.tile_group_idx && *r.tile_group_idx != tg) continue;
    if (!best || r.specificity > best->specificity ||
        (r.specificity == best->specificity && r.mask > best->mask))
      best = &r;
  }
  if (!best) {
    err = "no keyspec rule matches x:m:t:tg = " + quad_str(x, m, t, tg) +
          "; add a catch-all rule (protected=false to leave clear)";
    return false;
  }
  out.is_protected = best->is_protected;
  out.key = best->is_protected ? &keys_[best->key_idx] : nullptr;
  return true;
}

bool ProtectionStrategy::get_default_protection(EncryptionSettings& out, std::string& err) const {
  for (const LayerRule& r : rules_) {
    if (r.mask != 0) continue;
    out.is_protected = r.is_protected;
    out.key = r.is_protected ? &keys_[r.key_idx] : nullptr;
    return true;
  }
  err = "keyspec has no catch-all rule (no layer fields) to use as the track default";
  return false;
}

const Key* ProtectionStrategy::get_decryption_info(const Bytes16& kid) const {
  for (const Key& k : keys_)
    if (k.kid == kid) return &k;
  return nullptr;
}

std::optional<ProtectionStrategy> load_keyspec(const std::string& spec_path) {
  ProtectionStrategy ps;
  if (auto err = ps.parse_specification(spec_path)) {
    LIB_ERROR("{}", *err);
    return std::nullopt;
  }
  return ps;
}

}  // namespace av2_obu
