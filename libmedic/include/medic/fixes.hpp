// SPDX-License-Identifier: GPL-3.0-or-later
// Fix-Engine: plan -> (Nutzer bestaetigt) -> apply -> optional undo.
//
// Sicherheitsmodell (docs/ARCHITECTURE.md, CLAUDE.md):
//  * Schreiben nur ueber apply_plan/undo_txn und nur auf Pfade der Whitelist (PathPolicy).
//  * Nichts wird geloescht: Dateien werden umbenannt/verschoben, ueberschriebene Dateien vorher gesichert
//    nach /data/ps5medic/backups/<txn>/.
//  * Jede Aenderung steht in /data/ps5medic/journal.jsonl (SHA-256 vorher/nachher).
//  * apply_plan bricht bei jedem Fehler ab und macht bereits Erledigtes rueckgaengig.
//  * Absturzsicher: Jede Operation steht VOR der Ausfuehrung als "intent" im Journal (mit Backup-Pfad, Hashes, Wurzeln),
//    das Journal wird nur angehaengt und mit fsync gesichert, Dateien werden atomar ersetzt (Temp-Datei, fsync, Umbenennen).
//    Bleibt eine Transaktion unvollstaendig, rollt undo_txn sie anhand der Intents zurueck.
//
// Fix-Parameter (fix_params in der Regel):
//   rename_image_parentheses            keine
//   rename_case_prx                     keine; liest games.case_mismatch[] (case_sensitive 1), benennt auf den erwarteten Namen im selben Ordner um
//   smp_set_key                         section, key, legacy_key (optional), file (Standard config.ini), also (optional: weitere {section,key,legacy_key,value} derselben Datei),
//                                       mode "set" (Standard) | "add",
//                                       value | from {array, field, agg: "max"|"distinct"}
//   smp_disable_conflicting_backpork    files [Pfade], match (Regex, Standard "backpork")
//   move_duplicate_titleid              keine (optional FixOptions::keep); Ziel: <Scanpfad>/.duplicates/ (SM+ scannt Punkt-Ordner nicht)
//   smp_translate_v1_keys               keine; liest smp.v1_keys[] (flache v1-Zeilen in einer v2-config.ini)
//   autoload_insert_delay               keine; liest autoload.problems[] (kind elfldr_no_delay), fuegt "!4000" ein
//   autoload_remove_duplicates          keine; liest autoload.problems[] (kind duplicate), behaelt je Eintrag die erste Zeile
//   autoload_fix_missing                keine; liest autoload.problems[] (missing_slot, missing_file, entry_case): Schreibweise korrigieren,
//                                       sonst Zeile auskommentieren (WebKit-Liste) bzw. entfernen (Payload Manager)
//   quarantine_broken_elf               keine; liest payload.broken_elfs[], verschiebt nach <Ordner>/.medic_broken/ (nur Whitelist-Pfade)
//   quarantine_empty_image              keine; liest smp.images[] mit tiny=1 (unter 512 Byte), verschiebt nach <Ordner>/.medic_broken/ (nur Whitelist-Pfade)
//   quarantine_leftovers                keine; liest leftovers.files[] (.part, .tmp, .teil ... in den Scanpfaden), verschiebt nach <Ordner>/.medic_broken/ (derselbe Ordner,
//                                       nie loeschen; check_size bricht ab, wenn die Datei noch waechst)
//   quarantine_partial_folder           keine; liest games.partial_folders[] (zstd-Volumes ohne ampr_zstd.index), verschiebt den ganzen Ordner nach <Scanpfad>/.medic_broken/
//                                       (derselbe Scanpfad, nie loeschen; Marc, 16. Nov. 2026: S32)
//   chmod_exec                          keine; liest games.noexec[] (files[]), setzt das Ausfuehrungsrecht dazu (Modus | 0111); Rueckgaengig stellt den Modus wieder her
//   autokstuff_backport_off             keine; legt die leere Datei /data/autokstuff/backport.off an (schaltet den BackPork von autokstuff ab)
//   selftest_clear_marker               keine; setzt die Markierung "running" in /data/ps5medic/selftest/running.json auf "done" (Backup, Rueckgaengig bringt sie zurueck)
//   pldmgr_enable_autoload              keine; setzt AUTOLOAD_ENABLED=1 in /data/pldmgr/pldmgr_config.txt
//   smp_comment_invalid_lines           keine; liest smp.config_problems[] (line > 0), setzt "# " vor diese Zeilen der config.ini (SM+ nimmt dann den Standardwert)
//   block_update_file                   keine; liest update.pup_files[], benennt <USB>/PS5/UPDATE/PS5UPDATE.PUP in PS5UPDATE.PUP.blocked um
//   autoload_add_pldmgr                 keine; liest autoload.problems[] (kind pldmgr_not_listed), haengt pldmgr.elf an /data/ps5_autoloader/autoload.txt an
//   fix_image_nesting_hint              keine (nur Hinweis)
#pragma once
#include "medic/facts.hpp"
#include "medic/platform.hpp"
#include "medic/rules.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace medic {

struct Change {
    enum class Kind { Rename, WriteFile, Chmod };
    Kind kind = Kind::Rename;
    std::string path;     // Quelle bzw. zu schreibende Datei bzw. Datei, deren Modus sich aendert
    std::string to;       // nur Rename
    std::string content;  // nur WriteFile: neuer Gesamtinhalt
    // Nur Chmod: neuer Modus (z. B. 0777) und der Modus beim Planen. Aendert sich der Modus bis zur Bestaetigung (jemand hat die Rechte inzwischen gesetzt),
    // lehnt apply_plan ab; der alte Modus kommt ins Journal, Rueckgaengig stellt ihn wieder her.
    std::uint32_t mode = 0, base_mode = 0;
    std::string note_de, note_en;
    // Nur WriteFile: Zustand der Datei, auf dem der Plan beruht. Ist check_base gesetzt, lehnt apply_plan ab, wenn sich die
    // Datei seit der Vorschau geaendert hat (ShadowMount+, FTP oder der Nutzer): sonst stuende im Diff etwas anderes als
    // tatsaechlich geschrieben wird.
    bool check_base = false;
    bool base_existed = false;
    std::string base_sha;  // SHA-256 des Inhalts beim Planen (leer, wenn die Datei fehlte)
    // Nur Rename einer DATEI (Image, ELF): Groesse beim Planen. Aendert sie sich bis zur Bestaetigung (eine Uebertragung lief noch), lehnt apply_plan
    // ab, statt eine inzwischen vollstaendige Datei beiseitezulegen.
    bool check_size = false;
    std::uint64_t base_size = 0;
};

struct FixPlan {
    std::string fix_id, rule_id;
    std::vector<Change> changes;
    std::vector<std::string> warnings;  // z. B. uebersprungene Ziele
    std::string hint_de, hint_en;       // Anleitung (bei reinen Hinweis-Fixes)
    bool empty() const { return changes.empty(); }
};

struct FixOptions {
    std::string keep;  // move_duplicate_titleid: Pfad der Quelle, die bleiben soll
};

// Erzeugt den Plan, ohne etwas zu veraendern. Unbekannte Fixes ergeben einen leeren Plan mit Warnung.
FixPlan plan_fix(const Finding& finding, const Facts& facts, const IFileSystem& fs, const FixOptions& opt = {});

// ---- Sicherungs-Vorschau -------------------------------------------------
// Was apply_plan fuer eine Aenderung sichert (ohne etwas zu schreiben); die UI zeigt es vor dem Bestaetigen.
//   Copy    bestehende Datei wird ueberschrieben: Kopie unter /data/ps5medic/backups/<Zeit>/ (bytes = Groesse der Kopie)
//   Created Datei gibt es noch nicht: Rueckgaengig legt die neue Datei beiseite (keine Kopie)
//   Moved   Umbenennen/Verschieben: keine Kopie, Rueckgaengig verschiebt zurueck
//   Chmod   nur die Rechte: der alte Modus steht im Journal
struct BackupInfo {
    enum class Kind { Copy, Created, Moved, Chmod };
    Kind kind = Kind::Moved;
    std::uint64_t bytes = 0;
};
// existed/size: Zustand der Zieldatei beim Planen (nur fuer WriteFile; die UI kennt kein Dateisystem, sie liest den alten Inhalt ueber den Dienst).
BackupInfo backup_info(const Change& c, bool existed, std::uint64_t size);

struct BackupSummary {
    int copies = 0, created = 0, moves = 0, chmods = 0;
    std::uint64_t bytes = 0;  // Summe der Kopien
};
BackupSummary backup_summary(const std::vector<BackupInfo>& infos);

// ---- Whitelist ----------------------------------------------------------

class PathPolicy {
public:
    // extra_roots: Scanpfade aus den Fakten (smp.scan_roots). Angenommen werden nur Ordner unterhalb von /data/ sowie
    // /mnt/usb<N> und /mnt/ext<N>; zu breite (z. B. "/data", "/") und alle anderen (z. B. /user/app, /system_data,
    // /mnt/sandbox) werden ignoriert, auch wenn ein Scanpfad in der ShadowMount+-Config dorthin zeigt.
    explicit PathPolicy(std::vector<std::string> extra_roots = {});
    // Erlaubt sind Pfade strikt unterhalb der Whitelist-Ordner. /system, /system_ex, /dev sind immer gesperrt.
    bool allowed(const std::string& path, std::string* why = nullptr) const;
    // Entfernt doppelte/abschliessende Slashes; leer, wenn relativ oder ".." enthalten ist.
    static std::string normalize(const std::string& path);
    // Die angenommenen zusaetzlichen Wurzeln (ohne die festen). Das Journal merkt sie sich je Fix, damit "rueckgaengig"
    // auch dann geht, wenn der Scanpfad inzwischen aus der Config verschwunden ist.
    const std::vector<std::string>& extra_roots() const { return extra_; }

private:
    std::vector<std::string> roots_;
    std::vector<std::string> extra_;
};

PathPolicy policy_from_facts(const Facts& facts);

// Groesse einer Datei laut Eintrag im Elternordner; false bei Ordnern und fehlenden Eintraegen.
bool file_entry_size(const IFileSystem& fs, const std::string& path, std::uint64_t& size);

// ---- Anwenden / Rueckgaengig --------------------------------------------

struct ApplyOptions {
    std::string timestamp;   // z. B. "20261108T120000Z" (vom Aufrufer, damit testbar)
    bool confirmed = false;  // Nutzer hat den Plan gesehen und bestaetigt -- sonst wird nichts getan
};

struct ApplyResult {
    bool ok = false;
    std::string txn;    // Transaktions-ID (= Backup-Ordnername)
    std::string error;  // leer bei Erfolg
};

ApplyResult apply_plan(const FixPlan& plan, Platform& p, const PathPolicy& policy, const ApplyOptions& opt);

struct UndoResult {
    bool ok = false;
    std::string error;
};
UndoResult undo_txn(Platform& p, const PathPolicy& policy, const std::string& txn, const std::string& timestamp);

struct TxnInfo {
    std::string txn, ts, fix, rule;
    // applied    = abgeschlossen, rueckgaengig machbar
    // undone     = zurueckgenommen
    // aborted    = Fehler beim Anwenden, alles sauber zurueckgenommen
    // incomplete = abgebrochen (Stromausfall, Absturz) oder Rollback unvollstaendig: der Zustand ist unklar, "undo_txn" stellt
    //              den Ausgangszustand wieder her (auch wiederholt, bis es klappt)
    std::string state;
    int ops = 0;
};
std::vector<TxnInfo> history(const Platform& p);

constexpr const char* kJournalPath = "/data/ps5medic/journal.jsonl";
constexpr const char* kBackupRoot = "/data/ps5medic/backups";

}  // namespace medic
