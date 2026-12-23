// SPDX-License-Identifier: GPL-3.0-or-later
// Collectors fuer den Jailbreak-Stack ausserhalb von ShadowMount+: Autoload-Listen (Payload Manager, WebKit-Autoloader),
// ELF-Dateien (abgebrochene Uebertragung), nanoDNS-Log, etaHEN. Nur lesen.
#include "medic/collectors.hpp"
#include "medic/readtail.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <regex>
#include <set>
#include <sstream>
#include <utility>

namespace medic {
namespace {

using json = nlohmann::json;

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string join_path(const std::string& dir, const std::string& name) {
    return (!dir.empty() && dir.back() == '/') ? dir + name : dir + "/" + name;
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) out.push_back(std::move(line));
    return out;
}

constexpr std::size_t kMaxLogLines = 20000;
constexpr std::size_t kMaxLogBytes = 4u << 20;

// ---- Autoload-Listen -----------------------------------------------------------------------------------------------

constexpr const char* kPldmgrDir = "/data/pldmgr";
constexpr const char* kPldmgrList = "/data/pldmgr/autoload.txt";
constexpr const char* kLoaderDir = "/data/ps5_autoloader";
constexpr const char* kLoaderList = "/data/ps5_autoloader/autoload.txt";

// Payload Manager (src/autoload.c, config.c; Quelltext 0.5.1 und 0.6.x): "!<ms>" = Wartezeit, jede andere Zeile ein Eintrag;
// "#" ist dort KEIN Kommentar. Die Liste muss strikt sein, sonst startet die ganze Sequenz nicht.
constexpr std::size_t kPldmgrMaxBytes = 4095;
constexpr std::size_t kPldmgrMaxLine = 511;
constexpr long kPldmgrMaxDelayMs = 3600000;

// "/a/b/../c" -> "/a/c" (nur Text; Eintraege wie "../etaHEN/etaHEN.elf" zeigen aus dem Autoloader-Ordner hinaus, die Dateisicht lehnt ".." ab).
std::string resolve_dots(const std::string& path) {
    std::vector<std::string> parts;
    std::size_t i = 0;
    while (i <= path.size()) {
        std::size_t j = path.find('/', i);
        if (j == std::string::npos) j = path.size();
        const std::string seg = path.substr(i, j - i);
        if (seg == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (!seg.empty() && seg != ".") {
            parts.push_back(seg);
        }
        i = j + 1;
    }
    std::string out;
    for (const auto& s : parts) out += "/" + s;
    return out.empty() ? "/" : out;
}

void add_problem(json& arr, const char* kind, const std::string& file, const std::string& detail) {
    arr.push_back({{"kind", kind}, {"file", file}, {"detail", detail}});
}

bool all_digits(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); });
}

// Gemeinsame Pruefungen fuer beide Listen: doppelte Eintraege, "elfldr" ohne Wartezeit davor dem naechsten Eintrag, Payload Updater nicht am Ende.
// entries = (Eintrag, Zeile); `after_elfldr` = Eintrag direkt hinter einem Loader ohne "!<ms>" dazwischen.
void check_sequence(json& problems, const std::string& file, const std::vector<std::string>& lines) {
    std::set<std::string> seen;
    bool prev_was_elfldr = false;
    for (const auto& l : lines) {
        if (l.empty()) continue;
        if (l[0] == '!') {
            prev_was_elfldr = false;
            continue;
        }
        if (!seen.insert(l).second) add_problem(problems, "duplicate", file, l);
        if (prev_was_elfldr) add_problem(problems, "elfldr_no_delay", file, l);
        prev_was_elfldr = lower(l).find("elfldr") != std::string::npos;
    }
    // Payload Updater (knutwurst/ps5-plmgr-autoupdate): seine Anleitung verlangt ihn am Ende der Liste. Dahinter duerfen nur noch Wartezeiten stehen.
    const auto upd = std::find_if(lines.begin(), lines.end(), [](const std::string& l) { return !l.empty() && l[0] != '!' && lower(l).find("plmgr-autoupdate") != std::string::npos; });
    if (upd != lines.end())
        for (auto it = std::next(upd); it != lines.end(); ++it)
            if (!it->empty() && (*it)[0] != '!' && lower(*it).find("plmgr-autoupdate") == std::string::npos) {
                add_problem(problems, "updater_not_last", file, *upd);
                break;
            }
}

void collect_pldmgr_autoload(const IFileSystem& fs, Facts& f, json& problems) {
    std::string cfg;
    if (fs.read_file(join_path(kPldmgrDir, "pldmgr_config.txt"), cfg)) {
        for (const auto& l : split_lines(cfg)) {
            const std::string t = trim(l);
            if (t.rfind("AUTOLOAD_ENABLED=", 0) == 0 && all_digits(t.substr(17)) && t.size() <= 19) f.set("pldmgr.autoload_enabled", std::atoi(t.c_str() + 17));
        }
    }
    std::string text;
    if (!fs.read_file(kPldmgrList, text)) return;

    if (text.size() > kPldmgrMaxBytes) add_problem(problems, "syntax", kPldmgrList, "Datei groesser als 4095 Byte");
    if (text.find('\0') != std::string::npos) add_problem(problems, "syntax", kPldmgrList, "enthaelt ein NUL-Zeichen");

    std::vector<std::string> lines;
    for (const auto& raw : split_lines(text)) {
        const std::string l = trim(raw);
        if (l.empty()) continue;
        if (l.size() > kPldmgrMaxLine) add_problem(problems, "syntax", kPldmgrList, ">511");
        else if (l[0] == '!' && (!all_digits(l.substr(1)) || l.size() > 9 || std::atol(l.c_str() + 1) > kPldmgrMaxDelayMs))
            add_problem(problems, "syntax", kPldmgrList, "Wartezeit ungueltig: " + l);
        else if (l[0] != '!' && l.find(',') != std::string::npos)
            add_problem(problems, "syntax", kPldmgrList, "Komma in einer Zeile: " + l);
        lines.push_back(l);
    }
    int entries = 0;
    for (const auto& l : lines)
        if (l[0] != '!') ++entries;
    f.set("pldmgr.autoload_entries", entries);
    check_sequence(problems, kPldmgrList, lines);

    // Payload Manager 0.6: ein Eintrag "local/<name>" bzw. "repo/<name>" ist ein Ordner unter payloads/ mit einer .elf darin.
    // Das Layout gilt, wenn payloads/.layout existiert; in aelteren Versionen standen dort nur Dateinamen.
    if (fs.exists(join_path(kPldmgrDir, "payloads/.layout"))) {
        for (const auto& l : lines) {
            if (l[0] == '!' || (l.rfind("local/", 0) != 0 && l.rfind("repo/", 0) != 0)) continue;
            const std::string dir = join_path(join_path(kPldmgrDir, "payloads"), l);
            bool has_elf = false;
            for (const auto& e : fs.list_dir(dir))
                if (!e.is_dir && lower(e.name).size() > 4 && lower(e.name).compare(lower(e.name).size() - 4, 4, ".elf") == 0) has_elf = true;
            if (!has_elf) add_problem(problems, "missing_slot", kPldmgrList, l);
        }
    }
}

// WebKit-Autoloader (itsPLK/ps5-unified-autoloader, src/main.c): "#" leitet einen Kommentar ein (auch hinter Text), "@sync" ist
// eine Anweisung, "!<ms>" eine Wartezeit; sonst ein Dateiname relativ zum Autoloader-Ordner oder ein absoluter Pfad.
// Namen sind case-sensitiv.
void collect_loader_autoload(const IFileSystem& fs, json& problems) {
    std::string text;
    if (!fs.read_file(kLoaderList, text)) return;
    std::vector<std::string> lines;
    for (const auto& raw : split_lines(text)) {
        std::string l = raw;
        if (const auto c = l.find('#'); c != std::string::npos) l.erase(c);
        l = trim(l);
        if (l.empty() || l[0] == '@') continue;
        lines.push_back(l);
    }
    check_sequence(problems, kLoaderList, lines);
    const auto names = fs.list_dir(kLoaderDir);
    for (const auto& l : lines) {
        if (l[0] == '!') continue;
        const std::string path = resolve_dots(l[0] == '/' ? l : join_path(kLoaderDir, l));
        if (fs.exists(path)) continue;
        bool case_only = false;
        if (l[0] != '/')
            for (const auto& e : names)
                if (!e.is_dir && lower(e.name) == lower(l)) case_only = true;
        add_problem(problems, case_only ? "entry_case" : "missing_file", kLoaderList, l);
    }
    // Mit autoload.txt startet der Autoloader den Payload Manager nicht mehr von selbst; er laeuft nur, wenn pldmgr.elf in der
    // Liste steht (README itsPLK/ps5-bdjb-autoloader und ps5_lua_autoloader). Liegt pldmgr.elf im Ordner, fehlt aber in der
    // Liste, war das meist nicht gewollt: der Payload Manager fehlt nach jedem Start.
    const bool listed = std::any_of(lines.begin(), lines.end(), [](const std::string& l) { return l[0] != '!' && lower(l).find("pldmgr") != std::string::npos; });
    if (!listed)
        for (const auto& e : names)
            if (!e.is_dir && lower(e.name) == "pldmgr.elf") add_problem(problems, "pldmgr_not_listed", kLoaderList, e.name);
}

// ---- ELF-Dateien ---------------------------------------------------------------------------------------------------

constexpr std::size_t kMaxElfChecks = 400;

std::uint64_t le(const std::string& b, std::size_t off, int bytes) {
    std::uint64_t v = 0;
    for (int i = bytes - 1; i >= 0; --i) v = (v << 8) | static_cast<unsigned char>(b[off + static_cast<std::size_t>(i)]);
    return v;
}

// "ok", "too_small", "not_elf" (falsche Kennung, z. B. eine HTML-Fehlerseite), "truncated" (Programm-Header reichen ueber das
// Dateiende: die Pruefung des Loaders elfldr_sanity_check) oder "unreadable".
std::string elf_state(const IFileSystem& fs, const std::string& path, std::uint64_t size) {
    std::string h;
    // Groesse 0: eine wirklich leere Datei (abgebrochene Uebertragung) ist "too_small"; existiert sie nicht (haengender Link, stat fehlgeschlagen), ist es ein Lesefehler
    if (size == 0) return fs.exists(path) ? "too_small" : "unreadable";
    if (!fs.read_range(path, 0, 64, h)) return "unreadable";  // Lesefehler (Rechte) ist kein Befund
    if (size < 64 || h.size() < 64) return "too_small";
    if (std::memcmp(h.data(), "\x7f" "ELF", 4) != 0 || h[4] != 2) return "not_elf";
    const std::uint64_t phoff = le(h, 0x20, 8), phentsize = le(h, 0x36, 2), phnum = le(h, 0x38, 2);
    if (phnum == 0) return "ok";
    if (phentsize < 56 || phnum > 128 || phoff > size || phoff + phnum * phentsize > size) return "truncated";
    std::string ph;
    if (!fs.read_range(path, phoff, static_cast<std::size_t>(phnum * phentsize), ph)) return "unreadable";  // Lesefehler ist kein Befund "abgebrochene Uebertragung"
    if (ph.size() < phnum * phentsize) return "truncated";
    std::uint64_t end = 0;
    for (std::uint64_t i = 0; i < phnum; ++i) {
        const std::size_t base = static_cast<std::size_t>(i * phentsize);
        end = std::max(end, le(ph, base + 8, 8) + le(ph, base + 32, 8));
    }
    return end > size ? "truncated" : "ok";
}

bool is_elf_name(const std::string& n) {
    const std::string l = lower(n);
    return l.size() > 4 && l.compare(l.size() - 4, 4, ".elf") == 0;
}

void find_elfs(const IFileSystem& fs, const std::string& dir, int depth, json& out) {
    if (out.size() >= kMaxElfChecks) return;
    for (const auto& e : fs.list_dir(dir)) {
        if (out.size() >= kMaxElfChecks) return;
        const std::string path = join_path(dir, e.name);
        if (e.is_dir) {
            if (depth > 0 && e.name[0] != '.') find_elfs(fs, path, depth - 1, out);
        } else if (is_elf_name(e.name)) {
            out.push_back({{"path", path}, {"state", elf_state(fs, path, e.size)}, {"size", e.size}});
        }
    }
}

void collect_elfs(const IFileSystem& fs, Facts& f) {
    json files = json::array();
    find_elfs(fs, "/data/pldmgr/payloads", 3, files);
    find_elfs(fs, kLoaderDir, 0, files);
    find_elfs(fs, "/data/etaHEN", 1, files);
    find_elfs(fs, "/data/homebrew", 1, files);
    for (int i = 0; i < 8; ++i) find_elfs(fs, "/mnt/usb" + std::to_string(i), 0, files);
    json broken = json::array();
    for (const auto& e : files)
        if (e["state"] != "ok" && e["state"] != "unreadable") broken.push_back({{"path", e["path"]}, {"reason", e["state"]}});
    f.set("payload.elf_files", std::move(files));
    f.set("payload.broken_elfs", std::move(broken));
}

// ---- nanoDNS und etaHEN ----------------------------------------------------------------------------------------------

// Das nanoDNS-Log enthaelt jede DNS-Abfrage samt Domain und Client-IP. Als Beleg steht je Art nur die Fehlerzeile, bei "all upstreams failed for
// <Domain>" ohne die Domain und bei der nanodns.ini ohne die eingetragenen Werte (Zeilennummer und Grund genuegen); Abfragezeilen gelangen nie in Fakten (Formate aus nanoDNS main.c, v0.1 bis v0.4).
// Gemeldet wird nur, was JETZT noch gilt (Marc, 23. Dez. 2026: der Hinweis kam nach jedem Ruhemodus, obwohl nanoDNS laengst wieder antwortete):
//  - eine Antwort eines Upstream-Servers ("response via=<IPv4>", steht in jeder Fassung im Log) hebt fruehere Fehlschlaege auf,
//  - ein geoeffneter Port ("listening on", "listening socket restored on") hebt einen frueheren bind-Fehler auf,
//  - ein neuer Start von nanoDNS (Kopfzeile "NanoDNS v") hebt alles auf (v0.1 haengt ans alte Log an),
//  - ein Log von vor diesem Start der Konsole sagt nichts ueber jetzt.
// Warnungen zu IPv6 ("IPv6 listener unavailable", "IPv6 bind") sind kein Fehler der nanodns.ini: nanoDNS laeuft ohne IPv6 weiter.
// nanodns.upstream_failed_now = Fehlschlaege seit der letzten Antwort, nanodns.upstream_line, nanodns.port_blocked (Zeile), nanodns.config_lines[],
// nanodns.log.problems[]: kind (upstream|bind|warning), count, line
void collect_nanodns(const Platform& p, Facts& f) {
    static const char* kLog = "/data/nanodns/nanodns.log";
    const IFileSystem& fs = p.fs();
    const std::int64_t start = session_start(p), mt = fs.mtime(kLog);
    if (start > 0 && mt > 0 && mt + 120 < start) return;
    std::string text;
    if (!read_tail(fs, kLog, kMaxLogBytes, text)) return;
    static const std::regex answer(R"(^\[nanodns\] response via=[0-9])");
    static const std::regex bind(R"(^\[nanodns\] bind\(.*\) failed)");
    static const std::regex listening(R"(^\[nanodns\] (listening on|listening socket restored on) [0-9])");
    static const std::regex config(R"(^\[nanodns\] warning: .*\.ini:[0-9]+ )");
    static const std::regex address(R"(bind\([^)]*\))"), value("'[^']*'");  // eingetragene Werte (Adressen, Domainmuster) bleiben aus dem Beleg
    int upstream = 0, binds = 0, warnings = 0;
    std::string bind_line, warn_line;
    json config_lines = json::array();
    auto lines = split_lines(text);
    for (std::size_t i = lines.size() > kMaxLogLines ? lines.size() - kMaxLogLines : 0; i < lines.size(); ++i) {
        std::string& l = lines[i];
        cap_line(l);
        if (l.rfind("NanoDNS v", 0) == 0) {
            upstream = binds = warnings = 0;
            config_lines = json::array();
        } else if (l.rfind("[nanodns] all upstreams failed for ", 0) == 0) {
            ++upstream;
        } else if (std::regex_search(l, answer)) {
            upstream = 0;
        } else if (std::regex_search(l, bind)) {
            ++binds;
            bind_line = std::regex_replace(l, address, "bind(…:53)").substr(0, 200);
        } else if (std::regex_search(l, listening)) {
            binds = 0;
        } else if (std::regex_search(l, config)) {
            ++warnings;
            warn_line = std::regex_replace(l.substr(0, 400), value, "'…'");
            if (config_lines.size() < 5) config_lines.push_back(warn_line);
        }
    }
    const std::string up_line = "[nanodns] all upstreams failed";  // die Domain der Abfrage bleibt aussen vor
    json problems = json::array();
    if (upstream) problems.push_back({{"kind", "upstream"}, {"count", upstream}, {"line", up_line}});
    if (binds) problems.push_back({{"kind", "bind"}, {"count", binds}, {"line", bind_line}});
    if (warnings) problems.push_back({{"kind", "warning"}, {"count", warnings}, {"line", warn_line}});
    f.set("nanodns.log.problems", std::move(problems));
    f.set("nanodns.upstream_failed_now", upstream);
    if (upstream) f.set("nanodns.upstream_line", up_line + " (" + std::to_string(upstream) + "x)");
    if (binds) f.set("nanodns.port_blocked", bind_line);
    if (!config_lines.empty()) f.set("nanodns.config_lines", std::move(config_lines));
}

// etaHEN (Source Code/daemon): config.ini mit "Game_rest_kill=1" beendet beim Ruhemodus das offene Spiel; der Daemon schreibt
// "main etaHEN has crashed" ins etaHEN.log (bzw. legt etaHEN_crash.log an) und loescht beides beim naechsten Start.
void collect_etahen(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    std::string cfg;
    if (fs.read_file("/data/etaHEN/config.ini", cfg)) {
        for (const auto& raw : split_lines(cfg)) {
            const std::string l = trim(raw);
            if (l.empty() || l[0] == '#' || l[0] == ';' || l[0] == '[') continue;
            const auto eq = l.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = lower(trim(l.substr(0, eq))), val = trim(l.substr(eq + 1));
            if (key == "game_rest_kill") f.set("etahen.game_rest_kill", val == "1" ? 1 : 0);
            if (key == "util_rest_kill") f.set("etahen.util_rest_kill", val == "1" ? 1 : 0);
        }
    }
    std::string log;
    // Nur der naechste Start von etaHEN raeumt die Spuren weg. Stammen sie von vor dem letzten Hochfahren, sagen sie ueber jetzt nichts (zwei Minuten Spielraum).
    const auto current = [&](const char* path) {
        const std::int64_t boot = session_start(p), mt = fs.mtime(path);
        return !(boot > 0 && mt > 0 && mt + 120 < boot);
    };
    const bool crashed = (fs.exists("/data/etaHEN/etaHEN_crash.log") && current("/data/etaHEN/etaHEN_crash.log")) ||
                         (current("/data/etaHEN/etaHEN.log") && read_tail(fs, "/data/etaHEN/etaHEN.log", 1u << 20, log) && log.find("main etaHEN has crashed") != std::string::npos);
    if (crashed) f.set("etahen.crashed", true);
}

std::vector<std::string> fs_list(const IFileSystem& fs, const std::string& dir) {
    std::vector<std::string> v;
    for (const auto& e : fs.list_dir(dir)) v.push_back(e.name);
    return v;
}

// ---- Installationsdatei der Systemsoftware auf USB ------------------------------------------------------------------
// Die PS5 installiert von USB aus <Laufwerk>/PS5/UPDATE/PS5UPDATE.PUP (FAT32/exFAT, Anleitung von Sony zum abgesicherten Modus).
// Liegt die Datei auf einem Stick, der an der Konsole steckt, genuegt ein falscher Tastendruck im abgesicherten Modus. Gesucht wird
// ohne Ruecksicht auf Gross-/Kleinschreibung (exFAT/FAT32 unterscheiden sie nicht), nur auf /mnt/usb0..7.
std::string find_child(const IFileSystem& fs, const std::string& dir, const char* name, bool want_dir) {
    for (const auto& e : fs.list_dir(dir))
        if (e.is_dir == want_dir && lower(e.name) == name) return join_path(dir, e.name);
    return {};
}

void collect_update_files(const IFileSystem& fs, Facts& f) {
    json files = json::array();
    for (int i = 0; i < 8; ++i) {
        const std::string ps5 = find_child(fs, "/mnt/usb" + std::to_string(i), "ps5", true);
        if (ps5.empty()) continue;
        const std::string upd = find_child(fs, ps5, "update", true);
        if (upd.empty()) continue;
        for (const auto& e : fs.list_dir(upd))
            if (!e.is_dir && lower(e.name) == "ps5update.pup") files.push_back({{"path", join_path(upd, e.name)}, {"dir", upd}, {"size", e.size}});
    }
    f.set("update.pup_files", std::move(files));
}

// ---- Dateien im Platzhalter eines abgezogenen Laufwerks ---------------------------------------------------------------
// Ohne Laufwerk ist /mnt/usbN bzw. /mnt/extN nur ein kleiner Platzhalter (tmpfs) auf der Systempartition (getfsstat an der Test-Konsole, 9. Nov. 2026).
// Was dort hineingeschrieben wird, liegt nicht auf dem Laufwerk und fuellt die kleine Partition (PS5 Cooling Center 1.90.0 sperrt das deshalb).
// storage.placeholder_files[].{drive,count,desc}; nur bei ausdruecklichem tmpfs, eine fehlende Speicherangabe sagt nichts.
void collect_placeholder_files(const Platform& p, Facts& f) {
    json out = json::array();
    for (const auto& s : p.sys().storage()) {
        if (s.fstype != "tmpfs") continue;
        bool drive = false;
        for (const char* pre : {"/mnt/usb", "/mnt/ext"}) {
            const std::string pr = pre;
            if (s.mount.compare(0, pr.size(), pr) != 0 || s.mount.size() == pr.size()) continue;
            drive = std::all_of(s.mount.begin() + static_cast<long>(pr.size()), s.mount.end(), [](unsigned char c) { return std::isdigit(c); });
        }
        if (!drive) continue;
        const auto entries = fs_list(p.fs(), s.mount);
        if (entries.empty()) continue;
        std::string names;
        for (std::size_t i = 0; i < entries.size() && i < 3; ++i) names += (i ? ", " : "") + entries[i];
        if (entries.size() > 3) names += ", ...";
        out.push_back({{"drive", s.mount}, {"count", entries.size()}, {"desc", s.mount + ": " + std::to_string(entries.size()) + " (" + names + ")"}});
    }
    f.set("storage.placeholder_files", std::move(out));
}

}  // namespace

// Layout des Payload Managers (ab 0.6: Datei payloads/.layout mit "2") und lose ELF-Dateien direkt in payloads/. Der Entwickler
// (itsPLK/ps5-payload-manager #135): lose abgelegte Payloads liefen frueher nur zufaellig ueber einen losen rekursiven Scan.
// pldmgr.layout, pldmgr.loose_elfs[].{name,path}
void collect_pldmgr_layout(const IFileSystem& fs, Facts& f) {
    const std::string dir = "/data/pldmgr/payloads";
    std::string layout;
    if (fs.read_file(dir + "/.layout", layout) && layout.size() <= 16) f.set("pldmgr.layout", trim(layout));
    json loose = json::array();
    for (const auto& e : fs.list_dir(dir))
        if (!e.is_dir && is_elf_name(e.name) && loose.size() < 50) loose.push_back({{"name", e.name}, {"path", join_path(dir, e.name)}});
    f.set("pldmgr.loose_elfs", std::move(loose));
}

// autoload.problems[].{kind,file,detail}, pldmgr.autoload_enabled, pldmgr.autoload_entries
void collect_autoload(const Platform& p, Facts& f) {
    json problems = json::array();
    collect_pldmgr_autoload(p.fs(), f, problems);
    collect_pldmgr_layout(p.fs(), f);
    collect_loader_autoload(p.fs(), problems);
    f.set("autoload.problems", std::move(problems));
}

// payload.elf_files[].{path,state,size}, payload.broken_elfs[].{path,reason}
void collect_payload_files(const Platform& p, Facts& f) { collect_elfs(p.fs(), f); }

// AniketosHEN uebernimmt beim ersten Start die Daten von OnionHEN und schreibt je Versuch eine Zeile nach migration.log
// ("time=... status=<s> attempt=<n> from=... config=<c> ... [error=\"...\" detail=...]"; source/libonion_platform/source/migrate.c). Medic liest nur die
// letzte Zeile, und nur solange die Marke fuer den fertigen Umzug fehlt.
//   aniketoshen.migration_status   failed | gave-up | completed | busy | skipped | ...
//   aniketoshen.migration_config   none | kept-existing | migrated | rejected | failed
//   aniketoshen.migration_desc     "<Pfad>: <Zeile>" (Zeile hoechstens 400 Zeichen)
static void collect_aniketos_migration(const IFileSystem& fs, Facts& f) {
    for (const char* path : {"/data/AniketosHEN/migration.log", "/user/data/AniketosHEN/migration.log"}) {
        std::string tail;
        if (!read_tail(fs, path, 4096, tail)) continue;
        std::string line;
        std::istringstream in(tail);
        for (std::string l; std::getline(in, l);) {
            if (!l.empty() && l.back() == '\r') l.pop_back();
            if (l.rfind("time=", 0) == 0) line = l;
        }
        if (line.empty()) continue;
        if (line.size() > 400) line.resize(400);
        auto field = [&](const char* key) -> std::string {
            const std::string k = std::string(" ") + key + "=";
            const auto at = line.find(k);
            if (at == std::string::npos) return {};
            const auto b = at + k.size();
            return line.substr(b, line.find(' ', b) - b);
        };
        const std::string status = field("status");
        if (status.empty()) continue;
        f.set("aniketoshen.migration_status", status);
        if (const std::string c = field("config"); !c.empty()) f.set("aniketoshen.migration_config", c);
        f.set("aniketoshen.migration_desc", std::string(path) + ": " + line);
        return;
    }
}

// Werkzeuge, die sich gegenseitig oder sich selbst im Weg stehen (Quelltexte gelesen am 21. Dez. 2026, docs/RULES.md "Konflikte zwischen Werkzeugen").
//   tools.port_8888_shared    Web File Manager und zftpd laufen beide; beide wollen Port 8888 fuer ihre Weboberflaeche
//   cheatrunner.port_desc     "<Log>: <Meldung>": die laufende Fassung von CheatRunner bekam ihren Port nicht, eine alte haelt ihn noch
//   pldmgr.updater_desc       "<Log>: <Meldung>": der letzte Lauf des Payload Updaters brach ab, ohne etwas zu tun
static void collect_tool_conflicts(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    auto runs = [&](const char* name) {
        const json* r = f.get("proc.running");
        return r && r->is_array() && std::find(r->begin(), r->end(), json(name)) != r->end();
    };
    if (runs("web-file-mgr") && runs("zftpd")) f.set("tools.port_8888_shared", "Web File Manager + zftpd: Port 8888");

    // Letzte passende Meldung hinter dem letzten Sitzungsanfang. "" als Meldung in `marks` loescht eine fruehere (es ging danach doch).
    auto last_mark = [&](const char* path, const char* session, std::initializer_list<std::pair<const char*, const char*>> marks) {
        std::string tail, found;
        if (!read_tail(fs, path, 64 * 1024, tail)) return found;
        std::istringstream in(tail);
        for (std::string l; std::getline(in, l);) {
            if (l.find(session) != std::string::npos) found.clear();
            for (const auto& [text, shown] : marks)
                if (l.find(text) != std::string::npos) found = shown;
        }
        return found.empty() ? found : std::string(path) + ": " + found;
    };
    // CheatRunner schreibt beim Start selbst einen Sitzungskopf; laeuft es, gehoert die letzte Sitzung im Log also zu diesem Prozess.
    if (runs("cheatrunner"))
        if (const std::string d = last_mark("/data/cheatrunner/logs.txt", "--- CheatRunner ",
                                            {{"still in use after retries", "still in use after retries"},
                                             {"older instance is still answering", "older instance is still answering"},
                                             {"Listening on:", ""}});
            !d.empty())
            f.set("cheatrunner.port_desc", d);
    if (const std::string d = last_mark("/data/ps5-plmgr-autoupdate/update.log", "Z started",
                                        {{"the Payload API is turned off", "the Payload API is turned off"},
                                         {"Payload Manager API not reachable", "Payload Manager API not reachable"},
                                         {"nothing is updated until that is fixed", "nothing is updated until that is fixed"}});
        !d.empty())
        f.set("pldmgr.updater_desc", d);
}

// Werkzeuge, die zusaetzliche Controller bzw. Bluetooth-Geraete an die Konsole bringen (Quelltexte gelesen am 21. Dez. 2026, docs/RULES.md "Controller-Werkzeuge").
//   pad.tools[]           {name, desc}: AnyPad/OmniPad (Dateien in /data/anypad: diesen Ordner benutzen AnyPad, OmniPad PS5 und OmniPad CE gemeinsam; "OmniPad CE" nur,
//                         wenn das Protokoll seine Startzeile hat), HearBridge (Prozess hearbridge oder Ordner /data/hearbridge)
//   omnipad.version       Fassung aus der letzten Startzeile von /data/anypad/anypad.log ("OmniPad CE v1.7.5 (Build ..."); nur OmniPad CE schreibt sie so
//   omnipad.old_desc      "<Log>: OmniPad CE v<Fassung>", wenn die Fassung aelter als 1.7.4 ist
// Xbox360 Receiver bleibt aussen vor: er haengt sich nur in laufende Spiele ein (libScePad der Spielprozesse), nicht in den Controller-Test.
static bool version_older(const std::string& v, const std::string& than) {
    auto parts = [](const std::string& x) {
        std::vector<long> out;
        std::istringstream in(x);
        for (std::string t; std::getline(in, t, '.');) out.push_back(std::atol(t.c_str()));
        return out;
    };
    return parts(v) < parts(than);  // lexikografisch, kuerzere Listen davor: "1.7" < "1.7.4"
}

void collect_pad_tools(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    json tools = json::array();
    auto first_file = [&](std::initializer_list<const char*> paths) -> std::string {
        for (const char* q : paths)
            if (fs.exists(q)) return q;
        return {};
    };
    const std::string omni = first_file({"/data/anypad/anypad.log", "/data/anypad/omnipad.pid", "/data/anypad/omnipad_bt.db"});
    if (!omni.empty()) {
        std::string omni_name = "AnyPad/OmniPad";
        // Die Fassung steht in jeder Startzeile des angehaengten Protokolls: die letzte gilt (nur die Zahl, hoechstens 16 Zeichen)
        std::string tail;
        if (read_tail(fs, "/data/anypad/anypad.log", 64 * 1024, tail)) {
            static const std::string key = "OmniPad CE v";
            std::string ver;
            for (std::size_t at = tail.find(key); at != std::string::npos; at = tail.find(key, at + key.size())) {
                std::string v;
                for (std::size_t i = at + key.size(); i < tail.size() && v.size() < 16 && (std::isdigit(static_cast<unsigned char>(tail[i])) || tail[i] == '.'); ++i) v += tail[i];
                if (!v.empty() && std::isdigit(static_cast<unsigned char>(v[0]))) ver = v;
            }
            if (!ver.empty()) {
                omni_name = "OmniPad CE";
                f.set("omnipad.version", ver);
                if (version_older(ver, "1.7.4")) f.set("omnipad.old_desc", std::string("/data/anypad/anypad.log: OmniPad CE v") + ver);
            }
        }
        tools.push_back({{"name", omni_name}, {"desc", omni_name + ": " + omni}});
    }
    bool hb_running = false;
    if (const json* r = f.get("proc.running"); r && r->is_array()) hb_running = std::find(r->begin(), r->end(), json("hearbridge")) != r->end();
    const std::string hb = hb_running ? std::string("Prozess hearbridge") : first_file({"/data/hearbridge/headset.ini", "/data/hearbridge/port", "/data/hearbridge/tile.ver", "/data/hearbridge/adapter"});
    if (!hb.empty()) tools.push_back({{"name", "HearBridge"}, {"desc", "HearBridge: " + hb}});
    // PoorDS4 (ItsBlurf/PoorDS4, GPL-3.0): Bruecke fuer den drahtlosen DualShock 4, ELF-Payload; seine Dateien liegen unter /data/poords4/ (README und Release-Notizen,
    // Stand 20. Dez. 2026). Der Ordner allein ohne Inhalt zaehlt nicht. Prozessname und Port sind nicht belegt, darum nur dieses Merkmal.
    if (fs.is_dir("/data/poords4")) {
        const auto entries = fs.list_dir("/data/poords4");
        if (!entries.empty()) tools.push_back({{"name", "PoorDS4"}, {"desc", "PoorDS4: /data/poords4/" + entries.front().name}});  // die Datei als Beleg (Export schreibt genau sie)
    }
    f.set("pad.tools", std::move(tools));
}

// nanodns.log.*, etahen.*
// Werkzeuge der Szene, die Medic nur erkennt und nennt (Recherche 20. Dez. 2026, Quellen in docs/RULES.md "Szene-Werkzeuge"). Nur Datei-Merkmale und
// Prozessnamen (bei BBHEN eine Protokollzeile), keine Ports. Je Liste {name, desc}; desc nennt das Merkmal.
//   hen.variants[]       OnionHEN (bzw. BBHEN), AniketosHEN, nexHEN, HyperHEN (Medic prueft bisher nur etaHEN)
//   smp.kraken_build     ShadowMount+ mit eingebautem Kraken (Vov4k957/shadowmountplus-kraken): Cache /data/shadowmount/kraken/<ID>/.smp-kraken-*
//   tools.seen[]         Hilfsprogramme ohne Fehlerbild (App Title, Discord-RPC, PlayTime, WelcomeHubActivator, temps-bundle)
//   tools.debuggers[]    Debugger (ps5-remote-debugger)
//   jb.entries[]         Jailbreak-Einstiege mit Spuren auf der Konsole (Y2JB, LiteJB)
static void collect_scene_tools(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    std::set<std::string> procs;
    if (const json* r = f.get("proc.running"); r && r->is_array())
        for (const auto& n : *r)
            if (n.is_string()) procs.insert(n.get<std::string>());
    auto any_file = [&](std::initializer_list<const char*> paths) -> std::string {
        for (const char* q : paths)
            if (fs.exists(q)) return q;
        return {};
    };
    auto add = [](json& arr, const std::string& name, const std::string& mark) {
        if (!mark.empty()) arr.push_back({{"name", name}, {"desc", name + ": " + mark}});
    };
    json hens = json::array(), tools = json::array(), dbg = json::array(), jb = json::array();
    // AniketosHEN (xS3Cx/AniketosHEN, Abwandlung von OnionHEN): eigener Ordner. Nach dem Umzug bleibt /data/OnionHEN absichtlich als Sicherung liegen
    // (docs/aniketoshen-migration.md); mit der Marke .migrated_from_OnionHEN gilt er nicht mehr als eigene Installation.
    const std::string aniketos = any_file({"/data/AniketosHEN/config.ini", "/data/AniketosHEN/AniketosHEN.log", "/data/AniketosHEN/migration.log", "/user/data/AniketosHEN/config.ini"});
    const bool onion_migrated = !any_file({"/data/AniketosHEN/.migrated_from_OnionHEN", "/user/data/AniketosHEN/.migrated_from_OnionHEN"}).empty();
    if (!onion_migrated) {
        // BBHEN (ibmk15uchiha-dev/BBHEN) nutzt dieselben Pfade wie OnionHEN. Unterscheidbar nur an einer eigenen Protokollzeile seiner Ladesperre
        // (HomeReloadGuard, nur bei eingeschaltetem Protokoll); ohne sie steht es als OnionHEN in der Liste.
        std::string log, mark = any_file({"/data/OnionHEN/config.ini", "/data/OnionHEN/OnionHEN.log", "/user/data/OnionHEN/config.ini"});
        const bool bb = read_tail(fs, "/data/OnionHEN/OnionHEN.log", 256 * 1024, log) && log.find("waiting for input quiescence") != std::string::npos;
        add(hens, bb ? "BBHEN" : "OnionHEN", bb ? std::string("/data/OnionHEN/OnionHEN.log") : mark);
    }
    add(hens, "AniketosHEN", aniketos);
    if (!aniketos.empty() && !onion_migrated) collect_aniketos_migration(fs, f);
    {
        std::string m = procs.count("nexhen daemon") ? std::string("Prozess nexHEN Daemon") : any_file({"/data/nexHEN/config.ini", "/data/nexHEN/logs/daemon.txt"});
        add(hens, "nexHEN", m);
    }
    add(hens, "HyperHEN", any_file({"/data/HyperHEN/config.ini", "/data/HyperHEN/HyperHEN.log", "/user/data/HyperHEN/config.ini"}));
    bool kraken_build = false;
    for (const auto& e : fs.list_dir("/data/shadowmount/kraken"))
        if (e.is_dir && (fs.exists("/data/shadowmount/kraken/" + e.name + "/.smp-kraken-source") || fs.exists("/data/shadowmount/kraken/" + e.name + "/.smp-kraken-built"))) {
            kraken_build = true;
            break;
        }
    f.set("smp.kraken_build", kraken_build);
    add(tools, "App Title", procs.count("app title") ? std::string("Prozess App Title") : any_file({"/data/AppTitle/config.ini"}));
    add(tools, "PS5 Discord RPC", any_file({"/data/ps5-discord-rpc/config.ini"}));
    add(tools, "PlayTime", any_file({"/data/playtime_app.db.bak"}));
    add(tools, "WelcomeHubActivator", any_file({"/system_data/priv/mms/app.bckdb"}));
    add(tools, "temps-bundle", any_file({"/data/temps-bundle.cfg"}));
    add(dbg, "ps5-remote-debugger", any_file({"/data/ps5-remote-debugger/nids.csv", "/data/ps5-remote-debugger/dumps"}));
    add(jb, "Y2JB", any_file({"/user/download/PPSA01650/download0.dat", "/user/download/PPSA01651/download0.dat", "/user/download/PPSA01652/download0.dat"}));
    add(jb, "LiteJB", fs.is_dir("/user/app/LITE00001") ? std::string("/user/app/LITE00001") : std::string());
    f.set("hen.variants", std::move(hens));
    f.set("tools.seen", std::move(tools));
    f.set("tools.debuggers", std::move(dbg));
    f.set("jb.entries", std::move(jb));
}

void collect_helpers(const Platform& p, Facts& f) {
    collect_nanodns(p, f);
    collect_etahen(p, f);
    collect_update_files(p.fs(), f);
    collect_placeholder_files(p, f);
    collect_scene_tools(p, f);
    collect_tool_conflicts(p, f);
    collect_pad_tools(p, f);
}

}  // namespace medic
