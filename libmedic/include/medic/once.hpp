// SPDX-License-Identifier: GPL-3.0-or-later
// Einmal-Hinweise (Marc, 30. Nov. 2026): Regeln mit "once": true melden Ereignisse aus der Vergangenheit (Neustart ohne Herunterfahren, Fehlerverlauf,
// Abstuerze, Meldungen in Logs). Solche Befunde zeigt Medic in der Befundliste nur einmal; beim naechsten Check-up nur noch, was seitdem neu
// dazugekommen ist, und auch das nur einmal. Ein Ereignis ist ein Beleg-Eintrag (Zeitpunkt, "Code - Titel - 3x, Zeitpunkt", "Titel: Status
// (Zeitpunkt)", Logzeile mit Uhrzeit). Gemerkt wird in /data/ps5medic/seen.json (eigene Datei der App), und zwar erst, wenn der Check-up angezeigt
// wurde (IMedicService::commit_events): bricht die Anzeige vorher ab, erscheinen die Hinweise beim naechsten Mal. Gespeicherte Check-ups behalten
// die Befunde, wie sie gezeigt wurden; Bericht und Support-Paket enthalten immer alle Ereignisse.
#pragma once
#include "medic/platform.hpp"
#include "medic/rules.hpp"

#include <map>
#include <string>
#include <vector>

namespace medic {

constexpr const char* kSeenPath = "/data/ps5medic/seen.json";
constexpr std::size_t kSeenPerRule = 300;  // je Gruppe die juengsten Eintraege (aeltere fallen aus der Liste; die Belege sind auf 20 begrenzt)

using SeenMap = std::map<std::string, std::vector<std::string>>;  // Gruppe -> schon gezeigte Beleg-Eintraege (wie gezeigt, mit Zaehler)

// Gruppe eines Befunds in der Merkliste: sein Belegpfad. Regeln mit demselben Beleg (sys.unclean_boot und sys.unclean_boot_history lesen beide
// boot.unclean[].ts) teilen sich so eine Liste und zeigen dasselbe Ereignis nicht zweimal. Ohne Belegpfad die Regel-ID.
std::string once_group(const Finding& f);

// Schluessel eines Beleg-Eintrags: ohne Zaehler (" - 42x,"). Der Fehlerverlauf der Konsole verwirft alte Eintraege, dann sinkt die Zahl, ohne dass
// etwas passiert ist (an der .52 am 30. Nov. 2026: 43x, dann 42x); neu ist ein Ereignis mit einem neuen Zeitpunkt.
std::string once_key(const std::string& item);

// Zaehler eines Eintrags ("... - 42x, ..." -> 42); -1, wenn er keinen traegt. Steigt der Zaehler bei gleichem Schluessel ueber den hoechsten
// gemerkten, ist auch das ein neues Ereignis (ein weiteres Auftreten, das eine zurueckgestellte Uhr vor das juengste einordnet).
long once_count(const std::string& item);

// Liest die Datei; ohne Datei oder bei kaputtem Inhalt leer (dann erscheint jedes Ereignis noch einmal).
SeenMap load_seen(const IFileSystem& fs);

// Schreibt die Liste (ohne fs_rw: false).
bool save_seen(Platform& p, const SeenMap& seen);

// Laesst bei Einmal-Befunden nur die noch nicht gezeigten Beleg-Eintraege stehen; ein Befund ohne neuen Eintrag faellt weg.
// Die gezeigten Eintraege kommen in `seen`. Rueckgabe: true, wenn sich `seen` geaendert hat.
bool apply_once(std::vector<Finding>& findings, SeenMap& seen);

}  // namespace medic
