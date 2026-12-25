// SPDX-License-Identifier: GPL-3.0-or-later
#include "medic/collectors.hpp"
#include "medic/pfs.hpp"
#include "medic/image_reader.hpp"
#include "medic/history.hpp"
#include "medic/selftest.hpp"

#include "medic/readtail.hpp"
#include "medic/report.hpp"
#include "medic/rules.hpp"
#include "medic/sqlite_check.hpp"
#include "medic/title_catalog.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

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

std::string extension_of(const std::string& name) {
    auto pos = name.rfind('.');
    return pos == std::string::npos || pos == 0 ? std::string() : lower(name.substr(pos));
}

// Scanpfad aus der config.ini bereinigen: mehrere Schraegstriche hintereinander sind einer, der am Ende faellt weg ("/" bleibt).
std::string clean_scanpath(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (const char c : raw)
        if (c != '/' || out.empty() || out.back() != '/') out += c;
    while (out.size() > 1 && out.back() == '/') out.pop_back();
    return out;
}

bool starts_with_dir(const std::string& path, std::string dir) {
    while (dir.size() > 1 && dir.back() == '/') dir.pop_back();  // "/data/homebrew/" im Scanpfad ist derselbe Ordner wie "/data/homebrew"
    return path == dir || (path.size() > dir.size() && path.compare(0, dir.size(), dir) == 0 && path[dir.size()] == '/');
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(std::move(line));
    }
    return out;
}

// Namen klein geschrieben und ohne ".elf": geladene Payloads erscheinen auf der Konsole als "kstuff.elf",
// "shadowmountplus.elf" (erster Konsolenlauf), die Regeln vergleichen den Namen ohne Endung.
std::string normalize_proc_name(const std::string& n) {
    std::string name = lower(n);
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".elf") == 0) name.resize(name.size() - 4);
    return name;
}

// ---- ShadowMount+ -------------------------------------------------------

constexpr const char* kSmpDir = "/data/shadowmount";

// Standard-Scanpfade laut SM+ README (Reihenfolge: spezifischere Pfade zuerst).
// Eigene Pfade (scanpath / [scan] path) ersetzen diese Liste komplett.
std::vector<std::string> default_scan_paths() {
    std::vector<std::string> v = {"/data/homebrew", "/data/etaHEN/games"};
    std::vector<std::string> mounts = {"/mnt/ext0", "/mnt/ext1"};
    for (int i = 0; i < 8; ++i) mounts.push_back("/mnt/usb" + std::to_string(i));
    for (auto& m : mounts) {
        v.push_back(m + "/homebrew");
        v.push_back(m + "/etaHEN/games");
    }
    for (auto& m : mounts) v.push_back(m);
    return v;
}

const std::set<std::string> kImageExts = {".ffpfs", ".ffpfsc", ".exfat", ".ffpkg", ".dat"};

constexpr int kMaxScanLevel = 4;       // wie tief wir zur Faktensammlung suchen (Ebene 1 = direkt im Scanpfad)
constexpr std::size_t kMaxLogLines = 2000;
constexpr std::size_t kMaxLogBytes = 4u << 20;

struct IniLine {
    int line = 0;  // 1-basiert
    std::string section, key, value;
};

struct Config {
    json values = json::object();          // [section] key=value -> values[section][key]; ohne Sektion: values[key]
    std::vector<std::string> scanpaths;    // "scanpath=" (nur v1) und "[scan] path="
    bool v2 = false;                       // Sektion [config] vorhanden: Format v2 (1.7beta12)
    std::vector<IniLine> lines;            // alle Schluessel-Zeilen in Dateireihenfolge (fuer die Pruefungen unten)
    std::vector<int> unreadable_lines;     // Zeilen, die weder Kommentar, Sektion noch "schluessel = wert" sind
};

std::string safe_key(std::string k) {
    std::replace(k.begin(), k.end(), '.', '_');  // Punkte wuerden Fakt-Pfade zerschneiden
    return k;
}

// Wert hinter dem '=' so lesen wie ShadowMount+ (src/sm_config_file.c): '#' und ';' leiten einen Kommentar ein (v1 und v2);
// ab Konfigurationsformat v2 (Sektion [config], 1.7beta12) kann ein Wert in Anfuehrungszeichen stehen, dann zaehlen '#' und ';'
// darin nicht, und ein Backslash maskiert das folgende Zeichen (Backslash, Anfuehrungszeichen).
std::string decode_ini_value(const std::string& raw, bool v2) {
    std::string v = trim(raw);
    if (v2 && !v.empty() && v[0] == '"') {
        std::string out;
        for (std::size_t i = 1; i < v.size(); ++i) {
            if (v[i] == '\\' && i + 1 < v.size()) {
                out += v[++i];
                continue;
            }
            if (v[i] == '"') break;
            out += v[i];
        }
        return out;
    }
    if (const auto c = v.find_first_of("#;"); c != std::string::npos) v.erase(c);
    return trim(v);
}

Config parse_ini(const std::string& text) {
    Config c;
    std::string section;
    bool v2 = false;  // wie SM+: eine Sektion [config] macht die Datei zu Format v2
    for (const auto& l : split_lines(text)) {
        const std::string t = lower(trim(l));
        if (t.rfind("[config]", 0) == 0) v2 = true;
    }
    c.v2 = v2;
    int line_no = 0;
    for (auto line : split_lines(text)) {
        ++line_no;
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line[0] == '[') {
            auto end = line.find(']');
            section = end == std::string::npos ? std::string() : safe_key(lower(trim(line.substr(1, end - 1))));
            continue;
        }
        auto eq = line.find('=');
        if (eq == std::string::npos) {
            c.unreadable_lines.push_back(line_no);
            continue;
        }
        std::string key = safe_key(lower(trim(line.substr(0, eq))));
        std::string val = decode_ini_value(line.substr(eq + 1), v2);
        c.lines.push_back({line_no, section, key, val});
        // Eine v2-Datei kennt "scanpath=" nicht mehr (SM+ ignoriert die Zeile, Antwort aus dem Quelltext 1.7beta12).
        if ((key == "scanpath" && !v2) || (section == "scan" && key == "path")) {
            if (!val.empty()) c.scanpaths.push_back(clean_scanpath(val));
            continue;
        }
        if (section.empty()) c.values[key] = val;
        else {
            if (!c.values.contains(section) || !c.values[section].is_object()) c.values[section] = json::object();
            c.values[section][key] = val;
        }
    }
    return c;
}

// Wert aus Sektion ([section] key) oder aelterem flachem Schluessel. In einer v2-Datei gilt der flache Schluessel nicht:
// SM+ 1.7beta12 liest nur bekannte Paare (Sektion, Schluessel) und ignoriert den Rest ("[CFG] unknown setting").
const json* cfg_value(const Config& c, const char* section, const char* key, const char* legacy_flat) {
    if (c.values.contains(section) && c.values[section].is_object() && c.values[section].contains(key))
        return &c.values[section][key];
    if (!c.v2 && legacy_flat && c.values.contains(legacy_flat) && c.values[legacy_flat].is_string()) return &c.values[legacy_flat];
    return nullptr;
}

// ---- Pruefungen einer v2-Datei nach den Regeln von ShadowMount+ 1.7beta12 -------------------------------------------
// (sm_config_mount.c: ein einziger ungueltiger Wert verwirft die ganze Konfiguration; beim Start beendet sich der Payload,
//  beim Reload bleibt der alte Stand. Unter v1/beta11 wurden ungueltige Werte nur uebersprungen.)

struct V1Map {
    const char* v1;       // flacher v1-Schluessel
    const char* section;  // v2-Sektion; nullptr = keine verifizierte Entsprechung
    const char* key;
    bool add;             // mehrere Zeilen (scanpath -> [scan] path)
};

// Entsprechungen, die SM+ bei der Umwandlung der Test-Konsole selbst geschrieben hat (config-v1-backup/config.ini gegen die
// neue config.ini, 9. Nov. 2026), dazu scanpath -> [scan] path laut Dokumentation. Alle anderen v1-Namen sind bekannt, aber
// ohne verifizierte Entsprechung: der Befund nennt sie, der Fix fasst sie nicht an.
const V1Map kV1Keys[] = {
    {"scan_depth", "scan", "depth", false},
    {"scanpath", "scan", "path", true},
    {"api_bind_address", "api", "bind_address", false},
    {"fan_target_temperature", "fan", "target_temperature", false},
    {"auto_remove_missing_games", "library", "remove_missing", false},
    {"auto_remove_missing_delay_seconds", "library", "remove_delay_seconds", false},
    {"update_emulators", "emulators", "update_enabled", false},
    {"fakelib_default_mode", "fakelib", "default_mode", false},
    {"recursive_scan", nullptr, nullptr, false},
    {"scan_interval_seconds", nullptr, nullptr, false},
    {"stability_wait_seconds", nullptr, nullptr, false},
    {"api_enabled", nullptr, nullptr, false},
    {"api_port", nullptr, nullptr, false},
    {"mount_read_only", nullptr, nullptr, false},
    {"force_mount", nullptr, nullptr, false},
    {"persistent_image_mounts", nullptr, nullptr, false},
    {"auto_remove_games_with_dlc", nullptr, nullptr, false},
    {"backport_fakelib", nullptr, nullptr, false},
    {"fakelib_mode", nullptr, nullptr, false},
    {"fakelib_exclude", nullptr, nullptr, false},
    {"emulators_path", nullptr, nullptr, false},
    {"image_ro", nullptr, nullptr, false},
    {"image_rw", nullptr, nullptr, false},
    {"image_sector", nullptr, nullptr, false},
    {"pfsc_direct_game", nullptr, nullptr, false},  // schrieb eine alte Fassung von Game Compressor (Issue juma-sayeh 12)
};

const V1Map* find_v1(const std::string& key) {
    for (const auto& m : kV1Keys)
        if (key == m.v1) return &m;
    return nullptr;
}

bool is_flag_value(const std::string& v) {
    const std::string s = lower(v);
    return s == "1" || s == "0" || s == "true" || s == "false" || s == "yes" || s == "no" || s == "on" || s == "off";
}

bool is_int_in(const std::string& v, long lo, long hi) {
    if (v.empty() || v.size() > 9 || !std::all_of(v.begin(), v.end(), [](unsigned char ch) { return std::isdigit(ch); })) return false;
    const long n = std::stol(v);
    return n >= lo && n <= hi;
}

// Liefert eine kurze Beschreibung ("[scan] depth = 3"), wenn SM+ die Datei wegen dieser Zeile ablehnen wuerde.
std::string invalid_v2_value(const IniLine& l) {
    struct Check {
        const char* section;
        const char* key;
        int kind;  // 0 = Wahrheitswert, 1 = Zahl lo..hi, 2 = "system" oder 50..91
        long lo, hi;
    };
    static const Check kChecks[] = {
        {"general", "debug", 0, 0, 0},          {"general", "quiet_mode", 0, 0, 0},
        {"emulators", "update_enabled", 0, 0, 0}, {"emulators", "auto_update_ampr", 0, 0, 0},
        {"library", "remove_missing", 0, 0, 0},  {"library", "remove_delay_seconds", 1, 1, 86400},
        {"scan", "depth", 1, 1, 2},              {"scan", "interval_seconds", 1, 1, 3600},
        {"scan", "stability_wait_seconds", 1, 0, 3600}, {"fan", "target_temperature", 2, 50, 91},
    };
    for (const auto& c : kChecks) {
        if (l.section != c.section || l.key != c.key) continue;
        const bool ok = c.kind == 0 ? is_flag_value(l.value) : c.kind == 1 ? is_int_in(l.value, c.lo, c.hi) : (lower(l.value) == "system" || is_int_in(l.value, c.lo, c.hi));
        if (!ok) return "[" + l.section + "] " + l.key + " = " + l.value;
    }
    return {};
}

// "1/true/yes/on" -> 1, "0/false/no/off" -> 0, sonst Default.
int parse_flag(const json* v, int def) {
    if (!v || !v->is_string()) return def;
    std::string s = lower(v->get<std::string>());
    if (s == "1" || s == "true" || s == "yes" || s == "on") return 1;
    if (s == "0" || s == "false" || s == "no" || s == "off") return 0;
    return def;
}

int parse_int(const json* v, int def) {
    if (!v || !v->is_string()) return def;
    const std::string s = v->get<std::string>();
    if (s.empty() || !std::all_of(s.begin(), s.end(), [](unsigned char ch) { return std::isdigit(ch); })) return def;
    return std::min(std::stoi(s.substr(0, 6)), 99);
}

std::string title_id_from_name(const std::string& name) {
    static const std::regex re("PPSA[0-9]{5}");
    std::smatch m;
    return std::regex_search(name, m, re) ? m.str() : std::string();
}

std::string app_title_name(const json& param, const std::string& fallback);

// Anzeigename aus der param.json eines Quellordners (leer, wenn nicht lesbar oder ohne Namen).
// Kleine Textdatei mit Obergrenze lesen: read_file laedt erst alles (bis 256 MiB), eine riesige param.json im Scanpfad liess den ganzen Sammler scheitern
bool read_capped(const IFileSystem& fs, const std::string& path, std::string& out, std::size_t max = 1u << 20) {
    out.clear();
    return fs.read_range(path, 0, max + 1, out) && out.size() <= max;
}

json game_param(const IFileSystem& fs, const std::string& game_dir) {
    std::string text;
    if (!read_capped(fs, join_path(game_dir, "sce_sys/param.json"), text)) return nullptr;
    return json::parse(text, nullptr, false);
}

std::string title_id_from_param(const json& j) {
    if (!j.is_object()) return {};
    for (const char* key : {"titleId", "title_id", "TITLE_ID"})
        if (j.contains(key) && j[key].is_string()) return j[key].get<std::string>();
    return {};
}

// Cluster-Groesse aus dem exFAT-Boot-Sektor (Offset 3: "EXFAT   ", 108: BytesPerSectorShift, 109: SectorsPerClusterShift).
// 0 = kein exFAT-Header erkennbar.
// Zusaetzlich die Laenge des Dateisystems (VolumeLength, Offset 72, in Sektoren; Microsoft exFAT-Spezifikation, Abschnitt Main Boot Sector):
// volume_bytes = VolumeLength << BytesPerSectorShift, 0 = Feld leer oder unplausibel (dann keine Laengenpruefung).
struct ExfatInfo {
    std::uint64_t cluster = 0, volume_bytes = 0;
};

ExfatInfo exfat_info(const IFileSystem& fs, const std::string& path) {
    ExfatInfo r;
    std::string b;
    if (!fs.read_range(path, 0, 512, b) || b.size() < 110) return r;
    if (b.compare(3, 8, "EXFAT   ") != 0) return r;
    unsigned bps = static_cast<unsigned char>(b[108]), spc = static_cast<unsigned char>(b[109]);
    if (bps < 9 || bps > 12 || spc > 25 || bps + spc > 25) return r;  // ausserhalb der exFAT-Spezifikation
    r.cluster = std::uint64_t{1} << (bps + spc);
    std::uint64_t vol = 0;
    for (int i = 7; i >= 0; --i) vol = (vol << 8) | static_cast<unsigned char>(b[72 + static_cast<std::size_t>(i)]);
    if (vol >= 1 && vol <= (std::uint64_t{1} << 40)) r.volume_bytes = vol << bps;
    return r;
}

struct Entry {
    std::string path, name, ext, titleid, root;  // root = Scanpfad, unter dem der Eintrag gefunden wurde
    std::string title_name;                      // Name laut param.json des Spielordners (Images: leer)
    bool is_image = false;
    bool active = false;  // diese Quelle nutzt SM+ gerade (Link-Datei unter /user/app/<TITLE_ID>/)
    std::uint64_t size = 0;
    int level = 0;  // 1 = direkt im Scanpfad
};

// Sammelt Eintraege je Pfad (kleinste Ebene gewinnt, weil sich Scanpfade ueberlappen: /mnt/usb0 und /mnt/usb0/homebrew).
// Wie der Scanner von SM+ (sm_scan_tree.c): Namen mit '.' am Anfang werden auf jeder Ebene uebersprungen, "_..." nicht.
// Die Quarantaene der Fix-Engine heisst deshalb ".duplicates" (ein "_duplicates" wuerde bei Tiefe 2 mitgescannt).
// max_level: tiefer wird nicht gesucht. roots: ein Unterordner, der selbst Scanpfad ist, wird nur einmal durchsucht (als eigener Scanpfad, mit kleinerer Ebene).
void scan_dir(const IFileSystem& fs, const std::string& root, const std::string& dir, int level, int max_level, const std::set<std::string>& roots,
              std::map<std::string, Entry>& out) {
    for (const auto& e : fs.list_dir(dir)) {
        if (!e.name.empty() && e.name[0] == '.') continue;
        // "backports" ist laut SM+-README ein Overlay-Ordner (<scanpath>/backports/<TITLE_ID>/) und kein Spiel.
        // "sce_sys" ist nie eine Quelle: in Ordnern ohne param.json (z. B. PS4-Dumps) enthaelt es .dat-Dateien (npbind.dat),
        // die sonst als Images in grosser Tiefe gezaehlt wuerden (erster Konsolenlauf: falscher B10-Befund).
        if (e.is_dir && (e.name == "backports" || e.name == "sce_sys")) continue;
        // Ordner, die Windows auf USB-Laufwerken anlegt: nie eine Spielquelle (WPSettings.dat darin zaehlte als Image)
        if (e.is_dir && (e.name == "System Volume Information" || e.name == "$RECYCLE.BIN")) continue;
        const std::string path = join_path(dir, e.name);
        Entry en;
        en.root = root;
        en.path = path;
        en.name = e.name;
        en.level = level;
        if (e.is_dir) {
            if (fs.exists(join_path(path, "sce_sys/param.json"))) {  // Spielordner: nicht weiter hinein
                const json param = game_param(fs, path);
                en.titleid = title_id_from_param(param);
                en.title_name = param.is_object() ? app_title_name(param, std::string()) : std::string();
                if (en.titleid.empty()) en.titleid = title_id_from_name(e.name);
            } else {
                if (level < max_level && !roots.count(path)) scan_dir(fs, root, path, level + 1, max_level, roots, out);
                continue;
            }
        } else {
            en.ext = extension_of(e.name);
            if (!kImageExts.count(en.ext)) continue;
            en.is_image = true;
            en.size = e.size;
            en.titleid = title_id_from_name(e.name);
        }
        auto it = out.find(path);
        if (it == out.end() || it->second.level > level) out[path] = std::move(en);
    }
}

std::map<std::string, Entry> scan_roots(const IFileSystem& fs, const std::vector<std::string>& roots, int max_level = kMaxScanLevel) {
    std::map<std::string, Entry> out;
    std::set<std::string> present;
    for (auto& r : roots)
        if (fs.is_dir(r)) present.insert(r);
    for (auto& r : roots)
        if (present.count(r)) scan_dir(fs, r, r, 1, max_level, present, out);
    return out;
}

void collect_log_lines(const IFileSystem& fs, const std::string& path, Facts& f, const std::string& fact) {
    std::string text;
    json arr = json::array();
    if (read_tail(fs, path, kMaxLogBytes, text)) {
        auto lines = split_lines(text);
        std::size_t from = lines.size() > kMaxLogLines ? lines.size() - kMaxLogLines : 0;
        for (std::size_t i = from; i < lines.size(); ++i) {
            cap_line(lines[i]);  // eine einzige riesige Zeile soll weder den Speicher fuellen noch die Regex-Pruefungen lahmlegen
            if (!trim(lines[i]).empty()) arr.push_back(lines[i]);
        }
    } else if (fs.exists(path)) {
        return;  // vorhanden, aber nicht lesbar: der Fakt fehlt ("nicht geprueft"), statt als leeres Log "keine Fehler" zu behaupten
    }
    f.set(fact, std::move(arr));
}

// Letzte Titel-ID (vier Buchstaben, fuenf Ziffern) in einer Logzeile; ShadowMount+ schreibt sie hinter den Namen: "... <Name> (<ID>)"
std::string last_title_id(const std::string& s) {
    auto up = [](char c) { return c >= 'A' && c <= 'Z'; };
    auto dig = [](char c) { return c >= '0' && c <= '9'; };
    for (std::size_t i = s.size() < 9 ? 0 : s.size() - 8; i-- > 0;) {
        bool ok = (i == 0 || !up(s[i - 1])) && (i + 9 == s.size() || !dig(s[i + 9]));
        for (std::size_t k = 0; ok && k < 9; ++k) ok = k < 4 ? up(s[i + k]) : dig(s[i + k]);
        if (ok) return s.substr(i, 9);
    }
    return "";
}

// "<Name> (<ID>)" -> "<Name>"
std::string without_paren_tail(const std::string& s) {
    const auto open = s.rfind(" (");
    return open != std::string::npos && !s.empty() && s.back() == ')' ? s.substr(0, open) : s;
}

// Nur melden, was JETZT gilt (docs/RULES.md): Aus dem Log von ShadowMount+ fallen Fehlerzeilen heraus, deren Fehler sich spaeter im selben Log
// erledigt hat. Die Regeln sehen danach nur noch offene Fehler. Die Erfolgszeilen stammen aus dem Quelltext von ShadowMount+ (1.6beta4 bis 1.7):
//  - Haken in ShellCore verloren     -> "lost hooks restored", "hooks installed: ... install=1" oder eine Registrierung ueber den Haken
//  - Start belegt (status=16)        -> "launch mount ready" oder der haltende Titel wird freigegeben ("runtime release start"). Die Freigabe des
//                                       gescheiterten Titels selbst zaehlt nicht: ShadowMount+ raeumt nach jedem Fehlstart auf.
//  - Registrierung fehlgeschlagen    -> derselbe Titel ist danach angemeldet ("Installed", "Restored", "already present in app.db")
//  - Versuche aufgebraucht           -> "reset retry counters", Titel angemeldet, Image eingehaengt oder Datei nicht mehr da
//  - Quelle nicht fertig kopiert     -> "[ACTION] Installing/Remounting" fuer dieselbe Quelle oder Datei nicht mehr da
// Ein neuer Start von ShadowMount+ (Kopfzeile) beginnt von vorn; ein Log von vor diesem Start der Konsole sagt nichts ueber jetzt.
class SmpOpenErrors {
public:
    SmpOpenErrors(const IFileSystem& fs, const std::vector<std::string>& lines) : fs_(fs), lines_(lines), done_(lines.size(), false) {
        for (at_ = 0; at_ < lines_.size(); ++at_) read(lines_[at_]);
        drop_gone(kRetry);
        drop_gone(kUnstable);
    }
    bool done(std::size_t i) const { return done_[i]; }

private:
    enum Kind { kHook, kBusy, kRegister, kRetry, kUnstable, kKinds };

    static bool has(const std::string& l, const char* what) { return l.find(what) != std::string::npos; }
    static std::string after(const std::string& l, const char* what) {
        const auto pos = l.find(what);
        return pos == std::string::npos ? "" : trim(l.substr(pos + std::char_traits<char>::length(what)));
    }
    void add(Kind k, const std::string& key) { open_[k][key].push_back(at_); }
    void close(Kind k, const std::string& key) {
        const auto it = open_[k].find(key);
        if (it == open_[k].end()) return;
        for (std::size_t i : it->second) done_[i] = true;
        open_[k].erase(it);
    }
    void close_all(Kind k) {
        while (!open_[k].empty()) close(k, std::string(open_[k].begin()->first));
    }
    void registered(const std::string& id) {
        if (id.empty()) return;
        close(kRegister, id);
        close(kRetry, id);
    }
    // Nicht mehr vorhanden = der Ordner darueber ist lesbar, der Eintrag selbst fehlt (abgezogenes Laufwerk oder Snapshot ohne Ordner: unbekannt)
    void drop_gone(Kind k) {
        std::vector<std::string> gone;
        for (const auto& [key, at] : open_[k]) {
            const auto slash = key.rfind('/');
            if (key[0] == '/' && slash > 0 && !fs_.exists(key) && !fs_.list_dir(key.substr(0, slash)).empty()) gone.push_back(key);
        }
        for (const auto& key : gone) close(k, key);
    }
    // Einhaengepunkt eines Images: <Ordner>/<Dateiname ohne Endung>_<8 Hexziffern>
    static bool mount_line_of(const std::string& l, const std::string& image) {
        std::string stem = image.substr(image.rfind('/') + 1);
        stem = stem.substr(0, stem.rfind('.'));
        if (stem.empty() || l.size() < 9) return false;
        const std::size_t us = l.size() - 9;
        for (std::size_t i = us + 1; i < l.size(); ++i)
            if (!std::isxdigit(static_cast<unsigned char>(l[i]))) return false;
        const auto slash = l.rfind('/');
        return l[us] == '_' && slash != std::string::npos && slash < us && l.compare(slash + 1, us - slash - 1, stem) == 0;
    }

    void read(const std::string& l) {
        // Zu einem Fehlschlag gehoeren die Zeile "bridge consumed" davor und bis zu zwei danach: "NOTIFY: <Text> <Name> (<ID>)" und "code=0x..." (Zeilenumbruch in der Meldung)
        const bool after_fail = at_ > 0 && fail_at_ == at_ - 1, after_notify = at_ > 0 && notify_at_ == at_ - 1;
        if (has(l, "ShadowMount+ v") && has(l, " FW: ")) {
            for (int k = 0; k < kKinds; ++k) close_all(static_cast<Kind>(k));
            title_.clear();
        } else if (has(l, "[ACTION] Installing: ")) {
            title_ = last_title_id(l);
            const std::string name = without_paren_tail(after(l, "[ACTION] Installing: "));
            id_of_[name] = title_;
            source_taken(name);
        } else if (has(l, "[ACTION] Remounting: ")) {
            const std::string name = after(l, "[ACTION] Remounting: ");
            const auto it = id_of_.find(name);
            title_ = it == id_of_.end() ? "" : it->second;
            source_taken(name);
        } else if (has(l, "AppInstallAll hook is no longer installed") || has(l, "AppInstallTitleDir bridge unavailable")) {
            add(kHook, "");
            bridge_at_ = at_;
        } else if (has(l, "lost hooks restored") || (has(l, "] hooks installed: ") && !has(l, "install=0"))) {
            close_all(kHook);
        } else if (has(l, "AppInstallAll bridge consumed: ")) {
            title_ = last_title_id(l);
            consumed_at_ = at_;
            close_all(kHook);
        } else if (has(l, "[REG] Installed NEW!") || has(l, "[REG] Restored.")) {
            close_all(kHook);
            registered(title_);
        } else if (has(l, "[REG] Skip (already present in app.db)")) {
            registered(title_);
        } else if (has(l, "[REG] Installed: ") || has(l, "NOTIFY: installed game ")) {
            registered(last_title_id(l));
        } else if (has(l, "[REG] FAIL")) {
            const std::string id = last_title_id(l);
            fail_key_ = id.empty() ? title_ : id;
            // "AppInstallAll bridge consumed: <ID> result=0x..." direkt davor nennt Titel und Code und dient als Beleg: gehoert zum selben Fehlschlag
            if (at_ > 0 && consumed_at_ == at_ - 1) open_[kRegister][fail_key_].push_back(consumed_at_);
            add(kRegister, fail_key_);
            fail_at_ = at_;
        } else if (after_notify && l.compare(0, 7, "code=0x") == 0) {
            add(kRegister, fail_key_);
        } else if (after_fail && has(l, "NOTIFY: ")) {
            const std::string id = last_title_id(l);
            if (fail_key_.empty() && !id.empty()) {  // die Titel-ID steht erst in der Meldung
                auto& named = open_[kRegister][id];
                auto& unnamed = open_[kRegister][""];
                named.push_back(unnamed.back());
                unnamed.pop_back();
                if (unnamed.empty()) open_[kRegister].erase("");
                fail_key_ = id;
            }
            add(kRegister, fail_key_);
            notify_at_ = at_;
        } else if (has(l, "Register failed")) {
            // Direkt nach "bridge unavailable" ist es dieselbe Ursache (Haken verloren), kein zweiter Befund mit falschem Rat
            if (at_ > 0 && bridge_at_ == at_ - 1) {
                done_[at_] = true;
                return;
            }
            const std::string id = last_title_id(l);
            fail_key_ = id.empty() ? title_ : id;
            add(kRegister, fail_key_);
            notify_at_ = at_;
        } else if (has(l, "launch mount unavailable: ") && has(l, " status=16")) {
            add(kBusy, last_title_id(l));
        } else if (has(l, "launch mount ready: ")) {
            close_all(kBusy);
        } else if (has(l, "runtime release start: ")) {
            if (!open_[kBusy].count(last_title_id(l))) close_all(kBusy);
        } else if (has(l, "[RETRY] limit reached") || has(l, "retry limit reached (")) {
            const std::string image = after(l, "skipping image: ");
            add(kRetry, image.empty() ? last_title_id(l) : image);
        } else if (has(l, "reset retry counters before")) {
            close_all(kRetry);
        } else if (has(l, "] Mounted (")) {
            std::vector<std::string> mounted;
            for (const auto& [key, at] : open_[kRetry])
                if (!key.empty() && key[0] == '/' && mount_line_of(l, key)) mounted.push_back(key);
            for (const auto& key : mounted) close(kRetry, key);
        } else if (has(l, "source not stable yet:")) {
            const std::string rest = after(l, "source not stable yet:");
            const auto open = !rest.empty() && rest.back() == ')' ? rest.rfind(" (/") : std::string::npos;
            const std::string path = open == std::string::npos ? rest : rest.substr(open + 2, rest.size() - open - 3);
            if (path.empty()) return;
            if (open != std::string::npos) source_name_[path] = rest.substr(0, open);
            add(kUnstable, path);
        }
    }
    void source_taken(const std::string& name) {
        for (const auto& [path, n] : source_name_)
            if (n == name) close(kUnstable, path);
    }

    static constexpr std::size_t kNever = static_cast<std::size_t>(-1);
    const IFileSystem& fs_;
    const std::vector<std::string>& lines_;
    std::vector<bool> done_;
    std::map<std::string, std::vector<std::size_t>> open_[kKinds];  // Schluessel (Titel-ID, Pfad oder leer) -> Zeilen
    std::map<std::string, std::string> id_of_, source_name_;        // Name -> Titel-ID, Pfad -> Name
    std::string title_, fail_key_;                                  // Titel, den ShadowMount+ gerade bearbeitet
    std::size_t at_ = 0, fail_at_ = kNever, notify_at_ = kNever, bridge_at_ = kNever, consumed_at_ = kNever;
};

void drop_resolved_smp_errors(const Platform& p, const std::string& log, Facts& f) {
    const json* all = f.get("smp.log.lines");
    if (!all || !all->is_array() || all->empty()) return;
    const std::int64_t start = session_start(p), mt = p.fs().mtime(log);
    json kept = json::array();
    if (start <= 0 || mt <= 0 || mt + 120 >= start) {
        std::vector<std::string> lines;
        lines.reserve(all->size());
        for (const auto& l : *all) lines.push_back(l.is_string() ? l.get<std::string>() : std::string());
        const SmpOpenErrors open(p.fs(), lines);
        for (std::size_t i = 0; i < lines.size(); ++i)
            if (!open.done(i)) kept.push_back(std::move(lines[i]));
    }
    f.set("smp.log.lines", std::move(kept));
}

// "source not stable yet: <Name> (<Pfad>)" (oder nur "<Pfad>"): je Quelle zaehlen. Jeder normale Kopiervorgang erzeugt ein bis
// zwei solche Zeilen, bevor ShadowMount+ die Quelle installiert (echtes Log: zwei Zeilen, dann "Installing:"). Nur dieselbe
// Quelle mehrfach hintereinander deutet auf ein Problem hin; Zeilen verschiedener Quellen zaehlen nicht zusammen.
void collect_unstable_sources(Facts& f) {
    static const std::string kMarker = "source not stable yet:";
    std::vector<std::string> keys;
    std::vector<int> counts;
    if (const json* lines = f.get("smp.log.lines"); lines && lines->is_array())
        for (const auto& l : *lines) {
            if (!l.is_string()) continue;
            const std::string line = l.get<std::string>();
            const auto pos = line.find(kMarker);
            if (pos == std::string::npos) continue;
            const std::string rest = trim(line.substr(pos + kMarker.size()));
            std::string key = rest;
            if (!rest.empty() && rest.back() == ')') {
                const auto open = rest.rfind(" (/");
                if (open != std::string::npos) key = rest.substr(open + 2, rest.size() - open - 3);
            }
            const auto it = std::find(keys.begin(), keys.end(), key);
            if (it == keys.end()) {
                keys.push_back(key);
                counts.push_back(1);
            } else {
                ++counts[static_cast<std::size_t>(it - keys.begin())];
            }
        }
    json out = json::array();
    for (std::size_t i = 0; i < keys.size(); ++i) out.push_back({{"path", keys[i]}, {"count", counts[i]}});
    f.set("smp.unstable_sources", std::move(out));
}

// Gemountete Images unter /mnt/shadowmnt (Layout vorlaeufig, auf der Konsole in Phase 2 zu verifizieren):
//   /mnt/shadowmnt/<name>/            gemountetes Spiel-Image
//   /mnt/shadowmnt/pfsc/<name>/       gemounteter .ffpfsc-Container (soll ein inneres Image enthalten)
void collect_mounts(const IFileSystem& fs, Facts& f) {
    json mounts = json::array();
    const std::string base = "/mnt/shadowmnt";
    for (const auto& e : fs.list_dir(base)) {
        if (!e.is_dir) continue;
        const std::string path = join_path(base, e.name);
        if (e.name == "pfsc") {
            for (const auto& c : fs.list_dir(path)) {
                if (!c.is_dir) continue;
                const std::string cp = join_path(path, c.name);
                bool direct = fs.exists(join_path(cp, "sce_sys")) || fs.exists(join_path(cp, "eboot.bin"));
                bool nested = false;
                for (const auto& x : fs.list_dir(cp))
                    if (!x.is_dir && (kImageExts.count(extension_of(x.name)))) nested = true;
                mounts.push_back({{"kind", "pfsc"}, {"name", c.name}, {"path", cp}, {"direct_files", direct}, {"nested_image", nested}});
            }
            continue;
        }
        bool root_param = fs.exists(join_path(path, "sce_sys/param.json"));
        std::string extra;
        if (!root_param)
            for (const auto& x : fs.list_dir(path))
                if (x.is_dir && fs.exists(join_path(join_path(path, x.name), "sce_sys/param.json"))) {
                    extra = x.name;
                    break;
                }
        mounts.push_back({{"kind", "image"}, {"name", e.name}, {"path", path}, {"root_param", root_param},
                          {"extra_folder", !extra.empty()}, {"extra_folder_name", extra}});
    }
    f.set("smp.mounts", std::move(mounts));
}

}  // namespace

bool smp_v2_value_valid(const std::string& section, const std::string& key, const std::string& value) {
    IniLine l;
    l.section = section;
    l.key = key;
    l.value = value;
    return invalid_v2_value(l).empty();
}

void collect_firmware(const Platform& p, Facts& f) {
    // Ein nicht lesbarer Rohwert ("0x00000000" u. ae., siehe format_ps5_fw) ist keine Version: dann gilt die Firmware als unbekannt (leer), damit keine Regel
    // mit applies_fw unterdrueckt und kein Spiel nach ihr beurteilt wird; der Rohwert bleibt als fw.raw sichtbar
    std::string fw = p.sys().firmware();
    if (fw.compare(0, 2, "0x") == 0) {
        f.set("fw.raw", fw);
        fw.clear();
    }
    f.set("fw.version", fw);
    f.set("fw.model", p.sys().model());
}

void collect_processes(const Platform& p, Facts& f) {
    json arr = json::array();
    for (auto& n : p.procs().running()) arr.push_back(normalize_proc_name(n));
    // Eine leere Liste nach einem Lesefehler (z. B. sysctl ENOMEM) ist keine Aussage "es laeuft nichts": ohne Fakt feuern die Regeln darauf nicht, und der
    // Sammler steht als fehlgeschlagen im Bericht
    if (arr.empty() && !p.procs().readable()) throw std::runtime_error("Prozessliste nicht lesbar");
    f.set("proc.running", std::move(arr));
}

// net.port_9021 ("open"/"closed", fehlt wenn unbekannt), jb.seconds_after_boot, jb.first_process.
// "Jailbreak-Start" = der frueheste Prozess der Jailbreak-Kette (Loader, etaHEN, kstuff, ShadowMount+); die Startzeit
// kommt aus der Prozessliste, der Konsolenstart aus der Plattform. Ohne beides fehlt der Fakt (Regel feuert nicht).
void collect_system(const Platform& p, Facts& f) {
    switch (p.sys().local_port_state(9021)) {
        case PortState::Open: f.set("net.port_9021", "open"); break;
        case PortState::Closed: f.set("net.port_9021", "closed"); break;
        case PortState::Unknown: break;
    }

    // sys.temp.cpu_c / sys.temp.soc_c: Momentaufnahme in Grad Celsius; fehlt, wenn nicht lesbar.
    const Thermal th = p.sys().thermal();
    if (th.cpu_c >= 0) f.set("sys.temp.cpu_c", th.cpu_c);
    if (th.soc_c >= 0) f.set("sys.temp.soc_c", th.soc_c);
    if (th.cpu_c >= 0 || th.soc_c >= 0) {  // Beleg der Temperatur-Regeln: beide Werte (vorher nur CPU, auch wenn der SoC ausloeste)
        auto deg = [](double v) { return std::to_string(static_cast<int>(v + 0.5)) + " °C"; };
        f.set("sys.temp.desc", (th.cpu_c >= 0 ? "CPU " + deg(th.cpu_c) : std::string()) + (th.cpu_c >= 0 && th.soc_c >= 0 ? ", " : "") + (th.soc_c >= 0 ? "SoC " + deg(th.soc_c) : std::string()));
    }

    const std::int64_t boot = p.sys().boot_epoch();
    if (boot <= 0) return;
    static const std::set<std::string> kChain = {"elfldr", "etahen", "kstuff", "shadowmountplus"};
    std::int64_t first = 0;
    std::string first_name;
    for (const auto& i : p.procs().running_info()) {
        if (i.start_epoch <= 0) continue;
        const std::string name = normalize_proc_name(i.name);
        if (!kChain.count(name)) continue;
        if (first == 0 || i.start_epoch < first) {
            first = i.start_epoch;
            first_name = name;
        }
    }
    if (first == 0) return;
    f.set("jb.seconds_after_boot", std::max<std::int64_t>(0, first - boot));
    f.set("jb.first_process", first_name);
}

namespace {

constexpr std::size_t kMaxPluginBytes = 8u << 20;

// Das Plugin schreibt beim Start "ps5-theme 1.23 starting" (im Log mit Zeitstempel davor, im Programm fest eingebaut,
// teils als "[ps5-theme] 1.23 starting"). Version im Format Haupt.Neben mit zwei Nebenstellen. Leer = nichts gefunden.
std::string find_ps5theme_version(const std::string& text, bool want_last) {
    static const std::string kTag = "ps5-theme", kStarting = " starting";
    auto digit = [&](std::size_t i) { return i < text.size() && std::isdigit(static_cast<unsigned char>(text[i])); };
    std::string found;
    for (std::size_t pos = text.find(kTag); pos != std::string::npos; pos = text.find(kTag, pos + kTag.size())) {
        std::size_t i = pos + kTag.size();
        if (i < text.size() && text[i] == ']') ++i;
        if (i >= text.size() || text[i] != ' ') continue;
        while (i < text.size() && text[i] == ' ') ++i;
        const std::size_t major = i;
        while (digit(i)) ++i;
        if (i == major || i - major > 3 || i >= text.size() || text[i] != '.') continue;
        const std::size_t minor = ++i;
        while (digit(i)) ++i;
        if (i - minor != 2 || text.compare(i, kStarting.size(), kStarting) != 0) continue;
        found = text.substr(major, i - major);
        if (!want_last) break;
    }
    return found;
}

constexpr std::int64_t kOversizedReserveMiB = 4096;      // downloadDataSize (MiB) ab hier verdaechtig
constexpr std::uint64_t kSmallContentBytes = 1ull << 30; // darunter gilt der Inhalt als "klein"
constexpr std::size_t kMaxContentEntries = 20000;

// Prueft, ob der Inhalt unter `dir` kleiner als `limit` ist. false = gross oder nicht sicher bestimmbar
// (zu viele Eintraege, zu tief): dann wird nichts gemeldet.
bool content_below(const IFileSystem& fs, const std::string& dir, std::uint64_t limit, std::uint64_t& sum, std::size_t& entries, int depth) {
    if (depth > 8) return false;
    for (const auto& e : fs.list_dir(dir)) {
        if (++entries > kMaxContentEntries) return false;
        if (e.is_dir) {
            if (!content_below(fs, join_path(dir, e.name), limit, sum, entries, depth + 1)) return false;
        } else {
            sum += e.size;
            if (sum >= limit) return false;
        }
    }
    return true;
}

std::string app_title_name(const json& param, const std::string& fallback) {
    if (!param.contains("localizedParameters") || !param["localizedParameters"].is_object()) return fallback;
    const json& lp = param["localizedParameters"];
    std::vector<std::string> langs;
    if (lp.contains("defaultLanguage") && lp["defaultLanguage"].is_string()) langs.push_back(lp["defaultLanguage"].get<std::string>());
    langs.push_back("en-US");
    // Die Oberflaeche kennt Latin-1 und ein paar Satzzeichen (Schrift: ui/src/font_data.cpp). Ein Titel in anderer Schrift (japanisch, "Okami" mit Macron)
    // erschiene als "?": dann zaehlt der naechste darstellbare Titel (en-US), sonst bleibt der erste.
    auto drawable = [](const std::string& s) {
        for (std::size_t i = 0; i < s.size();) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            std::uint32_t cp = c;
            std::size_t n = 1;
            if (c >= 0xF0) { cp = c & 0x07; n = 4; }
            else if (c >= 0xE0) { cp = c & 0x0F; n = 3; }
            else if (c >= 0xC0) { cp = c & 0x1F; n = 2; }
            for (std::size_t k = 1; k < n && i + k < s.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
            i += n;
            const bool ok = cp < 0x100 || cp == 0x2122 || cp == 0x2013 || cp == 0x2018 || cp == 0x2019 || cp == 0x201C || cp == 0x201D || cp == 0x201E || cp == 0x2026 || cp == 0x2192;  // Latin-1, Markenzeichen (werden weggelassen), Satzzeichen, Pfeil
            if (!ok) return false;
        }
        return true;
    };
    std::string first;
    for (const auto& l : langs)
        if (lp.contains(l) && lp[l].is_object() && lp[l].contains("titleName") && lp[l]["titleName"].is_string()) {
            std::string name = lp[l]["titleName"].get<std::string>();
            if (drawable(name)) return name;
            if (first.empty()) first = std::move(name);
        }
    return first.empty() ? fallback : first;
}

}  // namespace

// ps5theme.version / ps5theme.source: laufende Version laut Log ("log"), sonst die Version der Plugin-Datei ("plugin").
void collect_plugins(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    std::string version, source, text;
    for (const char* log : {"/data/ps5-theme/logs/log.txt", "/data/ps5-theme/logs/log.1.txt"}) {
        if (!read_tail(fs, log, kMaxLogBytes, text)) continue;
        version = find_ps5theme_version(text, /*want_last=*/true);
        if (!version.empty()) {
            source = "log";
            break;
        }
    }
    if (version.empty() && fs.read_range("/data/etaHEN/plugins/ps5-theme.plugin", 0, kMaxPluginBytes, text)) {
        version = find_ps5theme_version(text, /*want_last=*/false);
        source = "plugin";
    }
    if (version.empty()) return;
    f.set("ps5theme.version", version);
    f.set("ps5theme.source", source);
}

// apps.oversized[]: installierte Apps, die laut param.json (downloadDataSize in MiB) mehrere GiB reservieren, obwohl
// ihre Dateien zusammen unter 1 GiB bleiben. Gepruft wird nur dann, wenn die Reservierung gross genug ist.
//
// apps.update_leftover[].{titleid,path,files,desc}: Spielordner unter /user/app, in denen nur Arbeitsdateien einer Update-Installation liegen (delta.pkg,
// latest.pbm, latest.pbm.backup, patch_disc.relocinfo, latest_deltasource.map) und sonst nichts: kein Spiel (kein eboot.bin, kein sce_sys). Nach PS5 Cleanup
// 1.8 (rest_ordner.h, GPL-3.0-or-later, da_Chris86; an einer Konsole: nur diese Dateien, 12 MB, Titel nicht mehr im Menue). Streng: genau diese Namen, nur
// Dateien; ein Unterordner oder eine andere Datei, und der Ordner zaehlt nicht.
void collect_apps(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    json arr = json::array(), leftover = json::array();
    static const std::set<std::string> update_files = {"delta.pkg", "latest.pbm", "latest.pbm.backup", "patch_disc.relocinfo", "latest_deltasource.map"};
    static const std::regex game_id(R"(^(PPSA|CUSA)[0-9]{5}$)");
    for (const auto& app : fs.list_dir("/user/app")) {
        if (!app.is_dir) continue;
        const std::string dir = join_path("/user/app", app.name);
        if (std::regex_match(app.name, game_id) && leftover.size() < 50) {
            const auto entries = fs.list_dir(dir);
            std::uint64_t bytes = 0;
            json names = json::array();
            bool only_update = !entries.empty();
            for (const auto& e : entries) {
                if (e.is_dir || !update_files.count(e.name)) {
                    only_update = false;
                    break;
                }
                bytes += e.size;
                names.push_back(e.name);
            }
            if (only_update) {
                std::string list;
                for (const auto& n : names) list += (list.empty() ? "" : ", ") + n.get<std::string>();
                leftover.push_back({{"titleid", app.name}, {"path", dir}, {"files", names}, {"bytes", bytes}, {"desc", dir + ": " + list}});
                continue;
            }
        }
        std::string text;
        if (!fs.read_file(join_path(dir, "sce_sys/param.json"), text)) continue;
        const json param = json::parse(text, nullptr, false);
        if (!param.is_object() || !param.contains("downloadDataSize")) continue;
        const json& v = param["downloadDataSize"];
        std::int64_t mib = 0;
        if (v.is_number_integer()) mib = v.get<std::int64_t>();
        else if (v.is_string()) mib = std::strtoll(v.get<std::string>().c_str(), nullptr, 10);
        if (mib < kOversizedReserveMiB) continue;
        std::uint64_t sum = 0;
        std::size_t entries = 0;
        if (!content_below(fs, dir, kSmallContentBytes, sum, entries, 0)) continue;
        arr.push_back({{"titleid", app.name}, {"name", app_title_name(param, app.name)}, {"reserved_mib", mib}, {"content_bytes", sum}});
    }
    f.set("apps.oversized", std::move(arr));
    f.set("apps.update_leftover", std::move(leftover));
}

namespace {

// requiredSystemSoftwareVersion bzw. sdkVersion der param.json: "0x1360000000000000" ist Firmware 13.60 (die ersten beiden Bytes,
// jedes als zwei Dezimalziffern in Hex; an echten param.json der Test-Konsole abgelesen: 0x0960... = 9.60, 0x0403... = 4.03).
// Leer, wenn das Feld fehlt, 0 ist (Homebrew) oder nicht in dieses Format passt.
std::string decode_param_fw(const json& param, const char* key) {
    if (!param.contains(key) || !param[key].is_string()) return {};
    const std::string s = param[key].get<std::string>();
    if (s.size() != 18 || s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) return {};
    for (std::size_t i = 2; i < s.size(); ++i)
        if (!std::isxdigit(static_cast<unsigned char>(s[i]))) return {};
    const std::uint64_t n = std::strtoull(s.c_str() + 2, nullptr, 16);
    int parts[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        const unsigned byte = static_cast<unsigned>((n >> (56 - 8 * k)) & 0xff);
        if ((byte >> 4) > 9 || (byte & 0xf) > 9) return {};
        parts[k] = static_cast<int>((byte >> 4) * 10 + (byte & 0xf));
    }
    if (parts[0] == 0) return {};
    char buf[16];
    std::snprintf(buf, sizeof buf, "%d.%02d", parts[0], parts[1]);
    return buf;
}

// SDK-Version aus dem Modulkopf einer Programmdatei (eboot.bin, .prx, .sprx), wie PS5 Cooling & System Center sie liest (an drei Spielen der
// Test-Konsole gemessen; die Module am 23. Nov. 2026 an zwei Ordner-Spielen derselben Konsole). Zwei Formen: eine fake-signierte SELF (Kopf
// 4F 15 3D 1D oder 54 14 F5 EE; ab 0x18 die Zahl der Eintraege n, je 32 Byte ab 0x20, danach der ELF-Kopf mit den Programmkoepfen; die Datei-Position
// des Modulkopfs steht im Eintrag des Segments, das ihn traegt) oder ein reines ELF (der Programmkopf nennt die Datei-Position selbst).
// Der Modulkopf ist PT_SCE_PROCPARAM (0x61000001, eboot.bin; Block mit "ORBI" bei +8) oder PT_SCE_MODULE_PARAM (0x61000002, Module; Kennung
// BF F4 13 3C bei +8); das u32 bei +0x14 ist die SDK-Version (0x04000033 = 4.00, 0x10000040 = 10.00). Zwei kleine Lesezugriffe, nie die ganze Datei
// (manche sind ueber 200 MB). 0 = nicht lesbar, auch bei verschluesselten oder komprimierten Segmenten: nie geraten.
std::uint32_t rd_le(const std::string& b, std::size_t off, int n) {
    std::uint64_t v = 0;
    for (int i = n - 1; i >= 0; --i) v = (v << 8) | static_cast<unsigned char>(b[off + static_cast<std::size_t>(i)]);
    return static_cast<std::uint32_t>(v);
}
std::uint64_t rd_le64(const std::string& b, std::size_t off) {
    return static_cast<std::uint64_t>(rd_le(b, off, 4)) | (static_cast<std::uint64_t>(rd_le(b, off + 4, 4)) << 32);
}

// Liest Bytebereiche der eboot.bin: aus einer Datei im Dateisystem oder aus einem exFAT-Image.
using RangeReader = std::function<bool(std::uint64_t, std::size_t, std::string&)>;

std::uint32_t program_sdk_raw(const RangeReader& read) {
    constexpr std::uint32_t kProcParam = 0x61000001u, kModuleParam = 0x61000002u;
    std::string h;
    if (!read(0, 4096, h) || h.size() < 0x100) return 0;
    std::uint32_t cnt = 0;  // 0: reines ELF
    std::size_t elf = 0;
    if (h.compare(0, 4, "\x4f\x15\x3d\x1d") == 0 || h.compare(0, 4, "\x54\x14\xf5\xee") == 0) {
        cnt = rd_le(h, 0x18, 2);
        if (cnt == 0 || cnt > 64) return 0;
        elf = 0x20 + static_cast<std::size_t>(cnt) * 0x20;
    } else if (h.compare(0, 4, "\x7f" "ELF") != 0) {
        return 0;
    }
    if (elf + 64 > h.size() || h.compare(elf, 4, "\x7f" "ELF") != 0) return 0;
    const std::uint64_t phoff = rd_le64(h, elf + 32);
    const std::uint32_t phent = rd_le(h, elf + 54, 2), phnum = rd_le(h, elf + 56, 2);
    if (phent != 56 || phnum == 0 || phnum > 64 || phoff > h.size() || elf + phoff + static_cast<std::uint64_t>(phnum) * 56 > h.size()) return 0;
    const std::size_t ph = elf + static_cast<std::size_t>(phoff);
    std::uint64_t pp = UINT64_MAX;
    std::uint32_t kind = 0;
    for (std::uint32_t i = 0; i < phnum; ++i) {
        const std::uint32_t type = rd_le(h, ph + i * 56, 4);
        if (type == kProcParam || type == kModuleParam) {
            pp = rd_le64(h, ph + i * 56 + 8);
            kind = type;
            break;
        }
    }
    if (pp == UINT64_MAX) return 0;
    // Der Block muss seine Kennung tragen (sonst ist es kein Modulkopf) und ist mindestens 0x18 Byte gross.
    const auto sdk_of = [kind](const std::string& b) -> std::uint32_t {
        if (b.size() != 0x18) return 0;
        const bool ok = kind == kProcParam ? b.compare(8, 4, "ORBI") == 0 : rd_le(b, 8, 4) == 0x3C13F4BFu;
        return ok ? rd_le(b, 0x14, 4) : 0;
    };
    std::string b;
    if (cnt == 0) return read(pp, 0x18, b) ? sdk_of(b) : 0;
    for (std::uint32_t i = 0; i < phnum; ++i) {
        const std::size_t p = ph + i * 56;
        const std::uint64_t off = rd_le64(h, p + 8), fsz = rd_le64(h, p + 32);
        if (pp < off || pp - off + 0x18 > fsz) continue;
        for (std::uint32_t e = 0; e < cnt; ++e) {
            const std::size_t en = 0x20 + e * 0x20;
            const std::uint64_t props = rd_le64(h, en);
            if (((props >> 20) & 0xFFFF) != i || (props & 0x10000) || (props & 0xA)) continue;  // anderes Segment, Pruefblock, verschluesselt oder komprimiert
            const std::uint64_t eoff = rd_le64(h, en + 8), efsz = rd_le64(h, en + 16), rel = pp - off;
            if (rel + 0x18 > efsz) continue;
            if (read(eoff + rel, 0x18, b))
                if (const std::uint32_t v = sdk_of(b)) return v;
        }
    }
    return 0;
}

std::string lower_ext_of(const std::string& path) {
    const auto dot = path.rfind('.');
    if (dot == std::string::npos) return {};
    std::string e = path.substr(dot);
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return e;
}

// "0x10000040" -> "10.00": die oberen zwei Bytes, je zwei Dezimalziffern in Hex (wie bei sdkVersion der param.json). Leer, wenn es nicht passt.
std::string sdk_raw_to_fw(std::uint32_t v) {
    if (v == 0) return {};
    int parts[2];
    for (int k = 0; k < 2; ++k) {
        const unsigned byte = (v >> (24 - 8 * k)) & 0xff;
        if ((byte >> 4) > 9 || (byte & 0xf) > 9) return {};
        parts[k] = static_cast<int>((byte >> 4) * 10 + (byte & 0xf));
    }
    if (parts[0] == 0) return {};
    char buf[16];
    std::snprintf(buf, sizeof buf, "%d.%02d", parts[0], parts[1]);
    return buf;
}

std::string lower_copy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// Das hoechste SDK der Module in <Ordner>/sce_module (.prx, .sprx) als "12.00"; leer, wenn keines lesbar ist. Je Modul nur die Kopfzeilen. Die Konsole
// prueft beim Start das SDK aller Programme, nicht nur das der eboot.bin: ein Backport-Werkzeug, das nach der eboot.bin abbricht, laesst die Module hoch
// (Befund des PS5 Dump & Image Converter vom 22. Nov. 2026). Nur bei Ordner-Spielen; in Images liest Medic nur die eboot.bin.
std::string module_sdk_in_folder(const IFileSystem& fs, const std::string& src) {
    constexpr std::size_t kMaxModules = 512;  // mehr hat kein echtes Spiel (einige Dutzend)
    std::string dir;
    for (const auto& e : fs.list_dir(src))
        if (e.is_dir && lower_copy(e.name) == "sce_module") {
            dir = join_path(src, e.name);
            break;
        }
    if (dir.empty()) return {};
    std::uint32_t best = 0;
    std::size_t n = 0;
    for (const auto& e : fs.list_dir(dir)) {
        if (e.is_dir) continue;
        const std::string ext = lower_ext_of(e.name);
        if (ext != ".prx" && ext != ".sprx") continue;
        if (++n > kMaxModules) break;
        const std::string path = join_path(dir, e.name);
        const std::uint32_t raw = program_sdk_raw([&](std::uint64_t off, std::size_t len, std::string& out) { return fs.read_range(path, off, len, out); });
        if (!sdk_raw_to_fw(raw).empty() && raw > best) best = raw;  // BCD: die Zahl ordnet wie die Version
    }
    return sdk_raw_to_fw(best);
}

// Firmware-Marke eines Backports im Spielordner: eine Datei "FW4" oder ein Ordner "fw10" in fakelib2 bzw. fakelib (ShadowMount+ nimmt fakelib2 zuerst, es
// gilt nur einer der beiden; so legen BackPork Kitchen und der PS5 Dump & Image Converter ihren Satz ab). Ergibt die kleinste Hauptversion unter den Marken,
// 0 ohne Marke. Ein fakelib nur mit AMPR EMU, PlayGo oder DLC EMU traegt keine Marke und ist kein Backport.
int fakelib_marker_major(const IFileSystem& fs, const std::string& src) {
    const auto entries = fs.list_dir(src);
    for (const char* want : {"fakelib2", "fakelib"})
        for (const auto& e : entries) {
            if (!e.is_dir || lower_copy(e.name) != want) continue;
            int lowest = 0;
            for (const auto& m : fs.list_dir(join_path(src, e.name))) {
                const std::string n = lower_copy(m.name);
                if (n.size() < 3 || n.size() > 4 || n.compare(0, 2, "fw") != 0) continue;
                if (!std::all_of(n.begin() + 2, n.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) continue;
                const int v = std::atoi(n.c_str() + 2);
                if (v > 0 && (lowest == 0 || v < lowest)) lowest = v;
            }
            return lowest;
        }
    return 0;
}

}  // namespace

// games.fw[]: PS5-Titel (PPSA...) unter /user/app mit der Firmware, die ihre param.json verlangt (SM+ legt dort je gemountetem Spiel
// einen Ordner mit sce_sys/param.json an). games.need_backport[]: davon die Titel, die eine neuere Firmware verlangen, als die Konsole hat,
// und fuer die es weder einen Backport-Ordner <Scanpfad>/backports/<TITLE_ID>[Zusatz]/ gibt noch einen im Spiel eingebauten Backport (SDK-Version der
// eboot.bin nicht ueber der Firmware, games.fw[].backport_inline; bei einem Ordner-Spiel zusaetzlich kein Modul in sce_module darueber) noch eine
// Firmware-Marke im fakelib (games.fw[].backport_marker). games.backport_incomplete[]: Ordner-Spiele mit herabgesetzter eboot.bin, deren Module noch ein
// SDK ueber der Firmware tragen (halber Backport). Nur lesen.
void collect_game_firmware(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    // Ein nicht lesbarer Rohwert ("0x00000000" u. ae., siehe format_ps5_fw) ist keine Version: dann gilt die Firmware als unbekannt und kein
    // Spiel wird fuer "braucht Backport" gehalten (Audit 12. Nov. 2026)
    std::string fw = p.sys().firmware();
    if (fw.compare(0, 2, "0x") == 0) fw.clear();
    std::vector<std::string> roots;
    if (const json* r = f.get("smp.scan_roots"); r && r->is_array())
        for (const auto& e : *r)
            if (e.is_string()) roots.push_back(e.get<std::string>());
    for (const auto& d : default_scan_paths()) roots.push_back(d);

    // Ordner je Titel aus ShadowMount+ (smp.titles): dort liegt die eboot.bin; Images sind nicht lesbar (dann bleibt es unbekannt).
    std::map<std::string, std::vector<std::string>> folders;
    if (const json* t = f.get("smp.titles"); t && t->is_array())
        for (const auto& e : *t)
            if (e.is_object() && e.contains("titleid") && e["titleid"].is_string() && e.contains("path") && e["path"].is_string())
                folders[e["titleid"].get<std::string>()].push_back(e["path"].get<std::string>());

    // Ordnernamen unter <Scanpfad>/backports/: ShadowMount+ ab beta6 und Kraken Mount nehmen auch einen Namenszusatz ("backports/PPSA01234-Muster/", "PPSA01234*"),
    // nicht nur den genauen Titel-ID-Namen (Auswahl vom 14. Nov. 2026, S11): sonst meldete Medic fuer so einen Ordner zu Unrecht "Backport fehlt"
    std::vector<std::string> backport_names;
    for (const auto& r : roots)
        for (const auto& b : fs.list_dir(join_path(r, "backports")))
            if (b.is_dir) backport_names.push_back(b.name);
    static const std::regex id_re("^PPSA[0-9]{5}$");
    json games = json::array(), need = json::array(), incomplete_list = json::array();
    for (const auto& app : fs.list_dir("/user/app")) {
        if (!app.is_dir || !std::regex_match(app.name, id_re)) continue;
        std::string text;
        if (!fs.read_file(join_path(join_path("/user/app", app.name), "sce_sys/param.json"), text)) continue;
        const json param = json::parse(text, nullptr, false);
        if (!param.is_object()) continue;
        const std::string required = decode_param_fw(param, "requiredSystemSoftwareVersion");
        if (required.empty()) continue;
        const bool needs = !fw.empty() && compare_versions(required, fw) > 0;
        bool backport = false;
        for (const auto& name : backport_names)
            if (name.compare(0, app.name.size(), app.name) == 0) {  // genau die Titel-ID oder die Titel-ID mit Zusatz
                backport = true;
                break;
            }
        std::string eboot_sdk, dir_src;  // dir_src: der Spielordner, aus dem die eboot.bin kam (sonst der erste Ordner der Quellen): dort liegen Module und fakelib
        if (const auto it = folders.find(app.name); it != folders.end())
            for (const auto& src : it->second) {
                std::uint32_t raw = 0;
                const bool folder = fs.is_dir(src);
                if (folder) {
                    if (dir_src.empty()) dir_src = src;
                    const std::string eboot = join_path(src, "eboot.bin");
                    raw = program_sdk_raw([&](std::uint64_t off, std::size_t n, std::string& out) { return fs.read_range(eboot, off, n, out); });
                } else if (const std::string ext = lower_ext_of(src); needs && (ext == ".exfat" || ext == ".ffpkg" || ext == ".ffpfs" || ext == ".ffpfsc")) {
                    // Nur, wenn das Spiel mehr als die Firmware verlangt: sonst aendert die Angabe nichts, und jedes Image oeffnen kostet Zeit.
                    // Image (exFAT, UFS2, PFS, PFSC): ohne Einhaengen aus dem Image lesen (libmedic/src/imgread.c)
                    if (const auto img = ImageReader::open(fs, src))
                        raw = program_sdk_raw([&](std::uint64_t off, std::size_t n, std::string& out) { return img->read_file("/eboot.bin", off, n, out); });
                }
                eboot_sdk = sdk_raw_to_fw(raw);
                if (!eboot_sdk.empty()) {
                    if (folder) dir_src = src;
                    break;
                }
            }
        // Kraken Mount haengt ein .pkg nicht aus der Datei ein, sondern legt dessen Inhalt in /data/krakenmount/caches/<TITLE_ID>/ ab (fertig, sobald .done
        // da ist): dort liegen eboot.bin, sce_module und fakelib wie in einem Spielordner. Ohne diese Quelle sah Medic bei so einem Spiel nie ein eingebautes
        // Backport (Marc, 23. Nov. 2026: ein FPKG-Spiel lief auf 12.00, Medic warnte trotzdem). Nur, wenn aus den anderen Quellen nichts zu lesen war.
        if (eboot_sdk.empty()) {
            const std::string cache = join_path("/data/krakenmount/caches", app.name);
            if (fs.exists(join_path(cache, ".done"))) {
                const std::string eboot = join_path(cache, "eboot.bin");
                eboot_sdk = sdk_raw_to_fw(program_sdk_raw([&](std::uint64_t off, std::size_t n, std::string& out) { return fs.read_range(eboot, off, n, out); }));
                if (!eboot_sdk.empty() || dir_src.empty()) dir_src = cache;
            }
        }
        // Backport im Spiel selbst (Marc, 12. Nov. 2026: zwei Spiele verlangen 13.60 und laufen auf 12.00; beide liegen als Image vor): Ein Backport-Werkzeug
        // setzt die SDK-Version in den Modulkoepfen herunter, param.json behaelt die alte Angabe. Liegt die SDK-Version der eboot.bin nicht ueber der Firmware
        // der Konsole, obwohl param.json mehr verlangt, ist das Spiel angepasst - bei einem Ordner-Spiel nur, wenn auch kein Modul in sce_module ueber der Firmware
        // liegt (sonst ein halber Backport: games.backport_incomplete). Ohne lesbare eboot.bin zaehlt eine Firmware-Marke im fakelib (Datei FW<N>, N nicht ueber der
        // Konsole), solange nichts Gelesenes widerspricht. Nur wenn die Dateien lesbar sind.
        std::string module_sdk;
        bool backport_inline = false, backport_marker = false, incomplete = false;
        int marker_fw = 0;  // Hauptversion der angewendeten fakelib-Marke
        if (!backport && needs) {
            const bool eboot_low = !eboot_sdk.empty() && compare_versions(eboot_sdk, fw) <= 0;
            if (eboot_low && !dir_src.empty()) module_sdk = module_sdk_in_folder(fs, dir_src);
            const bool modules_high = !module_sdk.empty() && compare_versions(module_sdk, fw) > 0;
            if (eboot_low && !modules_high) backport = backport_inline = true;
            else if (eboot_low) incomplete = true;
            else if (eboot_sdk.empty() && !dir_src.empty()) {
                const int marker = fakelib_marker_major(fs, dir_src);
                if (marker > 0 && marker <= std::atoi(fw.c_str())) {
                    backport = backport_marker = true;
                    marker_fw = marker;
                }
            }
        }
        games.push_back({{"titleid", app.name}, {"name", app_title_name(param, app.name)}, {"required_fw", required}, {"sdk_fw", decode_param_fw(param, "sdkVersion")},
                         {"eboot_sdk", eboot_sdk}, {"module_sdk", module_sdk}, {"backport", backport}, {"backport_inline", backport_inline},
                         {"backport_marker", backport_marker}, {"backport_marker_fw", marker_fw}, {"backport_incomplete", incomplete}, {"sdk_dir", dir_src}});
        if (incomplete)
            incomplete_list.push_back({{"titleid", app.name}, {"required_fw", required}, {"eboot_sdk", eboot_sdk}, {"module_sdk", module_sdk},
                                       {"desc", app.name + ": eboot.bin " + eboot_sdk + ", sce_module " + module_sdk}});
        else if (needs && !backport)
            need.push_back({{"titleid", app.name}, {"required_fw", required}, {"desc", app.name + ": " + required}});
    }
    f.set("games.fw", std::move(games));
    f.set("games.need_backport", std::move(need));
    f.set("games.backport_incomplete", std::move(incomplete_list));
}

namespace {
// "TITLE" aus einer param.sfo (PS4-Titel): Kopf "\0PSF", Schluesseltabelle ab Offset 8, Datentabelle ab 12, Anzahl bei 16, Eintraege zu 16 Bytes ab 20.
std::string sfo_title(const std::string& d) {
    auto u16 = [&](std::size_t o) { return static_cast<std::uint32_t>(static_cast<unsigned char>(d[o])) | (static_cast<std::uint32_t>(static_cast<unsigned char>(d[o + 1])) << 8); };
    auto u32 = [&](std::size_t o) { return u16(o) | (u16(o + 2) << 16); };
    if (d.size() < 20 || d.compare(0, 4, std::string("\0PSF", 4)) != 0) return {};
    const std::size_t kt = u32(8), dt = u32(12), n = std::min<std::size_t>(u32(16), 256);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t e = 20 + 16 * i;
        if (e + 16 > d.size()) break;
        const std::size_t k = kt + u16(e);
        if (k >= d.size() || d.compare(k, 6, std::string("TITLE\0", 6)) != 0) continue;
        const std::size_t off = dt + u32(e + 12), len = std::min<std::size_t>(u32(e + 4), 128);
        if (off >= d.size()) return {};
        std::string t = d.substr(off, std::min(len, d.size() - off));
        t.resize(std::strlen(t.c_str()));
        return t;
    }
    return {};
}
}  // namespace

// titles.names: Anzeigenamen je Titel-Kennung aus den Metadaten der Konsole, auch fuer nicht eingehaengte Titel und Systemanwendungen:
// /user/appmeta/<ID>/param.json, /user/app/<ID>/sce_sys/param.json, /system_ex/app/<ID>/sce_sys/param.json, /system/vsh/app/<ID>/sce_sys/param.json
// und /system_data/priv/appmeta/<ID>/param.sfo (PS4). Alle Kennungen aus vier Grossbuchstaben und fuenf Ziffern. Nur lesen, nur Namen (D17).
void collect_title_names(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    static const std::regex id_re("^[A-Z]{4}[0-9]{5}$");
    json names = json::object();
    std::size_t reads = 0;
    auto param_name = [&](const std::string& path, const std::string& id) {
        std::string text;
        if (++reads > 1200 || !fs.read_file(path, text) || text.size() > (256u << 10)) return std::string();
        if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);  // UTF-8-BOM
        const json j = json::parse(text, nullptr, false);
        std::string name = j.is_object() ? app_title_name(j, std::string()) : std::string();
        return name == id ? std::string() : name;  // ein Name, der nur die Kennung wiederholt, ist keiner
    };
    // Reihenfolge = Rang: was zuerst einen Namen liefert, gilt
    const std::pair<const char*, const char*> roots[] = {{"/user/appmeta", ""}, {"/user/app", "sce_sys/"}, {"/system_ex/app", "sce_sys/"}, {"/system/vsh/app", "sce_sys/"}};
    for (const auto& [root, sub] : roots)
        for (const auto& e : fs.list_dir(root)) {
            if (!e.is_dir || !std::regex_match(e.name, id_re) || names.contains(e.name)) continue;
            const std::string name = param_name(join_path(join_path(root, e.name), std::string(sub) + "param.json"), e.name);
            if (!name.empty()) names[e.name] = name;
        }
    for (const auto& e : fs.list_dir("/user/appmeta")) {  // PS4-Titel: Name aus der param.sfo
        std::string text;
        if (!e.is_dir || e.name.compare(0, 4, "CUSA") != 0 || !std::regex_match(e.name, id_re) || names.contains(e.name) || ++reads > 1200) continue;
        if (fs.read_file(join_path(join_path("/system_data/priv/appmeta", e.name), "param.sfo"), text) && text.size() <= (64u << 10))
            if (const std::string name = sfo_title(text); !name.empty()) names[e.name] = name;
    }
    f.set("titles.names", std::move(names));
}

void collect_storage(const Platform& p, Facts& f) {
    json arr = json::array();
    for (auto& s : p.sys().storage()) {
        double pct = s.total_bytes ? 100.0 * static_cast<double>(s.free_bytes) / static_cast<double>(s.total_bytes) : 0.0;
        arr.push_back({{"mount", s.mount}, {"total", s.total_bytes}, {"free", s.free_bytes}, {"free_pct", pct},
                       {"fstype", s.fstype}, {"readonly", s.read_only}});
    }
    f.set("storage.mounts", std::move(arr));
    for (auto& s : p.sys().storage())  // einfacher Pfad fuer die Messwerte im Verlauf
        if (s.mount == "/data" && s.total_bytes) f.set("storage.data_free_pct", 100.0 * static_cast<double>(s.free_bytes) / static_cast<double>(s.total_bytes));
}

// kstuff.version, kstuff.origin, smp.version, etahen.version ... (Quelle: ISystemInfo::components)
void collect_components(const Platform& p, Facts& f) {
    for (auto& [name, props] : p.sys().components())
        for (auto& [k, v] : props) f.set(safe_key(name) + "." + safe_key(k), v);
}

namespace {

// ShadowMount+ meldet beim Start "[API] HTTP/JSON ready: http://0.0.0.0:10101/api/v1 ..." (echtes Log, 1.7beta11). Daraus:
// smp.api.bind, smp.api.port und -- nur wenn die Plattform den Port pruefen kann -- smp.api.state ("open"/"closed").
// Ohne diese Zeile (API aus, aeltere Version, Start noch nicht abgeschlossen) fehlen die Fakten und keine Regel feuert.
// Geprueft wird 127.0.0.1: das passt zu 0.0.0.0 und 127.0.0.1; ist der Listener an eine bestimmte LAN-Adresse gebunden,
// sagt ein Loopback-Versuch nichts aus, dann bleibt der Zustand unbekannt. Die Bereit-Zeile steht nach einem laengeren
// Lauf nur noch am Anfang der Datei, deshalb wie bei der Version: erst die gelesenen Zeilen, dann die ersten 16 KiB.
void collect_smp_api(const Platform& p, Facts& f) {
    static const std::regex re(R"(\[API\] HTTP/JSON ready: http://([0-9A-Za-z.\-]+):([0-9]{1,5})/)");
    auto latest_in = [&](const std::vector<std::string>& lines, std::smatch& m) {
        for (auto it = lines.rbegin(); it != lines.rend(); ++it)
            if (std::regex_search(*it, m, re)) return true;
        return false;
    };
    std::vector<std::string> tail;
    if (const json* lines = f.get("smp.log.lines"); lines && lines->is_array())
        for (const auto& l : *lines)
            if (l.is_string()) tail.push_back(l.get<std::string>());
    // Die Treffergruppen werden sofort in eigene Strings kopiert: ein smatch zeigt in die durchsuchte Zeile, und die Zeilen der zweiten Suche
    // (head_lines) leben nur in diesem Block (Sanitizer-Fund, 12. Nov. 2026: Use-after-free).
    std::string bind, port_text;
    {
        std::smatch m;
        if (latest_in(tail, m)) {
            bind = m[1].str();
            port_text = m[2].str();
        } else {
            std::string head;
            if (!p.fs().read_range(join_path(kSmpDir, "debug.log"), 0, 16384, head)) return;
            const auto head_lines = split_lines(head);
            if (!latest_in(head_lines, m)) return;
            bind = m[1].str();
            port_text = m[2].str();
        }
    }
    const long port = std::strtol(port_text.c_str(), nullptr, 10);
    if (port < 1 || port > 65535) return;
    f.set("smp.api.bind", bind);
    f.set("smp.api.port", std::to_string(port));
    if (bind != "0.0.0.0" && bind != "127.0.0.1") return;
    switch (p.sys().local_port_state(static_cast<int>(port))) {
        case PortState::Open: f.set("smp.api.state", "open"); break;
        case PortState::Closed: f.set("smp.api.state", "closed"); break;
        case PortState::Unknown: break;
    }
}

}  // namespace

void collect_shadowmount(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    const std::string cfg_path = join_path(kSmpDir, "config.ini");

    std::string cfg_text;
    const bool cfg_read = fs.read_file(cfg_path, cfg_text);
    // Vorhanden, aber nicht lesbar (Lesefehler): nicht als "config.ini fehlt, Standardwerte" melden, sondern nichts ueber die Datei behaupten
    // (die uebrigen Fakten von ShadowMount+ werden trotzdem gesammelt)
    if (cfg_read || !fs.exists(cfg_path)) f.set("smp.config_present", cfg_read);
    Config cfg = parse_ini(cfg_text);
    f.set("smp.config", cfg.values);
    f.set("smp.scanpaths_custom", cfg.scanpaths);
    f.set("smp.config_v2", cfg.v2);
    // Nach der Umwandlung legt SM+ config-v1-backup/ready.ini an. Steht dann wieder eine v1-Datei in config.ini, verweigert
    // SM+ den Start (sm_config_file.c: Abbruch, damit die umgewandelten Dateien nicht von einer alten ueberschrieben werden).
    const bool v1_ready = fs.exists(join_path(kSmpDir, "config-v1-backup/ready.ini"));
    f.set("smp.v1_backup_ready", v1_ready);
    // SM+ setzt die Umwandlung nach der Marke nur fort, wenn config.ini Byte fuer Byte der Sicherung config-v1-backup/config.ini gleicht (same_file in
    // sm_config_file.c, sonst EBUSY und kein Start). Ist sie gleich, macht SM+ die unterbrochene Umwandlung selbst fertig: kein Befund.
    {
        std::string backup_text;
        f.set("smp.v1_matches_backup", v1_ready && cfg_read && fs.read_file(join_path(kSmpDir, "config-v1-backup/config.ini"), backup_text) && backup_text == cfg_text);
    }

    // Zeilen, die SM+ 1.7beta12 in einer v2-Datei ignoriert (flache v1-Namen) oder wegen derer es die Datei ablehnt.
    json v1keys = json::array(), problems = json::array();
    if (cfg.v2) {
        for (const auto& l : cfg.lines) {
            if (const V1Map* m = find_v1(l.key)) {
                // "[auto_update_ampr]" u. a. heissen in v1 und v2 gleich und stehen nicht in der Liste; hier nur echte v1-Namen.
                v1keys.push_back({{"key", m->v1}, {"value", l.value}, {"line", l.line}, {"section", l.section},
                                  {"target", m->section ? "[" + std::string(m->section) + "] " + m->key : std::string()},
                                  {"tsection", m->section ? m->section : ""}, {"tkey", m->key ? m->key : ""}, {"add", m->add}});
            } else if (const std::string bad = invalid_v2_value(l); !bad.empty()) {
                problems.push_back({{"line", l.line}, {"text", "L" + std::to_string(l.line) + ": " + bad}});
            }
        }
        for (int n : cfg.unreadable_lines) problems.push_back({{"line", n}, {"text", "L" + std::to_string(n)}});
        // Inhalt der Zeile (ohne Zeilenende) mitgeben: der Fix kommentiert nur aus, wenn die Zeile beim Anwenden noch so lautet (sonst hat sich die Datei geaendert)
        {
            std::vector<std::string> raw_lines;
            std::size_t start = 0;
            while (start <= cfg_text.size()) {
                const std::size_t e = cfg_text.find('\n', start);
                std::string l = cfg_text.substr(start, e == std::string::npos ? std::string::npos : e - start);
                if (!l.empty() && l.back() == '\r') l.pop_back();
                raw_lines.push_back(std::move(l));
                if (e == std::string::npos) break;
                start = e + 1;
            }
            for (auto& pr : problems) {
                const int ln = pr.value("line", 0);
                if (ln > 0 && static_cast<std::size_t>(ln) <= raw_lines.size()) pr["raw"] = raw_lines[static_cast<std::size_t>(ln) - 1];
            }
        }
        if (const json* ver = cfg.values.contains("config") && cfg.values["config"].is_object() && cfg.values["config"].contains("version") ? &cfg.values["config"]["version"] : nullptr;
            ver && ver->is_string() && ver->get<std::string>() != "2")
            problems.push_back({{"line", 0}, {"text", "[config] version = " + ver->get<std::string>() + " (erwartet: 2)"}});
    }
    f.set("smp.v1_keys", std::move(v1keys));
    f.set("smp.config_problems", std::move(problems));

    // Wirksame Einstellungen (Defaults laut SM+ README: scan depth 1, debug an).
    // fakelib: README kennt [fakelib] enabled; aelterer Schluessel backport_fakelib. Default "an" laut RULES.md (B5).
    // recursive_scan=1 erzwingt laut README scan_depth=2.
    int depth = parse_int(cfg_value(cfg, "scan", "depth", "scan_depth"), 1);
    if (parse_flag(cfg_value(cfg, "scan", "recursive", "recursive_scan"), 0) == 1) depth = std::max(depth, 2);
    f.set("smp.scan_depth", depth);
    f.set("smp.debug", parse_flag(cfg_value(cfg, "general", "debug", "debug"), 1));
    f.set("smp.fakelib_enabled", parse_flag(cfg_value(cfg, "fakelib", "enabled", "backport_fakelib"), 1));

    const bool custom = !cfg.scanpaths.empty();
    const std::vector<std::string> roots = custom ? cfg.scanpaths : default_scan_paths();
    f.set("smp.scan_roots", roots);
    f.set("smp.default_scan_roots", default_scan_paths());

    // Eigene Scanpfade auf einem Laufwerk, das nicht eingehaengt ist. Ohne Laufwerk sind /mnt/usbN und /mnt/extN auf der PS5
    // nur kleine tmpfs-Platzhalter (getfsstat auf der Test-Konsole, 9. Nov. 2026); fehlt die Speicherliste ganz, ist der
    // Zustand unbekannt und nichts wird gemeldet.
    {
        json missing = json::array();
        const auto storage = p.sys().storage();
        if (!storage.empty()) {
            for (const auto& root : cfg.scanpaths) {
                std::string drive;
                for (const char* prefix : {"/mnt/usb", "/mnt/ext"}) {
                    const std::string pre = prefix;
                    if (root.compare(0, pre.size(), pre) != 0) continue;
                    std::size_t i = pre.size();
                    while (i < root.size() && std::isdigit(static_cast<unsigned char>(root[i]))) ++i;
                    if (i > pre.size() && (i == root.size() || root[i] == '/')) drive = root.substr(0, i);
                }
                if (drive.empty()) continue;
                // Nur der ausdrueckliche Platzhalter zaehlt: eine Speicherliste ohne den Eintrag (aeltere Snapshots, unvollstaendige
                // Angaben) sagt nichts darueber, ob das Laufwerk steckt.
                const auto it = std::find_if(storage.begin(), storage.end(), [&](const StorageInfo& s) { return s.mount == drive; });
                if (it != storage.end() && it->fstype == "tmpfs") missing.push_back({{"path", root}, {"drive", drive}});
            }
        }
        f.set("smp.missing_drive_paths", std::move(missing));
    }
    // SM+ legt je installiertem Titel /user/app/<TITLE_ID>/mount_img.lnk (Pfad des Images) bzw. mount.lnk (Pfad des Ordners; bei
    // Images der Einhaengepunkt unter /mnt/shadowmnt) an (echtes Log und echte Dateien der Test-Konsole, 10. Nov. 2026). Damit bekommt
    // ein Image ohne TITLE_ID im Namen (z. B. Spiel.exfat) seine TITLE_ID, und ein Ordner desselben Titels daneben wird als Duplikat
    // erkannt: SM+ nutzt nur eine Quelle und meldet bei jedem Start "Duplikat <TITLE_ID> ignoriert". "active" = die von SM+ genutzte.
    std::map<std::string, std::string> active_source;  // Quellpfad -> TITLE_ID
    json links = json::array();
    {
        static const std::regex id_re("^PPSA[0-9]{5}$");
        for (const auto& app : fs.list_dir("/user/app")) {
            if (!app.is_dir || !std::regex_match(app.name, id_re)) continue;
            for (const char* kind : {"image", "folder"}) {
                std::string text;
                if (!fs.read_file(join_path(join_path("/user/app", app.name), std::string(kind) == "image" ? "mount_img.lnk" : "mount.lnk"), text)) continue;
                const auto nl = text.find_first_of("\r\n");
                if (nl != std::string::npos) text.erase(nl);
                text = trim(text);
                while (!text.empty() && text.back() == '\0') text.pop_back();
                if (text.size() < 2 || text.size() > 512 || text[0] != '/') continue;
                if (std::string(kind) == "folder" && starts_with_dir(text, "/mnt/shadowmnt")) continue;  // Einhaengepunkt eines Images, keine Quelle
                active_source[text] = app.name;
                links.push_back({{"titleid", app.name}, {"kind", kind}, {"path", text}});
            }
        }
    }
    f.set("smp.mount_links", std::move(links));

    auto entries = scan_roots(fs, roots);
    for (auto& [path, e] : entries) {
        const auto it = active_source.find(path);
        if (it == active_source.end()) continue;
        if (e.titleid.empty() && e.is_image) e.titleid = it->second;
        if (e.titleid == it->second) e.active = true;
    }

    json images = json::array(), deep = json::array();
    std::map<std::string, int> count;
    for (auto& [path, e] : entries)
        if (e.level <= depth && !e.titleid.empty()) ++count[e.titleid];

    json titles = json::array();
    for (auto& [path, e] : entries) {
        if (e.is_image) {
            json img = {{"name", e.name}, {"ext", e.ext}, {"path", e.path}, {"size", e.size}, {"level", e.level}};
            if (e.ext == ".exfat") {
                const ExfatInfo xi = exfat_info(fs, e.path);
                if (xi.cluster) img["cluster_size"] = xi.cluster;
                if (xi.volume_bytes) {
                    img["volume_bytes"] = xi.volume_bytes;
                    img["truncated"] = e.size < xi.volume_bytes ? 1 : 0;  // Datei kleiner als das beschriebene Dateisystem: unvollstaendige Kopie
                }
            }
            if (e.ext == ".ffpfs" || e.ext == ".ffpfsc") {
                std::string head;
                if (fs.read_range(e.path, 0, kPfsHeadBytes, head))
                    if (const std::uint64_t vol = pfs_volume_bytes(head)) {  // ein gebautes Abbild ist Blockzahl x Blockgroesse gross; kleiner = unvollstaendige Kopie
                        img["volume_bytes"] = vol;
                        img["truncated"] = e.size < vol ? 1 : 0;
                    }
            }
            if (e.ext != ".dat") {
                img["tiny"] = e.size < 512 ? 1 : 0;  // kleiner als ein Kopf: leer oder abgebrochen
            }
            images.push_back(std::move(img));
        }
        if (e.level > depth) {  // von SM+ bei dieser Tiefe nicht gescannt
            // Ohne erkennbare Titel-ID zaehlt nur ein Image mit echter Endung (die ID steht dann erst im Inneren); ein Spielordner oder eine
            // ".dat"-Datei (z. B. WPSettings.dat aus "System Volume Information") ist kein Spiel.
            if (e.titleid.empty() && (!e.is_image || e.ext == ".dat")) continue;
            // PS5 Cooling Center legt Sicherungen absichtlich unter <Laufwerk>/PS5-Sicherung/Spiele ab, tiefer als ShadowMount+ sucht (gamecopy.c)
            if (e.path.find("/PS5-Sicherung/") != std::string::npos) continue;
            deep.push_back({{"path", e.path}, {"level", e.level}, {"titleid", e.titleid}});
            continue;
        }
        if (!e.titleid.empty()) {
            json t = {{"titleid", e.titleid}, {"path", e.path}, {"root", e.root}, {"level", e.level}, {"dup_count", count[e.titleid]}, {"active", e.active}};
            if (!e.title_name.empty()) t["name"] = e.title_name;
            titles.push_back(std::move(t));
        }
    }
    f.set("smp.images", std::move(images));
    f.set("smp.titles", std::move(titles));
    f.set("smp.deep_sources", std::move(deep));

    // B9: Spiele in Standardpfaden, die wegen eigener Scanpfade nicht mehr gescannt werden.
    json hidden = json::array();
    if (custom)
        for (auto& [path, e] : scan_roots(fs, default_scan_paths(), std::min(depth, kMaxScanLevel))) {
            if (e.level > depth || e.titleid.empty()) continue;
            bool covered = std::any_of(cfg.scanpaths.begin(), cfg.scanpaths.end(), [&](auto& r) { return starts_with_dir(path, r); });
            if (!covered) hidden.push_back({{"path", e.path}, {"root", e.root}, {"titleid", e.titleid}});
        }
    f.set("smp.hidden_sources", std::move(hidden));

    collect_log_lines(fs, join_path(kSmpDir, "debug.log"), f, "smp.log.lines");
    drop_resolved_smp_errors(p, join_path(kSmpDir, "debug.log"), f);
    collect_log_lines(fs, join_path(kSmpDir, "autotune.ini"), f, "smp.autotune.lines");

    // Hat SM+ die Konfiguration abgelehnt, steht das im Log: "[CFG] invalid <was> at line N: <Schluessel>=<Wert>" bzw.
    // "[CFG] cannot read <Datei> near line N". Die Zeilennummer N zaehlt in der geglaetteten Liste, nicht in der Datei.
    if (const json* lines = f.get("smp.log.lines"); lines && lines->is_array()) {
        static const std::regex re(R"(\[CFG\] (invalid .*|cannot read .*))");
        json log_problems = json::array();
        for (const auto& l : *lines) {
            if (!l.is_string()) continue;
            std::smatch m;
            const std::string line = l.get<std::string>();
            if (std::regex_search(line, m, re)) log_problems.push_back({{"line", 0}, {"text", "Log: [CFG] " + trim(m[1].str())}});
        }
        if (!log_problems.empty()) {
            json all = f.get("smp.config_problems") ? *f.get("smp.config_problems") : json::array();
            for (auto& p2 : log_problems) all.push_back(std::move(p2));
            f.set("smp.config_problems", std::move(all));
        }
    }
    collect_unstable_sources(f);

    // ShadowMount+ schreibt beim Start "ShadowMount+ v1.7beta11 ... FW: 12.00" ins debug.log (erster Konsolenlauf).
    // Dient als Versionsquelle, solange die Plattform keine Komponenten-Version liefert; die juengste Startzeile gilt.
    // Auf einer laenger laufenden Konsole ist das Log laenger als die gelesenen letzten Zeilen, die Startzeile steht dann
    // nur noch am Anfang der Datei (am 8. Nov. so auf der Test-Konsole): deshalb zusaetzlich die ersten 16 KiB pruefen.
    if (!f.get("smp.version")) {
        static const std::regex re(R"(ShadowMount\+ v([0-9][0-9A-Za-z.\-]*))");
        auto latest_in = [&](const std::vector<std::string>& lines) {
            for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
                std::smatch m;
                if (!std::regex_search(*it, m, re)) continue;
                std::string v = m[1].str();
                while (!v.empty() && (v.back() == '.' || v.back() == '-')) v.pop_back();
                if (!v.empty()) return v;
            }
            return std::string();
        };
        std::vector<std::string> tail;
        if (const json* lines = f.get("smp.log.lines"); lines && lines->is_array())
            for (const auto& l : *lines)
                if (l.is_string()) tail.push_back(l.get<std::string>());
        std::string v = latest_in(tail);
        if (v.empty()) {
            std::string head;
            if (fs.read_range(join_path(kSmpDir, "debug.log"), 0, 16384, head)) v = latest_in(split_lines(head));
        }
        if (!v.empty()) f.set("smp.version", v);
    }
    collect_smp_api(p, f);
    collect_mounts(fs, f);
}

// Spielstaende und Konto: Die Metadaten jedes Spielstands (/user/home/<uid>/savedata_prospero_meta/user/<TITLE_ID>/[sce_bu_]<Name>.sfo,
// Format PSF) tragen ACCOUNT_ID, die Konto-ID, mit der er erstellt wurde. Der "Spielstandspeicher" sce_sdmemory legt das System bei jedem
// Spielstart neu an, seine ACCOUNT_ID ist daher die des jetzt aktiven Kontos. Beobachtung auf der Test-Konsole (10. Nov. 2026): Alle
// Spielstaende bis zum 3. Nov. tragen eine andere Konto-ID als die Speicher seit dem 7. Nov.; drei verschiedene Titel mit der alten ID
// zeigten im Spiel "Die gespeicherten Daten koennen nicht geladen werden, weil sie beschaedigt sind" (Eintrag "Beschaedigte Daten"),
// obwohl ihre Abbilder strukturell gesund sind. Ein Block-Vergleich von Abbild und Sicherung taugt dafuer nicht: auch die Abbilder
// von Spielstaenden, die nichts melden, weichen dort massiv ab. Die Liste in den Einstellungen zeigt alte Spielstaende trotzdem normal.
// Ohne eindeutige aktuelle Konto-ID (kein Speicher oder zwei verschiedene) wird nichts gemeldet.
static bool parse_psf(const std::string& d, std::map<std::string, std::string>& out) {
    auto u16 = [&](std::size_t o) { return static_cast<std::uint32_t>(static_cast<unsigned char>(d[o])) | static_cast<std::uint32_t>(static_cast<unsigned char>(d[o + 1])) << 8; };
    auto u32 = [&](std::size_t o) { return u16(o) | u16(o + 2) << 16; };
    if (d.size() < 20 || d.compare(0, 4, std::string("\0PSF", 4)) != 0) return false;
    const std::uint32_t key_table = u32(8), data_table = u32(12), count = u32(16);
    if (count > 64 || 20 + static_cast<std::uint64_t>(count) * 16 > d.size()) return false;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::size_t e = 20 + static_cast<std::size_t>(i) * 16;
        const std::uint32_t key_off = u16(e), fmt = u16(e + 2), len = u32(e + 4), data_off = u32(e + 12);
        const std::uint64_t kpos = static_cast<std::uint64_t>(key_table) + key_off, dpos = static_cast<std::uint64_t>(data_table) + data_off;
        if (kpos >= d.size() || dpos + len > d.size() || len > 4096) continue;
        const auto kend = d.find('\0', static_cast<std::size_t>(kpos));
        if (kend == std::string::npos) continue;
        const std::string key = d.substr(static_cast<std::size_t>(kpos), kend - static_cast<std::size_t>(kpos));
        std::string raw = d.substr(static_cast<std::size_t>(dpos), len);
        if (fmt == 0x0204) {
            while (!raw.empty() && raw.back() == '\0') raw.pop_back();
            out[key] = raw;
        } else {
            static const char* hex = "0123456789abcdef";
            std::string h;
            for (unsigned char c : raw) h += {hex[c >> 4], hex[c & 15]};
            out[key] = h;
        }
    }
    return true;
}

void collect_savedata(const Platform& p, Facts& f) {
    static const std::regex id_re("^PPSA[0-9]{5}$"), account_re("^[0-9a-f]{16}$");
    const IFileSystem& fs = p.fs();
    json foreign = json::array();
    std::string first_current;
    for (const auto& user : fs.list_dir("/user/home")) {
        if (!user.is_dir) continue;
        const std::string meta = join_path(join_path("/user/home", user.name), "savedata_prospero_meta/user");
        struct Save {
            std::string titleid, name, title, account, path;
            bool memory;
        };
        std::vector<Save> saves;
        std::set<std::string> seen;
        for (const auto& title : fs.list_dir(meta)) {
            if (!title.is_dir || !std::regex_match(title.name, id_re)) continue;
            for (const auto& file : fs.list_dir(join_path(meta, title.name))) {
                if (file.is_dir || file.size > 65536 || file.name.size() < 5 || file.name.compare(file.name.size() - 4, 4, ".sfo") != 0) continue;
                std::string data;
                std::map<std::string, std::string> psf;
                const std::string path = join_path(join_path(meta, title.name), file.name);
                if (!fs.read_file(path, data) || !parse_psf(data, psf)) continue;
                const std::string account = psf.count("ACCOUNT_ID") ? psf["ACCOUNT_ID"] : std::string();
                if (!std::regex_match(account, account_re) || account == "0000000000000000") continue;
                std::string name = psf.count("SAVEDATA_DIRECTORY") ? psf["SAVEDATA_DIRECTORY"] : file.name.substr(0, file.name.size() - 4);
                if (name.empty() || !seen.insert(title.name + "/" + name).second) continue;
                saves.push_back({title.name, name, psf.count("MAINTITLE") ? psf["MAINTITLE"] : std::string(), account, path, name == "sce_sdmemory"});
            }
        }
        std::set<std::string> current;
        for (const auto& s : saves)
            if (s.memory) current.insert(s.account);
        if (current.size() != 1) continue;
        const std::string& now = *current.begin();
        if (first_current.empty()) first_current = now;
        for (const auto& s : saves) {
            if (s.memory || s.account == now) continue;
            foreign.push_back({{"uid", user.name}, {"titleid", s.titleid}, {"name", s.name}, {"title", s.title}, {"account", s.account},
                               {"current", now}, {"path", s.path}, {"label", s.titleid + " " + s.name + (s.title.empty() ? std::string() : " (" + s.title + ")")}});
        }
    }
    if (!first_current.empty()) f.set("savedata.current_account", first_current);
    f.set("savedata.foreign", std::move(foreign));
}

// Startverlauf und Fehlerverlauf der Systemsoftware (beides auf der Test-Konsole am 10. Nov. 2026 gelesen, nur lesend).
// /system_data/priv/vshlog/vshlog.0.txt: eine Zeile je Ereignis, z. B. "Mon, 12 Oct 2026 16:52:51 +0000 Boot up (build#..., MAIN_SOC)",
// "... Shutdown for reboot", "... Shutdown". Jeder normale Neustart steht als "Shutdown for reboot" vor dem naechsten "Boot up" (40 von 49).
// Folgt ein "Boot up" direkt auf ein anderes "Boot up", ging die Sitzung ohne protokolliertes Herunterfahren zu Ende; das passt zu
// Absturz oder Stromverlust (abgeleitet, nicht bestaetigt). Fenster: 14 Tage vor dem letzten Eintrag, damit die Pruefung am PC gegen
// einen Snapshot dasselbe ergibt wie auf der Konsole.
// /system_data/priv/error/history/*.json: je Fehlermeldung eine JSON-Datei (Ring, 100 Stueck): shortError, titleId, tick (Mikrosekunden
// seit Jahr 1). Die Regeln werten Paare aus Code und Titel aus.
static std::int64_t days_from_civil(int y, int m, int d) {
    y -= m <= 2 ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = y - era * 400;
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<std::int64_t>(era) * 146097 + doe - 719468;
}

static std::string iso_from_epoch(std::int64_t t) {
    std::int64_t days = t / 86400;
    std::int64_t rem = t % 86400;
    if (rem < 0) {
        rem += 86400;
        --days;
    }
    days += 719468;
    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const int doe = static_cast<int>(days - era * 146097);
    const int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = yoe + static_cast<int>(era) * 400;
    const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int mp = (5 * doy + 2) / 153;
    const int d = doy - (153 * mp + 2) / 5 + 1;
    const int m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) ++y;
    char buf[40];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02dZ", y, m, d, static_cast<int>(rem / 3600), static_cast<int>(rem % 3600 / 60), static_cast<int>(rem % 60));
    return buf;
}

// "Mon, 12 Oct 2026 16:52:51 +0200 Boot up (...)" -> Unix-Sekunden (UTC) und Rest der Zeile.
static bool parse_vsh_line(const std::string& line, std::int64_t& epoch, std::string& msg) {
    static const std::regex re(R"(^\w{3}, (\d{1,2}) (\w{3}) (\d{4}) (\d{2}):(\d{2}):(\d{2}) ([+-])(\d{2})(\d{2}) (.*)$)");
    static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    std::smatch m;
    if (!std::regex_match(line, m, re)) return false;
    int mon = 0;
    for (int i = 0; i < 12; ++i)
        if (m[2].str() == months[i]) mon = i + 1;
    if (!mon) return false;
    const std::int64_t local = days_from_civil(std::stoi(m[3]), mon, std::stoi(m[1])) * 86400 + std::stoi(m[4]) * 3600 + std::stoi(m[5]) * 60 + std::stoi(m[6]);
    const int off = (std::stoi(m[8]) * 3600 + std::stoi(m[9]) * 60) * (m[7].str() == "-" ? -1 : 1);
    epoch = local - off;
    msg = m[10].str();
    return true;
}

// Spielraum zwischen kern.boottime und dem Eintrag "Boot up" (gemessen 5 bis 8 s an beiden Test-Konsolen). Ein frueherer Start faellt nie hinein:
// zwischen seinem Beginn und dem naechsten liegen ein Check-up, das Herunterfahren und rund 20 s bis zum neuen Eintrag.
constexpr std::int64_t kBootSlack = 60;

std::int64_t session_start(const Platform& p) {
    const std::int64_t boot = p.sys().boot_epoch();
    if (boot <= 0) return 0;
    std::string text;
    if (!read_tail(p.fs(), "/system_data/priv/vshlog/vshlog.0.txt", 64u << 10, text)) return boot;
    std::size_t pos = text.rfind(" Boot up (");
    if (pos == std::string::npos) return boot;
    pos = text.rfind('\n', pos);
    std::int64_t start = 0, suspended = 0, asleep = 0;  // suspended = Beginn einer noch offenen Ruhezeit
    for (auto line : split_lines(text.substr(pos == std::string::npos ? 0 : pos + 1))) {
        while (!line.empty() && line.back() == '\r') line.pop_back();
        cap_line(line);
        std::int64_t t = 0;
        std::string msg;
        if (!parse_vsh_line(line, t, msg)) {
            if (start == 0) return boot;  // der Starteintrag selbst ist nicht lesbar
            continue;
        }
        if (start == 0) {
            start = t;
        } else if (msg.compare(0, 7, "Suspend") == 0) {
            suspended = t;
        } else if (msg.compare(0, 6, "Resume") == 0 && suspended > 0) {
            asleep += std::max<std::int64_t>(0, t - suspended);
            suspended = 0;
        }
    }
    // Der Eintrag muss zum laufenden Start gehoeren: Ein Abstand, den die Ruhezeiten nicht erklaeren, heisst verstellte Uhr oder fehlender Eintrag.
    if (start <= 0 || start > boot + kBootSlack || boot - start > asleep + kBootSlack) return boot;
    return std::min(start, boot);
}

bool same_session(const Platform& p, std::int64_t old_boot_epoch) {
    const std::int64_t boot = p.sys().boot_epoch();
    return boot > 0 && old_boot_epoch > 0 && old_boot_epoch >= session_start(p) - kBootSlack && old_boot_epoch <= boot + kBootSlack;
}

void collect_system_logs(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    // Neustarts ohne protokolliertes Herunterfahren, nach denen die Konsole von selbst hochfuhr (Startgrund MAIN_SOC). So sieht ein Neustart aus, den ein
    // Werkzeug oder Payload ausloest: auf der zweiten Test-Konsole 15 von 17 solchen Starts, nach jedem steht 10 s spaeter CE-108262-9 im Fehlerverlauf
    // (18. Dez. 2026, Marc: die Neustarts kamen aus einem Fenster am PC, kein Fehler). Musste die Konsole danach von Hand eingeschaltet werden
    // (POWER_BUTTON, BLUETOOTH), war sie unerwartet aus: das zaehlt boot.unclean_off_14d.
    std::vector<std::int64_t> self_restarts;
    {  // Startverlauf
        std::string text;
        if (read_tail(fs, "/system_data/priv/vshlog/vshlog.0.txt", 1u << 20, text)) {  // juengstes MiB; eine erste angeschnittene Zeile verwirft parse_vsh_line
            struct Ev {
                std::int64_t t;
                bool boot;
                std::string cause;
            };
            std::vector<Ev> evs;
            for (auto line : split_lines(text)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
                cap_line(line);  // vor dem regulaeren Ausdruck: eine ueberlange Zeile (nach Stromausfall mit NUL aufgefuellt) brachte std::regex zum Absturz
                std::int64_t t = 0;
                std::string msg;
                if (!parse_vsh_line(line, t, msg)) continue;
                Ev e{t, msg.compare(0, 7, "Boot up") == 0, std::string()};
                if (e.boot) {
                    static const std::regex cause_re(R"(, (\w+)\)\s*$)");
                    std::smatch m;
                    if (std::regex_search(msg, m, cause_re)) e.cause = m[1].str();
                }
                evs.push_back(std::move(e));
            }
            if (!evs.empty()) {
                std::int64_t last = evs[0].t;
                for (const auto& e : evs) last = std::max(last, e.t);
                json unclean = json::array();
                int boots = 0, n14 = 0, off14 = 0;
                for (std::size_t i = 0; i < evs.size(); ++i) {
                    if (!evs[i].boot) continue;
                    ++boots;
                    if (i == 0 || !evs[i - 1].boot) continue;
                    const bool recent = evs[i].t >= last - 14 * 86400;
                    const bool self = evs[i].cause == "MAIN_SOC";
                    unclean.push_back({{"ts", iso_from_epoch(evs[i].t)}, {"epoch", evs[i].t}, {"cause", evs[i].cause}, {"recent", recent}, {"self", self}});
                    if (recent) ++n14;
                    if (recent && !self) ++off14;
                    if (self) self_restarts.push_back(evs[i].t);
                }
                f.set("boot.log_last", iso_from_epoch(last));
                f.set("boot.log_last_epoch", last);
                f.set("boot.boots_total", boots);
                f.set("boot.unclean_total", static_cast<int>(unclean.size()));
                f.set("boot.unclean_14d", n14);
                f.set("boot.unclean_off_14d", off14);
                // neueste zuerst: die Belege eines Befunds sind auf 20 begrenzt, ein neuer Neustart darf nicht hinten abgeschnitten werden (Einmal-Hinweise, once.hpp)
                std::reverse(unclean.begin(), unclean.end());
                f.set("boot.unclean", std::move(unclean));
            }
        }
    }
    if (fs.is_dir("/system_data/priv/error/history")) {  // Fehlerverlauf (fehlt der Ordner, fehlt der Fakt: nicht "0 Fehler")
        const std::string dir = "/system_data/priv/error/history";
        struct Agg {
            int count = 0;          // ohne Meldungen direkt nach einem Neustart von selbst
            int after_restart = 0;  // Meldungen bis 120 s nach einem Neustart von selbst: Bericht ueber das Ende der vorigen Sitzung, kein Fehler des Titels
            std::int64_t last = 0, last_other = 0, last_restart = 0;
        };
        auto after_self_restart = [&](std::int64_t when) {
            for (const auto t : self_restarts)
                if (when >= t && when <= t + 120) return true;
            return false;
        };
        std::map<std::pair<std::string, std::string>, Agg> pairs;
        int total = 0, seen = 0, payload_msgs = 0;
        static const std::regex code_re("^[A-Za-z0-9]{1,4}-[0-9]{3,6}(-[0-9]{1,2})?$|^0x[0-9A-Fa-f]{8}$"), title_re("^[A-Z]{4}[0-9]{5}$|^NPXS[0-9]{5}$");
        for (const auto& e : fs.list_dir(dir)) {
            if (e.is_dir || e.size > 4096 || e.name.size() < 6 || e.name.compare(e.name.size() - 5, 5, ".json") != 0) continue;
            if (++seen > 400) break;
            std::string t;
            if (!fs.read_file(join_path(dir, e.name), t)) continue;
            if (t.compare(0, 3, "\xEF\xBB\xBF") == 0) t.erase(0, 3);
            const json j = json::parse(t, nullptr, false);
            if (!j.is_object() || !j.contains("shortError") || !j["shortError"].is_string()) continue;
            const std::string code = j["shortError"].get<std::string>();
            if (!std::regex_match(code, code_re)) continue;
            // CE-108256-2 (intern 0x80BA000D) mit eigenem Text: so zeigen Payloads Meldungen an ("Welcome to NoUpdate", "ZER0DAY: ..."), kein Fehler
            // des Systems (Fehlerverlauf der Test-Konsole, 28. Nov. 2026). Nur gezaehlt, nicht in errors.pairs.
            if (code == "CE-108256-2" && (!j.contains("internalErrorCode") || (j["internalErrorCode"].is_number_integer() &&
                                                                              (j["internalErrorCode"].get<std::int64_t>() & 0xffffffffLL) == 0x80BA000DLL))) {
                ++payload_msgs;
                continue;
            }
            std::string title = j.contains("titleId") && j["titleId"].is_string() ? j["titleId"].get<std::string>() : std::string();
            if (!title.empty() && !std::regex_match(title, title_re)) title.clear();
            std::int64_t when = 0;
            if (j.contains("tick") && j["tick"].is_number_integer()) when = j["tick"].get<std::int64_t>() / 1000000 - 62135596800LL;
            Agg& a = pairs[{code, title}];
            if (when > 0 && after_self_restart(when)) {
                ++a.after_restart;
                a.last_restart = std::max(a.last_restart, when);
            } else {
                ++a.count;
                a.last_other = std::max(a.last_other, when);
            }
            a.last = a.count > 0 ? a.last_other : a.last_restart;  // Zeitpunkt im Beleg: die gezaehlten Meldungen, sonst die nach Neustarts
            ++total;
        }
        json arr = json::array();
        // juengste zuerst: die Belege eines Befunds sind auf 20 begrenzt, ein neuer Fehler darf nicht hinten abgeschnitten werden (Einmal-Hinweise)
        std::vector<std::pair<std::pair<std::string, std::string>, Agg>> ordered(pairs.begin(), pairs.end());
        std::stable_sort(ordered.begin(), ordered.end(), [](const auto& x, const auto& y) { return x.second.last > y.second.last; });
        for (const auto& [key, a] : ordered) {
            const std::string day = a.last > 0 ? iso_from_epoch(a.last).substr(0, 10) : std::string();
            // Im Beleg der Zeitpunkt des letzten Auftretens (nicht nur der Tag): ein neues Auftreten am selben Tag ist ein neues Ereignis (Einmal-Hinweise, once.hpp)
            const std::string when = a.last > 0 ? iso_from_epoch(a.last) : std::string();
            arr.push_back({{"code", key.first}, {"titleid", key.second}, {"count", a.count}, {"count_all", a.count + a.after_restart}, {"after_restart", a.after_restart},
                           {"last", day}, {"last_epoch", a.last}, {"last_other_epoch", a.last_other}, {"last_restart_epoch", a.last_restart},
                           {"label", key.first + " - " + (key.second.empty() ? std::string("System") : key.second) + " - " + std::to_string(a.count) + "x" + (when.empty() ? std::string() : ", " + when)}});
        }
        f.set("errors.total", total);
        f.set("errors.payload_messages", payload_msgs);
        f.set("errors.pairs", std::move(arr));
    }
}

// Datenbanken der Systemsoftware (SQLite), Stufe 1: nur Kopf, Groesse und Journal, ohne die Datenbank zu oeffnen. Pfade und Zustand
// auf der Test-Konsole am 10. Nov. 2026 per FTP gelesen: 15 Dateien, alle mit gueltigem Kopf, und die Seitenzahl im Kopf ergibt genau die
// Dateigroesse. SQLite-Dateiformat (sqlite.org/fileformat2.html): Kopf 100 Bytes; Seitengroesse bei 16 (1 = 65536); Nutzlast-Anteile bei
// 21..23 sind immer 64/32/32; Aenderungszaehler bei 24, Seitenzahl bei 28 und "Version-valid-for" bei 92 -- die Seitenzahl im Kopf gilt nur,
// wenn Aenderungszaehler und Version-valid-for gleich sind. Ein Journal ("<db>-journal") mit der Kennung d9 d5 05 f9 20 a1 63 d7 am Anfang
// ist eine unfertige Transaktion; SQLite rollt sie beim naechsten Oeffnen zurueck.
void collect_databases(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    std::vector<std::string> dirs = {"/system_data/priv/mms", "/system_data/priv/license", "/system_data/priv/pbtc", "/system_data/priv/cache/httpcache/nobackup",
                                     "/system_data/priv/system_logger2/nobackup/database"};
    for (const char* root : {"/system_data/savedata_prospero", "/system_data/savedata"})
        for (const auto& u : fs.list_dir(root))
            if (u.is_dir) dirs.push_back(join_path(join_path(root, u.name), "db/user"));
    auto be16 = [](const std::string& s, std::size_t o) { return (static_cast<unsigned>(static_cast<unsigned char>(s[o])) << 8) | static_cast<unsigned char>(s[o + 1]); };
    auto be32 = [&](const std::string& s, std::size_t o) { return (be16(s, o) << 16) | be16(s, o + 2); };
    json files = json::array();
    int count = 0;
    for (const auto& dir : dirs) {
        std::map<std::string, std::uint64_t> sizes;
        for (const auto& e : fs.list_dir(dir))
            if (!e.is_dir) sizes[e.name] = e.size;
        for (const auto& [name, size] : sizes) {
            if (name.size() < 4 || name.compare(name.size() - 3, 3, ".db") != 0) continue;
            if (++count > 64) break;
            const std::string path = join_path(dir, name);
            json d = {{"path", path}, {"name", name}, {"size", size}, {"readable", 0}, {"header_bad", 0}, {"truncated", 0}, {"unaligned", 0},
                      {"page_size", 0}, {"header_pages", 0}, {"journal_hot", 0}, {"journal_size", -1}, {"wal_size", -1}, {"integrity", -1}, {"integrity_note", ""}, {"integrity_skip", ""}};
            std::string head;
            if (size > 0 && size < 100 && fs.read_range(path, 0, 100, head) && head.size() == size) {
                d["readable"] = 1;  // kuerzer als der 100-Byte-Kopf einer SQLite-Datei: kann keine gueltige Datenbank sein
                d["header_bad"] = 1;
            } else if (fs.read_range(path, 0, 100, head) && head.size() == 100) {
                d["readable"] = 1;
                unsigned page = be16(head, 16);
                if (page == 1) page = 65536;
                const bool page_ok = page >= 512 && page <= 65536 && (page & (page - 1)) == 0;
                const bool magic_ok = head.compare(0, 16, std::string("SQLite format 3\0", 16)) == 0;
                const bool fractions_ok = static_cast<unsigned char>(head[21]) == 64 && static_cast<unsigned char>(head[22]) == 32 && static_cast<unsigned char>(head[23]) == 32;
                d["header_bad"] = magic_ok && page_ok && fractions_ok ? 0 : 1;
                if (!d["header_bad"].get<int>()) {
                    const std::uint64_t pages = be32(head, 28);
                    d["page_size"] = page;
                    d["header_pages"] = pages;
                    d["unaligned"] = size % page != 0 ? 1 : 0;
                    // Die Seitenzahl im Kopf gilt nur, wenn Aenderungszaehler und "Version-valid-for" uebereinstimmen.
                    if (be32(head, 24) == be32(head, 92) && pages > 0 && size < pages * page) d["truncated"] = 1;
                }
            }
            if (const auto j = sizes.find(name + "-journal"); j != sizes.end()) {
                d["journal_size"] = j->second;
                std::string jh;
                if (j->second >= 8 && fs.read_range(path + "-journal", 0, 8, jh) && jh.size() == 8 && jh == std::string("\xd9\xd5\x05\xf9\x20\xa1\x63\xd7", 8)) d["journal_hot"] = 1;
            }
            if (const auto w = sizes.find(name + "-wal"); w != sizes.end()) d["wal_size"] = w->second;
            // Stufe 2: integrity_check auf einer Kopie im Arbeitsspeicher (SQLite ohne Dateizugriff). Nicht geprueft wird bei auffaelligem Kopf, offenem
            // Rollback-Journal, Dateien ueber 32 MiB und wenn sich Datei oder WAL beim zweimaligen Lesen unterscheiden (die Konsole schreibt gerade).
            // Ein WAL mit Eintraegen wird in die Kopie eingerechnet, wie SQLite es beim Oeffnen tut. Der Grund steht in "integrity_skip"; "nicht
            // getestet" ist ein eigener Zustand und heisst nie "gesund".
            constexpr std::uint64_t kMaxIntegrityBytes = 32u << 20;
            const std::int64_t wal_size = d["wal_size"].get<std::int64_t>();
            std::string skip;
            if (d["readable"] != 1) skip = "unlesbar";
            else if (d["header_bad"] == 1 || d["truncated"] == 1 || d["unaligned"] == 1) skip = "kopf";
            else if (d["journal_hot"] == 1) skip = "journal";
            else if (size < 512) skip = "klein";
            else if (size > kMaxIntegrityBytes) skip = "gross";
            else if (wal_size > static_cast<std::int64_t>(kMaxIntegrityBytes)) skip = "wal_gross";
            if (skip.empty()) {
                std::string first, second, wal1, wal2;
                const bool wal_used = wal_size > 32;
                if (!fs.read_file(path, first) || !fs.read_file(path, second) || (wal_used && (!fs.read_file(path + "-wal", wal1) || !fs.read_file(path + "-wal", wal2)))) skip = "unlesbar";
                else if (first != second || wal1 != wal2 || first.size() != size) skip = "aendert_sich";
                else {
                    const SqliteCheck c = sqlite_integrity_check(first, wal1);
                    if (!c.ran) skip = "nicht_startbar";
                    else {
                        d["integrity"] = c.ok ? 1 : 0;
                        if (!c.ok) d["integrity_note"] = c.note;
                    }
                }
            }
            d["integrity_skip"] = skip;
            files.push_back(std::move(d));
        }
    }
    int integrity_tested = 0;
    for (const auto& d : files)
        if (d["integrity"] != -1) ++integrity_tested;
    f.set("db.integrity_tested", integrity_tested);
    f.set("db.count", static_cast<int>(files.size()));
    f.set("db.files", std::move(files));
}

// Spielordner: Dateinamen, die sich nur in Gross-/Kleinschreibung von dem unterscheiden, was das Spiel laedt. UFS (interne SSD, UFS2-Images) und
// nullfs darueber unterscheiden Gross- und Kleinschreibung, exFAT und FAT nicht. Belegt (ShadowMount+ #159 und #173, Eigentuemer: "Rename it" bzw.
// "use exfat or rename files", mehrere Nutzer bestaetigen): Unity-Spiele laden Media/Modules/Il2CppUserAssemblies.prx; liegt dort
// Il2cppUserAssemblies.prx, stuerzt das Spiel gleich nach dem Start ab (SIGSEGV in der eboot.bin, Adresse 0x0). Nur dieser eine Name ist bekannt;
// was ein Spiel sonst laedt, laesst sich von aussen nicht wissen. case_sensitive: 1 = Dateisystem unterscheidet (Befund), 0 = exFAT/FAT (harmlos).
void collect_game_files(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    const auto storage = p.sys().storage();
    auto fstype_of = [&](const std::string& path) {
        std::string best_mount, best_type;
        for (const auto& s : storage)
            if (path.compare(0, s.mount.size(), s.mount) == 0 && (path.size() == s.mount.size() || path[s.mount.size()] == '/' || s.mount == "/") && s.mount.size() >= best_mount.size()) {
                best_mount = s.mount;
                best_type = s.fstype;
            }
        return best_type;
    };
    json mismatches = json::array();
    const json* titles = f.get("smp.titles");
    std::set<std::string> done;
    if (titles && titles->is_array())
        for (const auto& t : *titles) {
            if (!t.is_object() || !t.contains("path") || !t["path"].is_string() || !t.contains("titleid") || !t["titleid"].is_string()) continue;
            const std::string path = t["path"].get<std::string>();
            if (!done.insert(path).second || !fs.is_dir(path)) continue;
            const std::string dir = join_path(path, "Media/Modules");
            for (const auto& e : fs.list_dir(dir)) {
                if (e.is_dir || lower(e.name) != "il2cppuserassemblies.prx" || e.name == "Il2CppUserAssemblies.prx") continue;
                const std::string type = fstype_of(dir);
                const bool insensitive = type == "exfatfs" || type == "msdosfs";
                // Dateisystemart unbekannt (Mount nicht gefunden): case_sensitive -1, damit weder der Befund fuer unterscheidende noch fuer nicht unterscheidende
                // Dateisysteme zutrifft
                mismatches.push_back({{"titleid", t["titleid"]}, {"path", join_path(dir, e.name)}, {"expected", "Il2CppUserAssemblies.prx"}, {"actual", e.name},
                                      {"fstype", type}, {"case_sensitive", type.empty() ? -1 : (insensitive ? 0 : 1)}});
            }
        }
    f.set("games.case_mismatch", std::move(mismatches));

    // eboot.bin: nur offensichtlich Unbrauchbares. Gueltig sind ELF (7F 45 4C 46) und SELF (4F 15 3D 1D, 54 14 F5 EE); verschluesselte Teile werden
    // nie gelesen. Gemeldet wird nur eine Datei unter 64 Byte oder eine reine Textdatei (z. B. eine gespeicherte Fehlerseite statt der Datei);
    // jedes andere unbekannte Format gilt als "nicht pruefbar" und ist kein Befund.
    json bad = json::array();
    done.clear();
    if (titles && titles->is_array())
        for (const auto& t : *titles) {
            if (!t.is_object() || !t.contains("path") || !t["path"].is_string() || !t.contains("titleid") || !t["titleid"].is_string()) continue;
            const std::string path = t["path"].get<std::string>();
            if (!done.insert(path).second || !fs.is_dir(path)) continue;
            std::uint64_t size = 0;
            bool found = false;
            for (const auto& e : fs.list_dir(path))
                if (!e.is_dir && e.name == "eboot.bin") {
                    size = e.size;
                    found = true;
                }
            if (!found) continue;
            std::string head;
            fs.read_range(join_path(path, "eboot.bin"), 0, 64, head);
            std::string reason;
            if (size < 64) {
                reason = "too_small";
            } else if (head.size() >= 16 && head.compare(0, 4, "\x7f" "ELF") != 0 && head.compare(0, 4, "\x4f\x15\x3d\x1d") != 0 && head.compare(0, 4, "\x54\x14\xf5\xee") != 0) {
                const bool text = std::all_of(head.begin(), head.begin() + 16, [](unsigned char c) { return (c >= 0x20 && c < 0x7f) || c == '\n' || c == '\r' || c == '\t'; });
                if (text) reason = "text";
            }
            if (!reason.empty()) bad.push_back({{"titleid", t["titleid"]}, {"path", join_path(path, "eboot.bin")}, {"size", size}, {"reason", reason}});
        }
    f.set("games.eboot_problems", std::move(bad));

    // Programmdateien ohne Ausfuehrungsbit (CE-107750-0): Die Konsole startet eine eboot.bin oder ein Modul nicht, das nicht ausfuehrbar ist. Je nach FTP-Server legt
    // die Kopie die Dateien mit 0666 statt 0777 an (gemessen an FW 12.00: ftpsrv 0777 startet, zftpd 0666 startet nicht; eigener Konsolentest am 13. Nov. 2026 mit
    // einer eboot.bin ohne Ausfuehrungsrecht). Geprueft werden nur die Dateien, die die Konsole als Programme laedt: eboot.bin, sce_module/, fakelib/, fakelib2/ und
    // Media/Modules/ (.prx, .sprx, .self). Der Modus kommt nur von der Konsole (IFileSystem::file_mode); wo er unbekannt ist (PC-Fixture, Symlink), steht nichts da.
    // games.noexec[]: titleid, path (Spielordner), count, files[] (bis 100) und modes[] (deren Modi, dezimal, gleiche Reihenfolge)
    auto program_name = [](const std::string& name) {
        const std::string l = lower(name);
        for (const char* ext : {".prx", ".sprx", ".self"})
            if (l.size() > std::char_traits<char>::length(ext) && l.compare(l.size() - std::char_traits<char>::length(ext), std::char_traits<char>::length(ext), ext) == 0) return true;
        return false;
    };
    json noexec = json::array();
    done.clear();
    if (titles && titles->is_array())
        for (const auto& t : *titles) {
            if (!t.is_object() || !t.contains("path") || !t["path"].is_string() || !t.contains("titleid") || !t["titleid"].is_string()) continue;
            const std::string path = t["path"].get<std::string>();
            if (!done.insert(path).second || !fs.is_dir(path)) continue;
            // exFAT und FAT kennen keine Dateimodi (die Einbindung nennt feste Werte): dort gibt es kein "fehlendes Ausfuehrungsrecht" und chmod bliebe wirkungslos
            if (const std::string type = fstype_of(path); type == "exfatfs" || type == "msdosfs") continue;
            std::vector<std::string> candidates = {join_path(path, "eboot.bin")};
            for (const char* sub : {"sce_module", "fakelib", "fakelib2", "Media/Modules"}) {
                const std::string dir = join_path(path, sub);
                for (const auto& e : fs.list_dir(dir))
                    if (!e.is_dir && program_name(e.name)) candidates.push_back(join_path(dir, e.name));
            }
            json files = json::array(), modes = json::array();
            int count = 0;
            for (const auto& c : candidates) {
                std::uint32_t mode = 0;
                if (!fs.file_mode(c, mode) || (mode & 0111u) != 0) continue;
                ++count;
                if (files.size() < 100) {
                    files.push_back(c);
                    modes.push_back(static_cast<long>(mode));
                }
            }
            if (count > 0) noexec.push_back({{"titleid", t["titleid"]}, {"path", path}, {"count", count}, {"files", std::move(files)}, {"modes", std::move(modes)}});
        }
    f.set("games.noexec", std::move(noexec));
}

// Reste abgebrochener Kopier- und Packvorgaenge in den Scanpfaden: Dump Forge schreibt unter einem Zwischennamen und benennt erst nach der Pruefung um; bei einem
// Abbruch (Strg-C, Absturz, Ruhemodus, Verbindungsverlust) bleiben die Reste liegen, und es loescht sie nie selbst. Der Converter hinterlaesst aehnliche Reste.
// Erkannt werden nur eindeutige Muster: <Name>.<Job>-<PID>.part und andere *.part, .<Datei>.forge-<PID>-<n>.tmp, .forge-probe-<PID>.part, *.teil, *.neu,
// *.unvollstaendig (Quellen: Dump Forge F04, finalize.rs; Converter G27). Gesucht wird direkt in den Scanpfaden (dort schreibt Forge seine Ausgabe). Ein Ordner mit
// sce_sys oder eboot.bin gilt nie als Rest.
// Ob gerade ein Job laeuft, laesst sich nicht erkennen (DirEntry hat keine Zeit): die Vorschau des Fixes sagt es, die Bestaetigung bleibt beim Nutzer.
// leftovers.files[]: path, name, size (0 bei Ordnern), is_dir, root
void collect_leftovers(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    auto leftover = [](const std::string& name) {
        const std::string l = lower(name);
        auto ends = [&](const char* s) {
            const std::size_t n = std::char_traits<char>::length(s);
            return l.size() > n && l.compare(l.size() - n, n, s) == 0;
        };
        if (ends(".orig.part")) return false;  // Undo-Journal von Dump Forge (S33, games.undo_journals): Medic fasst es nie an
        if (ends(".part") || ends(".teil") || ends(".neu") || ends(".unvollstaendig")) return true;
        if (l.rfind(".forge-probe-", 0) == 0) return true;
        return l.size() > 1 && l[0] == '.' && l.find(".forge-") != std::string::npos && ends(".tmp");
    };
    json files = json::array();
    std::set<std::string> seen;
    const json* roots = f.get("smp.scan_roots");
    if (roots && roots->is_array())
        for (const auto& r : *roots) {
            if (!r.is_string()) continue;
            const std::string root = r.get<std::string>();
            if (root.empty() || !seen.insert(root).second || !fs.is_dir(root)) continue;
            for (const auto& e : fs.list_dir(root)) {
                if (!leftover(e.name) || files.size() >= 200) continue;
                if (e.is_dir) {  // ein Ordner, der wie ein vollstaendiges Spiel aussieht, ist kein Rest (z. B. "Spiel.neu" mit sce_sys und eboot.bin)
                    bool game = false;
                    for (const auto& k : fs.list_dir(join_path(root, e.name))) {
                        const std::string kl = lower(k.name);
                        if ((k.is_dir && kl == "sce_sys") || (!k.is_dir && kl == "eboot.bin")) game = true;
                    }
                    if (game) continue;
                }
                files.push_back({{"path", join_path(root, e.name)}, {"name", e.name}, {"size", e.is_dir ? 0 : e.size}, {"is_dir", e.is_dir}, {"root", root}});
            }
        }
    f.set("leftovers.files", std::move(files));
}

// Vergleich mit den eigenen frueheren Messungen (Verlauf der Check-ups, history.hpp): Abweichung der jetzigen Temperatur vom Median der
// bis zu kMetricWindow frueheren Pruefungen, erst ab fuenf frueheren Werten. Die Ids sind die der Messwerte in rules.json.
// sys.temp.cpu_delta, sys.temp.soc_delta (Grad Celsius), baseline.temp_samples
void collect_baseline(const Platform& p, Facts& f) {
    const auto history = load_history(p.fs());
    std::size_t max_samples = 0;
    for (const auto& [metric, fact, delta] : {std::tuple{"cpu_temp", "sys.temp.cpu_c", "sys.temp.cpu_delta"}, {"soc_temp", "sys.temp.soc_c", "sys.temp.soc_delta"}}) {
        const json* now = f.get(fact);
        if (!now || !now->is_number()) continue;
        std::vector<double> past;
        for (auto it = history.rbegin(); it != history.rend() && past.size() < kMetricWindow; ++it)
            if (const auto m = it->metrics.find(metric); m != it->metrics.end()) past.push_back(m->second);
        if (past.size() < 5) continue;
        std::sort(past.begin(), past.end());
        const std::size_t n = past.size();
        const double median = n % 2 ? past[n / 2] : (past[n / 2 - 1] + past[n / 2]) / 2.0;
        f.set(delta, now->get<double>() - median);
        max_samples = std::max(max_samples, n);
    }
    if (max_samples) f.set("baseline.temp_samples", static_cast<long>(max_samples));
}

// Lüfterregler: die eigene App des Entwicklers (PS5 Cooling Center) und drei Payloads anderer Autoren. Ein Regler haelt die Konsole kuehl; dann sagt ein Waermetest
// wenig ueber die Standardkuehlung, und zwei Regler zugleich ueberschreiben sich. Vom Cooling Center nur Vorhandensein, Modus und Zieltemperatur aus der config.json
// (reine Zahlen und Modus). Die Merkmale der anderen stammen aus deren Quelltext (23. Nov. 2026, an der Konsole nicht geprueft; alle schreiben die Schwelle ueber
// /dev/icc_fan): Breeze (Prozess breeze und breeze-guard, Ordner /data/breeze), fan_target (Prozess fan_target), ps5-fan-control (Prozess ps5-fan-control, Datei
// fan_control.ini in /data oder /mnt/usb0 bis usb7). Ein Cooling Center laesst sich nicht am Prozessnamen erkennen (Payloads heissen auf der Konsole oft payload.elf):
// es zaehlt als "vorhanden", nie als "laeuft".
// fan.controller.name, fan.controller.mode, fan.controller.target_c (wie bisher: ein Regler, der den Lüfter wirklich regelt oder regeln kann),
// fan.controllers[] (alle Namen: laufend oder installiert), fan.controllers_running[] (nur die am Prozessnamen erkannten, die laufen)
void collect_fan_controller(const Platform& p, Facts& f) {
    std::vector<std::string> found, running;
    auto add = [](std::vector<std::string>& v, const std::string& n) {
        if (std::find(v.begin(), v.end(), n) == v.end()) v.push_back(n);
    };
    json cooling;
    std::string text;
    if (p.fs().read_file("/data/PS5-Cooling-Center/config.json", text)) {
        cooling = json::parse(text, nullptr, false);
        if (cooling.is_object()) add(found, "PS5 Cooling Center");
    }
    static const struct {
        const char* name;
        const char* proc;
    } kTools[] = {{"Breeze", "breeze"}, {"Breeze", "breeze-guard"}, {"fan_target", "fan_target"}, {"ps5-fan-control", "ps5-fan-control"}};
    if (const json* r = f.get("proc.running"); r && r->is_array())
        for (const auto& e : *r) {
            if (!e.is_string()) continue;
            for (const auto& t : kTools)
                if (e.get<std::string>() == t.proc) {
                    add(found, t.name);
                    add(running, t.name);
                }
        }
    if (p.fs().exists("/data/breeze")) add(found, "Breeze");
    bool ini = p.fs().exists("/data/fan_control.ini");
    for (int i = 0; i < 8 && !ini; ++i) ini = p.fs().exists("/mnt/usb" + std::to_string(i) + "/fan_control.ini");
    if (ini) add(found, "ps5-fan-control");
    // Kraken Mount ab 0.4.3: eigener Regler, solange in /data/krakenmount/config.toml "fan_on = true" steht (Quelltext 0.5.1, src/fan.rs und config.rs; Vorgabe
    // false). Er laeuft, wenn Kraken laeuft: seine Schnittstelle hat geantwortet (kraken.api.version, collect_kraken_api laeuft vorher) oder der Prozess
    // kraken-mount.elf (Name ab 0.4.5) steht in der Liste.
    // Verwaltet das Cooling Center Kraken ("an" in zustand.txt), laeuft dessen eigene Kopie: sie liest appcfg.toml statt config.toml und erreicht den Luefter
    // nicht (Cooling Center 2.14.0, src/kraken.c). Ein altes "fan_on = true" in config.toml zaehlt dann nicht.
    std::string cc_state;
    const bool cc_kraken = p.fs().read_file("/data/PS5-Cooling-Center/kraken/zustand.txt", cc_state) && cc_state.size() < 64 && trim(cc_state).compare(0, 2, "an") == 0;
    if (std::string toml; !cc_kraken && p.fs().read_file("/data/krakenmount/config.toml", toml)) {
        bool fan_on = false;
        std::istringstream in(toml);
        for (std::string line; std::getline(in, line);) {
            if (const auto hash = line.find('#'); hash != std::string::npos) line.erase(hash);
            const auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            auto trim = [](std::string s) {
                const auto a = s.find_first_not_of(" \t\r\"");
                const auto b = s.find_last_not_of(" \t\r\"");
                return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
            };
            if (trim(line.substr(0, eq)) == "fan_on") fan_on = trim(line.substr(eq + 1)) == "true";
        }
        if (fan_on) {
            add(found, "Kraken Mount");
            bool kraken_running = f.get("kraken.api.version") != nullptr;
            if (const json* r = f.get("proc.running"); r && r->is_array())
                for (const auto& e : *r)
                    if (e.is_string() && e.get<std::string>().rfind("kraken-mount", 0) == 0) kraken_running = true;
            if (kraken_running) add(running, "Kraken Mount");
        }
    }
    // autokstuff ab 1.5: setzt waehrend eines Spiels die Zieltemperatur aus /data/autokstuff/fan_target (README und main.c der v1.5). Ohne die Datei aendert es
    // nichts; aeltere Fassungen lesen sie nicht, eine angelegte Datei spricht aber fuer 1.5. Laufend: ein Prozess mit "autokstuff" im Namen.
    if (p.fs().exists("/data/autokstuff/fan_target")) {
        add(found, "autokstuff");
        if (const json* r = f.get("proc.running"); r && r->is_array())
            for (const auto& e : *r)
                if (e.is_string() && e.get<std::string>().find("autokstuff") != std::string::npos) add(running, "autokstuff");
    }
    if (found.empty()) return;

    if (cooling.is_object()) {
        f.set("fan.controller.name", std::string("PS5 Cooling Center"));
        if (cooling.contains("mode") && cooling["mode"].is_string()) f.set("fan.controller.mode", cooling["mode"].get<std::string>());
        if (cooling.contains("target_temp_c") && cooling["target_temp_c"].is_number()) f.set("fan.controller.target_c", cooling["target_temp_c"].get<double>());
        // Laeuft das Cooling Center? Am Prozessnamen nicht erkennbar (payload.elf), aber an seiner Weboberflaeche: http_port aus der config.json, sonst 8086
        // (PS5TM_DEFAULT_HTTP_PORT, Quelltext ps5tm.h). fan.cooling.port = "open" | "closed"; unbekannt = Fakt fehlt.
        int port = 8086;
        if (cooling.contains("http_port") && cooling["http_port"].is_number_integer()) {
            const long long v = cooling["http_port"].get<long long>();
            if (v > 0 && v < 65536) port = static_cast<int>(v);
        }
        switch (p.sys().local_port_state(port)) {
            case PortState::Open:
                f.set("fan.cooling.port", "open");
                // im Modus "observe" (Beobachten) regelt es nicht und kommt keinem anderen Regler in die Quere
                if (!(cooling.contains("mode") && cooling["mode"] == "observe") && std::find(running.begin(), running.end(), "PS5 Cooling Center") == running.end())
                    running.insert(running.begin(), "PS5 Cooling Center");  // laeuft: zaehlt fuer fan.double_controller
                break;
            case PortState::Closed: f.set("fan.cooling.port", "closed"); break;
            default: break;
        }
    } else if (!running.empty()) {
        f.set("fan.controller.name", running.front());  // nur ein laufender Regler regelt auch; ein installierter allein sagt nichts
    }
    f.set("fan.controllers", json(found));
    if (!running.empty()) f.set("fan.controllers_running", json(running));
}

// Die Uhr der Konsole gegen das Erscheinungsdatum dieser Version (kMedicReleaseEpoch, einen Tag Spielraum): Eine Uhr davor geht sicher falsch, etwa nach einem leeren
// Uhrenpuffer. Das stoert Zertifikate (der Regel-Download prueft sie gegen diese Uhr, posix_http.cpp), Anmeldung und Zeitstempel. Ohne lesbare Uhr fehlen die Fakten.
// sys.clock_epoch, sys.clock_ok, sys.clock_desc (nur bei falscher Uhr: Uhrzeit und Datum der Version)
void collect_clock(const Platform& p, Facts& f) {
    const std::int64_t now = p.sys().now_epoch();
    if (now <= 0) return;
    f.set("sys.clock_epoch", static_cast<long>(now));
    const bool ok = now >= kMedicReleaseEpoch - 86400;
    f.set("sys.clock_ok", ok);
    if (!ok) f.set("sys.clock_desc", iso_from_epoch(now) + ", PS5 Medic " + kMedicVersion + " " + kMedicReleaseDate);
}

// Startzeit aus der Kopfzeile "# boot <Zahl>" von klog_boot.txt; 0 = keine gueltige Kopfzeile
static std::int64_t klog_header_epoch(const std::string& line) {
    const std::string digits = line.rfind("# boot ", 0) == 0 ? line.substr(7) : std::string();
    if (digits.empty() || digits.size() > 18 || digits.find_first_not_of("0123456789") != std::string::npos) return 0;
    return std::stoll(digits);
}

// Kernel-Log (Freigabe von Marc, D10). Zuerst die Momentaufnahme des Kernels (kern.msgbuf, Marc 25. Dez. 2026): Sie braucht keinen klogsrv, und das
// Lesen verbraucht nichts. Ist sie nicht lesbar, bleibt klogsrv (Port 3232); dort VERBRAUCHT das Lesen, was sich seit dem letzten Leser angesammelt hat.
// Beide zeigen nur, was der Puffer noch enthaelt. "Nichts im Kernel-Log" heisst deshalb nie "in Ordnung". Von klogsrv kommen hoechstens 256 KiB in 1,5 s,
// nichts wird gesendet. Es bleiben nur Zeilen mit Fehlerwoertern oder von kstuff bzw. dem Kernel (Warnung/Fehler), ohne Prioritaetsvorsatz, auf 220 Zeichen
// gekuerzt, ohne Doppelte, die juengsten 120; Ausgaben von Payloads ("[payload.elf]", darunter Medic selbst) werden uebersprungen, sonst laese Medic
// seine eigene Ausgabe.
// klog.readable (1 = gelesen), klog.source (msgbuf | klogsrv), klog.total_lines, klog.lines[]
constexpr std::size_t kKlogNewMax = 120, kKlogAllMax = 200;

void collect_klog(const Platform& p, Facts& f) {
    std::string raw;
    const bool snapshot = p.sys().kernel_log_snapshot(raw);
    if (snapshot) {
        std::replace(raw.begin(), raw.end(), '\0', '\n');
        // Der Ringpuffer beginnt mitten in einer Zeile, und die letzte wird vielleicht gerade geschrieben: beide weglassen, sonst kaeme bei jedem
        // Check-up ein anderes Bruchstueck in die gesammelte Datei.
        const auto first = raw.find('\n'), last = raw.rfind('\n');
        raw = first == std::string::npos ? std::string() : raw.substr(first + 1, last - first);
    } else if (!p.sys().read_local_stream(3232, 256u << 10, 1500, raw)) {
        return;
    }
    f.set("klog.readable", 1);
    f.set("klog.source", snapshot ? "msgbuf" : "klogsrv");
    static const std::regex interesting(R"(error|fail|panic|fatal|crash|assert|\[kstuff\.elf\]|\[KERNEL\] (WARNING|ERROR))", std::regex::icase | std::regex::ECMAScript);
    std::vector<std::string> found;
    std::set<std::string> seen;
    long total = 0;
    for (std::string line : split_lines(raw)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        ++total;
        if (line.size() > 4 && line[0] == '<') {  // Prioritaetsvorsatz "<118>"
            const auto gt = line.find('>');
            if (gt != std::string::npos && gt <= 5) line.erase(0, gt + 1);
        }
        if (line.find("[payload.elf]") != std::string::npos) continue;
        if (line.size() > 2000) line.resize(2000);  // vor dem regulaeren Ausdruck: eine ueberlange Zeile brachte std::regex schon zum Absturz
        if (!std::regex_search(line, interesting)) continue;
        if (line.size() > 220) line.resize(220);
        if (seen.insert(line).second) found.push_back(line);
    }
    if (found.size() > kKlogNewMax) found.erase(found.begin(), found.end() - kKlogNewMax);  // die Momentaufnahme beginnt jedes Mal beim Aeltesten: das Neueste zaehlt
    const json lines = found;
    f.set("klog.total_lines", total);
    f.set("klog.new_lines", lines);  // nur der Strom dieses Lesens; persist_klog haengt sie an die Datei
    // Zeilen aus fruehren Check-ups desselben Konsolenstarts (Datei von persist_klog) dazunehmen: die neuen kommen zuletzt
    std::vector<std::string> all;
    std::set<std::string> have;
    std::string stored;
    if (p.fs().read_file(kKlogBootPath, stored)) {
        const auto old_lines = split_lines(stored);
        if (!old_lines.empty() && same_session(p, klog_header_epoch(old_lines[0])))
            for (std::size_t i = 1; i < old_lines.size(); ++i)
                if (!old_lines[i].empty() && have.insert(old_lines[i]).second) all.push_back(old_lines[i]);
    }
    f.set("klog.persisted_lines", static_cast<long>(all.size()));
    for (const auto& l : found)
        if (have.insert(l).second) all.push_back(l);
    if (all.size() > kKlogAllMax) all.erase(all.begin(), all.end() - kKlogAllMax);
    f.set("klog.lines", json(all));
}

bool persist_klog(Platform& p, const Facts& facts) {
    IFileSystemRW* rw = p.fs_rw();
    const json* fresh = facts.get("klog.new_lines");
    if (!rw || !fresh || !fresh->is_array() || fresh->empty()) return false;
    const std::int64_t boot = p.sys().boot_epoch();
    if (boot == 0) return false;  // ohne bekannte Startzeit laesst sich nicht sagen, zu welchem Start die Zeilen gehoeren
    std::string header = "# boot " + std::to_string(boot);
    std::string text;
    std::vector<std::string> have;
    if (p.fs().read_file(kKlogBootPath, text)) {
        const auto lines = split_lines(text);
        if (!lines.empty() && same_session(p, klog_header_epoch(lines[0]))) {
            header = lines[0];  // nach dem Ruhemodus weicht die Startzeit ab: die Kopfzeile der Datei bleibt
            have.assign(lines.begin() + 1, lines.end());
        } else if (!lines.empty() && lines[0].rfind("# boot ", 0) == 0) {
            // anderer Konsolenstart: die alte Datei beiseite legen (nie loeschen); gelingt das nicht, wird nichts ueberschrieben
            const std::string old_epoch = lines[0].substr(7);
            if (old_epoch.empty() || old_epoch.find_first_not_of("0123456789") != std::string::npos) return false;
            if (!rw->rename(kKlogBootPath, "/data/ps5medic/klog_boot_" + old_epoch + ".txt")) return false;
        } else {
            return false;  // fremde Datei gleichen Namens: nicht anfassen
        }
    } else if (p.fs().exists(kKlogBootPath)) {
        return false;  // da, aber gerade nicht lesbar: nicht ueberschreiben (nie loeschen)
    }
    std::set<std::string> seen(have.begin(), have.end());
    std::string out = header + "\n";
    for (const auto& l : have) out += l + "\n";
    bool added = false;
    for (const auto& l : *fresh) {
        if (!l.is_string()) continue;
        const std::string line = l.get<std::string>();
        if (out.size() + line.size() + 1 > kKlogBootMaxBytes) break;
        if (seen.insert(line).second) {
            out += line + "\n";
            added = true;
        }
    }
    return (added || !p.fs().exists(kKlogBootPath)) && rw->write_file(kKlogBootPath, out);
}

// Titelabgleich (Ausnahme von D17, Freigabe von Marc am 11. Nov. 2026): liest aus /system_data/priv/mms/app.db NUR die Spalten titleId und metaDataPath
// der Tabelle tbl_contentinfo (nie Namen, Spielzeiten, Konten oder Kaeufe) auf einer Kopie im Speicher und vergleicht mit den Ordnern /user/app und
// /system_ex/app. Nicht gelesen wird bei offenem Journal, Dateien ueber 32 MiB, wenn sich Datei oder WAL beim zweimaligen Lesen unterscheiden oder die
// Tabelle fehlt (dann bleibt appdb.registered ungesetzt: nicht geprueft).
// appdb.registered, appdb.entries[].{titleid,path}, appdb.orphans[].{titleid,path,dir}, appdb.unregistered[].{titleid,path}, appdb.mismatch (eine der beiden Listen hat Eintraege)
void collect_app_registry(const Platform& p, Facts& f) {
    const IFileSystem& fs = p.fs();
    const std::string path = "/system_data/priv/mms/app.db";
    if (!fs.exists(path)) return;
    std::string first, second, wal1, wal2, jh;
    std::uint64_t size = 0, wal_size = 0;
    for (const auto& e : fs.list_dir("/system_data/priv/mms")) {
        if (e.name == "app.db") size = e.size;
        if (e.name == "app.db-wal") wal_size = e.size;
    }
    if (size < 512 || size > (32u << 20) || wal_size > (32u << 20)) return;
    if (fs.read_range(path + "-journal", 0, 8, jh) && jh == std::string("\xd9\xd5\x05\xf9\x20\xa1\x63\xd7", 8)) return;  // offenes Journal
    const bool wal_used = wal_size > 32;
    if (!fs.read_file(path, first) || !fs.read_file(path, second) || (wal_used && (!fs.read_file(path + "-wal", wal1) || !fs.read_file(path + "-wal", wal2)))) return;
    if (first != second || wal1 != wal2 || first.size() != size) return;
    constexpr std::size_t kRegistryRows = 2000;  // bei mehr Zeilen waere "kein Eintrag" kein Beweis: dann keine Titel als "nicht registriert" melden
    const SqliteRows rows = sqlite_select_text(first, wal1, "SELECT titleId, metaDataPath FROM tbl_contentinfo", 2, kRegistryRows);
    if (!rows.ran) return;
    json entries = json::array(), orphans = json::array(), unregistered = json::array();
    std::set<std::string> known;  // Ordnernamen und Titel-IDs der Eintraege
    static const std::regex under_app(R"(^(/user/app|/system_ex/app)/([^/]+)/)");
    for (const auto& r : rows.rows) {
        if (r[0].size() > 64 || r[1].size() > 1024) continue;  // keine echte Zeile der App-Datenbank; ueberlange Texte gehoeren nicht in einen regulaeren Ausdruck
        if (entries.size() < kRegistryRows) entries.push_back({{"titleid", r[0]}, {"path", r[1]}});
        known.insert(r[0]);
        std::smatch m;
        if (std::regex_search(r[1], m, under_app)) {
            known.insert(m[2].str());
            const std::string dir = m[1].str() + "/" + m[2].str();
            if (!fs.is_dir(dir) && orphans.size() < 100) orphans.push_back({{"titleid", r[0]}, {"path", r[1]}, {"dir", dir}});
        }
    }
    static const std::regex game_id(R"(^(PPSA|CUSA)[0-9]{5}$)");
    for (const auto& e : fs.list_dir("/user/app"))
        if (e.is_dir && std::regex_match(e.name, game_id) && !known.count(e.name) && !rows.truncated && unregistered.size() < 100) unregistered.push_back({{"titleid", e.name}, {"path", "/user/app/" + e.name}});
    f.set("appdb.registered", static_cast<long>(rows.rows.size()));
    f.set("appdb.truncated", rows.truncated);
    f.set("appdb.mismatch", !orphans.empty() || !unregistered.empty());  // ein Wert statt zweier Listen: eine Regel mit einer leeren []-Liste feuert nie
    f.set("appdb.entries", std::move(entries));
    f.set("appdb.orphans", std::move(orphans));
    f.set("appdb.unregistered", std::move(unregistered));
}

// Namen fuer Reste ohne Kachel (20. Dez. 2026): Eintraege mit titleid und desc bekommen "name" und " - <Name>" am Ende von desc.
// Zuerst der Name aus den Metadaten der Konsole (titles.names), sonst aus der mitgelieferten Titelliste (title_catalog.hpp, andshrew, MIT).
static void apply_title_names(Facts& f) {
    const json* console_names = f.get("titles.names");
    const auto catalog = title_catalog();
    auto lookup = [&](const std::string& id) {
        if (console_names && console_names->is_object() && console_names->contains(id) && (*console_names)[id].is_string()) return (*console_names)[id].get<std::string>();
        return catalog ? catalog->find(id) : std::string();
    };
    static const std::pair<const char*, const char*> kLists[] = {{"content", "dlc_without_game"}, {"content", "license_without_game"}, {"content", "download_tasks"},
                                                                 {"apps", "update_leftover"}, {"tiles", "ghost"}};
    json& root = f.root();
    for (const auto& [group, list] : kLists) {
        if (!root.contains(group) || !root[group].is_object() || !root[group].contains(list) || !root[group][list].is_array()) continue;
        for (auto& e : root[group][list]) {
            if (!e.is_object() || !e.contains("titleid") || !e["titleid"].is_string() || !e.contains("desc") || !e["desc"].is_string()) continue;
            std::string name = lookup(e["titleid"].get<std::string>());
            if (name.size() > 120) name.resize(120);
            if (name.empty() || name == e["titleid"].get<std::string>()) continue;
            e["name"] = name;
            e["desc"] = e["desc"].get<std::string>() + " - " + name;
        }
    }
}

Facts collect_all(const Platform& p, const std::function<void(int, int)>& progress) {
    Facts f;
    json failed = json::array();
    constexpr int kSteps = 43;  // 41 Collectors + Namen + Gateway (nur fuer die Fortschrittsanzeige; Abweichungen schaden nicht)
    int done = 0;
    // Jeder Collector einzeln: ein Fehler (z. B. beschaedigtes JSON in einer von Hand bearbeiteten Datei) beendet nicht den ganzen Check-up,
    // sondern wird als collector.failed vermerkt; die uebrigen Fakten bleiben gueltig (Audit 12. Nov. 2026)
    auto run = [&](const char* name, auto&& fn) {
        try {
            fn();
        } catch (const std::exception& e) {
            failed.push_back({{"name", name}, {"error", e.what()}});
        } catch (...) {
            failed.push_back({{"name", name}, {"error", "unbekannt"}});
        }
        if (progress) progress(std::min(++done, kSteps), kSteps);
    };
#define MEDIC_RUN(fn) run(#fn, [&] { fn(p, f); })
    MEDIC_RUN(collect_firmware);
    MEDIC_RUN(collect_components);
    MEDIC_RUN(collect_processes);
    MEDIC_RUN(collect_system);
    MEDIC_RUN(collect_storage);
    MEDIC_RUN(collect_shadowmount);
    MEDIC_RUN(collect_plugins);
    MEDIC_RUN(collect_apps);
    MEDIC_RUN(collect_game_firmware);
    MEDIC_RUN(collect_title_names);
    MEDIC_RUN(collect_autoload);
    MEDIC_RUN(collect_payload_files);
    MEDIC_RUN(collect_helpers);
    MEDIC_RUN(collect_savedata);
    MEDIC_RUN(collect_system_logs);
    MEDIC_RUN(collect_databases);
    MEDIC_RUN(collect_game_files);
    MEDIC_RUN(collect_leftovers);
    MEDIC_RUN(collect_game_runtime);
    MEDIC_RUN(collect_game_folders);
    MEDIC_RUN(collect_game_layout);
    MEDIC_RUN(collect_game_hints);
    MEDIC_RUN(collect_kraken);
    MEDIC_RUN(collect_kraken_api);
    MEDIC_RUN(collect_ampr_trace);
    MEDIC_RUN(collect_dumpforge);
    MEDIC_RUN(collect_p5z);
    MEDIC_RUN(collect_converters);
    MEDIC_RUN(collect_appdb_tools);
    MEDIC_RUN(collect_tool_traces);
    MEDIC_RUN(collect_kstuff_file);
    MEDIC_RUN(collect_compat);
    MEDIC_RUN(collect_baseline);
    MEDIC_RUN(collect_selftest);
    MEDIC_RUN(collect_fan_controller);
    MEDIC_RUN(collect_clock);
    MEDIC_RUN(collect_klog);
    MEDIC_RUN(collect_app_registry);
    MEDIC_RUN(collect_content_leftovers);
    MEDIC_RUN(collect_ghost_tiles);
    MEDIC_RUN(collect_haul);  // zuletzt: nimmt sein Spiel aus den Listen der anderen heraus
#undef MEDIC_RUN
    run("titles.apply", [&] { apply_title_names(f); });
    run("net.gateway", [&] {
        if (const std::string gw = p.sys().default_gateway(); !gw.empty()) f.set("net.gateway", gw);  // fuer den lokalen Netztest des Selbsttests
    });
    f.set("collector.failed", std::move(failed));
    return f;
}

}  // namespace medic
