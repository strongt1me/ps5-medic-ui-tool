// SPDX-License-Identifier: GPL-3.0-or-later
#include "medic_ui/service.hpp"
#include "medic_ui/i18n.hpp"

#include "medic/collectors.hpp"
#include "medic/history.hpp"
#include "medic/once.hpp"
#include "medic/jsondump.hpp"
#include "medic/support.hpp"
#include "medic/checks.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <set>
#include <string>
#include <nlohmann/json.hpp>

namespace medic::ui {

namespace {

std::string utc_now() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y%m%dT%H%M%SZ", &tm);
    return buf;
}

}  // namespace

LocalService::LocalService(medic::Platform& platform, medic::RuleSet rules, std::function<std::string()> clock)
    : p_(platform), rules_(std::move(rules)), clock_(clock ? std::move(clock) : std::function<std::string()>(utc_now)) {}

namespace {

// Alle Fakten, die eine Regel in `when` abfragt (Schluessel "fact"; bei "a.b[].c" gilt das Feld bis zur eckigen Klammer).
void collect_rule_facts(const nlohmann::json& j, std::set<std::string>& out) {
    if (j.is_object()) {
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (it.key() == "fact" && it.value().is_string()) {
                std::string f = it.value().get<std::string>();
                if (const auto br = f.find('['); br != std::string::npos) f.resize(br);
                out.insert(f);
            } else {
                collect_rule_facts(it.value(), out);
            }
        }
    } else if (j.is_array()) {
        for (const auto& e : j) collect_rule_facts(e, out);
    }
}

}  // namespace

CheckResult LocalService::run_check() {
    // Die Sammler brauchen fast die ganze Zeit; Auswerten und Speichern bekommen das letzte Zehntel.
    facts_ = medic::collect_all(p_, [this](int done, int total) {
        if (progress_ && total > 0) progress_(0.9 * done / total);
    });
    if (progress_) progress_(0.92);
    medic::persist_klog(p_, facts_);  // gelesene Kernel-Log-Zeilen sichern (verbrauchendes Lesen, D10b)
    CheckResult r;
    r.fw = p_.sys().firmware();
    r.model = p_.sys().model();
    r.rules_version = rules_.db_version;
    r.findings = medic::evaluate(rules_, facts_);
    std::vector<medic::Finding> carried;  // Ereignis-Hinweise, die run_recheck() aus dem Check-up davor uebernimmt (in dieser Pruefung nicht neu festgestellt)
    report_findings_ = r.findings;  // Bericht und Support-Paket zeigen immer alles, auch Ereignisse, die die Befundliste schon einmal gezeigt hat
    pending_seen_set_ = false;
    if (p_.fs_rw()) {  // Ereignis-Hinweise (once) nur einmal; ohne Schreibzugriff bleibt alles sichtbar (nichts wird gemerkt)
        medic::SeenMap seen = medic::load_seen(p_.fs());
        if (medic::apply_once(r.findings, seen)) {  // gemerkt wird erst, wenn die UI den Check-up zeigt (commit_events)
            pending_seen_ = std::move(seen);
            pending_seen_set_ = true;
        }
        if (carry_events_) {  // nach einer Reparatur: was eben noch in der Liste stand, bleibt stehen
            for (const auto& old : last_findings_) {
                if (!old.once) continue;
                const auto it = std::find_if(r.findings.begin(), r.findings.end(), [&](const medic::Finding& f) { return f.rule_id == old.rule_id; });
                if (it == r.findings.end()) {
                    r.findings.push_back(old);
                    carried.push_back(old);
                } else {  // in der Zwischenzeit kam etwas dazu: die neuen Eintraege vor die schon gezeigten
                    for (const auto& e : old.evidence)
                        if (it->evidence.size() < 20 && std::find(it->evidence.begin(), it->evidence.end(), e) == it->evidence.end()) it->evidence.push_back(e);
                }
            }
            std::stable_sort(r.findings.begin(), r.findings.end(), [](const medic::Finding& a, const medic::Finding& b) {
                if (a.severity != b.severity) return a.severity < b.severity;
                return a.rule_id < b.rule_id;
            });
        }
    }
    r.coverage = medic::evaluate_coverage(rules_, facts_);
    {
        const nlohmann::json* failed = facts_.get("collector.failed");
        r.incomplete = rules_.rules.empty() || (failed && failed->is_array() && !failed->empty());
    }
    // Verlauf: gegen die letzte Pruefung vergleichen, dann diese Pruefung anhaengen (ohne Schreibzugriff nur der Vergleich).
    const std::string now = clock_();
    const auto hist = medic::load_history(p_.fs());
    prev_run_ts_ = hist.empty() ? std::string() : hist.back().ts;
    const auto metrics = medic::evaluate_metrics(rules_, facts_);
    r.resolved = medic::annotate_with_history(r.findings, hist, now);
    // Ein uebernommener Ereignis-Hinweis ist nichts neu Festgestelltes: er behaelt seine Verlaufsangaben (sonst stieg "seit n Pruefungen" mit jeder
    // Reparatur, und ab drei galt die Dringlichkeit als hoeher) und kommt nicht in den Verlauf dieser Pruefung.
    const auto is_carried = [&](const medic::Finding& f) {
        return std::any_of(carried.begin(), carried.end(), [&](const medic::Finding& c) { return c.rule_id == f.rule_id; });
    };
    for (auto& f : r.findings)
        for (const auto& c : carried)
            if (c.rule_id == f.rule_id) {
                f.status = c.status;
                f.first_seen = c.first_seen;
                f.seen_runs = c.seen_runs;
            }
    std::vector<medic::Finding> history_findings;
    for (const auto& f : r.findings)
        if (!is_carried(f)) history_findings.push_back(f);
    // "Behoben" nur, wenn die Regel auch ausgewertet werden konnte: fehlt einer ihrer Fakten (Lesefehler, USB gezogen), ist sie nicht behoben,
    // sondern in dieser Pruefung nicht geprueft worden.
    r.resolved.erase(std::remove_if(r.resolved.begin(), r.resolved.end(),
                                    [&](const std::string& id) {
                                        for (const auto& rule : rules_.rules) {
                                            if (rule.id != id) continue;
                                            if (rule.once) return true;  // Ereignis-Hinweis: fehlt, weil schon gezeigt, nicht weil behoben
                                            std::set<std::string> names;
                                            collect_rule_facts(rule.when, names);
                                            for (const auto& n : names)
                                                if (!facts_.get(n)) return true;
                                        }
                                        return false;
                                    }),
                     r.resolved.end());
    r.metrics = medic::metric_changes(rules_, metrics, hist);
    if (progress_) progress_(0.97);
    bool saved = medic::append_history(p_, medic::make_history_run(now, rules_.db_version, r.fw, history_findings, metrics));
    {  // jeder Check-up als eigene Datei, damit man ihn spaeter einzeln ansehen und vergleichen kann
        medic::StoredCheck sc;
        sc.ts = now;
        sc.fw = r.fw;
        sc.model = r.model;
        sc.rules_version = r.rules_version;
        sc.findings = r.findings;
        sc.coverage = r.coverage;
        sc.resolved = r.resolved;
        sc.metrics = r.metrics;
        // Einrichtung fuer den Vergleich zweier Check-ups: Versionen der Bausteine und Zahl der Spiele
        const auto text_fact = [&](const char* k) {
            const nlohmann::json* v = facts_.get(k);
            return v && v->is_string() ? v->get<std::string>() : std::string();
        };
        if (const std::string v = text_fact("smp.version"); !v.empty()) sc.setup.emplace_back("smp.version", v);
        if (const std::string v = text_fact("kstuff.file_version"); !v.empty()) sc.setup.emplace_back("kstuff.file_version", v);
        if (const nlohmann::json* t = facts_.get("smp.titles"); t && t->is_array()) sc.setup.emplace_back("games.count", std::to_string(t->size()));
        if (const nlohmann::json* rt = facts_.get("games.runtime"); rt && rt->is_array()) {
            std::set<std::string> vers;
            for (const auto& e : *rt)
                if (e.is_object() && e.value("lib_kind", std::string()) == "ng" && e.contains("lib_version") && e["lib_version"].is_string() && !e["lib_version"].get<std::string>().empty())
                    vers.insert(e["lib_version"].get<std::string>());
            std::string joined;
            for (const auto& v : vers) joined += (joined.empty() ? "" : ", ") + v;
            if (!joined.empty()) sc.setup.emplace_back("ampr.versions", joined);
        }
        saved = medic::save_check(p_, sc) && saved;
    }
    // Die Fakten zu Spielen, Resten, nanoDNS, Kraken, kstuff und zur Quelle des Kernel-Logs dieses Check-ups (nur auf der Konsole, nicht im Bericht): zeigen, was Medic gelesen hat, auch wenn
    // kein Befund entstand (Laufzeit-Version in Images, Pack-Zustand, Beleg-Zeilen)
    if (saved && p_.fs_rw() && p_.fs().is_dir("/data/ps5medic")) {  // nur auf der Konsole (Medic-Ordner vorhanden) und zusammen mit dem gespeicherten Check-up
        nlohmann::json out = console_facts_json();
        out["ts"] = now;
        p_.fs_rw()->write_file("/data/ps5medic/last_facts.json", medic::dump_safe(out, 1) + "\n");
    }
    r.history_saved = saved;
    r.ts = now;
    last_run_ts_ = now;
    last_findings_ = r.findings;
    // Verlaufsangaben (neu / seit wann) in die Liste fuer den Bericht uebernehmen; ein schon frueher gezeigtes Ereignis traegt dort keine
    for (auto& f : report_findings_) {
        const auto it = std::find_if(r.findings.begin(), r.findings.end(), [&](const medic::Finding& x) { return x.rule_id == f.rule_id; });
        if (it == r.findings.end()) continue;
        f.status = it->status;
        f.first_seen = it->first_seen;
        f.seen_runs = it->seen_runs;
    }
    last_resolved_ = r.resolved;
    last_metrics_ = r.metrics;
    return r;
}

std::vector<medic::GameInfo> LocalService::games() {
    if (!facts_.get("fw.version")) return {};  // noch kein Check-up
    // Die Indizes in GameInfo::findings beziehen sich auf die Befundliste, die die UI zeigt: ohne die ausgeblendeten Befunde (sonst verschoeben sie sich,
    // und "Betrifft: ..." und die Spieldetails zeigten den falschen Befund)
    const auto ignored = medic::load_ignored(p_.fs());
    std::vector<medic::Finding> visible;
    for (const auto& f : last_findings_)
        if (f.once || !medic::is_hidden(f.rule_id, f.severity, ignored)) visible.push_back(f);  // wie App::refilter: Ereignis-Hinweise sind nie ausgeblendet
    return medic::collect_game_infos(facts_, visible);
}

medic::FixPlan LocalService::plan_fix(const medic::Finding& f) { return medic::plan_fix(f, facts_, p_.fs()); }

medic::ApplyResult LocalService::apply_fix(const medic::FixPlan& plan) {
    medic::ApplyOptions opt;
    opt.timestamp = clock_();
    opt.confirmed = true;  // die UI hat den Plan gezeigt und das Kreuz abgewartet
    ensure_facts();
    return medic::apply_plan(plan, p_, medic::policy_from_facts(facts_), opt);
}

std::string LocalService::read_text(const std::string& path) {
    std::string s;
    return p_.fs().read_file(path, s) ? s : std::string();
}

std::vector<medic::TxnInfo> LocalService::history() { return medic::history(p_); }

std::vector<medic::CheckSummary> LocalService::checks() { return medic::list_checks(p_.fs()); }

bool LocalService::load_check(const std::string& id, medic::StoredCheck& out) {
    if (!medic::load_check(p_.fs(), id, out)) return false;
    // Check-ups aus 0.6.1 und frueher kennen "once" nicht: nach den heutigen Regeln nachtragen, sonst zaehlte ein Ereignis im Vergleich als behoben
    for (auto& f : out.findings)
        if (!f.once)
            for (const auto& rule : rules_.rules)
                if (rule.id == f.rule_id) {
                    f.once = rule.once;
                    break;
                }
    return true;
}

CheckResult LocalService::run_recheck() {
    struct Reset {  // auch wenn die Pruefung mit einer Ausnahme endet: der naechste gewoehnliche Check-up uebernimmt nichts
        bool& flag;
        ~Reset() { flag = false; }
    } reset{carry_events_};
    carry_events_ = true;
    return run_check();
}

void LocalService::commit_events() {
    if (!pending_seen_set_) return;
    pending_seen_set_ = false;
    medic::save_seen(p_, pending_seen_);  // scheitert das Schreiben, erscheinen die Hinweise beim naechsten Check-up noch einmal
}

bool LocalService::delete_check(const std::string& id) { return medic::delete_check(p_, id); }

int LocalService::delete_older_checks(std::size_t keep) { return medic::delete_checks_except_newest(p_, keep); }

medic::UndoResult LocalService::undo(const std::string& txn) {
    ensure_facts();
    return medic::undo_txn(p_, medic::policy_from_facts(facts_), txn, clock_());
}

// Die Pfad-Whitelist von Reparatur und Rueckgaengig kommt aus den Scanpfaden der Fakten. Ohne Check-up in dieser Sitzung
// (App neu gestartet, direkt in den Verlauf) sind die Fakten leer, und jedes Rueckgaengigmachen ausserhalb der Standardpfade
// scheiterte mit "Pfad nicht in der Whitelist". Deshalb vorher sammeln, wenn noch nichts da ist.
void LocalService::ensure_facts() {
    if (facts_.get("smp.scan_roots")) return;
    facts_ = medic::collect_all(p_);
    medic::persist_klog(p_, facts_);  // collect_all liest das Kernel-Log verbrauchend: die gelesenen Zeilen nicht verwerfen, sondern sichern
}

namespace {

// Die Datei mit der hoeheren db_version aus mehreren Orten (wie libmedic/newest.hpp, aber ueber die Dateisystem-Schnittstelle der Plattform).
// false: keine brauchbare Datei.
template <class Set, class Loader>
bool read_newest(const medic::IFileSystem& fs, const std::vector<std::string>& paths, Loader load, Set& out) {
    bool found = false;
    for (const std::string& path : paths) {
        std::string text;
        if (!fs.read_file(path, text)) continue;
        try {
            Set s = load(text);
            if (!found || medic::compare_versions(s.db_version, out.db_version) > 0) {
                out = std::move(s);
                found = true;
            }
        } catch (const std::exception&) {
        }
    }
    return found;
}

}  // namespace

// Mindeststand fuer ein Update: nie aelter als die mitgelieferten Dateien, mit denen diese Fassung gebaut wurde (der Build setzt die beiden
// Werte aus knowledge/rules.json und knowledge/error_codes.json). Sonst haette eine Konsole ohne geladene Regeldatei (nur ps5medicui.elf aus dem
// Katalog des Payload Managers) keine Untergrenze, und ein Angreifer auf dem Weg zum Server koennte ihr die aelteste je signierte Fassung
// unterschieben (Pruefung 1. Dez. 2026). Gleich alt ist erlaubt: ob das Update neuer ist als das Geladene, prueft check_rule_update.
#ifndef MEDIC_RULES_BASELINE
#define MEDIC_RULES_BASELINE ""
#endif
#ifndef MEDIC_CODES_BASELINE
#define MEDIC_CODES_BASELINE ""
#endif
namespace {
bool below_baseline(const std::string& version, const char* baseline) {
    return baseline[0] != '\0' && !version.empty() && medic::compare_versions(version, baseline) < 0;
}
// Angebot unter dem Mindeststand ablehnen (wie "nicht neuer")
void apply_baseline(medic::RuleUpdateOffer& o, const char* baseline) {
    if (o.state == medic::RuleUpdateOffer::State::Ready && below_baseline(o.new_version, baseline)) {
        o.state = medic::RuleUpdateOffer::State::Rejected;
        o.reason = "not_newer";
    }
}
}  // namespace

bool LocalService::reload_rules() {
    // nach einem Update liegt die neue Datei unter knowledge/; die mitgelieferte zaehlt, wenn sie neuer ist (wie beim Start des Dienstes)
    medic::RuleSet s;
    if (!read_newest<medic::RuleSet>(p_.fs(), {medic::kRulesPath, "/data/homebrew/PS5MEDIC/rules.json"}, [](const std::string& x) { return medic::load_rules_from_string(x); }, s)) return false;
    rules_ = std::move(s);
    return true;
}

medic::RuleUpdateOffer LocalService::check_rule_update() {
    medic::RuleUpdateOffer o = medic::check_rule_update(p_.fs(), rules_.db_version, nullptr, keys_ ? &*keys_ : nullptr);
    apply_baseline(o, MEDIC_RULES_BASELINE);
    o.old_rule_count = rules_.rules.size();
    return o;
}

medic::RuleUpdateResult LocalService::install_rule_update() {
    const medic::RuleSet before = rules_;
    if (const medic::RuleUpdateOffer o = check_rule_update(); o.state == medic::RuleUpdateOffer::State::Rejected && o.reason == "not_newer") {
        medic::RuleUpdateResult refused;  // auch unter dem Mindeststand dieser Fassung
        refused.error = o.reason;
        return refused;
    }
    medic::RuleUpdateResult r = medic::install_rule_update(p_, rules_.db_version, clock_(), keys_ ? &*keys_ : nullptr);
    if (r.ok) {
        rules_before_install_ = before;
        if (!reload_rules()) r.error = "reload_failed";  // installiert, gilt aber erst nach einem Neustart
    }
    return r;
}

medic::RuleUpdateResult LocalService::rollback_rule_update() {
    medic::RuleUpdateResult r = medic::rollback_rule_update(p_, clock_());
    if (!r.ok) return r;
    if (!r.backup_path.empty()) {                                   // die bisherige Datei ist wieder aktiv
        if (!reload_rules()) r.error = "reload_failed";
    }
    else if (rules_before_install_) rules_ = *rules_before_install_;  // es galten die mitgelieferten Regeln
    else (void)reload_rules();  // neue Sitzung seit der Installation: die mitgelieferte Datei einlesen
    return r;
}

bool LocalService::reload_error_codes() {
    medic::ErrorCodeSet s;
    if (!read_newest<medic::ErrorCodeSet>(p_.fs(), {medic::kErrorCodesPath, "/data/homebrew/PS5MEDIC/error_codes.json"}, [](const std::string& x) { return medic::load_error_codes_from_string(x); }, s)) return false;
    error_codes_ = std::move(s);
    return true;
}

namespace {

std::string gib_text(double bytes) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f GiB", bytes / (1024.0 * 1024.0 * 1024.0));
    return buf;
}

std::string fact_string(const medic::Facts& f, const char* path) {
    const nlohmann::json* v = f.get(path);
    return v && v->is_string() ? v->get<std::string>() : std::string();
}

bool starts_with(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

}  // namespace

// Einstieg des Controller-Tests: welche Controller-Werkzeuge jetzt da sind (collect_pad_tools: wenige Dateien, nur lesend). Bewusst nicht aus dem letzten
// Check-up: ohne Check-up (der Controller-Test ist direkt nach dem Start erreichbar) fehlten die Hinweise sonst immer. Nur die Prozessliste kommt von dort.
std::vector<ContextLine> LocalService::pad_tool_notes() {
    std::vector<ContextLine> out;
    medic::Facts live;
    if (const nlohmann::json* r = facts_.get("proc.running")) live.set("proc.running", *r);
    medic::collect_pad_tools(p_, live);
    const nlohmann::json* t = live.get("pad.tools");
    if (!t || !t->is_array()) return out;
    for (const auto& e : *t) {
        const std::string name = e.is_object() ? e.value("name", std::string()) : std::string();
        if (name == "OmniPad CE" || name == "AnyPad/OmniPad") {  // AnyPad, OmniPad PS5 und OmniPad CE teilen sich /data/anypad
            out.push_back({"omnipad", {}});
            if (!fact_string(live, "omnipad.old_desc").empty()) out.push_back({"omnipad_old", {{"v", fact_string(live, "omnipad.version")}}});
        } else if (name == "HearBridge") {
            out.push_back({"hearbridge", {}});
        } else if (name == "PoorDS4") {
            out.push_back({"poords4", {}});
        }
    }
    return out;
}

// "Was Medic gerade sieht": Fakten des letzten Check-ups, ausgewaehlt nach dem `context` des Eintrags. Es wird nichts neu gesammelt
// (ein Check-up dauert Sekunden) und nichts geschrieben.
CodeContext LocalService::code_context(const medic::ErrorCode& code) {
    CodeContext c;
    if (code.context.empty() || !facts_.get("fw.version")) return c;  // kein Kontext verlangt bzw. noch kein Check-up
    c.available = true;
    const std::string fw = fact_string(facts_, "fw.version");
    for (const std::string& kind : code.context) {
        if (kind == "fw") {
            c.lines.push_back({"fw", {{"fw", fw.empty() ? std::string("?") : fw}}});
        } else if (kind == "storage" || kind == "drives") {
            const nlohmann::json* m = facts_.get("storage.mounts");
            bool any = false;
            if (m && m->is_array())
                for (const auto& s : *m) {
                    if (!s.is_object() || !s.contains("total") || !s["total"].is_number()) continue;
                    const double total = s["total"].get<double>(), free_b = s.contains("free") && s["free"].is_number() ? s["free"].get<double>() : 0;
                    if (total < 1e9) continue;  // leere Mountpunkte melden die Groesse eines winzigen Dateisystems
                    const std::string mount = s.value("mount", std::string("?")), fstype = s.value("fstype", std::string());
                    const bool external = starts_with(mount, "/mnt/usb") || starts_with(mount, "/mnt/ext");
                    char pct[16];
                    std::snprintf(pct, sizeof pct, "%.0f", 100.0 * free_b / total);
                    if (kind == "storage") {
                        c.lines.push_back({"storage", {{"mount", mount}, {"free", gib_text(free_b)}, {"total", gib_text(total)}, {"pct", pct}}});
                        any = true;
                    } else if (external) {
                        c.lines.push_back({s.value("readonly", false) ? "drive_ro" : "drive", {{"mount", mount}, {"fstype", fstype.empty() ? std::string("?") : fstype}, {"total", gib_text(total)}}});
                        any = true;
                    }
                }
            if (!any) c.lines.push_back({kind == "storage" ? "storage_none" : "drive_none", {}});
        } else if (kind == "smp") {
            const std::string v = fact_string(facts_, "smp.version");
            if (v.empty()) {
                c.lines.push_back({"smp_missing", {}});
            } else {
                c.lines.push_back({"smp", {{"v", v}}});
                const bool leak = std::any_of(last_findings_.begin(), last_findings_.end(), [](const medic::Finding& f) { return f.rule_id == "smp.leak_pre_beta11"; });
                c.lines.push_back({leak ? "smp_leak" : "smp_no_leak", {}});
            }
        } else if (kind == "need_backport") {
            std::string list;
            for (const char* key : {"games.need_backport", "games.backport_incomplete"})  // auch der halbe Backport: seine Module verlangen noch mehr, als die Konsole hat
                if (const nlohmann::json* n = facts_.get(key); n && n->is_array())
                    for (const auto& g : *n) list += (list.empty() ? "" : ", ") + g.value("titleid", std::string("?")) + " (" + g.value("required_fw", std::string("?")) + ")";
            if (!list.empty()) {
                c.lines.push_back({"need_backport", {{"list", list}, {"fw", fw}}});
            } else {
                c.lines.push_back({"need_backport_none", {{"fw", fw.empty() ? std::string("?") : fw}}});
            }
        }
    }
    return c;
}

medic::RuleUpdateOffer LocalService::check_codes_update() {
    medic::RuleUpdateOffer o = medic::check_rule_update(p_.fs(), error_codes_.db_version, nullptr, keys_ ? &*keys_ : nullptr, medic::KnowledgeKind::ErrorCodes);
    apply_baseline(o, MEDIC_CODES_BASELINE);
    o.old_rule_count = error_codes_.codes.size();
    return o;
}

medic::RuleUpdateResult LocalService::install_codes_update() {
    const medic::ErrorCodeSet before = error_codes_;
    if (const medic::RuleUpdateOffer o = check_codes_update(); o.state == medic::RuleUpdateOffer::State::Rejected && o.reason == "not_newer") {
        medic::RuleUpdateResult refused;
        refused.error = o.reason;
        return refused;
    }
    medic::RuleUpdateResult r = medic::install_rule_update(p_, error_codes_.db_version, clock_(), keys_ ? &*keys_ : nullptr, medic::KnowledgeKind::ErrorCodes);
    if (r.ok) {
        codes_before_install_ = before;
        if (!reload_error_codes()) r.error = "reload_failed";
    }
    return r;
}

medic::RuleUpdateResult LocalService::rollback_codes_update() {
    medic::RuleUpdateResult r = medic::rollback_rule_update(p_, clock_(), medic::KnowledgeKind::ErrorCodes);
    if (!r.ok) return r;
    if (!r.backup_path.empty()) {                                          // die bisherige Datei ist wieder aktiv
        if (!reload_error_codes()) r.error = "reload_failed";
    }
    else if (codes_before_install_) error_codes_ = *codes_before_install_;  // es galt die mitgelieferte Datei
    else {  // neue Sitzung seit der Installation: die mitgelieferte Datei einlesen
        std::string text;
        if (p_.fs().read_file("/data/homebrew/PS5MEDIC/error_codes.json", text)) {
            try {
                error_codes_ = medic::load_error_codes_from_string(text);
            } catch (const std::exception&) {
            }
        }
    }
    return r;
}

std::string LocalService::rule_update_url() { return medic::effective_update_url(p_.fs()); }

// Hinweis auf neue Regeln (Entscheidung von Marc, 21. Dez. 2026; rule_latest.hpp): nur lesende Zugriffe auf Dateisystem und Netz, nichts wird geschrieben.
// Laeuft in einem Hintergrund-Thread: darum keine Zugriffe auf rules_ oder error_codes_ (die ersetzt eine Installation auf dem Hauptthread).
medic::RuleLatest LocalService::fetch_rule_latest() {
    const medic::AppSettings cfg = medic::load_app_settings(p_.fs());
    if (!cfg.rule_download || !cfg.rule_hint) {
        medic::RuleLatest r;
        r.error = "disabled";
        return r;
    }
    if (!http_) {
        medic::RuleLatest r;
        r.error = "no_network";
        return r;
    }
    return medic::fetch_rule_latest(*http_, cfg.effective_url, keys_ ? *keys_ : medic::trusted_rule_keys());
}

bool LocalService::rules_news(const medic::RuleLatest& latest) {
    return latest.ok && (medic::rule_version_newer(latest.rules, rules_.db_version) || medic::rule_version_newer(latest.error_codes, error_codes_.db_version));
}

std::string LocalService::language() { return medic::configured_value(p_.fs(), "language"); }

bool LocalService::set_language(const std::string& code) { return medic::set_config_value(p_, "language", code); }
medic::AppSettings LocalService::settings() { return medic::load_app_settings(p_.fs()); }
bool LocalService::set_setting(const std::string& key, const std::string& value) { return medic::set_app_setting(p_, key, value); }
medic::BackupUsage LocalService::backup_usage() { return medic::backup_usage(p_.fs()); }

medic::RuleDownloadResult LocalService::download_rule_update() {
    if (!medic::load_app_settings(p_.fs()).rule_download) {  // Einstellung "Regel-Download aus": kein Netzzugriff
        medic::RuleDownloadResult r;
        r.error = "disabled";
        return r;
    }
    if (!http_) {
        medic::RuleDownloadResult r;
        r.error = "no_network";
        return r;
    }
    return medic::download_rule_update(p_, *http_, rule_update_url(), clock_(), keys_ ? &*keys_ : &medic::trusted_rule_keys());
}

std::vector<medic::TestResult> LocalService::selftest_last() { return medic::load_last_selftest(p_.fs()); }

bool LocalService::selftest_begin(const std::vector<std::string>& ids) {
    selftest_facts_ = medic::collect_all(p_);  // erst sammeln, dann den Marker setzen (sonst saehe der Lauf seinen eigenen Marker als Absturz)
    medic::persist_klog(p_, selftest_facts_);  // das Kernel-Log ist gelesen (verbrauchend): sichern, sonst fehlen die Zeilen im naechsten Check-up
    return medic::selftest_begin(p_, clock_(), ids);
}

medic::TestResult LocalService::selftest_run(const std::string& id) {
    const medic::TestDef* d = medic::find_test(id);
    if (!d) {
        medic::TestResult r;
        r.id = id;
        r.status = medic::TestStatus::Error;
        r.reason = "unknown_test";
        return r;
    }
    medic::TestContext ctx;
    ctx.today = clock_().substr(0, 8);
    return medic::run_selftest(p_, selftest_facts_, *d, ctx);
}

void LocalService::selftest_start(const std::string& id) {
    selftest_id_ = id;
    selftest_session_.reset();
    if (const medic::TestDef* d = medic::find_test(id)) {
        medic::TestContext ctx;
        ctx.today = clock_().substr(0, 8);
        selftest_session_ = medic::begin_selftest_session(p_, selftest_facts_, *d, ctx);
    }
}

SelftestStep LocalService::selftest_step() {
    SelftestStep s;
    s.done = true;
    s.progress = 1;
    if (!selftest_session_) {
        s.result.id = selftest_id_;
        s.result.status = medic::TestStatus::Error;
        s.result.reason = "unknown_test";
        return s;
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (selftest_t0_.time_since_epoch().count() == 0) selftest_t0_ = t0;
    try {
        s.done = selftest_session_->step();
    } catch (const std::exception&) {
        s.result.id = selftest_id_;
        s.result.status = medic::TestStatus::Error;  // ein Fehler im Test ist nie "passed"
        s.result.reason = "exception";
        selftest_session_.reset();
        selftest_t0_ = {};  // sonst enthielte die Dauer des naechsten Tests die Zeit des abgebrochenen
        return s;
    }
    s.progress = selftest_session_->progress();
    if (s.done) {
        s.result = selftest_session_->result();
        s.result.id = selftest_id_;
        s.result.duration_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - selftest_t0_).count();
        selftest_session_.reset();
        selftest_t0_ = {};
    }
    return s;
}

void LocalService::selftest_record(const medic::TestResult& r) { medic::selftest_record(p_, clock_(), r); }

void LocalService::selftest_abort() {
    if (selftest_session_) selftest_session_->abort("cancelled");
}

bool LocalService::selftest_end(const std::vector<medic::TestResult>& results, bool cancelled) {
    // Ergebnisse frueherer Laeufe bleiben stehen, soweit dieser Lauf den Test nicht enthielt: ein Schnelltest loeschte sonst das Ergebnis des vollen
    // Tests, und jeder Lauf das des Controller- und des Bildschirmtests (Pruefung 1. Dez. 2026). Jedes Ergebnis traegt seinen eigenen Zeitpunkt.
    std::vector<medic::TestResult> all = results;
    for (const auto& old : selftest_last())
        if (std::none_of(all.begin(), all.end(), [&](const medic::TestResult& x) { return x.id == old.id; })) all.push_back(old);
    return medic::selftest_finish(p_, clock_(), all, cancelled);
}

nlohmann::json LocalService::console_facts_json() const {
    nlohmann::json out = nlohmann::json::object();
    for (const char* k : {"games.runtime", "games.pack_problems", "games.index_problems", "games.noexec", "games.incomplete", "games.runtime_skipped", "leftovers.files", "games.partial_folders",
                          "games.undo_journals", "games.fakelib_layout", "games.with_fakelib", "games.unsigned_elf", "games.flex_small", "games.playgo_missing", "games.trophy_missing", "nanodns.log.problems",
                          "kraken.log_present", "kraken.sparse_extent", "kraken.sysex_readonly", "kraken.pkg_other", "kraken.pkg_truncated", "kraken.cache_block", "kraken.ampr_foreign", "kraken.kstuff_missing", "kraken.launch_failed",
                          "kraken.crashes", "kraken.waiting_for_smp", "kraken.cc_managed", "kraken.old_folder", "kraken.ps4_in_folder", "kraken.api.present", "kraken.api.version", "kraken.api.games_error",
                          "kraken.api.games_duplicate", "kraken.api.cache_low_space", "kraken.api.ampr_kind", "kraken.api.ampr_version", "ampr.trace_problems", "ampr.stale_cache",
                          "forge.version", "games.p5z", "games.two_mounters", "smp.deep_sources", "errors.payload_messages", "kstuff.file", "kstuff.file_version",
                          "klog.source", "klog.total_lines", "haul"})
        if (const nlohmann::json* v = facts_.get(k)) out[k] = *v;
    return out;
}

std::vector<medic::IgnoreEntry> LocalService::ignored() { return medic::load_ignored(p_.fs()); }

bool LocalService::set_hidden(const std::string& rule_id, medic::Severity severity, bool hide) {
    if (hide && !medic::can_hide(severity)) return false;  // kritische Befunde bleiben sichtbar
    const std::string ts = clock_();
    return medic::save_ignored(p_, medic::set_hidden(medic::load_ignored(p_.fs()), rule_id, severity, ts, hide));
}

bool LocalService::dismiss_event(const std::string& rule_id) {
    const auto it = std::find_if(last_findings_.begin(), last_findings_.end(), [&](const medic::Finding& f) { return f.once && f.rule_id == rule_id; });
    if (it == last_findings_.end()) return false;
    last_findings_.erase(it);
    return true;
}

SupportResult LocalService::make_support() {
    SupportResult r;
    const std::string ts = clock_();
    const std::string zip_path = medic::support_path_for(ts), key_path = medic::support_key_path_for(ts);
    if (!p_.fs_rw() || zip_path.empty()) {
        r.error = "no_write";
        return r;
    }
    medic::ReportInput in = medic::make_report_input(p_, facts_, rules_, report_findings_, ts);
    in.resolved = last_resolved_;
    in.prev_ts = prev_run_ts_;
    in.metrics = last_metrics_;
    // Vergleich mit dem vorigen Check-up (nur Regelnamen, Schweregrade, Einrichtung), wenn es einen gibt
    std::string compare;
    const auto list = medic::list_checks(p_.fs());
    medic::StoredCheck a, b;
    // den Check-up dieser Sitzung suchen (list[0] ist er nicht, wenn das Speichern scheiterte oder er geloescht wurde), dazu seinen Vorgaenger
    std::size_t cur = list.size();
    for (std::size_t i = 0; i < list.size(); ++i)
        if (!last_run_ts_.empty() && list[i].ts == last_run_ts_) {
            cur = i;
            break;
        }
    if (cur + 1 < list.size() && load_check(list[cur].id, a) && load_check(list[cur + 1].id, b)) {  // ueber den Dienst: traegt once bei alten Check-ups nach
        const medic::CheckDiff d = medic::compare_checks(a, b);
        compare = "Check-up " + a.ts + " gegen " + b.ts + " / check-up " + a.ts + " vs " + b.ts + "\n";
        for (const auto& f : d.added) compare += "+ " + f.rule_id + " (" + medic::to_string(f.severity) + ")\n";
        std::vector<std::string> gone;
        for (const auto& f : d.resolved) gone.push_back(f.rule_id);
        const auto repairs = medic::repairs_between(medic::history(p_), gone, b.ts, a.ts);
        for (const auto& f : d.resolved) {
            compare += "- " + f.rule_id + " (" + medic::to_string(f.severity) + ")";
            for (const auto& l : repairs)
                if (l.rule_id == f.rule_id) compare += " by repair: " + l.fix + " (" + l.ts + ")";
            compare += "\n";
        }
        for (const auto& s : d.severity_changed) compare += "~ " + s.now.rule_id + " (" + medic::to_string(s.before) + " -> " + medic::to_string(s.now.severity) + ")\n";
        for (const auto& s : d.setup_changed) compare += "setup " + s.key + ": " + (s.from.empty() ? "-" : s.from) + " -> " + (s.to.empty() ? "-" : s.to) + "\n";
        if (d.added.empty() && d.resolved.empty() && d.severity_changed.empty() && d.setup_changed.empty()) compare += "keine Unterschiede / no differences\n";
    }
    const medic::SupportBundle bundle = medic::build_support_bundle(in, medic::dump_safe(console_facts_json(), 1) + "\n", compare);
    // Neue Dateien, nie ueberschreiben: gibt es sie schon (zweiter Aufruf in derselben Sekunde), wird nichts geschrieben
    if (p_.fs().exists(zip_path) || p_.fs().exists(key_path) || !p_.fs_rw()->write_file(key_path, bundle.key) || !p_.fs_rw()->write_file(zip_path, bundle.zip)) {
        r.error = "write_failed";
        return r;
    }
    r.saved = true;
    r.path = zip_path;
    r.key_path = key_path;
    r.titles = bundle.titles;
    r.names = bundle.names;
    return r;
}

ReportResult LocalService::make_report(medic::ReportLang lang) {
    ReportResult r;
    const std::string ts = clock_();
    medic::ReportInput in = medic::make_report_input(p_, facts_, rules_, report_findings_, ts);
    in.resolved = last_resolved_;
    in.prev_ts = prev_run_ts_;
    in.metrics = last_metrics_;
    if (const medic::ErrorCode* e = error_codes_.find(reported_error_)) {
        in.error_code = e->id;
        in.error_title_de = e->title_de;
        in.error_title_en = e->title_en;
    }
    // fr/it/es: Texte der Regeln, Messwerte, Selbsttests, Pruefbereiche und Fehlercodes aus der Uebersetzung der Oberflaeche
    in.l10n = [](medic::ReportLang l, const char* section, const std::string& id, const char* field) -> const std::string* {
        const std::string code = medic::report_lang_code(l);
        for (const Lang x : kAllLangs)
            if (code == lang_code(x)) return Knowledge::get(x).text(section, id, field);
        return nullptr;
    };

    // Der einzige Schreibzugriff ausserhalb der Fix-Engine: eine Markdown-Datei in /data/ps5medic/reports/.
    const std::string path = medic::report_path_for(ts);
    if (!p_.fs_rw() || path.empty()) {
        r.error = "no_write";
    } else if (!p_.fs_rw()->write_file(path, medic::build_report(in, lang))) {
        r.error = "write_failed";
    } else {
        r.saved = true;
        r.path = path;
        in.saved_path = path;
    }
    r.qr_text = medic::build_report_compact(in, lang, kQrMaxBytes, &r.truncated);
    return r;
}

}  // namespace medic::ui
