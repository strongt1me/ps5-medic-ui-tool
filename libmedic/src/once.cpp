// SPDX-License-Identifier: GPL-3.0-or-later
#include "medic/once.hpp"

#include "medic/jsondump.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>

namespace medic {

using json = nlohmann::json;

SeenMap load_seen(const IFileSystem& fs) {
    SeenMap out;
    std::string text;
    if (!fs.read_file(kSeenPath, text) || text.size() > (4u << 20)) return out;
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object() || !j.contains("rules") || !j["rules"].is_object()) return out;
    for (auto it = j["rules"].begin(); it != j["rules"].end(); ++it) {
        if (it.key().empty() || !it.value().is_array() || out.size() >= 500) continue;
        auto& v = out[it.key()];
        for (const auto& e : it.value())
            if (e.is_string()) v.push_back(e.get<std::string>());
        if (v.size() > kSeenPerRule) v.erase(v.begin(), v.end() - static_cast<std::ptrdiff_t>(kSeenPerRule));
    }
    return out;
}

bool save_seen(Platform& p, const SeenMap& seen) {
    IFileSystemRW* rw = p.fs_rw();
    if (!rw) return false;
    json rules = json::object();
    for (const auto& [id, items] : seen) rules[id] = items;
    return rw->write_file(kSeenPath, dump_safe(json{{"version", 1}, {"rules", rules}}, 1) + "\n");
}

bool apply_once(std::vector<Finding>& findings, SeenMap& seen) {
    bool changed = false;
    std::vector<Finding> out;
    out.reserve(findings.size());
    for (auto& f : findings) {
        if (!f.once) {
            out.push_back(std::move(f));
            continue;
        }
        auto& known = seen[f.rule_id];
        const std::set<std::string> have(known.begin(), known.end());
        // Ohne Beleg steht die Regel selbst fuer das Ereignis (leerer Eintrag): einmal gezeigt, dann nicht mehr
        const std::vector<std::string> items = f.evidence.empty() ? std::vector<std::string>{std::string()} : f.evidence;
        std::vector<std::string> fresh;
        for (const auto& e : items)
            if (!have.count(e)) fresh.push_back(e);
        if (fresh.empty()) continue;
        known.insert(known.end(), fresh.begin(), fresh.end());
        if (known.size() > kSeenPerRule) known.erase(known.begin(), known.end() - static_cast<std::ptrdiff_t>(kSeenPerRule));
        changed = true;
        if (!f.evidence.empty()) f.evidence = std::move(fresh);
        out.push_back(std::move(f));
    }
    findings = std::move(out);
    return changed;
}

}  // namespace medic
