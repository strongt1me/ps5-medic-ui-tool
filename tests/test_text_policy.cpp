// SPDX-License-Identifier: GPL-3.0-or-later
// Textregel: PS5 Medic nennt nie ein Update der Systemsoftware/Firmware (Entscheidung von Marc, 10. Nov. 2026).
// Geprueft werden die Erkennung selbst, die Lader (auch fuer signierte Updates) und alle Texte, die die App ausliefert.
#include "check.hpp"
#include "medic/error_codes.hpp"
#include "medic/rules.hpp"
#include "medic/text_policy.hpp"

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>

using nlohmann::json;

namespace {

std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool throws_policy(const json& j) {
    try {
        medic::require_no_system_update_advice(j, "test");
        return false;
    } catch (const std::runtime_error&) {
        return true;
    }
}

// Alle Strings eines JSON-Baums (ohne '_'-Felder) auf die Textregel pruefen; liefert die Stellen mit Treffern.
std::string offending(const json& j, const std::string& path = "") {
    if (j.is_string()) {
        const std::string hit = medic::find_system_update_advice(j.get<std::string>());
        return hit.empty() ? std::string() : path + ": " + hit + "\n";
    }
    std::string out;
    if (j.is_array())
        for (std::size_t i = 0; i < j.size(); ++i) out += offending(j[i], path + "[" + std::to_string(i) + "]");
    else if (j.is_object())
        for (auto it = j.begin(); it != j.end(); ++it)
            if (it.key().empty() || it.key()[0] != '_') out += offending(it.value(), path + "." + it.key());
    return out;
}

}  // namespace

void text_policy_tests() {
    using medic::find_system_update_advice;

    // Verboten: jede Form von "Systemsoftware/Firmware aktualisieren"
    for (const char* s : {"Die Systemsoftware auf die neueste Version aktualisieren.", "Ein Systemupdate ist hier nicht der Weg.", "Install a system update.",
                          "Update the system software to the latest version.", "Die Firmware des Routers aktualisieren.", "Firmware-Update einspielen",
                          "Auf eine neuere Firmware updaten: firmware upgrade", "Die neueste Systemsoftware installieren", "System-Update im Safe Mode",
                          "Sony empfiehlt Updates für Systemsoftware und App.", "Führe die Systemaktualisierung durch.", "Die Firmware auf 12.02 aktualisieren.",
                          "https://x.de - Bitte das Systemupdate installieren.",
                          "Neue Firmware installieren.", "Eine neuere Firmware einspielen.", "Install a newer firmware.", "Flash the latest FW.",
                          "Die aktuelle Systemsoftware installieren.", "Update your PS5.", "Auf FW 12.00 aktualisieren.", "Die Konsole aktualisieren.",
                          "Eine neuere Firmware-Version installieren.", "Eine neuere Firmware-Version einspielen.", "Install the latest PS5 firmware.", "Install PS5 firmware 12.02.",
                          "Install the official firmware from Sony.", "Update FW.", "FW aktualisieren.", "Die FW auf 12.00 aktualisieren.", "Update to the latest FW.",
                          "Updaten auf FW 13.00.", "Mettez à jour votre console.", "Aggiorna la tua PS5.", "Actualiza la consola.", "Installez le micrologiciel.",
                          "Installa il firmware.", "Instala el firmware.", "Mettez à jour le micrologiciel.", "Mets à jour le firmware.", "METTEZ À JOUR LE MICROLOGICIEL."})
        CHECK(!find_system_update_advice(s).empty(), std::string("Textregel erkennt: ") + s);

    // Unsichtbare Zeichen mitten im Wort (Wortverbinder U+2060, Links-rechts-Marke U+200E, Richtungssteuerung U+202C, mongolischer Vokaltrenner U+180E)
    for (const char* s : {"Install a newer firm\xE2\x81\xA0" "ware.", "Update the system soft\xE2\x80\x8E" "ware to the latest version.", "Firmware-Update ein\xE2\x80\xAC" "spielen", "Update FW\xE1\xA0\x8E" "."})
        CHECK(!find_system_update_advice(s).empty(), "Textregel erkennt Text mit unsichtbaren Zeichen");

    // Dieselbe Regel in Franzoesisch, Italienisch und Spanisch
    for (const char* s : {"Mettre à jour le micrologiciel de la console.", "Faire une mise à jour du firmware.", "Actualiser le logiciel système.",
                          "Aggiorna il firmware della console.", "Un aggiornamento del software di sistema risolve il problema.", "Il firmware va aggiornato.",
                          "Actualiza el firmware de la consola.", "Una actualización del software del sistema lo arregla.", "El firmware se debe actualizar.",
                          "Installa l'ultimo aggiornamento di sistema.", "Instala la última actualización del sistema.", "Faites la mise à jour du système."})
        CHECK(!find_system_update_advice(s).empty(), std::string("Textregel erkennt (fr/it/es): ") + s);
    for (const char* s : {"Mettre à jour le jeu.", "Firmware requis : 13.60", "Aggiornare ShadowMount+.", "Firmware richiesto: 13.60", "Actualizar ShadowMount+.", "Firmware requerido: 13.60"})
        CHECK(find_system_update_advice(s).empty(), std::string("Textregel erlaubt (fr/it/es): ") + s + " -> " + find_system_update_advice(s));

    // Erlaubt: andere Updates, der Menuepfad zum Zuruecksetzen, Firmware als reine Angabe
    for (const char* s : {"Das Spiel aktualisieren.", "ShadowMount+ aktualisieren.", "ps5-theme auf Version 1.53 oder neuer aktualisieren.",
                          "Hilft nichts davon, die Konsole zurücksetzen („Settings > System > System Software > Reset Options > Reset Your Console“). Danach das Spiel neu installieren.",
                          "Das Spiel ist für eine höhere Firmware-Version gebaut als die der Konsole. Es braucht einen Backport.", "Firmware: 12.00",
                          "Die installierte Firmware ist 12.00.", "Auf der Konsole ist Firmware 12.00 installiert.", "Installiere BackPork, damit das Spiel auf der Firmware läuft.",
                          "Backport installieren, wenn das Spiel eine höhere Firmware braucht.", "The game needs a higher firmware; install BackPork.",
                          "Check the firmware version, then install ps5-theme 1.53.", "Update the PS5 Medic rules.", "Aktualisiere die PS5 Medic Regeln.",
                          "Update the PlayStation Network settings.", "PS5 Update-Server nicht erreichbar", "PS5 updates are blocked by DNS", "Update the console's DNS settings.",
                          "Update kstuff on FW 12.00", "kstuff-lite aktualisieren (FW 4.03)", "Der Payload ist für FW 12.00 gebaut; installiere ihn trotzdem.",
                          "Install the firmware backport plugin (BackPork).", "Install a Firmware Backport so the game starts.", "Installiere ein Firmware-Backport, damit das Spiel startet.",
                          "Install firmware-independent payloads only.", "Spielstände sichern und danach die Konsole aktualisieren wir nicht.",
                          "Fakelib-Updates ausschalten", "Spiel neu installieren.", "ShadowMount+ installieren.", "Install ps5-theme 1.53.", "Update ps5-theme to version 1.53 or newer.", "Das Dateisystem aktualisieren wir nicht.", "Mise à jour du système de fichiers du disque."})
        CHECK(find_system_update_advice(s).empty(), std::string("Textregel erlaubt: ") + s + " -> " + find_system_update_advice(s));

    // Baumpruefung: '_'-Felder (Kommentare) und https-Adressen sind ausgenommen
    CHECK(throws_policy(json::parse(R"({"a":{"b":["ok","Systemsoftware aktualisieren"]}})")), "Baum: Treffer in verschachteltem Array");
    CHECK(!throws_policy(json::parse(R"({"_note":"Systemupdate","a":"https://example.org/system-update"})")), "Baum: _-Felder und Adressen ausgenommen");

    // Lader: eine Datei mit so einem Text wird abgelehnt (gilt damit auch fuer heruntergeladene, signierte Dateien)
    const std::string bad_rules = R"({"schema_version":1,"db_version":"t","rules":[{"id":"t.rule","severity":"info","when":{"fact":"x","eq":"1"},)"
                                  R"("text":{"de":"Bitte die Systemsoftware aktualisieren.","en":"e"},"source":"https://example.org","verified":"doc"}]})";
    bool rejected = false;
    try {
        medic::load_rules_from_string(bad_rules);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    CHECK(rejected, "rules.json mit Systemupdate-Hinweis wird abgelehnt");
    const std::string bad_codes = R"({"schema_version":1,"db_version":"t","codes":[{"id":"CE-100028-1","title":{"de":"T","en":"T"},)"
                                  R"("text":{"de":"Erklaerung.","en":"Explanation."},"steps":{"de":["Update the system software."],"en":["Update the system software."]},)"
                                  R"("source":"https://www.playstation.com/x","checked":"2026-11-09","level":"doc"}]})";
    rejected = false;
    try {
        medic::load_error_codes_from_string(bad_codes);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    CHECK(rejected, "error_codes.json mit Systemupdate-Hinweis wird abgelehnt");

    // Was die App ausliefert: Wissensdateien und UI-Texte duerfen nichts nennen
    const std::string root = MEDIC_SOURCE_DIR;
    for (const char* f : {"/knowledge/rules.json", "/knowledge/error_codes.json", "/ui/i18n/de.json", "/ui/i18n/en.json", "/ui/i18n/fr.json", "/ui/i18n/it.json", "/ui/i18n/es.json",
                          "/knowledge/l10n/fr.json", "/knowledge/l10n/it.json", "/knowledge/l10n/es.json", "/knowledge/l10n/fr.errors.json", "/knowledge/l10n/it.errors.json",
                          "/knowledge/l10n/es.errors.json"}) {
        const json j = json::parse(slurp(root + f), nullptr, false);
        CHECK(!j.is_discarded(), std::string("lesbar: ") + f);
        if (j.is_discarded()) continue;
        const std::string bad = offending(j);
        CHECK(bad.empty(), std::string("kein Systemupdate-Hinweis in ") + f + ":\n" + bad);
    }
}
