// SPDX-License-Identifier: GPL-3.0-or-later
#include "medic/rule_latest.hpp"

#include "medic/rule_download.hpp"  // kMaxSigBytes
#include "medic/rules.hpp"          // compare_versions

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>

namespace medic {

namespace {

// Eine db_version besteht aus Ziffern und Punkten (z. B. 2026.11.83), hoechstens 24 Zeichen, beginnt und endet mit einer Ziffer.
bool valid_version(const std::string& v) {
    if (v.empty() || v.size() > 24 || !std::isdigit(static_cast<unsigned char>(v.front())) || !std::isdigit(static_cast<unsigned char>(v.back()))) return false;
    return std::all_of(v.begin(), v.end(), [](unsigned char c) { return std::isdigit(c) || c == '.'; });
}

}  // namespace

RuleLatest fetch_rule_latest(IHttpClient& http, const std::string& base_url, const std::vector<TrustedKey>& keys, int timeout_ms) {
    RuleLatest out;
    if (base_url.empty()) {
        out.error = "no_url";
        return out;
    }
    auto get = [&](const std::string& name, std::size_t max, std::string& body) {
        const HttpResponse r = http.get(join_url(base_url, name), max, timeout_ms);
        if (!r.error.empty()) {
            out.error = "net_" + r.error;
            return false;
        }
        if (r.status != 200) {
            out.error = "http_status";
            return false;
        }
        body = r.body;
        return true;
    };
    std::string text, sig;
    if (!get("latest.json", kMaxLatestBytes, text) || !get("latest.json.sig", kMaxSigBytes, sig)) return out;
    switch (verify_rules_signature(text, sig, keys).result) {
        case SigResult::Valid: break;
        case SigResult::Malformed: out.error = "sig_malformed"; return out;
        case SigResult::UnknownKey: out.error = "sig_unknown_key"; return out;
        default: out.error = "sig_invalid"; return out;
    }
    try {
        const nlohmann::json j = nlohmann::json::parse(text);
        if (!j.is_object() || !j.contains("schema") || !j["schema"].is_number_integer() || j["schema"].get<int>() != 1 || !j.contains("rules") || !j["rules"].is_string()) {
            out.error = "bad_format";
            return out;
        }
        const std::string rules = j["rules"].get<std::string>();
        std::string codes;
        if (j.contains("error_codes")) {
            if (!j["error_codes"].is_string()) {
                out.error = "bad_format";
                return out;
            }
            codes = j["error_codes"].get<std::string>();
        }
        if (!valid_version(rules) || (!codes.empty() && !valid_version(codes))) {
            out.error = "bad_format";
            return out;
        }
        out.rules = rules;
        out.error_codes = codes;
        out.ok = true;
    } catch (const std::exception&) {
        out.error = "bad_format";
    }
    return out;
}

bool rule_version_newer(const std::string& offered, const std::string& current) {
    return valid_version(offered) && (current.empty() || compare_versions(offered, current) > 0);
}

std::string make_latest_json(const std::string& rules_version, const std::string& codes_version) {
    nlohmann::json j;
    j["schema"] = 1;
    j["rules"] = rules_version;
    if (!codes_version.empty()) j["error_codes"] = codes_version;
    return j.dump() + "\n";
}

}  // namespace medic
