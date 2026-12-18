// SPDX-License-Identifier: GPL-3.0-or-later
// JSON-Ausgabe, die an ungueltigem UTF-8 nicht abbricht (Dateinamen und Logzeilen der Konsole sind nicht immer gueltiges UTF-8):
// die Standard-Ausgabe von nlohmann wirft dort type_error 316, und ein Fehler beim Speichern oder Exportieren kippt den ganzen Lauf.
#pragma once
#include "medic/platform.hpp"

#include <nlohmann/json.hpp>
#include <string>

namespace medic {

inline std::string dump_safe(const nlohmann::json& j, int indent = -1) {
    return j.dump(indent, ' ', false, nlohmann::json::error_handler_t::replace);
}

// Laesst sich eine vorhandene JSON-Datei nicht lesen oder zerlegen, wird sie vor dem Ueberschreiben beiseitegelegt (<pfad>.kaputt, nie loeschen;
// Pruefung 18. Dez. 2026): sonst ersetzte das naechste Speichern etwa die ausgeblendeten Befunde still durch eine leere Liste.
// false, wenn das Beiseitelegen scheitert (dann nicht speichern).
inline bool keep_unreadable_json(const IFileSystem& fs, IFileSystemRW& rw, const std::string& path) {
    if (!fs.exists(path)) return true;
    std::string text;
    if (fs.read_file(path, text) && text.size() <= (4u << 20) && nlohmann::json::parse(text, nullptr, false).is_object()) return true;
    for (int n = 1; n <= 20; ++n) {
        const std::string aside = path + ".kaputt" + (n == 1 ? std::string() : "." + std::to_string(n));
        if (!fs.exists(aside)) return rw.rename(path, aside);
    }
    return false;
}

}  // namespace medic
