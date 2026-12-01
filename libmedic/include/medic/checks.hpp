// SPDX-License-Identifier: GPL-3.0-or-later
// Archiv der Check-ups: Jeder Check-up wird als eigene Datei /data/ps5medic/checks/<Zeit>.json gespeichert (Befunde mit Text, Belegen und
// Reparaturangebot, Firmware, Regelversion, Abdeckung, behobene Regeln und Messwerte). Man kann spaeter einen auswaehlen und ansehen, so wie er
// damals war, und zwei Staende vergleichen. Eine bestehende Datei wird nie ueberschrieben (bei gleicher Zeit bekommt die neue ein Suffix).
// Loeschen (Marc, 28. Nov. 2026): einzeln oder alle bis auf die juengsten kChecksKeepManual im Verlauf, und beim Speichern bleiben von selbst nur
// die juengsten kChecksKeepAuto. Endgueltig, nur Dateien in diesem Ordner (IFileSystemRW::remove_check_file); history.jsonl bleibt unberuehrt. Die Dateien liegen nur im eigenen Ordner und koennen Pfade und Titelnamen aus den Belegen enthalten
// (wie die Berichte); sie verlassen die Konsole nur, wenn jemand sie abholt. Der Verlauf fuer Vergleiche und Dringlichkeit bleibt history.hpp.
#pragma once
#include "medic/fixes.hpp"
#include "medic/history.hpp"
#include "medic/platform.hpp"
#include "medic/rules.hpp"

#include <string>
#include <vector>

namespace medic {

constexpr const char* kChecksDir = "/data/ps5medic/checks";
constexpr std::size_t kChecksListMax = 100;      // so viele juengste Check-ups zeigt die Liste (aelteste bleiben als Dateien)
constexpr std::size_t kCheckMaxBytes = 2u << 20;  // groessere Dateien werden nicht gelesen
constexpr std::size_t kChecksKeepAuto = 50;      // beim Speichern bleiben die juengsten 50, aeltere werden geloescht
constexpr std::size_t kChecksKeepManual = 10;    // "Aeltere loeschen" im Verlauf behaelt die juengsten 10

struct StoredCheck {
    std::string id;  // Dateiname ohne ".json" (die Zeit, ggf. mit Suffix); beim Speichern leer lassen
    std::string ts, fw, model, rules_version;
    std::vector<Finding> findings;
    std::vector<CoverageResult> coverage;
    std::vector<std::string> resolved;
    std::vector<MetricChange> metrics;
    // Einrichtung dieses Check-ups (Schluessel -> Text, z. B. "smp.version" -> "1.7beta12"); fehlt in aelteren Dateien. Nur zum Vergleich.
    std::vector<std::pair<std::string, std::string>> setup;
};

struct CheckSummary {
    std::string id, ts, fw, model, rules_version;
    int total = 0, critical = 0, warning = 0, info = 0;
    int events = 0;    // davon Ereignis-Hinweise (once): sie erscheinen nur einmal, ihr Wegfall ist kein Fortschritt
    int untested = 0;  // nicht gepruefte Bereiche
};

// Speichert den Check-up (ohne fs_rw oder mit ungueltiger Zeit: false). Liefert die vergebene id.
bool save_check(Platform& p, const StoredCheck& c, std::string* id = nullptr);

// Die juengsten Check-ups (neueste zuerst, hoechstens kChecksListMax); unlesbare Dateien werden uebersprungen.
std::vector<CheckSummary> list_checks(const IFileSystem& fs);

// Loescht einen Check-up endgueltig (false: ungueltige id, Datei fehlt oder Loeschen nicht moeglich).
bool delete_check(Platform& p, const std::string& id);
// Loescht alle Check-ups ausser den juengsten `keep` gueltigen (nach Zeit im Namen). Dateien, die sich lesen, aber nicht zerlegen lassen, gehen mit; Dateien mit
// Lesefehler bleiben liegen. Liefert die Zahl der geloeschten.
// keep_id: nie loeschen (der gerade gespeicherte Check-up, auch wenn die Uhr zurueckgestellt wurde und er nach Namen nicht zu den juengsten zaehlt).
int delete_checks_except_newest(Platform& p, std::size_t keep, const std::string& keep_id = std::string());

// Laedt einen Check-up; false bei ungueltiger id, fehlender oder beschaedigter Datei.
bool load_check(const IFileSystem& fs, const std::string& id, StoredCheck& out);

// Vergleich zweier Check-ups nach Regel-ID: neu (nur im neueren), behoben (nur im aelteren), unveraendert (in beiden). Die Befunde stammen
// aus dem Check-up, in dem sie stehen (bei "unveraendert" aus dem neueren).
// severity_changed: Regel in beiden Check-ups, aber mit anderem Schweregrad (steht nicht in "unchanged"). setup_changed: geaenderte Einrichtung
// (Firmware, Modell, Regelstand und die Eintraege aus StoredCheck::setup); from/to leer = fehlte. Ohne Einrichtungsdaten im aelteren
// Check-up (alte Datei) werden dessen setup-Eintraege nicht als "neu" gemeldet.
struct SeverityChange {
    Finding now;
    Severity before = Severity::Info;
};
struct SetupChange {
    std::string key, from, to;
};
struct CheckDiff {
    std::vector<Finding> added, resolved, unchanged;
    std::vector<SeverityChange> severity_changed;
    std::vector<SetupChange> setup_changed;
};
CheckDiff compare_checks(const StoredCheck& newer, const StoredCheck& older);

// "Behoben durch Reparatur X": Welche der behobenen Regeln hat eine Reparatur dieser App behoben? Gesucht wird im Journal (history()) je Regel die
// jungste abgeschlossene, nicht zurueckgenommene Transaktion, deren Zeit nach `after_ts` (frueherer Check-up) und hoechstens bei `until_ts`
// (spaeterer Check-up; leer = offen) liegt. Eine Regel ohne solche Transaktion wurde anders behoben (von Hand, durch ein Update) und bekommt
// keinen Eintrag: nichts wird dazuerfunden.
struct RepairLink {
    std::string rule_id, fix, txn, ts;
};
std::vector<RepairLink> repairs_between(const std::vector<TxnInfo>& journal, const std::vector<std::string>& rule_ids, const std::string& after_ts,
                                        const std::string& until_ts);

}  // namespace medic
