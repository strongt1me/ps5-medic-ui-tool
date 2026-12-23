// SPDX-License-Identifier: GPL-3.0-or-later
// Schnittstelle zwischen UI und Medic-Kern. Die UI kennt nur dieses Interface; dahinter steckt entweder der Kern im
// selben Prozess (LocalService: PC-Vorschau, Tests, Payload) oder spaeter eine Verbindung zu einem privilegierten
// Dienst auf der Konsole (die Titel-App darf /data und /mnt nicht selbst lesen, siehe docs/PHASE3.md).
#pragma once
#include "medic/checks.hpp"
#include "medic/error_codes.hpp"
#include "medic/fixes.hpp"
#include "medic/games.hpp"
#include "medic/platform.hpp"
#include "medic/http.hpp"
#include "medic/report.hpp"
#include "medic/rule_download.hpp"
#include "medic/rule_latest.hpp"
#include "medic/rule_update.hpp"
#include "medic/history.hpp"
#include "medic/ignore.hpp"
#include "medic/once.hpp"
#include "medic/rules.hpp"
#include "medic/selftest.hpp"
#include "medic/settings.hpp"

#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace medic::ui {

struct CheckResult {
    std::string fw, model, rules_version;
    std::vector<medic::Finding> findings;
    std::vector<medic::CoverageResult> coverage;  // Pruefbereiche; nicht gepruefte sind "nicht geprueft", nie "in Ordnung"
    bool incomplete = false;                      // keine Regeln geladen oder ein Collector ist ausgefallen: kein "keine Befunde" in Gruen
    std::vector<std::string> resolved;            // Regeln, die die letzte Pruefung noch meldete und die jetzt fehlen
    std::vector<medic::MetricChange> metrics;     // Messwerte mit Veraenderung seit der letzten Pruefung
    std::string ts;                               // Zeitpunkt dieses Check-ups (UTC, JJJJMMTTThhmmssZ); leer: unbekannt
    bool history_saved = true;                    // Verlauf und Einzelpruefung konnten geschrieben werden (sonst fehlt diese Pruefung im Verlauf)
};

// Ein Schritt eines laufenden Selbsttests (siehe selftest.hpp, TestSession).
struct SelftestStep {
    bool done = false;
    double progress = 0;  // 0 bis 1
    medic::TestResult result;  // gueltig, wenn done
};

struct ReportResult {
    bool saved = false;      // voller Bericht liegt unter `path`
    std::string path;        // leer, wenn nicht gespeichert
    std::string error;       // Kennung, warum nicht gespeichert: "no_write" | "write_failed" (leer bei Erfolg)
    std::string qr_text;     // Kurzfassung fuer den QR-Code (anonymisiert)
    bool truncated = false;  // die Kurzfassung laesst Befunde weg
};

// Support-Paket (ZIP, anonymisiert) und der Schluessel dazu; beides nur im eigenen Ordner /data/ps5medic/support/.
struct SupportResult {
    bool saved = false;
    std::string path, key_path;
    std::string error;  // "no_write" | "write_failed" (leer bei Erfolg)
    std::size_t titles = 0, names = 0;  // ersetzte Titel-IDs und Namen
};

// Groesse der Kurzfassung im QR-Code: bis Version 20 (97 Module) bleibt er vom Sofa aus mit dem Handy lesbar.
constexpr std::size_t kQrMaxBytes = 640;

// Eine Zeile aus "Was Medic gerade sieht": `kind` waehlt den Text der UI (ctx.<kind>), `args` fuellt dessen Platzhalter.
struct ContextLine {
    std::string kind;
    std::map<std::string, std::string> args;
};

// Angaben der Konsole zu einem Fehlercode (nur lesend, aus dem letzten Check-up dieser Sitzung). available = false: noch kein Check-up
// gelaufen, es gibt nichts anzuzeigen.
struct CodeContext {
    bool available = false;
    std::vector<ContextLine> lines;
};

class IMedicService {
public:
    virtual ~IMedicService() = default;
    virtual CheckResult run_check() = 0;
    // Erneute Pruefung nach einer Reparatur: Ereignis-Hinweise (once), die der Check-up davor gezeigt hat und die nicht als erledigt markiert sind,
    // bleiben stehen (sonst waeren sie nach der ersten Reparatur ungelesen weg).
    virtual CheckResult run_recheck() { return run_check(); }
    // Der Check-up ist angezeigt: erst jetzt gelten seine Ereignis-Hinweise als gesehen (once.hpp).
    virtual void commit_events() {}
    // Fortschritt eines laufenden run_check (0 bis 1), zwischen den Pruefbereichen gerufen; leer = keiner.
    virtual void set_progress(std::function<void(double)> /*cb*/) {}
    virtual medic::FixPlan plan_fix(const medic::Finding& f) = 0;
    // Schreibt wirklich. Die UI ruft das nur nach ausdruecklicher Bestaetigung des Nutzers auf (Vorschau -> Kreuz).
    virtual medic::ApplyResult apply_fix(const medic::FixPlan& plan) = 0;
    virtual std::string read_text(const std::string& path) = 0;  // fuer die Diff-Vorschau; leer, wenn nicht lesbar
    virtual std::vector<medic::TxnInfo> history() = 0;
    // Befunde ausblenden (nur die Anzeige; Verlauf, Check-up-Dateien und Bericht behalten alle Befunde). Der Standard speichert nichts.
    virtual std::vector<medic::IgnoreEntry> ignored() { return {}; }
    virtual bool set_hidden(const std::string& /*rule_id*/, medic::Severity /*severity*/, bool /*hide*/) { return false; }
    // Einen Ereignis-Hinweis (once) aus dem aktuellen Check-up nehmen ("Erledigt"); er ist schon als gezeigt gemerkt und kommt nur bei einem neuen Ereignis wieder
    virtual bool dismiss_event(const std::string& /*rule_id*/) { return false; }
    // Archiv der Check-ups (libmedic/include/medic/checks.hpp): jeder Check-up einzeln, nur lesend; neueste zuerst.
    virtual std::vector<medic::CheckSummary> checks() { return {}; }
    virtual bool load_check(const std::string& id, medic::StoredCheck& out) {
        (void)id;
        (void)out;
        return false;
    }
    // Check-ups endgueltig loeschen (Marc, 28. Nov. 2026): einen bzw. alle bis auf die juengsten `keep`. Der Standard loescht nichts.
    virtual bool delete_check(const std::string& /*id*/) { return false; }
    virtual int delete_older_checks(std::size_t /*keep*/) { return 0; }
    // Ansicht "Pro Spiel" (libmedic/include/medic/games.hpp): aus den Fakten und Befunden des letzten Check-ups dieser Sitzung; Befund-Indizes
    // gelten fuer dessen Befundliste. Leer, solange noch kein Check-up gelaufen ist. Liest nichts neu und schreibt nichts.
    virtual std::vector<medic::GameInfo> games() { return {}; }
    virtual medic::UndoResult undo(const std::string& txn) = 0;
    // Bericht zum letzten Check-up: schreibt ihn (nur) nach /data/ps5medic/reports/ und liefert die QR-Kurzfassung.
    // Die UI ruft das nur auf Quadrat-Taste auf.
    virtual ReportResult make_report(medic::ReportLang lang) = 0;
    virtual SupportResult make_support() { SupportResult r; r.error = "no_write"; return r; }  // nur der lokale Dienst schreibt
    // Manuelles Regel-Update aus einer Datei (siehe libmedic/include/medic/rule_update.hpp). check schreibt nichts; install und
    // rollback schreiben und werden von der UI nur nach ausdruecklicher Bestaetigung (Kreuz) aufgerufen. Nach Erfolg gelten die
    // neuen bzw. wiederhergestellten Regeln sofort fuer den naechsten Check-up.
    virtual medic::RuleUpdateOffer check_rule_update() = 0;
    virtual medic::RuleUpdateResult install_rule_update() = 0;
    virtual medic::RuleUpdateResult rollback_rule_update() = 0;
    // Regel-Download (siehe libmedic/include/medic/rule_download.hpp). rule_update_url() ist die in config.ini eingetragene Adresse
    // (leer: keine). download_rule_update() legt rules.json und rules.json.sig in den Update-Ordner, nur mit gueltiger Signatur; die UI ruft es
    // nur nach ausdruecklicher Bestaetigung auf und danach check_rule_update(). Ohne Netzzugang (PC-Vorschau, Tests) Fehler "no_network".
    virtual std::string rule_update_url() = 0;
    // Hinweis auf neue Regeln (rule_latest.hpp): fetch_rule_latest() holt latest.json (blockiert hoechstens ein paar Sekunden: die App ruft es in einem
    // Hintergrund-Thread auf) und tut es nur bei eingeschaltetem Regel-Download UND "Auf neue Regeln hinweisen"; sonst oder ohne Netz ok = false.
    // rules_news() vergleicht auf dem Hauptthread mit den laufenden Regeln und Fehlercodes: true, wenn eines von beiden neuer ist.
    virtual medic::RuleLatest fetch_rule_latest() { return {}; }
    virtual bool rules_news(const medic::RuleLatest& latest) {
        (void)latest;
        return false;
    }
    virtual medic::RuleDownloadResult download_rule_update() = 0;
    // Gespeicherte Sprache der Oberflaeche (config.ini, Schluessel language: de en fr it es); leer = keine. set_language speichert sie.
    virtual std::string language() { return {}; }
    virtual bool set_language(const std::string& /*code*/) { return true; }
    // Weitere Einstellungen (libmedic/include/medic/settings.hpp, config.ini). Standard: alles auf Vorgabe; set_setting speichert nur gueltige
    // Schluessel und Werte (false: nicht gespeichert, die Einstellung gilt dann nur fuer diese Sitzung nicht).
    virtual medic::AppSettings settings() { return {}; }
    virtual bool set_setting(const std::string& /*key*/, const std::string& /*value*/) { return false; }
    // Platz der eigenen Sicherungen (nur Anzeige).
    virtual medic::BackupUsage backup_usage() { return {}; }
    // Update der Fehlercode-Datei (error_codes.json im Update-Ordner), gleiche Pruefungen und gleicher Ablauf wie beim Regel-Update.
    // Standard: es gibt nie ein Angebot. check schreibt nichts; install und rollback schreiben und werden nur nach ausdruecklicher
    // Bestaetigung (Kreuz) aufgerufen.
    virtual medic::RuleUpdateOffer check_codes_update() { return {}; }
    virtual medic::RuleUpdateResult install_codes_update() {
        medic::RuleUpdateResult r;
        r.error = "no_write";
        return r;
    }
    virtual medic::RuleUpdateResult rollback_codes_update() {
        medic::RuleUpdateResult r;
        r.error = "no_write";
        return r;
    }
    // Selbsttest (libmedic/include/medic/selftest.hpp): nur lesende Tests. begin sammelt frische Fakten und setzt den Absturz-Marker (false: kein
    // Schreibzugriff, der Lauf geht trotzdem), run fuehrt einen Test aus, end schreibt Ergebnis und setzt den Marker auf "done".
#ifdef MEDIC_NATIVE_APP
    virtual std::vector<medic::TestDef> selftest_defs() { return {}; }  // die native App kennt die Tests nicht selbst, der Dienst liefert sie
#else
    virtual std::vector<medic::TestDef> selftest_defs() { return medic::selftest_registry(); }
#endif
    virtual std::vector<medic::TestResult> selftest_last() { return {}; }
    virtual bool selftest_begin(const std::vector<std::string>& ids) {
        (void)ids;
        return true;  // ohne Dienst gibt es keinen Marker zu schreiben
    }
    virtual medic::TestResult selftest_run(const std::string& id) {
        medic::TestResult r;
        r.id = id;
        r.status = medic::TestStatus::Skipped;
        r.reason = "no_service";
        return r;
    }
    // Schrittweise Ausfuehrung: start waehlt den Test, step macht einen Schritt (hoechstens ein paar Sekunden), abort beendet ihn nach dem
    // laufenden Schritt als cancelled. Standard: ein einziger Schritt ueber selftest_run (Fakes, einfache Dienste).
    virtual void selftest_start(const std::string& id) { st_default_id_ = id; }
    virtual SelftestStep selftest_step() {
        SelftestStep s;
        s.done = true;
        s.progress = 1;
        s.result = selftest_run(st_default_id_);
        return s;
    }
    virtual void selftest_abort() {}
    virtual bool selftest_end(const std::vector<medic::TestResult>& results, bool cancelled) {
        (void)results;
        (void)cancelled;
        return true;
    }
    // Ergebnis eines Nutzer-Tests (Pad, Anzeige) in das letzte Ergebnis eintragen.
    virtual void selftest_record(const medic::TestResult& r) { (void)r; }
    std::string st_default_id_;
    // Zusaetzliche Angaben der Konsole zu einem Fehlercode, so wie sie dessen `context` verlangt. Liest nur; sammelt nichts neu,
    // sondern benutzt die Fakten des letzten Check-ups (Standard: nichts).
    virtual CodeContext code_context(const medic::ErrorCode& code) {
        (void)code;
        return {};
    }
    // Hinweise zu Werkzeugen, die Controller oder Bluetooth der Konsole beeinflussen, fuer den Einstieg des Controller-Tests. Sieht beim
    // Aufruf selbst nach (wenige Dateien, nur lesend), auch ohne Check-up; leer, wenn nichts erkannt wurde. kind: "omnipad", "omnipad_old" (args: v), "hearbridge", "poords4".
    virtual std::vector<ContextLine> pad_tool_notes() { return {}; }
    // Vermerkt einen Fehlercode fuer den naechsten Bericht (leer = keinen). Nur im Speicher; geschrieben wird erst beim Bericht.
    virtual void set_reported_error(const std::string& id) { (void)id; }
    // Fehlercode-Nachschlagewerk (knowledge/error_codes.json). Nur Text zum Lesen; die Liste ist leer, wenn keine Datei geladen wurde.
    virtual const medic::ErrorCodeSet& error_codes() {
        static const medic::ErrorCodeSet none;
        return none;
    }
};

// Kern im selben Prozess. `clock` liefert Zeitstempel fuer Backups/Journal (Standard: UTC "YYYYMMDDTHHMMSSZ").
class LocalService : public IMedicService {
public:
    LocalService(medic::Platform& platform, medic::RuleSet rules, std::function<std::string()> clock = nullptr);
    CheckResult run_check() override;
    CheckResult run_recheck() override;
    void commit_events() override;
    void set_progress(std::function<void(double)> cb) override { progress_ = std::move(cb); }
    medic::FixPlan plan_fix(const medic::Finding& f) override;
    medic::ApplyResult apply_fix(const medic::FixPlan& plan) override;
    std::string read_text(const std::string& path) override;
    std::vector<medic::TxnInfo> history() override;
    std::vector<medic::CheckSummary> checks() override;
    bool load_check(const std::string& id, medic::StoredCheck& out) override;
    bool delete_check(const std::string& id) override;
    int delete_older_checks(std::size_t keep) override;
    std::vector<medic::GameInfo> games() override;
    medic::UndoResult undo(const std::string& txn) override;
    ReportResult make_report(medic::ReportLang lang) override;
    SupportResult make_support() override;
    std::vector<medic::IgnoreEntry> ignored() override;
    bool set_hidden(const std::string& rule_id, medic::Severity severity, bool hide) override;
    bool dismiss_event(const std::string& rule_id) override;
    nlohmann::json console_facts_json() const;
    medic::RuleUpdateOffer check_rule_update() override;
    medic::RuleUpdateResult install_rule_update() override;
    medic::RuleUpdateResult rollback_rule_update() override;
    std::string rule_update_url() override;
    medic::RuleLatest fetch_rule_latest() override;
    bool rules_news(const medic::RuleLatest& latest) override;
    std::string language() override;
    bool set_language(const std::string& code) override;
    medic::AppSettings settings() override;
    bool set_setting(const std::string& key, const std::string& value) override;
    medic::BackupUsage backup_usage() override;
    medic::RuleDownloadResult download_rule_update() override;
    const medic::ErrorCodeSet& error_codes() override { return error_codes_; }
    CodeContext code_context(const medic::ErrorCode& code) override;
    std::vector<ContextLine> pad_tool_notes() override;
    void set_reported_error(const std::string& id) override { reported_error_ = id; }
    std::vector<medic::TestResult> selftest_last() override;
    bool selftest_begin(const std::vector<std::string>& ids) override;
    medic::TestResult selftest_run(const std::string& id) override;
    void selftest_start(const std::string& id) override;
    SelftestStep selftest_step() override;
    void selftest_abort() override;
    void selftest_record(const medic::TestResult& r) override;
    bool selftest_end(const std::vector<medic::TestResult>& results, bool cancelled) override;
    medic::RuleUpdateOffer check_codes_update() override;
    medic::RuleUpdateResult install_codes_update() override;
    medic::RuleUpdateResult rollback_codes_update() override;
    void set_error_codes(medic::ErrorCodeSet set) { error_codes_ = std::move(set); }

    // Ohne Client gibt es keinen Download. `h` gehoert dem Aufrufer und muss laenger leben als der Dienst.
    void set_http_client(medic::IHttpClient* h) { http_ = h; }
    // Schluessel fuer die Signaturpruefung (Standard: die eingebauten). Nur fuer Tests gedacht.
    void set_trusted_keys(std::vector<medic::TrustedKey> keys) { keys_ = std::move(keys); }

private:
    medic::Platform& p_;
    medic::RuleSet rules_;
    medic::ErrorCodeSet error_codes_;
    std::string reported_error_;  // fuer den Bericht vermerkter Fehlercode
    medic::Facts facts_;
    std::vector<medic::Finding> last_findings_;
    std::vector<medic::Finding> report_findings_;  // alle Befunde des letzten Check-ups, auch schon gezeigte Ereignisse: fuer Bericht und Support-Paket
    medic::SeenMap pending_seen_;                  // Merkliste nach dem letzten Check-up, geschrieben erst mit commit_events()
    bool pending_seen_set_ = false;
    bool carry_events_ = false;                    // run_recheck(): gezeigte Ereignis-Hinweise uebernehmen
    std::vector<std::string> last_resolved_;
    std::string prev_run_ts_;  // Zeit der Pruefung vor der letzten (Verlauf); Grundlage fuer "behoben durch Reparatur"
    std::string last_run_ts_;  // Zeit der letzten Pruefung dieser Sitzung (fuer den Vergleich im Support-Paket)
    medic::Facts selftest_facts_;  // frische Fakten des laufenden Selbsttests
    std::unique_ptr<medic::TestSession> selftest_session_;
    std::string selftest_id_;
    std::chrono::steady_clock::time_point selftest_t0_{};
    std::vector<medic::MetricChange> last_metrics_;
    std::optional<medic::ErrorCodeSet> codes_before_install_;  // dito fuer die Fehlercodes
    bool reload_error_codes();
    std::optional<medic::RuleSet> rules_before_install_;  // fuer den Rollback, wenn es vorher keine Datei im Wissensordner gab

    bool reload_rules();
    void ensure_facts();
    std::function<std::string()> clock_;
    medic::IHttpClient* http_ = nullptr;
    std::function<void(double)> progress_;
    std::optional<std::vector<medic::TrustedKey>> keys_;
};

}  // namespace medic::ui
