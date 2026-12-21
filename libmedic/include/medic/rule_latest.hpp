// SPDX-License-Identifier: GPL-3.0-or-later
// Hinweis auf neue Regeln (Entscheidung von Marc, 21. Dez. 2026): Beim Start holt die App einmal zwei winzige Dateien von der Update-Adresse,
// `latest.json` und `latest.json.sig`, und vergleicht die darin genannte db_version mit den laufenden Regeln. Ist sie neuer, zeigt die Startseite
// "Neue Regeln verfuegbar". Das ist der Grund fuer den Abruf und sein einziger Zweck: es wird nichts installiert und nichts in den Update-Ordner
// geschrieben (das bleibt dem Regel-Download auf ausdruecklichen Befehl, rule_download.hpp).
//
// Grenzen wie beim Regel-Download: nur GET, nur die Update-Adresse (effective_update_url), keine Weiterleitungen, nichts wird gesendet ausser der
// Anfrage mit Host und "PS5-Medic"; je Datei hoechstens 3 s und 2 KiB bzw. 4 KiB; nur mit eingeschaltetem Regel-Download und eingeschaltetem
// "Auf neue Regeln hinweisen"; jeder Fehler bleibt still (kein Hinweis, keine Meldung).
//
// Format von latest.json (eine Zeile JSON): {"schema":1,"rules":"2026.11.83","error_codes":"2026.11.18"}
// Signiert wird sie mit demselben Schluessel wie die Regeln (`medic-sign latest`, Format der .sig wie in signature.hpp). Ohne gueltige Signatur gilt
// sie als nicht vorhanden: ein Server kann den Hinweis hoechstens unterdruecken oder eine alte, echte Fassung zeigen.
#pragma once
#include "medic/http.hpp"
#include "medic/signature.hpp"

#include <string>
#include <vector>

namespace medic {

constexpr std::size_t kMaxLatestBytes = 2048;
constexpr int kLatestTimeoutMs = 3000;  // je Abruf

struct RuleLatest {
    bool ok = false;           // gueltig signiert und lesbar
    std::string rules;         // db_version der neuesten Regeln laut latest.json
    std::string error_codes;   // db_version der neuesten Fehlercodes (leer: nicht genannt)
    std::string error;         // sonst: no_url | net_<fehler> | http_status | sig_invalid | sig_malformed | sig_unknown_key | bad_format
};

// Holt und prueft latest.json von `base_url` (mit oder ohne Schraegstrich am Ende). Wirft nie; schreibt nichts.
RuleLatest fetch_rule_latest(IHttpClient& http, const std::string& base_url, const std::vector<TrustedKey>& keys, int timeout_ms = kLatestTimeoutMs);

// Ist `offered` eine echte, neuere Version als `current`? (leer oder unlesbar: nein)
bool rule_version_newer(const std::string& offered, const std::string& current);

// Der Inhalt von latest.json fuer das Signierwerkzeug und die Tests.
std::string make_latest_json(const std::string& rules_version, const std::string& codes_version);

}  // namespace medic
