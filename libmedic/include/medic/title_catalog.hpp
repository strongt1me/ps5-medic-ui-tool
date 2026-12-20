// SPDX-License-Identifier: GPL-3.0-or-later
// Titelnamen aus einer mitgelieferten Liste (knowledge/titles.bin, erzeugt von tools/gen_titles.py aus andshrew/PlayStation-Titles, MIT).
// Damit bekommen Reste ohne Kachel (Zusatzinhalte ohne Spiel, Lizenzen, Update-Reste, Geisterkacheln) einen Namen, auch wenn die Konsole
// keine Metadaten mehr dazu hat. Nur Nachschlagen, nie Netz. Ohne geladene Liste liefert find() nichts, und alles bleibt wie vorher.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace medic {

class TitleCatalog {
public:
    // Gepacktes Format: "MTL1", Laenge des Textes (4 Byte, little endian), zlib-Daten. false bei kaputten Daten.
    bool load_packed(const std::string& bytes);
    // Text: je Zeile "<Kennung>\t<Name>", sortiert; Zeilen mit "#" sind Kommentare.
    bool load_text(std::string text);
    // Name zur Kennung (z. B. "PPSA01234"), leer wenn unbekannt.
    std::string find(const std::string& id) const;
    std::size_t size() const { return rows_.size(); }

private:
    std::string text_;
    std::vector<std::uint32_t> rows_;  // Zeilenanfaenge, sortiert nach Kennung
};

// Prozessweite Liste: einmal beim Start setzen (Dienst, medic-cli). nullptr = keine Liste.
void set_title_catalog(std::shared_ptr<const TitleCatalog> catalog);
std::shared_ptr<const TitleCatalog> title_catalog();
// Liest die gepackte Datei vom Dateisystem des Rechners bzw. der Konsole und setzt sie; false, wenn sie fehlt oder kaputt ist.
bool load_title_catalog_file(const std::string& path);

}  // namespace medic
