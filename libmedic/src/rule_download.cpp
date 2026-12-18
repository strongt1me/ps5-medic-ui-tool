// SPDX-License-Identifier: GPL-3.0-or-later
#include "medic/rule_download.hpp"

#include "medic/rule_update.hpp"
#include "medic/sha256.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <sstream>

namespace medic {

namespace {

constexpr int kTimeoutMs = 15000;
// Alle Abrufe zusammen (Regeln, Signatur, Fehlercodes, Signatur): die Oberflaeche wartet synchron, also hoechstens so lange (vorher bis zu 4 x 15 s)
constexpr int kTotalMs = 30000;

std::string trim(const std::string& s) {
    std::size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

bool valid_timestamp(const std::string& ts) {
    return !ts.empty() && ts.size() <= 40 &&
           std::all_of(ts.begin(), ts.end(), [](unsigned char c) { return std::isalnum(c) || c == '-' || c == '_'; });
}

std::string dir_file(const char* name) { return std::string(kRulesUpdateDir) + "/" + name; }

}  // namespace

std::string configured_value(const IFileSystem& fs, const std::string& key) {
    std::string text;
    if (!fs.read_file(kConfigPath, text)) return {};
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) text.erase(0, 3);  // UTF-8-BOM (Windows-Editor): sonst wuerde der Schluessel der ersten Zeile nicht erkannt
    std::istringstream in(text);
    std::string line, value;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        if (trim(line.substr(0, eq)) == key) {  // die letzte Zeile gilt
            value = trim(line.substr(eq + 1));
            if (value.size() >= 2 && (value[0] == '"' || value[0] == '\'') && value.back() == value[0]) value = trim(value.substr(1, value.size() - 2));  // update_url="http://..."
        }
    }
    return value;
}

std::string configured_update_url(const IFileSystem& fs) { return configured_value(fs, "update_url"); }

std::string effective_update_url(const IFileSystem& fs) {
    if (configured_value(fs, "update_source") == "default") return kDefaultUpdateUrl;  // Einstellung "Standardquelle": update_url bleibt stehen, wird aber nicht benutzt
    const std::string url = configured_update_url(fs);
    return url.empty() ? std::string(kDefaultUpdateUrl) : url;
}

bool set_config_value(Platform& p, const std::string& key, const std::string& value) {
    IFileSystemRW* rw = p.fs_rw();
    if (!rw || key.empty() || key.find_first_of("=\r\n") != std::string::npos || value.find_first_of("\r\n") != std::string::npos) return false;
    std::string text;
    if (!p.fs().read_file(kConfigPath, text) && p.fs().exists(kConfigPath)) return false;  // nicht lesbar: die Einstellungen nicht ueberschreiben
    std::istringstream in(text);
    std::string line, out;
    bool done = false;
    while (std::getline(in, line)) {
        const std::string t = trim(line);
        const auto eq = t.find('=');
        if (!t.empty() && t[0] != '#' && t[0] != ';' && eq != std::string::npos && trim(t.substr(0, eq)) == key) {
            if (!done) out += key + "=" + value + "\n";  // die erste Zeile ersetzen, weitere Zeilen mit demselben Schluessel entfallen
            done = true;
            continue;
        }
        out += line + "\n";
    }
    if (!done) out += key + "=" + value + "\n";
    rw->make_dirs("/data/ps5medic");
    return rw->write_file(kConfigPath, out);
}

RuleDownloadResult download_rule_update(Platform& p, IHttpClient& http, const std::string& base_url, const std::string& timestamp,
                                        const std::vector<TrustedKey>* verify_keys) {
    RuleDownloadResult r;
    if (base_url.empty()) {
        r.error = "no_url";
        return r;
    }
    HttpUrl parsed;
    if (!parse_http_url(base_url, parsed, r.error)) return r;  // bad_url
    if (!p.fs_rw()) {
        r.error = "no_write";
        return r;
    }
    if (!valid_timestamp(timestamp)) {
        r.error = "bad_timestamp";
        return r;
    }

    // Ein '#' oder '?' in der Adresse haengt der Dateiname sonst hinter Fragment oder Abfrage ("http://h/x#f/rules.json"): beide Abrufe gingen an dieselbe Adresse
    if (base_url.find_first_of("#?") != std::string::npos) {
        r.error = "bad_url";
        return r;
    }
    const auto started = std::chrono::steady_clock::now();
    auto budget = [&]() {  // Zeit fuer den naechsten Abruf: hoechstens kTimeoutMs, zusammen hoechstens kTotalMs
        const long long used = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        return static_cast<int>(std::max(0LL, std::min<long long>(kTimeoutMs, kTotalMs - used)));
    };
    // 1. Beide Dateien in den Speicher holen. Scheitert eine, bleibt der Dateibaum unberuehrt.
    struct Item {
        const char* name;
        std::size_t max;
        std::string body;
    } items[] = {{"rules.json", kMaxRulesBytes, {}}, {"rules.json.sig", kMaxSigBytes, {}}};
    for (auto& it : items) {
        r.file = it.name;
        if (budget() < 500) {
            r.error = "net_timeout";
            return r;
        }
        const HttpResponse resp = http.get(join_url(base_url, it.name), it.max, budget());
        if (!resp.error.empty()) {
            r.error = "net_" + resp.error;
            r.detail = resp.detail;
            return r;
        }
        r.http_status = resp.status;
        if (resp.status != 200) {
            r.error = "http_status";
            return r;
        }
        it.body = resp.body;
    }
    r.file.clear();
    r.http_status = 0;
    if (verify_keys) {  // Signatur vor jedem Schreiben pruefen (siehe rule_download.hpp)
        switch (verify_rules_signature(items[0].body, items[1].body, *verify_keys).result) {
            case SigResult::Valid: break;
            case SigResult::Malformed: r.error = "sig_malformed"; return r;
            case SigResult::UnknownKey: r.error = "sig_unknown_key"; return r;
            case SigResult::BadSignature: r.error = "sig_invalid"; return r;
        }
    }

    // 2. Was schon im Update-Ordner liegt, beiseite legen (nie loeschen), damit die neue Datei nicht mit alten Resten gemischt wird.
    const std::string aside = dir_file("replaced") + "/" + timestamp;
    // Liegt genau diese Fassung schon im Update-Ordner (frueherer Abruf, als "nicht neuer" liegen geblieben), bleibt sie liegen: sonst legte jeder
    // Druck auf "Herunterladen" eine weitere Kopie nach replaced/ (rund 0,5 MB je Abruf), und nichts raeumt dort auf.
    const auto unchanged = [&](const char* name, const std::string& body) {
        std::string cur;
        return p.fs().read_range(dir_file(name), 0, body.size() + 1, cur) && cur == body;
    };
    const bool same_rules = unchanged(items[0].name, items[0].body) && unchanged(items[1].name, items[1].body) && !p.fs().exists(dir_file("rules.json.sha256"));
    if (!same_rules) {
        for (const char* name : {"rules.json", "rules.json.sha256", "rules.json.sig"})
            if (p.fs().exists(dir_file(name)) && !p.fs_rw()->rename(dir_file(name), aside + "/" + name)) {
                r.error = "write_failed";
                r.file = name;
                return r;
            }

        // 3. Erst die Regeln, dann die Signatur. Bricht es dazwischen ab, fehlt der Signatur-Partner: check_rule_update lehnt das
        //    ab ("no_checksum"), es wird nie etwas ungeprueft angenommen.
        for (auto& it : items) {
            if (!p.fs_rw()->write_file(dir_file(it.name), it.body)) {
                r.error = "write_failed";
                r.file = it.name;
                return r;
            }
        }
    }

    // Spur im Protokoll (update.log): nur Zeitpunkt, Adresse und Pruefsumme. Der Typ stoert die Rollback-Logik nicht.
    std::string log;
    if (p.fs().read_file(kRulesUpdateLog, log) || !p.fs().exists(kRulesUpdateLog)) {  // ein nicht lesbares Protokoll bleibt unberuehrt
        if (!log.empty() && log.back() != '\n') log += '\n';
        log += nlohmann::json({{"type", "rules_download"}, {"ts", timestamp}, {"url", base_url}, {"bytes", items[0].body.size()}, {"sha256", sha256_hex(items[0].body)}}).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
        p.fs_rw()->write_file(kRulesUpdateLog, log);
    }

    r.ok = true;
    r.bytes = items[0].body.size();

    // 4. Fehlercodes: optional, beide Dateien oder keine. Ein Fehler hier macht den Regel-Download nicht ungueltig.
    Item codes[] = {{"error_codes.json", kMaxRulesBytes, {}}, {"error_codes.json.sig", kMaxSigBytes, {}}};
    bool offered = true;
    for (auto& it : codes) {
        if (budget() < 500) {
            r.codes_error = "net_timeout";
            r.codes_file = it.name;
            offered = false;
            break;
        }
        const HttpResponse resp = http.get(join_url(base_url, it.name), it.max, budget());
        if (!resp.error.empty()) {
            r.codes_error = "net_" + resp.error;
            r.codes_file = it.name;
            offered = false;
            break;
        }
        if (resp.status != 200) {
            offered = false;
            if (&it != &codes[0] || resp.status != 404) {  // 404 bei der Datei selbst: der Server bietet keine Fehlercodes an
                r.codes_error = "http_status";
                r.codes_file = it.name;
            }
            break;
        }
        it.body = resp.body;
    }
    if (!offered) return r;
    if (verify_keys && verify_rules_signature(codes[0].body, codes[1].body, *verify_keys).result != SigResult::Valid) {
        r.codes_error = "sig_invalid";
        r.codes_file = codes[0].name;
        return r;
    }
    const bool same_codes = unchanged(codes[0].name, codes[0].body) && unchanged(codes[1].name, codes[1].body) && !p.fs().exists(dir_file("error_codes.json.sha256"));
    if (!same_codes) {
        for (const char* name : {"error_codes.json", "error_codes.json.sha256", "error_codes.json.sig"})
            if (p.fs().exists(dir_file(name)) && !p.fs_rw()->rename(dir_file(name), aside + "/" + name)) {
                r.codes_error = "write_failed";
                r.codes_file = name;
                return r;
            }
        for (auto& it : codes)
            if (!p.fs_rw()->write_file(dir_file(it.name), it.body)) {
                r.codes_error = "write_failed";
                r.codes_file = it.name;
                return r;
            }
    }
    std::string log2;
    if (p.fs().read_file(kRulesUpdateLog, log2) || !p.fs().exists(kRulesUpdateLog)) {
        if (!log2.empty() && log2.back() != '\n') log2 += '\n';
        log2 += nlohmann::json({{"type", "error_codes_download"}, {"ts", timestamp}, {"url", base_url}, {"bytes", codes[0].body.size()}, {"sha256", sha256_hex(codes[0].body)}}).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
        p.fs_rw()->write_file(kRulesUpdateLog, log2);
    }
    r.codes_ok = true;
    return r;
}

}  // namespace medic
