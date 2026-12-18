// SPDX-License-Identifier: GPL-3.0-or-later
#include "medic/once.hpp"

#include "medic/jsondump.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace medic {

using json = nlohmann::json;

namespace {

// Stelle eines Zaehlers " - <Ziffern>x" (gefolgt von "," oder dem Ende) ab `from`: Anfang und Ende in [b, e), sonst false. Ohne std::regex (auf der Konsole teuer).
bool find_count(const std::string& item, std::size_t from, std::size_t& b, std::size_t& e) {
    for (std::size_t i = from; i + 3 < item.size(); ++i) {
        if (item.compare(i, 3, " - ") != 0) continue;
        std::size_t j = i + 3;
        while (j < item.size() && item[j] >= '0' && item[j] <= '9') ++j;
        if (j > i + 3 && j < item.size() && item[j] == 'x' && (j + 1 == item.size() || item[j + 1] == ',')) {
            b = i;
            e = j + 1;
            return true;
        }
    }
    return false;
}

void trim_list(std::vector<std::string>& v) {
    if (v.size() > kSeenPerRule) v.erase(v.begin(), v.end() - static_cast<std::ptrdiff_t>(kSeenPerRule));
}

}  // namespace

std::string once_group(const Finding& f) { return f.evidence_path.empty() ? f.rule_id : f.evidence_path; }

std::string once_key(const std::string& item) {
    std::string out;
    out.reserve(item.size());
    std::size_t pos = 0, b = 0, e = 0;
    while (find_count(item, pos, b, e)) {
        out.append(item, pos, b - pos);
        pos = e;
    }
    out.append(item, pos, std::string::npos);
    return out;
}

long once_count(const std::string& item) {
    std::size_t b = 0, e = 0;
    if (!find_count(item, 0, b, e)) return -1;
    long v = 0;
    for (std::size_t i = b + 3; i + 1 < e && v < 100000000; ++i) v = v * 10 + (item[i] - '0');
    return v;
}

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
        trim_list(v);
    }
    return out;
}

bool save_seen(Platform& p, const SeenMap& seen) {
    IFileSystemRW* rw = p.fs_rw();
    if (!rw || !keep_unreadable_json(p.fs(), *rw, kSeenPath)) return false;
    json rules = json::object();
    for (const auto& [id, items] : seen)
        if (!items.empty()) rules[id] = items;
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
        const std::string group = once_group(f);
        // Bekannte Schluessel mit dem hoechsten gemerkten Zaehler; -1: (auch) ohne Zaehler gemerkt, dann macht ein Zaehler nichts mehr neu
        std::map<std::string, long> known;
        const auto note = [&](const std::string& item) {
            const long c = once_count(item);
            const auto [it, fresh] = known.emplace(once_key(item), c);
            if (!fresh) it->second = (it->second < 0 || c < 0) ? -1 : std::max(it->second, c);
        };
        if (const auto it = seen.find(group); it != seen.end())
            for (const auto& e : it->second) note(e);
        if (group != f.rule_id)  // Listen aus Testfassungen vor 0.6.2, die je Regel-ID merkten
            if (const auto it = seen.find(f.rule_id); it != seen.end())
                for (const auto& e : it->second) note(e);
        // Ohne Beleg steht die Regel selbst fuer das Ereignis: einmal gezeigt, dann nicht mehr
        const std::vector<std::string> items = f.evidence.empty() ? std::vector<std::string>{"#" + f.rule_id} : f.evidence;
        std::vector<std::string> fresh;
        for (const auto& e : items) {
            const long c = once_count(e);
            const auto it = known.find(once_key(e));
            if (it != known.end() && !(c >= 0 && it->second >= 0 && c > it->second)) continue;  // schon gezeigt und der Zaehler nicht gestiegen
            fresh.push_back(e);
            note(e);
        }
        if (fresh.empty()) continue;
        auto& list = seen[group];
        list.insert(list.end(), fresh.begin(), fresh.end());
        trim_list(list);
        changed = true;
        if (!f.evidence.empty()) f.evidence = std::move(fresh);
        out.push_back(std::move(f));
    }
    findings = std::move(out);
    return changed;
}

}  // namespace medic
