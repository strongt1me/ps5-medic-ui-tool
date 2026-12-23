// SPDX-License-Identifier: GPL-3.0-or-later
// Tests der UI: Canvas, Schrift/Umbruch, Texte, PNG, Bildschirmablauf (mit Fake-Dienst) und eine Ende-zu-Ende-Reparatur
// ueber LocalService gegen eine Fixture-Kopie.
#include "check.hpp"
#include "medic/collectors.hpp"
#include "medic/error_codes.hpp"
#include "medic/history.hpp"
#include "medic/once.hpp"
#include "medic_ui/app.hpp"
#include "medic_ui/font.hpp"
#include "medic_ui/icons.hpp"
#include "medic/http.hpp"
#include "medic/sha256.hpp"
#include "medic/signature.hpp"
#include "medic_ui/pad_nav.hpp"
#include "medic_ui/png.hpp"
#include "medic_ui/shot_hook.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;
using namespace medic;
using namespace medic::ui;
using json = nlohmann::json;

namespace {

struct FakeService : IMedicService {
    CheckResult result;
    FixPlan plan;
    ApplyResult apply_result{true, "T1", ""};
    std::vector<TxnInfo> hist;
    std::vector<IgnoreEntry> ign;  // Ausblendungen im Speicher
    int commits = 0, rechecks = 0;
    std::vector<std::string> dismissed;
    bool dismiss_event(const std::string& rule_id) override {
        dismissed.push_back(rule_id);
        return true;
    }
    void commit_events() override { ++commits; }
    CheckResult run_recheck() override {
        ++rechecks;
        return run_check();
    }
    UndoResult undo_result{true, ""};
    int checks = 0, plans = 0, applies = 0, undos = 0, reports = 0;
    int selftest_begins = 0, selftest_runs = 0, selftest_ends = 0;
    bool begin_ok = true, end_ok = true;
    std::vector<TestResult> recorded;
    void selftest_record(const TestResult& r) override { recorded.push_back(r); }
    bool last_cancelled = false;
    std::vector<TestResult> last_results;
    bool selftest_begin(const std::vector<std::string>&) override {
        ++selftest_begins;
        return begin_ok;
    }
    TestResult selftest_run(const std::string& id) override {
        ++selftest_runs;
        TestResult r;
        r.id = id;
        r.status = TestStatus::Passed;
        return r;
    }
    bool selftest_end(const std::vector<TestResult>& r, bool cancelled) override {
        ++selftest_ends;
        last_results = r;
        last_cancelled = cancelled;
        return end_ok;
    }
    std::string last_undo;
    ReportResult report_result{true, "/data/ps5medic/reports/report_T.md", "", "PS5 Medic 0.4.0 test\n3 Befund(e):\n[KRITISCH] a.crit\n [HINWEIS] c.info\n", false};
    ReportLang last_report_lang = ReportLang::De;

    RuleUpdateOffer offer;
    RuleUpdateResult install_result{true, "", "2026.12.01", "/data/ps5medic/knowledge/backups/rules_T.json"};
    RuleUpdateResult rollback_result{true, "", "2026.11.08", "/data/ps5medic/knowledge/backups/rules_rolledback_T.json"};
    int update_checks = 0, installs = 0, rollbacks = 0;
    std::string url;                     // Download-Adresse aus der Konfiguration
    RuleDownloadResult download_result = [] { RuleDownloadResult r; r.ok = true; return r; }();
    int downloads = 0;
    medic::AppSettings cfg;                 // Einstellungen, die der Fake liefert
    medic::BackupUsage backups;
    std::map<std::string, std::string> saved;  // gespeicherte Schluessel (set_setting)
    bool save_ok = true;
    medic::AppSettings settings() override { return cfg; }
    bool set_setting(const std::string& k, const std::string& v) override {
        if (!save_ok) return false;
        saved[k] = v;
        return true;
    }
    medic::BackupUsage backup_usage() override { return backups; }
    ErrorCodeSet errors;  // Fehlercode-Nachschlagewerk (leer: keine Datei geladen)
    int error_loads = 0;
    // Update der Fehlercode-Datei, Vermerk fuer den Bericht
    RuleUpdateOffer codes_offer;
    RuleUpdateResult codes_install_result{true, "", "2026.12.10", ""};
    RuleUpdateResult codes_rollback_result{true, "", "2026.11.10", ""};
    int codes_checks = 0, codes_installs = 0, codes_rollbacks = 0;
    ErrorCodeSet errors_after_codes_install;  // gilt nach einer erfolgreichen Installation (leer: bleibt)
    std::string reported;
    int reported_calls = 0;
    RuleUpdateOffer check_codes_update() override {
        ++codes_checks;
        return codes_offer;
    }
    RuleUpdateResult install_codes_update() override {
        ++codes_installs;
        if (codes_install_result.ok && !errors_after_codes_install.codes.empty()) errors = errors_after_codes_install;
        return codes_install_result;
    }
    RuleUpdateResult rollback_codes_update() override {
        ++codes_rollbacks;
        return codes_rollback_result;
    }
    void set_reported_error(const std::string& id) override {
        reported = id;
        ++reported_calls;
    }
    const ErrorCodeSet& error_codes() override {
        ++error_loads;
        return errors;
    }
    std::string rule_update_url() override { return url; }
    RuleDownloadResult download_rule_update() override {
        ++downloads;
        return download_result;
    }
    RuleUpdateOffer check_rule_update() override {
        ++update_checks;
        return offer;
    }
    RuleUpdateResult install_rule_update() override {
        ++installs;
        return install_result;
    }
    RuleUpdateResult rollback_rule_update() override {
        ++rollbacks;
        return rollback_result;
    }

    ReportResult make_report(ReportLang lang) override {
        ++reports;
        last_report_lang = lang;
        return report_result;
    }

    CheckResult run_check() override {
        ++checks;
        if (progress_cb)
            for (double v : progress_steps) progress_cb(v);
        return result;
    }
    void set_progress(std::function<void(double)> cb) override { progress_cb = std::move(cb); }
    std::vector<medic::GameInfo> games() override { return game_list; }
    std::vector<medic::GameInfo> game_list;
    std::function<void(double)> progress_cb;
    std::vector<double> progress_steps;
    FixPlan plan_fix(const Finding&) override {
        ++plans;
        return plan;
    }
    ApplyResult apply_fix(const FixPlan&) override {
        ++applies;
        return apply_result;
    }
    std::string read_text(const std::string&) override { return "a=1\nb=2\n"; }
    std::vector<TxnInfo> history() override { return hist; }
    std::vector<IgnoreEntry> ignored() override { return ign; }
    bool set_hidden(const std::string& rule_id, Severity sev, bool hide) override {
        if (hide && !can_hide(sev)) return false;
        ign = ::medic::set_hidden(ign, rule_id, sev, "20261116T120000Z", hide);
        return true;
    }
    UndoResult undo(const std::string& t) override {
        ++undos;
        last_undo = t;
        return undo_result;
    }
};

Finding mk_finding(const std::string& id, Severity s, bool fix) {
    Finding f;
    f.rule_id = id;
    f.severity = s;
    f.text_de = "Deutscher Text für " + id + " mit Umlauten äöüß und einem sehr langen Satz, der mehrere Zeilen füllen soll, damit der Umbruch greift.";
    f.text_en = "English text for " + id + " with a very long sentence that should fill several lines so that wrapping applies.";
    f.evidence = {"/data/a", "/mnt/usb0/homebrew/Ein Ordner/Spiel (5).ffpfsc"};
    if (fix) f.fix = "smp_set_key";
    f.source = "https://example.org/issue/1";
    f.verified = "doc";
    return f;
}

FixPlan mk_plan() {
    FixPlan p;
    p.fix_id = "smp_set_key";
    p.rule_id = "x";
    Change c;
    c.kind = Change::Kind::WriteFile;
    c.path = "/data/shadowmount/config.ini";
    c.content = "a=1\nb=3\nc=4\n";
    c.note_de = "Setzt b auf 3.";
    c.note_en = "Sets b to 3.";
    p.changes.push_back(c);
    return p;
}

std::vector<TxnInfo> mk_history() {
    TxnInfo a;
    a.txn = "20261108T100000Z-1";
    a.ts = "20261108T100000Z";
    a.fix = "smp_set_key";
    a.rule = "smp.debug_off";
    a.state = "applied";
    a.ops = 1;
    TxnInfo b = a;
    b.txn = "20261107T090000Z-1";
    b.ts = "20261107T090000Z";
    b.state = "undone";
    return {b, a};  // chronologisch; die UI zeigt neueste zuerst
}

void press(App& a, std::initializer_list<Button> bs) {
    for (auto b : bs) a.handle(b);
}

// Absolute Wege vom Startbild (unabhaengig von der bisherigen Auswahl): L1 bis ganz oben, R1 bis zur Kachel, Kreuz.
// Kacheln: 1 Spiele, 2 Verlauf, 3 Controller-Test, 4 Mehr. Mehr: 0 Reparaturen, 1 Selbsttest, 2 Regeln, 3 Backups/Rueckgaengig, 4 Bericht, 5 Fehlercodes, 6 Einstellungen.
void start_open(App& a, int tile) {
    press(a, {Button::L1, Button::L1, Button::L1, Button::L1});
    for (int i = 0; i < tile; ++i) a.handle(Button::R1);
    a.handle(Button::Cross);
}
void more_open(App& a, int item) {
    start_open(a, 4);
    for (int i = 0; i < item; ++i) a.handle(Button::Down);
    a.handle(Button::Cross);
}

// Prueft den Bildschirm "Pruefe..." sichtbar, fuehrt dann den Check aus.
void run_check_via_ui(App& a, Canvas& cv) {
    a.handle(a.screen() == App::Screen::Start ? Button::Square : Button::Cross);  // Start: Quadrat prueft jederzeit (Kreuz oeffnet bei Befunden die Liste)
    CHECK(a.screen() == App::Screen::Running, "Start: der Check-up startet");
    a.update();
    CHECK(a.screen() == App::Screen::Running, "Check laeuft erst, nachdem 'Pruefe...' gezeichnet wurde");
    a.render(cv);
    a.update();
}

int distinct_colors(const Canvas& c) {
    std::set<Color> s;
    for (int y = 0; y < c.height(); y += 3)
        for (int x = 0; x < c.width(); x += 3) s.insert(c.at(x, y));
    return static_cast<int>(s.size());
}

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string no_cr_trim(std::string s) {
    s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
    return s;
}

std::set<std::string> tree(const fs::path& root) {
    std::set<std::string> t;
    for (auto& e : fs::recursive_directory_iterator(root)) {
        std::string rel = fs::relative(e.path(), root).generic_string();
        if (rel.rfind("fs/data/ps5medic", 0) == 0) continue;
        t.insert(rel);
    }
    return t;
}

struct TempCopy {
    fs::path dir;
    explicit TempCopy(const std::string& fixture) {
        static int n = 0;
        dir = fs::temp_directory_path() / ("medic-ui-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(++n));
        fs::remove_all(dir);
        fs::copy(fs::path(MEDIC_SOURCE_DIR) / "tests" / "fixtures" / fixture, dir, fs::copy_options::recursive);
    }
    ~TempCopy() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

void test_system_language() {
    CHECK(lang_from_system_id(4) == Lang::De, "Systemsprache 4 = Deutsch");
    CHECK(lang_from_system_id(1) == Lang::En && lang_from_system_id(18) == Lang::En, "Systemsprache 1/18 = Englisch");
    CHECK(lang_from_system_id(2) == Lang::Fr && lang_from_system_id(22) == Lang::Fr, "Systemsprache 2/22 = Franzoesisch");
    CHECK(lang_from_system_id(5) == Lang::It, "Systemsprache 5 = Italienisch");
    CHECK(lang_from_system_id(3) == Lang::Es && lang_from_system_id(20) == Lang::Es, "Systemsprache 3/20 = Spanisch");
    CHECK(lang_from_system_id(0) == Lang::En && lang_from_system_id(6) == Lang::En && lang_from_system_id(8) == Lang::En && lang_from_system_id(99) == Lang::En,
          "Systemsprache ohne Uebersetzung (Japanisch, Niederlaendisch, Russisch, unbekannt) = Englisch");
    CHECK(lang_from_system_id(-1) == Lang::En, "Systemsprache nicht lesbar = Englisch");
    FakeService svc;
    App a(svc, lang_from_system_id(5));
    CHECK(a.lang() == Lang::It, "App uebernimmt die uebergebene Systemsprache, wenn nichts gespeichert ist");
}

void canvas_tests() {
    Canvas c(40, 30);
    c.clear(rgb(10, 20, 30));
    CHECK(c.at(0, 0) == rgb(10, 20, 30), "Canvas: clear");
    c.fill_rect(-5, -5, 10, 10, rgb(255, 0, 0));  // teilweise ausserhalb
    CHECK(c.at(0, 0) == rgb(255, 0, 0) && c.at(5, 5) == rgb(10, 20, 30), "Canvas: fill_rect wird geclippt");
    CHECK(c.at(-1, 0) == 0 && c.at(0, 99) == 0, "Canvas: at ausserhalb liefert 0");
    c.put(100, 100, rgb(1, 2, 3));  // darf nicht abstuerzen
    const Color half = blend(rgb(0, 0, 0), 0x80FFFFFFu);
    CHECK(((half >> 16) & 0xFF) >= 127 && ((half >> 16) & 0xFF) <= 129, "blend: halbes Alpha mischt zur Haelfte");
    CHECK(blend(rgb(5, 5, 5), rgb(200, 200, 200)) == rgb(200, 200, 200), "blend: deckend ersetzt");
    c.fill_round_rect(2, 2, 30, 20, 8, rgb(0, 255, 0));
    CHECK(c.at(15, 12) == rgb(0, 255, 0), "Canvas: Rundrechteck fuellt die Mitte");
    CHECK(c.at(2, 2) != rgb(0, 255, 0), "Canvas: Rundrechteck rundet die Ecke");
    Canvas g(60, 60);
    g.clear(rgb(0, 0, 0));
    for (auto gl : {PadGlyph::Cross, PadGlyph::Circle, PadGlyph::Square, PadGlyph::Triangle, PadGlyph::UpDown, PadGlyph::LeftRight, PadGlyph::Shoulders}) {
        Canvas t(60, 60);
        t.clear(rgb(0, 0, 0));
        t.draw_pad_glyph(gl, 30, 30, 44, rgb(255, 255, 255));
        CHECK(distinct_colors(t) > 2, "Canvas: Pad-Symbol zeichnet Pixel");
    }
}

void font_tests() {
    const Font& f = Font::get(Font::Id::Body);
    CHECK(f.width("Hello") > 0 && f.width("Hello") == f.width("H") + f.width("ello"), "Font: Breite ist die Summe der Zeichen");
    CHECK(f.width("中") == f.width("?"), "Font: unbekanntes Zeichen erscheint als '?'");
    CHECK(f.line_height() > f.ascent() && f.ascent() > 10, "Font: Zeilenmasse plausibel");
    for (auto id : {Font::Id::Small, Font::Id::Body, Font::Id::Title}) {
        Canvas c(300, 100);
        c.clear(rgb(0, 0, 0));
        Font::get(id).draw(c, 4, 4, "Äöü ß – „x“ …", rgb(255, 255, 255));
        CHECK(distinct_colors(c) > 4, "Font: Umlaute und Sonderzeichen werden gezeichnet");
    }
    Canvas c(300, 60);
    c.clear(rgb(0, 0, 0));
    f.draw(c, 0, 0, "Hello World Hello World", rgb(255, 255, 255), 100);
    bool right_empty = true;
    for (int y = 0; y < 60; ++y)
        for (int x = 101; x < 300; ++x)
            if (c.at(x, y) != rgb(0, 0, 0)) right_empty = false;
    CHECK(right_empty, "Font: max_width schneidet rechts ab");

    std::size_t i = 0;
    CHECK(next_codepoint("\xC3\xA4", i) == 0xE4 && i == 2, "UTF-8: ae-Umlaut");
    i = 0;
    CHECK(next_codepoint("\xE2\x80\xA6", i) == 0x2026 && i == 3, "UTF-8: Auslassungspunkte");
    i = 0;
    CHECK(next_codepoint("\xE2\x80", i) == 0xFFFD, "UTF-8: abgeschnittene Folge ist ungueltig");
    i = 0;
    CHECK(next_codepoint("\x80", i) == 0xFFFD, "UTF-8: Folgebyte allein ist ungueltig");

    // Umbruch
    const std::string text = "Dieselbe TITLE_ID liegt in mehreren Quellen vor und ShadowMount+ erwartet pro Titel nur eine Quelle";
    auto lines = wrap_text(f, text, 400);
    CHECK(lines.size() > 1, "wrap: langer Text bricht um");
    bool fits = true;
    std::string joined;
    for (auto& l : lines) {
        if (f.width(l) > 400) fits = false;
        joined += (joined.empty() ? "" : " ") + l;
    }
    CHECK(fits, "wrap: keine Zeile ist breiter als erlaubt");
    CHECK(joined == text, "wrap: der Text bleibt vollstaendig erhalten");

    const std::string path = "/mnt/usb0/homebrew/EinSehrLangerOrdnerNameOhneLeerzeichen/UndNochEinUnterordnerMitLangemNamen/spiel.ffpfsc";
    auto pl = wrap_text(Font::get(Font::Id::Small), path, 220);
    std::string pj;
    bool pfits = true;
    for (auto& l : pl) {
        pj += l;
        if (Font::get(Font::Id::Small).width(l) > 220) pfits = false;
    }
    CHECK(pl.size() > 2 && pfits && pj == path, "wrap: Pfade ohne Leerzeichen werden zeichenweise getrennt");

    auto cut = wrap_text(f, text, 300, 2);
    CHECK(cut.size() == 2 && cut.back().find("…") != std::string::npos && f.width(cut.back()) <= 300, "wrap: max_lines kuerzt mit Auslassungspunkten");
    CHECK(wrap_text(f, "", 300).size() == 1, "wrap: leerer Text ergibt eine leere Zeile");
    CHECK(wrap_text(f, "a\n\nb", 300).size() == 3, "wrap: Zeilenenden und Leerzeilen bleiben");
    const std::string e = elide(f, "/mnt/usb0/homebrew/Rennspiel (5).ffpfsc", 150);
    CHECK(f.width(e) <= 150 && e.find("…") != std::string::npos, "elide: passt in die Breite");
    CHECK(elide(f, "kurz", 150) == "kurz", "elide: kurzer Text bleibt unveraendert");
}

void i18n_tests() {
    const auto& de = Strings::get(Lang::De);
    const auto& en = Strings::get(Lang::En);
    CHECK(de.keys() == en.keys(), "i18n: Deutsch und Englisch haben dieselben Schluessel");
    std::regex token("\\{[a-z_]+\\}");
    for (auto& k : de.keys()) {
        std::set<std::string> a, b;
        const std::string sd = de(k), se = en(k);
        for (std::sregex_iterator it(sd.begin(), sd.end(), token), end; it != end; ++it) a.insert(it->str());
        for (std::sregex_iterator it(se.begin(), se.end(), token), end; it != end; ++it) b.insert(it->str());
        CHECK(a == b, "i18n: gleiche Platzhalter in " + k);
        CHECK(!sd.empty() && !se.empty(), "i18n: kein leerer Text in " + k);
    }
    CHECK(de.fmt("findings.summary", {{"n", "7"}}).find("7") != std::string::npos, "i18n: Platzhalter werden ersetzt");
    CHECK(de("gibt.es.nicht") == "!gibt.es.nicht!" && !Strings::missing().empty(), "i18n: fehlender Schluessel ist sichtbar und wird vermerkt");
    Strings::missing().clear();

    const fs::path dir = fs::path(MEDIC_SOURCE_DIR) / "ui" / "i18n";
    CHECK(no_cr_trim(slurp(dir / "de.json")) == no_cr_trim(kDeJson), "i18n: eingebettetes Deutsch entspricht de.json (tools/embed_i18n.py ausfuehren)");
    CHECK(no_cr_trim(slurp(dir / "en.json")) == no_cr_trim(kEnJson), "i18n: eingebettetes Englisch entspricht en.json (tools/embed_i18n.py ausfuehren)");
    CHECK(no_cr_trim(slurp(dir / "fr.json")) == no_cr_trim(kFrJson), "i18n: eingebettetes Franzoesisch entspricht fr.json (tools/embed_i18n.py ausfuehren)");
    CHECK(no_cr_trim(slurp(dir / "it.json")) == no_cr_trim(kItJson), "i18n: eingebettetes Italienisch entspricht it.json (tools/embed_i18n.py ausfuehren)");
    CHECK(no_cr_trim(slurp(dir / "es.json")) == no_cr_trim(kEsJson), "i18n: eingebettetes Spanisch entspricht es.json (tools/embed_i18n.py ausfuehren)");

    // Die Wissenstexte (Regeln, Abdeckung, Messwerte, Selbsttests, Fehlercodes), die die Konsole fuer fr/it/es zeigt: eingebettet muss gleich knowledge/l10n sein
    // (vergessener Lauf von tools/embed_i18n.py: sonst zeigte die Konsole den alten Text, und alle Tests blieben gruen)
    const fs::path kdir = fs::path(MEDIC_SOURCE_DIR) / "knowledge" / "l10n";
    const std::pair<const char*, const char*> overlays[] = {{"fr", kFrKnowledge}, {"it", kItKnowledge}, {"es", kEsKnowledge}};
    for (const auto& [lang, embedded] : overlays) {
        nlohmann::json base = nlohmann::json::parse(slurp(kdir / (std::string(lang) + ".json")), nullptr, false);
        const nlohmann::json errs = nlohmann::json::parse(slurp(kdir / (std::string(lang) + ".errors.json")), nullptr, false);
        const nlohmann::json emb = nlohmann::json::parse(embedded, nullptr, false);
        bool same = base.is_object() && errs.is_object() && emb.is_object();
        if (same) {
            base.update(errs);
            same = base == emb;
        }
        CHECK(same, std::string("i18n: eingebettete Wissenstexte ") + lang + " entsprechen knowledge/l10n (tools/embed_i18n.py ausfuehren)");
    }
}

void png_tests() {
    Canvas c(64, 48);
    c.clear(rgb(30, 60, 90));
    const fs::path p = fs::temp_directory_path() / ("medic-ui-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".png");
    CHECK(write_png(p.string(), c), "PNG: schreiben");
    const std::string s = slurp(p);
    CHECK(s.size() > 100 && s.compare(1, 3, "PNG") == 0, "PNG: Signatur");
    CHECK(static_cast<unsigned char>(s[19]) == 64 && static_cast<unsigned char>(s[23]) == 48, "PNG: Breite und Hoehe im Kopf");
    CHECK(s.find("IEND") != std::string::npos, "PNG: Endmarke");
    CHECK(write_png(p.string(), c, 2), "PNG: verkleinert schreiben");
    std::error_code ec;
    fs::remove(p, ec);
}

// Spiel-Einzelansicht mit vielen Angaben (Muster: zwei Quellen, Backport fehlt, wiederkehrender Fehler, Log, mehrere Gruende) in allen Sprachen;
// mit MEDIC_TEST_SHOTS=<ordner> werden die Bilder zusaetzlich als PNG geschrieben (Sichtpruefung).
void game_detail_rich_tests() {
    FakeService svc;
    svc.result.fw = "4.03";
    svc.result.model = "CFI-1216A";
    auto mk = [](const char* id, Severity sev, const char* de, const char* en) {
        Finding f;
        f.rule_id = id;
        f.severity = sev;
        f.text_de = de;
        f.text_en = en;
        return f;
    };
    svc.result.findings = {mk("errors.recurring_title", Severity::Warning, "Der Fehlerverlauf der Systemsoftware (/system_data/priv/error/history) enthaelt denselben CE-Fehlercode mehrfach fuer denselben Titel.", "The error history repeats the same CE code for the same title."),
                           mk("game.needs_backport", Severity::Warning, "Fuer diese Spiele verlangt die param.json eine hoehere Firmware-Version, als die Konsole hat (Evidenz: Titel und verlangte Version).", "param.json asks for a higher firmware version than the console has."),
                           mk("smp.duplicate_titleid", Severity::Warning, "Dieselbe TITLE_ID liegt in mehreren Quellen vor (z. B. ein Spielordner und ein Image desselben Spiels). ShadowMount+ nutzt nur eine.", "The same TITLE_ID exists in several sources."),
                           mk("smp.register_failed", Severity::Warning, "Die Registrierung eines Spiels ist fehlgeschlagen. Zuerst das Launcher-Icon entfernen und neu registrieren.", "Registering a game failed."),
                           mk("custom.neue_regel_ohne_titel", Severity::Info, "Eine Regel aus einem Update ohne Kurztitel: der erste Satz dient als Titel. Der Rest ist die Erklaerung.", "A rule from an update without a short title.")};
    svc.result.findings[1].evidence = {"PPSA01234: 13.60", "NPXS20001 (Konsole 4.03)"};
    medic::GameInfo g;
    g.titleid = "PPSA01234";
    g.name = "Testspiel Eins";
    g.sources = {{"/data/homebrew/GameA", "/data/homebrew", "folder", false, 2}, {"/mnt/usb0/PPSA01234.ffpfs", "/mnt/usb0", "image", true, 2}};
    g.registered = -1;
    g.required_fw = "13.60";
    g.backport = 0;
    g.needs_backport = true;
    g.oversized = true;
    g.errors = {{"CE-108262-9", 3, "2035-06-02"}};
    g.log_lines = {"[REG] FAIL: 0x80F50005 PPSA01234", "retry PPSA01234 attach failed"};
    g.findings = {0, 1, 2, 3, 4};
    svc.game_list = {g};
    const char* dir = std::getenv("MEDIC_TEST_SHOTS");
    Canvas cv(App::kWidth, App::kHeight);
    for (Lang lang : {Lang::De, Lang::En, Lang::Fr, Lang::It, Lang::Es}) {
        App app(svc, lang);
        run_check_via_ui(app, cv);
        app.render(cv);
        if (dir && lang == Lang::De) {
            write_png(std::string(dir) + "/findings_de.png", cv, 1);
            app.handle(Button::Down);
            app.handle(Button::Cross);  // Befund 2 (mit Evidenz) ansehen
            app.render(cv);
            write_png(std::string(dir) + "/finding_detail_de.png", cv, 1);
            app.handle(Button::Circle);
        }
        app.handle(Button::Circle);  // Befundliste -> Start
        start_open(app, 1);  // Spiele
        app.handle(Button::Cross);  // Einzelansicht
        CHECK(app.screen() == App::Screen::GameDetail, "Spiel-Detail (viele Angaben): Einzelansicht offen");
        app.render(cv);
        for (int i = 0; i < 4; ++i) app.handle(Button::Down);  // durch die Gruende blaettern: nichts bricht
        app.render(cv);
        CHECK(app.screen() == App::Screen::GameDetail, "Spiel-Detail (viele Angaben): Blaettern in den Gruenden");
        if (dir) write_png(std::string(dir) + "/game_detail_" + (lang == Lang::De ? "de" : lang == Lang::En ? "en" : lang == Lang::Fr ? "fr" : lang == Lang::It ? "it" : "es") + ".png", cv, 1);
    }
}

// Fortschritt des Check-ups: die Herzlinie fuellt sich, der Host wird zwischen den Schritten zum Zeichnen aufgerufen
void check_progress_tests() {
    const Color kAccent = rgb(76, 154, 255);  // Akzentfarbe der Oberflaeche (app.cpp)
    FakeService svc;
    svc.result.fw = "12.00";
    svc.progress_steps = {0.1, 0.5, 0.9};
    Canvas cv(App::kWidth, App::kHeight);
    App app(svc);
    int hooks = 0;
    std::vector<int> accent_counts;
    app.set_redraw_hook([&] {
        ++hooks;
        app.render(cv);
        int n = 0;
        for (int y = 300; y < 640; y += 2)
            for (int x = 0; x < cv.width(); x += 2) n += cv.at(x, y) == kAccent;
        accent_counts.push_back(n);
    });
    run_check_via_ui(app, cv);
    CHECK(hooks == 3 && svc.checks == 1, "Fortschritt: der Host wird je Schritt zum Zeichnen gerufen");
    CHECK(accent_counts.size() == 3 && accent_counts[0] < accent_counts[1] && accent_counts[1] < accent_counts[2], "Fortschritt: die helle Linie waechst mit dem Fortschritt");
    CHECK(!svc.progress_cb && app.screen() == App::Screen::Findings, "Fortschritt: Rueckruf danach abgemeldet, Befunde angezeigt");
}

void screen_flow_tests() {
    FakeService svc;
    svc.result.fw = "12.00";
    svc.result.model = "CFI-7021";
    svc.result.rules_version = "2026.11.08";
    svc.result.findings = {mk_finding("a.crit", Severity::Critical, true), mk_finding("b.warn", Severity::Warning, false), mk_finding("c.info", Severity::Info, true)};
    svc.plan = mk_plan();
    svc.hist = mk_history();
    Canvas cv(App::kWidth, App::kHeight);
    Strings::missing().clear();

    App app(svc);
    CHECK(app.screen() == App::Screen::Start && svc.checks == 0, "Flow: Start, noch nichts geprueft");
    app.render(cv);
    CHECK(distinct_colors(cv) > 8, "Flow: Start-Bildschirm ist nicht leer");

    run_check_via_ui(app, cv);
    CHECK(app.screen() == App::Screen::Findings && svc.checks == 1 && app.finding_count() == 3, "Flow: Check liefert die Befunde");
    app.render(cv);

    // Bericht (Quadrat): nur in der Befundliste; ausser dort legt keine Taste einen Bericht an
    CHECK(svc.reports == 0, "Flow: bis hierher wurde kein Bericht angelegt");
    press(app, {Button::Cross, Button::Square});
    CHECK(app.screen() == App::Screen::Detail && svc.reports == 0, "Flow: Quadrat in den Details legt keinen Bericht an");
    press(app, {Button::Circle, Button::Square});
    CHECK(app.screen() == App::Screen::Report && svc.reports == 1 && svc.last_report_lang == ReportLang::De, "Flow: Quadrat in der Liste oeffnet den Bericht (Deutsch)");
    app.render(cv);
    {  // QR-Code ist gezeichnet: genau schwarze und weisse Flaechen rechts
        bool white = false, black = false;
        for (int y = 150; y < 950; y += 3)
            for (int x = 1036; x < 1824; x += 3) {
                white = white || cv.at(x, y) == rgb(255, 255, 255);
                black = black || cv.at(x, y) == rgb(0, 0, 0);
            }
        CHECK(white && black, "Flow: der Bericht zeigt einen QR-Code (schwarz auf weiss)");
    }
    {  // Quadrat wechselt den QR-Code zur Adresse der Issue-Vorlage und zurueck; es wird nichts geschrieben oder aufgerufen
        Canvas a(App::kWidth, App::kHeight), b2(App::kWidth, App::kHeight);
        app.render(a);
        press(app, {Button::Square});
        app.render(b2);
        bool differs = false;
        for (int y = 200; y < 900 && !differs; y += 5)
            for (int x = 1036; x < 1824 && !differs; x += 5) differs = a.at(x, y) != b2.at(x, y);
        CHECK(app.screen() == App::Screen::Report && svc.reports == 1 && differs, "Bericht: Quadrat zeigt den QR-Code der Issue-Vorlage");
        press(app, {Button::Square});
        app.render(b2);
        bool same = true;
        for (int y = 200; y < 900 && same; y += 5)
            for (int x = 1036; x < 1824 && same; x += 5) same = a.at(x, y) == b2.at(x, y);
        CHECK(same, "Bericht: noch einmal Quadrat zeigt wieder den Bericht");
        medic::QrCode q;
        CHECK(medic::qr_encode(medic::kIssueUrl, q) && std::string(medic::kIssueUrl).rfind("https://github.com/strongt1me/ps5-medic-ui-tool/issues/", 0) == 0,
              "Bericht: die Issue-Adresse passt in einen QR-Code und zeigt auf das Projekt");
    }
    for (auto b : {Button::Cross, Button::Triangle, Button::L1, Button::R1, Button::Options, Button::Left, Button::Right, Button::Up, Button::Down})
        app.handle(b);
    CHECK(app.screen() == App::Screen::Report && svc.reports == 1 && svc.applies == 0 && svc.undos == 0, "Flow: im Bericht aendern die uebrigen Tasten nichts");
    press(app, {Button::Circle});
    CHECK(app.screen() == App::Screen::Findings, "Flow: Kreis geht aus dem Bericht zur Liste");
    svc.report_result.saved = false;
    svc.report_result.path.clear();
    svc.report_result.error = "no_write";
    svc.report_result.truncated = true;
    press(app, {Button::Square});
    CHECK(app.screen() == App::Screen::Report && svc.reports == 2, "Flow: Bericht ohne Schreibzugriff laesst sich anzeigen");
    app.render(cv);
    svc.report_result.error = "write_failed";
    press(app, {Button::Circle, Button::Square});
    app.render(cv);
    svc.report_result.qr_text = std::string(5000, 'x');  // passt in keinen QR-Code
    press(app, {Button::Circle, Button::Square});
    CHECK(app.screen() == App::Screen::Report, "Flow: zu langer QR-Text bricht die Anzeige nicht");
    app.render(cv);
    press(app, {Button::Circle});

    // Auswahl
    press(app, {Button::Up});
    CHECK(app.selected() == 0, "Flow: Auswahl bleibt oben");
    press(app, {Button::Down, Button::Down, Button::Down, Button::Down});
    CHECK(app.selected() == 2, "Flow: Auswahl bleibt unten");
    press(app, {Button::Up, Button::Up});
    CHECK(app.selected() == 0, "Flow: Auswahl geht hoch");

    // Detail und zurueck
    press(app, {Button::Cross});
    CHECK(app.screen() == App::Screen::Detail, "Flow: Kreuz oeffnet Details");
    app.render(cv);
    press(app, {Button::Circle});
    CHECK(app.screen() == App::Screen::Findings, "Flow: Kreis geht zur Liste zurueck");

    // Reparatur ohne Fix: nichts passiert
    press(app, {Button::Down, Button::Triangle});
    CHECK(app.screen() == App::Screen::Findings && svc.plans == 0, "Flow: Dreieck ohne Fix tut nichts");

    // Reparatur abbrechen: nie geschrieben
    press(app, {Button::Up, Button::Triangle});
    CHECK(app.screen() == App::Screen::FixPreview && svc.plans == 1 && svc.applies == 0, "Flow: Dreieck zeigt die Vorschau, schreibt aber nicht");
    app.render(cv);
    press(app, {Button::Circle});
    CHECK(app.screen() == App::Screen::Findings && svc.applies == 0, "Flow: Abbrechen schreibt nichts");
    press(app, {Button::Cross, Button::Triangle});
    CHECK(app.screen() == App::Screen::FixPreview && svc.applies == 0, "Flow: Vorschau auch aus den Details");
    press(app, {Button::Circle});
    CHECK(app.screen() == App::Screen::Detail, "Flow: Abbrechen geht zu den Details zurueck");
    press(app, {Button::Circle});

    // Reparatur bestaetigen
    press(app, {Button::Triangle});
    for (auto b : {Button::Square, Button::Triangle, Button::L1, Button::R1, Button::Options, Button::Left, Button::Right, Button::Up, Button::Down})
        app.handle(b);
    CHECK(svc.applies == 0 && app.screen() == App::Screen::FixPreview, "Flow: nur das Kreuz bestaetigt");
    press(app, {Button::Cross});
    CHECK(svc.applies == 1 && app.screen() == App::Screen::FixDone, "Flow: Kreuz fuehrt die Reparatur aus");
    app.render(cv);
    CHECK(Strings::get(Lang::De).has("fixdone.restart_hint") && Strings::get(Lang::En).has("fixdone.restart_hint"), "Flow: Neustart-Hinweis nach der Reparatur existiert");
    press(app, {Button::Cross});  // noch vor der Nachpruefung: sie laeuft gleich von selbst, ein gewoehnlicher Check-up dazwischen naehme die Ereignis-Hinweise weg
    CHECK(app.screen() == App::Screen::FixDone && svc.checks == 1, "Flow: Kreuz vor der Nachpruefung startet keinen eigenen Check-up");
    app.render(cv);
    app.update();
    CHECK(svc.checks == 2 && svc.rechecks == 1 && app.screen() == App::Screen::FixDone, "Flow: die Nachpruefung laeuft von selbst");
    press(app, {Button::Cross});
    CHECK(app.screen() == App::Screen::Findings, "Flow: danach fuehrt Kreuz zur Liste");

    // Fehlschlag
    svc.apply_result = {false, "", "Schreiben verweigert"};
    press(app, {Button::Triangle, Button::Cross});
    CHECK(app.screen() == App::Screen::FixDone && svc.applies == 2, "Flow: fehlgeschlagene Reparatur wird gemeldet");
    app.render(cv);
    press(app, {Button::Circle});
    CHECK(app.screen() == App::Screen::Start, "Flow: Kreis zurueck zum Start");

    // Leerer Plan: Kreuz bestaetigt nichts
    svc.plan = FixPlan{};
    svc.plan.fix_id = "fix_image_nesting_hint";
    svc.plan.hint_de = "Bitte den Ordner umbauen.";
    svc.plan.hint_en = "Please rearrange the folder.";
    press(app, {Button::Up});
    run_check_via_ui(app, cv);
    press(app, {Button::Triangle});
    app.render(cv);
    const int before = svc.applies;
    press(app, {Button::Cross});
    CHECK(svc.applies == before && app.screen() == App::Screen::FixPreview, "Flow: leerer Plan kann nicht bestaetigt werden");
    press(app, {Button::Circle, Button::Circle});
    svc.plan = mk_plan();

    // Verlauf und Rueckgaengig
    start_open(app, 2);
    press(app, {Button::Square});
    CHECK(app.screen() == App::Screen::History, "Flow: Verlauf oeffnen");
    app.render(cv);
    press(app, {Button::Down, Button::Cross});  // 'undone' ist nicht rueckgaengig machbar
    CHECK(app.screen() == App::Screen::History && svc.undos == 0, "Flow: bereits Rueckgaengiges laesst sich nicht erneut zuruecknehmen");
    press(app, {Button::Up, Button::Cross});
    CHECK(app.screen() == App::Screen::UndoConfirm && svc.undos == 0, "Flow: Rueckgaengig fragt erst nach");
    app.render(cv);
    press(app, {Button::Circle});
    CHECK(app.screen() == App::Screen::History && svc.undos == 0, "Flow: Abbrechen nimmt nichts zurueck");
    press(app, {Button::Cross, Button::Cross});
    CHECK(svc.undos == 1 && svc.last_undo == "20261108T100000Z-1" && app.screen() == App::Screen::FixDone, "Flow: Bestaetigen nimmt die richtige Transaktion zurueck");
    app.render(cv);
    press(app, {Button::Cross});
    CHECK(app.screen() == App::Screen::History, "Flow: nach dem Zuruecknehmen zurueck zum Verlauf");
    press(app, {Button::Circle});

    // Einstellungen und Sprache
    Canvas de(App::kWidth, App::kHeight), en(App::kWidth, App::kHeight);
    press(app, {Button::Circle});  // aus dem Verlauf zurueck (Kreis: Verlauf, Check-ups, Start)
    more_open(app, 6);  // Einstellungen liegen unter Mehr
    CHECK(app.screen() == App::Screen::Settings && app.lang() == Lang::De, "Flow: Einstellungen, Deutsch");
    app.render(de);
    press(app, {Button::Right});
    CHECK(app.lang() == Lang::En, "Flow: Rechts wechselt die Sprache");
    app.render(en);
    bool differ = false;
    for (int y = 0; y < App::kHeight && !differ; y += 2)
        for (int x = 0; x < App::kWidth; x += 2)
            if (de.at(x, y) != en.at(x, y)) {
                differ = true;
                break;
            }
    CHECK(differ, "Flow: Sprachwechsel aendert die Darstellung");
    press(app, {Button::Circle});
    CHECK(app.screen() == App::Screen::Maintenance, "Flow: Einstellungen schliessen (zurueck zu Mehr)");
    CHECK(!app.quit_requested(), "Flow: Zurueck aus Einstellungen beendet die App nicht");
    press(app, {Button::Circle});
    CHECK(app.screen() == App::Screen::Start && !app.quit_requested(), "Flow: Kreis in Mehr fuehrt ins Startbild");
    press(app, {Button::Circle});
    CHECK(app.quit_requested() && app.screen() == App::Screen::Start, "Flow: Kreis auf dem Start beendet die App");

    // Alle Bildschirme in beiden Sprachen ohne fehlende Texte
    for (Lang l : {Lang::De, Lang::En}) {
        App a(svc, l);
        a.render(cv);
        a.handle(Button::Cross);
        a.render(cv);
        a.update();
        a.render(cv);
        a.handle(Button::Cross);
        a.render(cv);
        a.handle(Button::Triangle);
        a.render(cv);
        a.handle(Button::Cross);
        a.render(cv);
        a.handle(Button::Cross);  // erneut pruefen
        a.render(cv);
        a.update();
        a.handle(Button::Circle);
        a.handle(Button::Down);
        a.handle(Button::Cross);
        a.render(cv);
        a.handle(Button::Cross);
        a.render(cv);
        a.handle(Button::Circle);
        a.handle(Button::Circle);
        a.handle(Button::Down);
        a.handle(Button::Cross);
        a.render(cv);
    }
    CHECK(Strings::missing().empty(), "Flow: alle gezeichneten Texte existieren in beiden Sprachen");
}

void edge_tests() {
    FakeService svc;
    Canvas cv(App::kWidth, App::kHeight);

    // Keine Befunde
    App a(svc);
    run_check_via_ui(a, cv);
    CHECK(a.screen() == App::Screen::Findings && a.finding_count() == 0, "Edge: leere Befundliste");
    a.render(cv);
    press(a, {Button::Down, Button::Up, Button::Triangle});
    CHECK(a.screen() == App::Screen::Findings, "Edge: ohne Befunde passiert bei Navigation nichts");
    press(a, {Button::Cross});
    CHECK(a.screen() == App::Screen::Running, "Edge: Kreuz prueft erneut");
    a.render(cv);
    a.update();
    press(a, {Button::Circle});
    start_open(a, 2);
    press(a, {Button::Square});
    CHECK(a.screen() == App::Screen::History, "Edge: Verlauf ohne Eintraege");
    a.render(cv);
    press(a, {Button::Cross, Button::Down, Button::Up});
    CHECK(a.screen() == App::Screen::History, "Edge: Kreuz im leeren Verlauf tut nichts");

    // Befunde ausblenden: Options blendet Warnung/Hinweis aus, Kritisch nie; Rechts zeigt die Liste, Kreuz dort zeigt wieder an
    {
        FakeService hs;
        hs.result.findings = {mk_finding("h.crit", Severity::Critical, false), mk_finding("h.warn", Severity::Warning, false), mk_finding("h.info", Severity::Info, false)};
        App h(hs);
        Canvas hc(App::kWidth, App::kHeight);
        run_check_via_ui(h, hc);
        CHECK(h.finding_count() == 3 && h.screen() == App::Screen::Findings, "Ausblenden: drei sichtbare Befunde");
        press(h, {Button::Options});
        CHECK(h.finding_count() == 3 && hs.ign.empty(), "Ausblenden: ein kritischer Befund laesst sich nicht ausblenden");
        press(h, {Button::Down, Button::Options});
        CHECK(h.finding_count() == 2 && hs.ign.size() == 1 && hs.ign[0].rule_id == "h.warn", "Ausblenden: die Warnung ist weg und gemerkt");
        h.render(hc);
        write_png((std::filesystem::temp_directory_path() / "medic_findings_chip.png").string(), hc, 2);  // Sichtpruefung: Chip "Ausgeblendet 1"
        press(h, {Button::Right});
        CHECK(h.screen() == App::Screen::Hidden, "Ausblenden: Rechts oeffnet die Liste der ausgeblendeten");
        h.render(hc);
        write_png((std::filesystem::temp_directory_path() / "medic_hidden_list.png").string(), hc, 2);
        press(h, {Button::Cross});
        CHECK(h.screen() == App::Screen::Findings && h.finding_count() == 3 && !hs.ign[0].active, "Ausblenden: Wieder anzeigen bringt den Befund zurueck (Eintrag bleibt inaktiv)");
        press(h, {Button::Down, Button::Down, Button::Options});
        CHECK(h.finding_count() == 2, "Ausblenden: auch ein Hinweis laesst sich ausblenden");
        press(h, {Button::Right, Button::Circle});
        CHECK(h.screen() == App::Screen::Findings, "Ausblenden: Kreis fuehrt aus der Liste zurueck");
        // Nach einem neuen Check-up bleibt der Befund ausgeblendet; Steigt der Schweregrad, erscheint er wieder
        press(h, {Button::Circle});
        run_check_via_ui(h, hc);
        CHECK(h.finding_count() == 2, "Ausblenden: gilt auch beim naechsten Check-up");
        hs.result.findings[2].severity = Severity::Warning;
        press(h, {Button::Circle});
        run_check_via_ui(h, hc);
        CHECK(h.finding_count() == 3, "Ausblenden: ein hoeherer Schweregrad zeigt den Befund wieder");
    }

    // Vorschau mit mehreren Aenderungen verschiedener Art: Sicherungszeile je Aenderung und Summe unten, nichts ueberlappt (Bild zur Sichtpruefung im Temp-Ordner)
    {
        FakeService multi;
        multi.result.findings.push_back(mk_finding("rule.multi", Severity::Warning, true));
        multi.plan = mk_plan();
        multi.plan.fix_id = "quarantine_leftovers";
        multi.plan.changes[0].note_de = "config.ini aendern: [general] debug=1 (vorher Backup)";
        multi.plan.changes[0].note_en = "Change config.ini: [general] debug=1 (backup first)";
        for (int i = 0; i < 3; ++i) {
            Change c;
            c.kind = Change::Kind::Rename;
            c.path = "/data/homebrew/Spiel-" + std::to_string(i) + "/ampr_zstd.index.part";
            c.to = "/data/homebrew/Spiel-" + std::to_string(i) + "/.medic_broken/ampr_zstd.index.part";
            c.note_de = "Rest einer abgebrochenen Uebertragung beiseitelegen";
            c.note_en = "Set aside a leftover of an interrupted transfer";
            multi.plan.changes.push_back(c);
        }
        Change ch;
        ch.kind = Change::Kind::Chmod;
        ch.path = "/data/homebrew/Spiel-0/eboot.bin";
        ch.mode = 0777;
        ch.base_mode = 0666;
        ch.note_de = "Rechte 0666 -> 0777";
        ch.note_en = "Permissions 0666 -> 0777";
        multi.plan.changes.push_back(ch);
        multi.plan.warnings = {"ein Ziel wurde uebersprungen"};
        App m(multi);
        Canvas mc(App::kWidth, App::kHeight);
        run_check_via_ui(m, mc);
        press(m, {Button::Triangle});
        CHECK(m.screen() == App::Screen::FixPreview, "Vorschau: Plan mit mehreren Aenderungen");
        m.render(mc);
        write_png((std::filesystem::temp_directory_path() / "medic_fixprev_multi.png").string(), mc, 2);
    }

    // Viele und sehr lange Eintraege
    FakeService big;
    for (int i = 0; i < 25; ++i) big.result.findings.push_back(mk_finding("rule." + std::to_string(i), i % 3 == 0 ? Severity::Critical : (i % 3 == 1 ? Severity::Warning : Severity::Info), i % 2 == 0));
    big.result.findings[0].evidence.assign(40, std::string(300, 'x'));
    big.result.findings[0].text_de = std::string(5000, 'y');
    big.plan = mk_plan();
    for (int i = 0; i < 9; ++i) {
        Change c;
        c.kind = Change::Kind::Rename;
        c.path = "/mnt/usb0/homebrew/" + std::string(200, 'p') + std::to_string(i);
        c.to = c.path + "_to_delete";
        c.note_de = c.note_en = std::string(400, 'n');
        big.plan.changes.push_back(c);
    }
    big.plan.warnings = {std::string(500, 'w'), "zweite Warnung"};
    for (int i = 0; i < 30; ++i) big.hist.push_back(mk_history()[1]);
    App b(big);
    run_check_via_ui(b, cv);
    for (int i = 0; i < 30; ++i) b.handle(Button::Down);
    CHECK(b.selected() == 24, "Edge: Auswahl laeuft bis zum letzten Befund");
    b.render(cv);
    for (int i = 0; i < 30; ++i) b.handle(Button::Up);
    b.render(cv);
    press(b, {Button::Cross});
    b.render(cv);
    press(b, {Button::Triangle});
    CHECK(b.screen() == App::Screen::FixPreview, "Edge: Vorschau mit vielen langen Aenderungen");
    b.render(cv);
    press(b, {Button::Circle, Button::Circle, Button::Circle});
    start_open(b, 2);
    press(b, {Button::Square});
    for (int i = 0; i < 40; ++i) b.handle(Button::Down);
    b.render(cv);
    CHECK(b.screen() == App::Screen::History, "Edge: langer Verlauf");
}

// Fund vom 8. Nov. auf der Konsole: App neu gestartet, ohne Check-up direkt in den Verlauf, Rueckgaengig scheiterte mit
// "Pfad nicht in der Whitelist", weil die Whitelist aus den Fakten des (nie gelaufenen) Check-ups kam.
void undo_in_new_session_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    TempCopy t("b8_pos");
    const auto before = tree(t.dir);
    auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
    Canvas cv(App::kWidth, App::kHeight);
    {  // erste Sitzung: Check-up und Reparatur
        LocalService s1(*platform, rules, [] { return std::string("20261108T120000Z"); });
        App app(s1);
        run_check_via_ui(app, cv);
        press(app, {Button::Triangle, Button::Cross});
        CHECK(app.screen() == App::Screen::FixDone && tree(t.dir) != before, "Neue Sitzung: Vorbereitung, die Reparatur ist angewendet");
    }
    // zweite Sitzung: neuer Dienst, kein Check-up
    LocalService s2(*platform, rules, [] { return std::string("20261108T130000Z"); });
    App app2(s2);
    start_open(app2, 2);
    press(app2, {Button::Square});
    CHECK(app2.screen() == App::Screen::History, "Neue Sitzung: Verlauf ohne Check-up");
    app2.render(cv);
    press(app2, {Button::Cross});
    CHECK(app2.screen() == App::Screen::UndoConfirm, "Neue Sitzung: Rueckgaengig fragt nach");
    press(app2, {Button::Cross});
    CHECK(app2.screen() == App::Screen::FixDone, "Neue Sitzung: Ergebnis");
    app2.render(cv);
    CHECK(tree(t.dir) == before, "Neue Sitzung: Rueckgaengig ohne vorherigen Check-up stellt den Dateibaum wieder her");
}

void end_to_end_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    TempCopy t("b8_pos");
    const auto before = tree(t.dir);
    auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
    LocalService svc(*platform, rules, [] { return std::string("20261108T120000Z"); });
    App app(svc);
    Canvas cv(App::kWidth, App::kHeight);

    run_check_via_ui(app, cv);
    CHECK(app.finding_count() >= 1, "E2E: der Check findet die doppelte TITLE_ID");
    press(app, {Button::Triangle});
    CHECK(app.screen() == App::Screen::FixPreview, "E2E: Vorschau");
    app.render(cv);
    CHECK(tree(t.dir) == before, "E2E: die Vorschau veraendert nichts");
    press(app, {Button::Cross});
    CHECK(app.screen() == App::Screen::FixDone, "E2E: Reparatur ausgefuehrt");
    app.render(cv);
    CHECK(tree(t.dir) != before, "E2E: die Reparatur hat Dateien verschoben");
    press(app, {Button::Circle});
    CHECK(app.screen() == App::Screen::FixDone, "E2E: Kreis ueberspringt die ausstehende Nachpruefung nicht");
    app.update();
    app.render(cv);
    app.update();

    press(app, {Button::Circle});
    start_open(app, 2);
    press(app, {Button::Square});
    CHECK(app.screen() == App::Screen::History, "E2E: Verlauf");
    app.render(cv);
    press(app, {Button::Cross});
    CHECK(app.screen() == App::Screen::UndoConfirm, "E2E: Rueckgaengig fragt nach");
    app.render(cv);
    press(app, {Button::Cross});
    CHECK(app.screen() == App::Screen::FixDone, "E2E: Rueckgaengig ausgefuehrt");
    CHECK(tree(t.dir) == before, "E2E: nach dem Rueckgaengigmachen ist der Dateibaum wieder wie vorher");
}

std::set<std::string> full_tree(const fs::path& root) {  // anders als tree(): auch /data/ps5medic (ohne den Verlauf der Check-ups: jede Pruefung haengt an history.jsonl an)
    std::set<std::string> t;
    for (auto& e : fs::recursive_directory_iterator(root)) {
        std::string rel = fs::relative(e.path(), root).generic_string();
        if (rel == "fs/data/ps5medic/history.jsonl" || rel == "fs/data/ps5medic" || rel.rfind("fs/data/ps5medic/checks", 0) == 0) continue;  // der Ordner entsteht mit dem Verlauf; seine Dateien zaehlen weiter
        t.insert(std::move(rel));
    }
    return t;
}

// ---- Regel-Update ------------------------------------------------------------

void rules_update_flow_tests() {
    Strings::missing().clear();
    Canvas cv(App::kWidth, App::kHeight);
    using State = RuleUpdateOffer::State;
    const std::initializer_list<Button> others = {Button::Triangle, Button::L1, Button::R1, Button::Options, Button::Left, Button::Right, Button::Up, Button::Down};

    for (Lang l : {Lang::De, Lang::En}) {
        FakeService svc;
        svc.result.fw = "12.00";
        svc.result.rules_version = "2026.11.08";
        svc.result.findings = {mk_finding("a.crit", Severity::Critical, true)};
        svc.offer.old_version = "2026.11.08";
        svc.offer.old_rule_count = 22;
        App app(svc, l);
        run_check_via_ui(app, cv);
        press(app, {Button::Circle});
        more_open(app, 2);  // Mehr -> Regeln aktualisieren
        CHECK(app.screen() == App::Screen::RulesUpdate && svc.update_checks == 1 && app.lang() == l, "Update-Flow: Kreuz auf Regeln aktualisieren oeffnet den Bildschirm (Sprache bleibt)");

        // keine Datei: nichts kann ausgeloest werden
        app.render(cv);
        for (auto b : others) app.handle(b);
        app.handle(Button::Cross);
        CHECK(app.screen() == App::Screen::RulesUpdate && svc.installs == 0 && svc.rollbacks == 0, "Update-Flow: ohne Datei tut keine Taste etwas ausser Kreis");
        press(app, {Button::Circle});
        CHECK(app.screen() == App::Screen::Maintenance, "Update-Flow: Kreis geht zurueck zu Mehr");

        // abgelehnt: jeder Grund wird dargestellt
        svc.offer.state = State::Rejected;
        for (const char* reason : {"no_rules_file", "no_checksum", "checksum_mismatch", "invalid_rules", "not_newer", "too_large", "unreadable"}) {
            svc.offer.reason = reason;
            svc.offer.detail = std::string(reason) == "invalid_rules" ? "rule 'x': 'severity' fehlt" : "";
            press(app, {Button::Cross});
            app.render(cv);
            press(app, {Button::Cross});  // Kreuz auf einem abgelehnten Angebot installiert nichts
            CHECK(app.screen() == App::Screen::RulesUpdate && svc.installs == 0, std::string("Update-Flow: abgelehnt (") + reason + ") laesst sich nicht installieren");
            press(app, {Button::Circle});
        }

        // bereit: nur Kreuz installiert
        svc.offer.state = State::Ready;
        svc.offer.reason.clear();
        svc.offer.detail.clear();
        svc.offer.new_version = "2026.12.01";
        svc.offer.new_rule_count = 24;
        svc.offer.sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        press(app, {Button::Cross});
        app.render(cv);
        for (auto b : others) app.handle(b);
        CHECK(app.screen() == App::Screen::RulesUpdate && svc.installs == 0, "Update-Flow: bereit, aber nur das Kreuz installiert");
        press(app, {Button::Cross});
        CHECK(svc.installs == 1 && app.finding_count() == 0, "Update-Flow: Kreuz installiert, die alten Befunde gelten nicht mehr");
        app.render(cv);
        press(app, {Button::Cross});
        CHECK(app.screen() == App::Screen::Maintenance, "Update-Flow: nach der Installation zurueck zu Mehr");
        press(app, {Button::Circle});
        app.render(cv);  // Start: kein Ergebnis mehr

        // Installation scheitert: Meldung, Befunde bleiben
        FakeService fail;
        fail.result = svc.result;
        fail.offer = svc.offer;
        fail.install_result = {false, "write_failed", "", ""};
        App app2(fail, l);
        run_check_via_ui(app2, cv);
        press(app2, {Button::Circle});
        more_open(app2, 2);
        press(app2, {Button::Cross});
        CHECK(fail.installs == 1 && app2.screen() == App::Screen::RulesUpdate, "Update-Flow: Fehlschlag wird angezeigt");
        app2.render(cv);
        press(app2, {Button::Cross});
        CHECK(app2.screen() == App::Screen::Maintenance, "Update-Flow: nach dem Fehlschlag zurueck");
        fail.install_result.error = "voellig_unbekannt";  // unbekannte Kennung: allgemeiner Text
        press(app2, {Button::Cross, Button::Cross});
        app2.render(cv);

        // Rollback: erst Rueckfrage, dann nur Kreuz
        svc.offer = RuleUpdateOffer{};
        svc.offer.old_version = "2026.12.01";
        svc.offer.can_rollback = true;
        svc.offer.installed_version = "2026.12.01";
        more_open(app, 2);  // Start -> Mehr -> Regeln aktualisieren
        app.render(cv);
        press(app, {Button::Triangle});
        CHECK(svc.rollbacks == 0, "Update-Flow: Dreieck fragt nur nach, setzt nichts zurueck");
        app.render(cv);
        press(app, {Button::Circle});
        press(app, {Button::Triangle});
        for (auto b : {Button::Square, Button::Triangle, Button::L1, Button::R1, Button::Options, Button::Left, Button::Right, Button::Up, Button::Down}) app.handle(b);
        CHECK(svc.rollbacks == 0, "Update-Flow: in der Rueckfrage setzt nur das Kreuz zurueck");
        press(app, {Button::Cross});
        CHECK(svc.rollbacks == 1, "Update-Flow: Kreuz in der Rueckfrage setzt zurueck");
        app.render(cv);
        press(app, {Button::Cross});

        svc.rollback_result = {false, "nothing_to_roll_back", "", ""};
        press(app, {Button::Cross, Button::Triangle, Button::Cross});
        app.render(cv);
        CHECK(app.screen() == App::Screen::RulesUpdate, "Update-Flow: Rollback-Fehlschlag wird angezeigt");
    }
    CHECK(Strings::missing().empty(), "Update-Flow: alle gezeichneten Texte existieren in beiden Sprachen");
}

void rules_update_service_tests() {
    const std::string kPath = std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json";
    const RuleSet rules = load_rules_from_file(kPath);
    json nj = json::parse(slurp(kPath));
    nj["db_version"] = "2026.12.01";
    const std::string new_text = nj.dump(2) + "\n";
    auto spit = [](const fs::path& p, const std::string& t) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary | std::ios::trunc) << t;
    };
    auto clock = [] { return std::string("20261109T100000Z"); };
    auto put_update = [&](const fs::path& dir) {
        spit(dir / "fs/data/ps5medic/knowledge/update/rules.json", new_text);
        spit(dir / "fs/data/ps5medic/knowledge/update/rules.json.sha256", sha256_hex(new_text) + "  rules.json\n");
    };

    {  // ohne Datei im Wissensordner (es galten die mitgelieferten Regeln): Installation und Rollback ueber die UI
        TempCopy t("b2_pos");
        put_update(t.dir);
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        LocalService svc(*platform, rules, clock);
        const auto offer = svc.check_rule_update();
        CHECK(offer.state == RuleUpdateOffer::State::Ready && offer.new_version == "2026.12.01" && offer.old_version == rules.db_version && offer.old_rule_count == rules.rules.size(),
              "Update-E2E: Angebot kennt alte und neue Regeln");
        CHECK(svc.run_check().rules_version == rules.db_version, "Update-E2E: vorher gelten die alten Regeln");

        App app(svc);
        Canvas cv(App::kWidth, App::kHeight);
        more_open(app, 2);
        CHECK(app.screen() == App::Screen::RulesUpdate, "Update-E2E: Mehr -> Regeln aktualisieren");
        app.render(cv);
        press(app, {Button::Cross});
        app.render(cv);
        CHECK(slurp(t.dir / "fs/data/ps5medic/knowledge/rules.json") == new_text, "Update-E2E: Kreuz installiert die neue Datei");
        CHECK(svc.run_check().rules_version == "2026.12.01", "Update-E2E: die neuen Regeln gelten sofort");

        press(app, {Button::Cross, Button::Cross});  // zurueck nach Mehr, wieder oeffnen
        CHECK(svc.check_rule_update().can_rollback, "Update-E2E: Rollback ist moeglich");
        press(app, {Button::Triangle, Button::Cross});
        CHECK(!fs::exists(t.dir / "fs/data/ps5medic/knowledge/rules.json"), "Update-E2E: Rollback legt die Datei beiseite");
        CHECK(svc.run_check().rules_version == rules.db_version, "Update-E2E: nach dem Rollback gelten wieder die alten Regeln");
    }
    {  // mit vorhandener Datei im Wissensordner
        TempCopy t("b2_pos");
        spit(t.dir / "fs/data/ps5medic/knowledge/rules.json", slurp(kPath));
        put_update(t.dir);
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        LocalService svc(*platform, rules, clock);
        CHECK(svc.install_rule_update().ok && svc.run_check().rules_version == "2026.12.01", "Update-E2E: Installation mit vorhandener Datei");
        const auto rb = svc.rollback_rule_update();
        CHECK(rb.ok && slurp(t.dir / "fs/data/ps5medic/knowledge/rules.json") == slurp(kPath) && svc.run_check().rules_version == rules.db_version,
              "Update-E2E: Rollback stellt die vorherige Datei wieder her, die Regeln gelten sofort");
    }
    {  // abgelehnt: die Regeln bleiben, nichts wird geschrieben
        TempCopy t("b2_pos");
        put_update(t.dir);
        spit(t.dir / "fs/data/ps5medic/knowledge/update/rules.json.sha256", std::string(64, '0') + "\n");
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        LocalService svc(*platform, rules, clock);
        const auto r = svc.install_rule_update();
        CHECK(!r.ok && r.error == "checksum_mismatch" && svc.run_check().rules_version == rules.db_version && !fs::exists(t.dir / "fs/data/ps5medic/knowledge/rules.json"),
              "Update-E2E: falsche Pruefsumme -> keine Installation, alte Regeln bleiben");
    }
    {  // Mindeststand: ohne geladene Regeln (nur ps5medicui.elf aus dem Katalog) gilt der Stand, mit dem diese Fassung gebaut wurde
        const auto with_version = [&](const std::string& v) {
            json j = json::parse(slurp(kPath));
            j["db_version"] = v;
            return j.dump(2) + "\n";
        };
        for (const bool older : {true, false}) {
            TempCopy t("b2_pos");
            const std::string text = with_version(older ? "2026.11.01" : rules.db_version);
            spit(t.dir / "fs/data/ps5medic/knowledge/update/rules.json", text);
            spit(t.dir / "fs/data/ps5medic/knowledge/update/rules.json.sha256", sha256_hex(text) + "  rules.json\n");
            auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
            LocalService svc(*platform, RuleSet{}, clock);
            const auto offer = svc.check_rule_update();
            if (older) {
                CHECK(offer.state == RuleUpdateOffer::State::Rejected && offer.reason == "not_newer", "Update-Mindeststand: aelter als die mitgelieferten Regeln wird abgelehnt, auch ohne geladene Regeln");
                const auto r = svc.install_rule_update();
                CHECK(!r.ok && r.error == "not_newer" && !fs::exists(t.dir / "fs/data/ps5medic/knowledge/rules.json"), "Update-Mindeststand: keine Installation");
            } else {
                CHECK(offer.state == RuleUpdateOffer::State::Ready, "Update-Mindeststand: gleich alt wie mitgeliefert ist ohne geladene Regeln erlaubt");
            }
        }
    }
}


// Regel-Download in der Oberflaeche: Rueckfrage, Anzeige vor dem Abruf, Ergebnis.
void rules_download_flow_tests() {
    Strings::missing().clear();
    Canvas cv(App::kWidth, App::kHeight);
    using State = RuleUpdateOffer::State;

    for (Lang l : {Lang::De, Lang::En}) {
        FakeService svc;
        svc.offer.old_version = "2026.11.08";
        svc.offer.old_rule_count = 22;
        App app(svc, l);
        more_open(app, 2);  // Start -> Mehr -> Regeln aktualisieren
        CHECK(app.screen() == App::Screen::RulesUpdate && svc.downloads == 0, "Download-Flow: Regel-Update offen, noch nichts geholt");
        app.render(cv);

        // Ohne eingetragene Adresse: Anleitung, Kreuz tut nichts, Kreis geht zurueck
        press(app, {Button::Square});
        app.render(cv);
        app.update();
        press(app, {Button::Cross});
        app.render(cv);
        app.update();
        CHECK(svc.downloads == 0 && svc.update_checks == 1 && app.screen() == App::Screen::RulesUpdate, "Download-Flow: ohne Adresse wird nichts geholt");
        press(app, {Button::Circle});
        CHECK(app.screen() == App::Screen::RulesUpdate, "Download-Flow: Kreis geht aus der Anleitung zum Angebot zurueck");

        // Mit Adresse: Rueckfrage; Kreis bricht ab, ohne Netz zu benutzen
        svc.url = "http://192.168.1.50:8000/ps5medic/";
        press(app, {Button::Square});
        app.render(cv);
        press(app, {Button::Circle});
        app.update();
        CHECK(svc.downloads == 0, "Download-Flow: Abbrechen in der Rueckfrage holt nichts");

        // Bestaetigen: erst "Lade ..." zeichnen, dann abrufen (wie beim Check-up)
        press(app, {Button::Square, Button::Cross});
        app.update();
        CHECK(svc.downloads == 0, "Download-Flow: der Abruf beginnt erst, nachdem 'Lade ...' gezeichnet wurde");
        press(app, {Button::Cross, Button::Triangle, Button::Square, Button::Circle});  // waehrenddessen ohne Wirkung
        app.render(cv);
        CHECK(svc.downloads == 0, "Download-Flow: Zeichnen allein ruft nichts ab");
        svc.offer.state = State::Ready;
        svc.offer.new_version = "2026.12.01";
        svc.offer.new_rule_count = 23;
        svc.offer.auth = "signature";
        svc.offer.signed_by = "04de66c8c642d706";
        svc.offer.sha256 = std::string(64, 'a');
        app.update();
        CHECK(svc.downloads == 1 && svc.update_checks == 2 && svc.installs == 0 && app.screen() == App::Screen::RulesUpdate, "Download-Flow: ein Abruf, danach wird geprueft, installiert wird nichts");
        app.render(cv);
        press(app, {Button::Cross});
        CHECK(svc.installs == 1, "Download-Flow: installiert wird erst mit dem Kreuz auf dem Angebot");
        press(app, {Button::Cross});  // Fertig-Bildschirm -> Mehr

        // Fehlschlag: Meldung, nichts angeboten, Kreuz kehrt zurueck
        svc.download_result = {};
        svc.download_result.error = "http_status";
        svc.download_result.http_status = 404;
        svc.download_result.file = "rules.json";
        svc.offer = RuleUpdateOffer{};
        press(app, {Button::Cross});  // Mehr: Regeln aktualisieren
        CHECK(app.screen() == App::Screen::RulesUpdate, "Download-Flow: wieder im Regel-Update");
        press(app, {Button::Square, Button::Cross});
        app.render(cv);
        app.update();
        const int checks_before = svc.update_checks;
        CHECK(svc.downloads == 2, "Download-Flow: zweiter Abruf");
        app.render(cv);
        press(app, {Button::Cross});
        app.render(cv);
        CHECK(svc.update_checks == checks_before && svc.installs == 1 && app.screen() == App::Screen::RulesUpdate, "Download-Flow: nach einem Fehlschlag wird nichts geprueft oder installiert");

        // Jede Fehlerkennung hat einen Text
        for (const char* code : {"no_url", "bad_url", "no_write", "write_failed", "bad_timestamp", "no_network", "http_status", "net_resolve", "net_connect", "net_timeout",
                                 "net_network", "net_tls", "net_redirect", "net_too_large", "net_bad_response"}) {
            svc.download_result.error = code;
            press(app, {Button::Square, Button::Cross});
            app.render(cv);
            app.update();
            app.render(cv);
            press(app, {Button::Cross});
        }
        // Angebote mit Signaturproblemen: Text je Grund
        svc.offer.state = State::Rejected;
        for (const char* reason : {"sig_malformed", "sig_unknown_key", "sig_invalid"}) {
            svc.offer.reason = reason;
            svc.download_result = {};
            svc.download_result.ok = true;
            press(app, {Button::Square, Button::Cross});
            app.render(cv);
            app.update();
            app.render(cv);
            press(app, {Button::Cross});
            CHECK(svc.installs == 1, std::string("Download-Flow: abgelehnt (") + reason + ") laesst sich nicht installieren");
        }
    }
    CHECK(Strings::missing().empty(), "Download-Flow: kein Text fehlt (" + (Strings::missing().empty() ? std::string() : *Strings::missing().begin()) + ")");
    for (const char* key : {"update.error.no_url", "update.error.bad_url", "update.error.no_network", "update.error.net_connect", "update.error.net_timeout",
                            "update.error.net_resolve", "update.error.net_network", "update.error.net_tls", "update.error.detail", "update.error.net_redirect", "update.error.net_too_large", "update.error.net_bad_response",
                            "update.error.http_status", "update.rejected.sig_malformed", "update.rejected.sig_unknown_key", "update.rejected.sig_invalid", "update.auth_sig",
                            "update.confirm_download", "update.no_url", "update.downloading", "update.download_failed", "update.downloaded_from", "update.download"})
        CHECK(Strings::get(Lang::De).has(key) && Strings::get(Lang::En).has(key), std::string("Download-Flow: Text in beiden Sprachen: ") + key);
}

// Ersatz fuer das Netz: liefert vorbereitete Antworten.
struct ScriptedHttp : medic::IHttpClient {
    std::map<std::string, std::string> files;  // Adresse -> Inhalt; fehlt sie, kommt 404
    std::vector<std::string> asked;
    medic::HttpResponse get(const std::string& url, std::size_t, int) override {
        asked.push_back(url);
        medic::HttpResponse r;
        auto it = files.find(url);
        r.status = it == files.end() ? 404 : 200;
        if (it != files.end()) r.body = it->second;
        return r;
    }
};

// Hinweis auf neue Regeln (libmedic/rule_latest.hpp): beim Start holt die App latest.json samt Signatur, nur mit Regel-Download UND Hinweis an.
void rule_hint_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    const ErrorCodeSet codes = load_error_codes_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/error_codes.json");
    medic::Ed25519Seed seed, other_seed;
    seed.fill(0x44);
    other_seed.fill(0x55);
    const medic::Ed25519KeyPair key = medic::ed25519_keypair_from_seed(seed), other = medic::ed25519_keypair_from_seed(other_seed);
    const std::vector<medic::TrustedKey> trusted = {medic::make_trusted_key(key.pk)};
    const std::string base = "http://192.0.2.10:8000/regeln/";
    auto spit = [](const fs::path& p, const std::string& t) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary | std::ios::trunc) << t;
    };
    auto clock = [] { return std::string("20261221T100000Z"); };
    struct Out {
        bool news;
        std::vector<std::string> asked;
        std::vector<std::uint32_t> pixels;
    };
    // Ein Start: App ohne Anzeige-Hook holt den Hinweis gleich im ersten update() (wie die Tests des Regel-Downloads)
    auto probe = [&](const std::string& extra_cfg, const std::string& latest, const std::string& sig, bool with_http = true) {
        TempCopy t("b2_pos");
        spit(t.dir / "fs/data/ps5medic/config.ini", "update_url=" + base + "\n" + extra_cfg);
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        LocalService svc(*platform, rules, clock);
        svc.set_error_codes(codes);
        ScriptedHttp http;
        if (!latest.empty()) http.files[base + "latest.json"] = latest;
        if (!sig.empty()) http.files[base + "latest.json.sig"] = sig;
        if (with_http) svc.set_http_client(&http);
        svc.set_trusted_keys(trusted);
        App app(svc);
        Canvas cv(App::kWidth, App::kHeight);
        app.update();
        app.render(cv);
        Out o{app.rules_news(), http.asked, {}};
        o.pixels.assign(cv.data(), cv.data() + static_cast<std::size_t>(App::kWidth) * App::kHeight);
        return o;
    };
    auto signed_latest = [&](const std::string& r, const std::string& c, const medic::Ed25519KeyPair& k) {
        const std::string text = medic::make_latest_json(r, c);
        return std::make_pair(text, medic::make_signature_file(k, text));
    };
    const std::vector<std::string> both = {base + "latest.json", base + "latest.json.sig"};
    const std::string cur = rules.db_version, cur_codes = codes.db_version;

    const auto newer = signed_latest("2099.01.01", cur_codes, key);
    const Out a = probe("", newer.first, newer.second);
    CHECK(a.news && a.asked == both, "Hinweis: neuere Regeln -> Hinweis; gefragt wird nur nach latest.json und latest.json.sig");
    const auto same = signed_latest(cur, cur_codes, key);
    const Out b = probe("", same.first, same.second);
    CHECK(!b.news && b.asked == both, "Hinweis: gleicher Stand -> kein Hinweis");
    CHECK(a.pixels != b.pixels, "Hinweis: der Startbildschirm sieht mit Hinweis anders aus (Zeile und Punkt an \"Mehr\")");
    const auto older = signed_latest("2020.01.01", "2020.01.01", key);
    CHECK(!probe("", older.first, older.second).news, "Hinweis: aeltere Angabe (altes, echtes latest.json) -> kein Hinweis");
    const auto codes_new = signed_latest(cur, "2099.01.01", key);
    CHECK(probe("", codes_new.first, codes_new.second).news, "Hinweis: nur die Fehlercodes sind neuer -> Hinweis");
    const auto no_codes = signed_latest("2099.01.01", "", key);
    CHECK(probe("", no_codes.first, no_codes.second).news, "Hinweis: latest.json ohne Fehlercodes ist gueltig");
    const auto forged = signed_latest("2099.01.01", "", other);
    CHECK(!probe("", forged.first, forged.second).news, "Hinweis: Signatur eines fremden Schluessels -> kein Hinweis");
    CHECK(!probe("", newer.first + " ", newer.second).news, "Hinweis: veraenderte Datei -> kein Hinweis");
    CHECK(!probe("", newer.first, "").news && probe("", newer.first, "").asked == both, "Hinweis: ohne .sig -> kein Hinweis");
    const Out nofile = probe("", "", "");
    CHECK(!nofile.news && nofile.asked.size() == 1 && nofile.asked[0] == base + "latest.json", "Hinweis: latest.json fehlt (404) -> still, ohne zweite Anfrage");
    const Out off = probe("rule_hint=off\n", newer.first, newer.second);
    CHECK(!off.news && off.asked.empty(), "Hinweis: Einstellung aus -> kein Netzzugriff");
    const Out nodl = probe("rule_download=off\n", newer.first, newer.second);
    CHECK(!nodl.news && nodl.asked.empty(), "Hinweis: Regel-Download aus -> kein Netzzugriff");
    CHECK(!probe("", newer.first, newer.second, /*with_http=*/false).news, "Hinweis: ohne Netz-Client -> kein Hinweis, kein Absturz");

    {  // nicht vor dem Startbild; nur einmal je Sitzung
        TempCopy t("b2_pos");
        spit(t.dir / "fs/data/ps5medic/config.ini", "update_url=" + base + "\n");
        auto platform = make_snapshot_platform(t.dir.string(), true);
        LocalService svc(*platform, rules, clock);
        svc.set_error_codes(codes);
        ScriptedHttp http;
        http.files[base + "latest.json"] = newer.first;
        http.files[base + "latest.json.sig"] = newer.second;
        svc.set_http_client(&http);
        svc.set_trusted_keys(trusted);
        App app(svc);
        Canvas splash(App::kWidth, App::kHeight);
        app.show_splash(splash);
        app.update();
        CHECK(http.asked.empty() && !app.rules_news(), "Hinweis: waehrend des Startbilds noch kein Abruf");
        for (int i = 0; i < 200; ++i) app.update();
        CHECK(app.rules_news() && http.asked == both, "Hinweis: nach dem Startbild geholt, genau einmal");
    }
    {  // mit Anzeige (Hintergrund-Thread): der Hinweis erscheint ohne Tastendruck, die App wartet nicht darauf
        TempCopy t("b2_pos");
        spit(t.dir / "fs/data/ps5medic/config.ini", "update_url=" + base + "\n");
        auto platform = make_snapshot_platform(t.dir.string(), true);
        LocalService svc(*platform, rules, clock);
        svc.set_error_codes(codes);
        ScriptedHttp http;
        http.files[base + "latest.json"] = newer.first;
        http.files[base + "latest.json.sig"] = newer.second;
        svc.set_http_client(&http);
        svc.set_trusted_keys(trusted);
        {
            App app(svc);
            app.set_redraw_hook([] {});
            app.update();
            bool seen = false;
            for (int i = 0; i < 500 && !seen; ++i) {
                app.update();
                seen = app.rules_news();
                if (!seen) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            CHECK(seen && !app.animating(), "Hinweis: im Hintergrund geholt, danach keine Animation mehr");
            CHECK(http.asked == both, "Hinweis: auch im Thread nur die zwei Dateien");
        }
        App quick(svc);  // beenden, solange der Abruf noch laeuft: der Destruktor wartet darauf, nichts haengt
        quick.set_redraw_hook([] {});
        quick.update();
    }
    {  // nach der Installation der neuen Regeln gilt der Hinweis nicht mehr
        TempCopy t("b2_pos");
        json nj = json::parse(slurp(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json"));
        nj["db_version"] = "2099.01.01";
        const std::string new_text = nj.dump(2) + "\n";
        spit(t.dir / "fs/data/ps5medic/config.ini", "update_url=" + base + "\n");
        auto platform = make_snapshot_platform(t.dir.string(), true);
        LocalService svc(*platform, rules, clock);
        svc.set_error_codes(codes);
        ScriptedHttp http;
        http.files[base + "latest.json"] = newer.first;
        http.files[base + "latest.json.sig"] = newer.second;
        http.files[base + "rules.json"] = new_text;
        http.files[base + "rules.json.sig"] = medic::make_signature_file(key, new_text);
        svc.set_http_client(&http);
        svc.set_trusted_keys(trusted);
        App app(svc);
        Canvas cv(App::kWidth, App::kHeight);
        app.update();
        CHECK(app.rules_news(), "Hinweis: vor dem Update angezeigt");
        more_open(app, 2);
        press(app, {Button::Square, Button::Cross});
        app.render(cv);
        app.update();
        app.render(cv);
        press(app, {Button::Cross});  // installieren
        app.render(cv);
        app.update();
        CHECK(!app.rules_news(), "Hinweis: nach der Installation der neuen Regeln verschwindet er");
    }
}

// Ganz durch: config.ini -> Quadrat -> Kreuz -> Pruefung der Signatur -> Kreuz installiert -> neue Regeln gelten.
void rules_download_service_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    json nj = json::parse(slurp(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json"));
    nj["db_version"] = "2026.12.09";
    const std::string new_text = nj.dump(2) + "\n";
    medic::Ed25519Seed seed;
    seed.fill(0x33);
    const medic::Ed25519KeyPair key = medic::ed25519_keypair_from_seed(seed);
    const std::vector<medic::TrustedKey> trusted = {medic::make_trusted_key(key.pk)};
    const std::string base = "http://192.0.2.10:8000/regeln/";
    auto spit = [](const fs::path& p, const std::string& t) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary | std::ios::trunc) << t;
    };
    auto clock = [] { return std::string("20261109T140000Z"); };
    auto go_to_update = [](App& app) {
        more_open(app, 2);
    };

    {  // gueltig signiert: angeboten und installiert
        TempCopy t("b2_pos");
        spit(t.dir / "fs/data/ps5medic/config.ini", "update_url=" + base + "\nrule_hint=off\n");  // der Hinweis-Abruf hat einen eigenen Test (rule_hint_tests)
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        LocalService svc(*platform, rules, clock);
        ScriptedHttp http;
        http.files[base + "rules.json"] = new_text;
        http.files[base + "rules.json.sig"] = medic::make_signature_file(key, new_text);
        svc.set_http_client(&http);
        svc.set_trusted_keys(trusted);
        App app(svc);
        Canvas cv(App::kWidth, App::kHeight);
        go_to_update(app);
        press(app, {Button::Square});
        app.render(cv);
        CHECK(http.asked.empty(), "Download-E2E: die Rueckfrage allein benutzt das Netz nicht");
        press(app, {Button::Cross});
        app.render(cv);
        app.update();
        CHECK(http.asked.size() == 3 && http.asked[0] == base + "rules.json" && http.asked[1] == base + "rules.json.sig" && http.asked[2] == base + "error_codes.json",
              "Download-E2E: rules.json, rules.json.sig und die Anfrage nach error_codes.json (404), nicht mehr");
        CHECK(!fs::exists(t.dir / "fs/data/ps5medic/knowledge/rules.json"), "Download-E2E: bis zur Bestaetigung bleiben die aktiven Regeln unberuehrt");
        app.render(cv);
        const auto offer = svc.check_rule_update();
        CHECK(offer.state == RuleUpdateOffer::State::Ready && offer.auth == "signature" && offer.signed_by == medic::key_id_of(key.pk), "Download-E2E: Angebot ist signiert");
        press(app, {Button::Cross});
        app.render(cv);
        CHECK(slurp(t.dir / "fs/data/ps5medic/knowledge/rules.json") == new_text && svc.run_check().rules_version == "2026.12.09", "Download-E2E: Kreuz installiert, die neuen Regeln gelten sofort");
    }
    {  // untergeschobene Datei: Signatur passt nicht -> abgelehnt, nichts installiert
        TempCopy t("b2_pos");
        spit(t.dir / "fs/data/ps5medic/config.ini", "update_url=" + base + "\nrule_hint=off\n");  // der Hinweis-Abruf hat einen eigenen Test (rule_hint_tests)
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        LocalService svc(*platform, rules, clock);
        ScriptedHttp http;
        const std::string evil = new_text + " ";
        http.files[base + "rules.json"] = evil;
        http.files[base + "rules.json.sig"] = medic::make_signature_file(key, new_text);
        svc.set_http_client(&http);
        svc.set_trusted_keys(trusted);
        App app(svc);
        Canvas cv(App::kWidth, App::kHeight);
        go_to_update(app);
        press(app, {Button::Square, Button::Cross});
        app.render(cv);
        app.update();
        app.render(cv);
        const auto offer = svc.check_rule_update();
        CHECK(offer.state != RuleUpdateOffer::State::Ready && !fs::exists(t.dir / "fs/data/ps5medic/knowledge/update/rules.json"),
              "Download-E2E: veraenderte Datei wird schon beim Herunterladen abgelehnt, nichts liegt im Update-Ordner");
        press(app, {Button::Cross});
        CHECK(!fs::exists(t.dir / "fs/data/ps5medic/knowledge/rules.json") && svc.run_check().rules_version == rules.db_version && !svc.install_rule_update().ok,
              "Download-E2E: abgelehnte Datei laesst sich nicht installieren, alte Regeln gelten");
    }
    {  // ohne Netz-Client (PC-Vorschau) und ohne Adresse
        TempCopy t("b2_pos");
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        LocalService svc(*platform, rules, clock);
        CHECK(svc.rule_update_url() == medic::kDefaultUpdateUrl && svc.download_rule_update().error == "no_network", "Download-E2E: ohne Adresse gilt die Standardadresse, ohne Netz-Client kein Abruf");
        spit(t.dir / "fs/data/ps5medic/config.ini", "update_url=" + base + "\nrule_hint=off\n");  // der Hinweis-Abruf hat einen eigenen Test (rule_hint_tests)
        CHECK(svc.rule_update_url() == base && svc.download_rule_update().error == "no_network", "Download-E2E: ohne Netz-Client kein Abruf, Kennung no_network");
    }
}

void report_service_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    auto clock = [] { return std::string("20261108T130000Z"); };
    const std::string report_file = "fs/data/ps5medic/reports/report_20261108T130000Z.md";

    {  // schreibbar: genau eine Datei im Berichtsordner, sonst bleibt alles wie es war
        TempCopy t("b2_pos");
        const auto before = full_tree(t.dir);
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        LocalService svc(*platform, rules, clock);
        svc.run_check();
        const ReportResult r = svc.make_report(ReportLang::En);
        CHECK(r.saved && r.error.empty() && r.path == "/data/ps5medic/reports/report_20261108T130000Z.md", "Bericht: gespeichert unter dem Zeitstempel-Namen");
        const std::string content = fs::exists(t.dir / report_file) ? slurp(t.dir / report_file) : std::string();
        CHECK(content.find("# PS5 Medic – Report") != std::string::npos && content.find("smp.parentheses_in_pfs_name") != std::string::npos &&
                  content.find("Firmware: 4.03") != std::string::npos,
              "Bericht: Datei enthaelt Kopf, Befund und Firmware (Englisch)");
        std::vector<std::string> added;
        for (auto& p : full_tree(t.dir))
            if (!before.count(p)) added.push_back(p);
        const bool only_reports = std::all_of(added.begin(), added.end(), [](const std::string& p) {
            return p == "fs/data/ps5medic" || p.rfind("fs/data/ps5medic/reports", 0) == 0 || p == "fs/data/ps5medic/last_facts.json";
        });
        CHECK(only_reports && std::find(added.begin(), added.end(), report_file) != added.end(), "Bericht: es kommt nur eine Datei unter /data/ps5medic/reports/ hinzu");
        CHECK(r.qr_text.find("Report: /data/ps5medic/reports/report_20261108T130000Z.md") != std::string::npos && !r.truncated, "Bericht: QR-Text nennt die Datei");
        CHECK(r.qr_text.find("smp.parentheses_in_pfs_name") != std::string::npos, "Bericht: QR-Text nennt die Befunde");
    }
    {  // nur lesend (z. B. PC-Vorschau): nichts wird geschrieben, den QR-Text gibt es trotzdem
        TempCopy t("b2_pos");
        const auto before = full_tree(t.dir);
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/false);
        LocalService svc(*platform, rules, clock);
        svc.run_check();
        const ReportResult r = svc.make_report(ReportLang::De);
        CHECK(!r.saved && r.error == "no_write" && r.path.empty() && !r.qr_text.empty() && full_tree(t.dir) == before, "Bericht: ohne Schreibzugriff wird nichts geschrieben");
        CHECK(r.qr_text.find("Bericht:") == std::string::npos, "Bericht: kein Dateipfad im QR-Text, wenn nichts gespeichert wurde");
    }
    {  // kaputte Uhr: kein Pfad, nichts geschrieben (der Pfad entsteht nur aus einem gueltigen Zeitstempel)
        TempCopy t("b2_pos");
        const auto before = full_tree(t.dir);
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        LocalService svc(*platform, rules, [] { return std::string("../../etc/x"); });
        svc.run_check();
        const ReportResult r = svc.make_report(ReportLang::De);
        CHECK(!r.saved && r.path.empty() && full_tree(t.dir) == before, "Bericht: ungueltiger Zeitstempel schreibt nichts");
    }
    {  // UI: englische Oberflaeche -> englischer Bericht; auch ohne Befunde moeglich
        FakeService svc;
        svc.result.fw = "12.00";
        App app(svc, Lang::En);
        Canvas cv(App::kWidth, App::kHeight);
        run_check_via_ui(app, cv);
        press(app, {Button::Square});
        CHECK(app.screen() == App::Screen::Report && svc.reports == 1 && svc.last_report_lang == ReportLang::En, "Bericht: Englisch und ohne Befunde");
        app.render(cv);
    }
}

// ---- Steuerung: linker Stick, Steuerkreuz-Wiederholung, L1/R1 ------------------------------------

using Buttons = std::vector<Button>;

void pad_nav_tests() {
    {  // Stick: Schwelle, sofortiger Schritt, Wiederholung nur fuer Hoch/Runter
        PadNav n;
        Buttons out;
        n.stick(0, 15000, 0, out);
        n.poll(1000, out);
        CHECK(out.empty(), "Stick: Ausschlag unter der Schwelle (Drift) loest nichts aus");
        n.stick(0, 20000, 1000, out);
        CHECK(out == Buttons{Button::Down}, "Stick: nach unten loest sofort einen Schritt aus");
        out.clear();
        n.poll(1299, out);
        CHECK(out.empty(), "Stick: vor Ablauf der Wartezeit keine Wiederholung");
        n.poll(1300, out);
        CHECK(out == Buttons{Button::Down}, "Stick: gehalten wiederholt Runter nach 300 ms");
        out.clear();
        n.poll(1340, out);
        CHECK(out.empty(), "Stick: Wiederholung im Takt, nicht in jedem Bild");
        n.poll(1370, out);
        CHECK(out == Buttons{Button::Down}, "Stick: danach alle 70 ms");
        out.clear();
        n.stick(0, 10000, 1380, out);  // Hysterese: zwischen kOff und kOn bleibt er gedrueckt
        n.poll(1450, out);
        CHECK(out == Buttons{Button::Down}, "Stick: Hysterese haelt die Richtung bei leichtem Zurueckgehen");
        out.clear();
        n.stick(0, 5000, 1460, out);
        n.poll(2000, out);
        CHECK(out.empty(), "Stick: losgelassen, keine Wiederholung mehr");
        n.stick(0, -30000, 2100, out);
        CHECK(out == Buttons{Button::Up}, "Stick: nach oben (Y negativ)");
    }
    {  // Zurueckfedern beim Loslassen: zwischen kOff und kOn darf keine NEUE Richtung entstehen
        PadNav n;
        Buttons out;
        n.stick(30000, 0, 100, out);
        CHECK(out == Buttons{Button::Right}, "Stick: nach rechts");
        out.clear();
        n.stick(8000, 9500, 120, out);  // Down waere nur 9500 > kOff, aber unter kOn
        n.poll(500, out);
        CHECK(out.empty(), "Stick: beim Zurueckfedern keine neue Richtung unterhalb von kOn");
        n.stick(0, 20000, 600, out);
        CHECK(out == Buttons{Button::Down}, "Stick: eine echte neue Richtung (ueber kOn) zaehlt weiter");
    }
    {  // Links/Rechts: genau ein Schritt, keine Wiederholung (in den Einstellungen wuerde sonst die Sprache flackern)
        PadNav n;
        Buttons out;
        n.stick(-25000, 0, 0, out);
        n.poll(5000, out);
        n.poll(5200, out);
        CHECK(out == Buttons{Button::Left}, "Stick: links ist ein einzelner Schritt");
        out.clear();
        n.stick(0, 0, 5300, out);
        n.stick(25000, 3000, 5400, out);
        CHECK(out == Buttons{Button::Right}, "Stick: rechts");
    }
    {  // Diagonale: nur die staerkere Achse zaehlt; Richtungswechsel loest neu aus
        PadNav n;
        Buttons out;
        n.stick(20000, 22000, 0, out);
        CHECK(out == Buttons{Button::Down}, "Stick: Diagonale waehlt die staerkere Achse");
        out.clear();
        n.stick(26000, 22000, 10, out);
        CHECK(out == Buttons{Button::Right}, "Stick: Richtungswechsel loest sofort aus");
        out.clear();
        n.stick(-32768, 0, 20, out);  // kleinster moeglicher Achsenwert
        CHECK(out == Buttons{Button::Left}, "Stick: Extremwert -32768 ist gueltig");
    }
    {  // Steuerkreuz: sofort, Vorrang vor dem Stick, Wiederholung beim Halten
        PadNav n;
        Buttons out;
        n.dpad(Button::Down, true, 0, out);
        CHECK(out == Buttons{Button::Down}, "Kreuz: Druck loest sofort aus (auch ohne Bild dazwischen)");
        n.dpad(Button::Down, false, 10, out);
        n.poll(2000, out);
        CHECK(out == Buttons{Button::Down}, "Kreuz: kurzes Antippen ergibt genau einen Schritt");
        out.clear();
        n.dpad(Button::Down, true, 3000, out);
        out.clear();
        n.poll(3300, out);
        n.poll(3370, out);
        CHECK(out == (Buttons{Button::Down, Button::Down}), "Kreuz: gehalten wiederholt");
        out.clear();
        n.dpad(Button::Down, false, 3520, out);
        n.poll(4000, out);
        CHECK(out.empty(), "Kreuz: losgelassen hoert die Wiederholung auf");
    }
    {  // Kreuz hat Vorrang vor dem Stick; nach dem Loslassen kein Extra-Schritt
        PadNav n;
        Buttons out;
        n.stick(0, 30000, 0, out);
        out.clear();
        n.dpad(Button::Up, true, 100, out);
        CHECK(out == Buttons{Button::Up}, "Kreuz: hat Vorrang vor dem Stick");
        out.clear();
        n.dpad(Button::Up, false, 150, out);
        CHECK(out.empty(), "Kreuz: Loslassen loest keinen Schritt des noch gehaltenen Sticks aus");
        n.poll(600, out);
        CHECK(out == Buttons{Button::Down}, "Kreuz: der gehaltene Stick laeuft danach weiter");
    }
    {  // Zwei Kreuz-Tasten: die zuletzt gedrueckte gilt, beim Loslassen faellt sie auf die andere zurueck
        PadNav n;
        Buttons out;
        n.dpad(Button::Up, true, 0, out);
        n.dpad(Button::Down, true, 5, out);
        CHECK(out == (Buttons{Button::Up, Button::Down}), "Kreuz: zuletzt gedrueckte Richtung gilt");
        out.clear();
        n.dpad(Button::Down, false, 10, out);
        CHECK(out.empty(), "Kreuz: Rueckfall auf die noch gehaltene Taste ohne Extra-Schritt");
    }
    {  // Fremde Tasten und Zuruecksetzen
        PadNav n;
        Buttons out;
        n.dpad(Button::Cross, true, 0, out);
        n.dpad(Button::L1, true, 0, out);
        n.poll(10000, out);
        CHECK(out.empty(), "Kreuz: nur Richtungstasten werden verarbeitet (Stick und Nav loesen nie Kreuz/Kreis aus)");
        n.stick(0, 30000, 0, out);
        out.clear();
        n.reset();
        n.poll(10000, out);
        CHECK(out.empty(), "reset: nichts bleibt gedrueckt");
        n.stick(0, 30000, 10000, out);
        CHECK(out == Buttons{Button::Down}, "reset: der Stick funktioniert danach wieder");
    }
}

void shoulder_and_stick_flow_tests() {
    FakeService svc;
    svc.result.findings = {mk_finding("a.crit", Severity::Critical, true), mk_finding("b.warn", Severity::Warning, false), mk_finding("c.info", Severity::Info, true)};
    svc.plan = mk_plan();
    Canvas cv(App::kWidth, App::kHeight);
    Strings::missing().clear();

    {  // Start: L1/R1 wie Hoch/Runter, Links/Rechts zwischen den vier Kacheln
        App a(svc);
        press(a, {Button::R1, Button::Cross});
        CHECK(a.screen() == App::Screen::Running, "Start: R1 waehlt die erste Kachel (Spiele); ohne Check-up wird erst geprueft");
        a.render(cv);
        a.update();
        CHECK(a.screen() == App::Screen::GameList, "Start: Spiele zeigt nach dem Check-up die Liste");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Start, "Start: Kreis aus den Spielen");
        press(a, {Button::L1, Button::L1, Button::R1, Button::R1, Button::Cross, Button::Square});
        CHECK(a.screen() == App::Screen::History, "Start: R1 zweimal waehlt Verlauf (Quadrat dort: Journal)");
        press(a, {Button::Circle, Button::Circle, Button::Right, Button::Cross});
        CHECK(a.screen() == App::Screen::PadTest, "Start: Rechts springt von Verlauf zur Kachel Controller-Test");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Start, "Start: Kreis im Einstieg des Controller-Tests fuehrt zur Startseite");
        press(a, {Button::Right, Button::Cross});
        CHECK(a.screen() == App::Screen::Maintenance, "Start: Rechts springt von Controller-Test zu Mehr");
        press(a, {Button::Circle, Button::Left, Button::Left, Button::Cross});
        CHECK(a.screen() == App::Screen::CheckList, "Start: Links springt von Mehr ueber den Controller-Test zu Verlauf");
        press(a, {Button::Circle, Button::L1, Button::L1, Button::L1, Button::Left, Button::Right, Button::Cross});
        CHECK(a.screen() == App::Screen::Findings, "Start: oben (Statusfeld) bleiben Links/Rechts wirkungslos; Kreuz oeffnet die Befunde");
    }
    {  // Einstellungen: ueber Mehr
        App a(svc);
        more_open(a, 6);
        CHECK(a.screen() == App::Screen::Settings, "Einstellungen offen (unter Mehr)");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Maintenance, "Einstellungen: Kreis fuehrt zurueck zu Mehr");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Start && !a.quit_requested(), "Mehr: Kreis fuehrt ins Startbild");
    }
    {  // Einstellungen: nur die Sprache (das Regel-Update liegt unter Mehr, nicht doppelt hier)
        App a(svc);
        more_open(a, 6);
        CHECK(a.screen() == App::Screen::Settings, "Einstellungen offen");
        press(a, {Button::Up, Button::R1});
        CHECK(a.screen() == App::Screen::Settings, "Einstellungen: Hoch/R1 oeffnen kein Regel-Update");
        press(a, {Button::Right});
        CHECK(a.lang() == Lang::En, "Einstellungen: Rechts wechselt die Sprache");
    }
    {  // Einstellungen: Zeilen wechseln, Werte speichern
        FakeService s2;
        s2.result = svc.result;
        App a(s2);
        Canvas cv2(App::kWidth, App::kHeight);
        more_open(a, 6);
        a.render(cv2);
        press(a, {Button::Down, Button::Right});  // Zeile 2: Textgroesse
        CHECK(s2.saved["text_size"] == "large" && Font::large(), "Einstellungen: Textgroesse gross wird gespeichert und gilt sofort");
        a.render(cv2);  // grosse Schrift: kein Absturz, Bildschirm bleibt
        press(a, {Button::Cross});
        CHECK(s2.saved["text_size"] == "normal" && !Font::large(), "Einstellungen: Kreuz schaltet zurueck");
        press(a, {Button::Down, Button::Right});  // Kontrast
        CHECK(s2.saved["contrast"] == "high", "Einstellungen: hoher Kontrast gespeichert");
        a.render(cv2);
        press(a, {Button::Down, Button::Right, Button::Right});  // Zeitzone +2 h
        CHECK(s2.saved["utc_offset"] == "120", "Einstellungen: Zeitzone in Stunden");
        press(a, {Button::R1, Button::L1, Button::L1, Button::Left});
        CHECK(s2.saved["utc_offset"] == "45", "Einstellungen: L1/R1 stellen Viertelstunden (120 + 15 - 15 - 15 - 60)");
        a.render(cv2);
        press(a, {Button::Down, Button::Cross});  // Check-up beim Start
        CHECK(s2.saved["autostart_check"] == "on", "Einstellungen: Check-up beim Start gespeichert");
        press(a, {Button::Down, Button::Cross});  // Regel-Download
        CHECK(s2.saved["rule_download"] == "off", "Einstellungen: Regel-Download aus gespeichert");
        press(a, {Button::Down, Button::Cross});  // Auf neue Regeln hinweisen
        CHECK(s2.saved["rule_hint"] == "off", "Einstellungen: Hinweis auf neue Regeln aus gespeichert");
        press(a, {Button::Down, Button::Cross});  // Netztest
        CHECK(s2.saved["net_test"] == "off", "Einstellungen: Netztest aus gespeichert");
        press(a, {Button::Down, Button::Cross});  // Quelle: ohne eigene Adresse nichts umzuschalten
        CHECK(s2.saved.count("update_source") == 0, "Einstellungen: ohne eigene Adresse gibt es keine Quelle zu wechseln");
        press(a, {Button::Down, Button::Cross});  // Ausgeblendete Befunde: noch kein Check-up
        CHECK(a.screen() == App::Screen::Settings, "Einstellungen: ausgeblendete Befunde ohne Check-up oeffnen nichts");
        press(a, {Button::Down, Button::Cross, Button::Right});  // Sicherungen: nur Anzeige
        CHECK(a.screen() == App::Screen::Settings, "Einstellungen: Sicherungen sind nur eine Anzeige");
        a.render(cv2);
        press(a, {Button::Down});
        for (int i = 0; i < 12; ++i) press(a, {Button::Up});
        press(a, {Button::Cross});  // Zeile 0 (Sprache) wechselt weiter
        CHECK(a.lang() != Lang::De, "Einstellungen: ganz oben wechselt Kreuz die Sprache");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Maintenance, "Einstellungen: Kreis zurueck");
        App fresh(svc);  // Standardansicht wieder herstellen (Schrift und Farben sind global)
        fresh.render(cv2);
        CHECK(!Font::large(), "Einstellungen: eine App mit Standardwerten setzt die normale Schrift wieder");
    }
    {  // Einstellungen: eigene Quelle umschalten, Speichern schlaegt fehl
        FakeService s3;
        s3.cfg.custom_url = "http://example.test/rules/";
        s3.cfg.custom_source = true;
        s3.cfg.effective_url = s3.cfg.custom_url;
        App a(s3);
        more_open(a, 6);
        for (int i = 0; i < 8; ++i) press(a, {Button::Down});  // Quelle
        press(a, {Button::Cross});
        CHECK(s3.saved["update_source"] == "default", "Einstellungen: Standardquelle gewaehlt");
        press(a, {Button::Cross});
        CHECK(s3.saved["update_source"] == "custom", "Einstellungen: eigene Quelle wieder gewaehlt");
        s3.save_ok = false;
        press(a, {Button::Up, Button::Cross});  // Netztest: Speichern scheitert -> Schalter bleibt, wie er war
        Canvas cv3(App::kWidth, App::kHeight);
        a.render(cv3);
        CHECK(a.screen() == App::Screen::Settings && s3.saved["net_test"].empty(), "Einstellungen: Netzschalter ohne Speichern aendert nichts");
    }
    {  // Einstellungen: Check-up beim Start
        FakeService s4;
        s4.cfg.autostart_check = true;
        App a(s4);
        a.update();
        CHECK(a.screen() == App::Screen::Running, "Check-up beim Start: der Check-up beginnt");
        FakeService s5;
        App b(s5);
        b.update();
        CHECK(b.screen() == App::Screen::Start, "Check-up beim Start: aus = nichts passiert");
    }
    {  // Regel-Download aus: Quadrat holt nichts
        FakeService s6;
        s6.cfg.rule_download = false;
        App a(s6);
        more_open(a, 2);
        CHECK(a.screen() == App::Screen::RulesUpdate, "Regel-Download aus: Regel-Update offen");
        Canvas cv6(App::kWidth, App::kHeight);
        a.render(cv6);
        press(a, {Button::Square, Button::Cross});
        CHECK(s6.downloads == 0 && a.screen() == App::Screen::RulesUpdate, "Regel-Download aus: Quadrat und Kreuz holen nichts");
    }
    {  // Details: zwischen den Befunden blaettern
        App a(svc);
        run_check_via_ui(a, cv);
        press(a, {Button::Cross});
        CHECK(a.screen() == App::Screen::Detail && a.selected() == 0, "Details: offen beim ersten Befund");
        press(a, {Button::R1});
        CHECK(a.screen() == App::Screen::Detail && a.selected() == 1, "Details: R1 zeigt den naechsten Befund");
        press(a, {Button::Right, Button::Right});
        CHECK(a.selected() == 2, "Details: Rechts blaettert weiter und stoppt am letzten Befund");
        a.render(cv);
        press(a, {Button::L1});
        CHECK(a.selected() == 1, "Details: L1 zeigt den vorherigen Befund");
        press(a, {Button::Left, Button::Left, Button::Left});
        CHECK(a.selected() == 0 && a.screen() == App::Screen::Detail, "Details: Links stoppt am ersten Befund");
        const int plans = svc.plans;
        press(a, {Button::R1, Button::Triangle});  // Befund 1 hat keine Reparatur
        CHECK(a.screen() == App::Screen::Detail && svc.plans == plans, "Details: Reparatur gilt dem angezeigten Befund (ohne Fix passiert nichts)");
        press(a, {Button::R1, Button::Triangle});  // Befund 2 hat eine
        CHECK(a.screen() == App::Screen::FixPreview && svc.plans == plans + 1, "Details: Reparatur gilt dem angezeigten Befund (mit Fix kommt die Vorschau)");
        press(a, {Button::Circle, Button::Circle});
        CHECK(a.screen() == App::Screen::Findings && a.selected() == 2, "Details: die Liste steht danach beim zuletzt gezeigten Befund");
    }
    {  // Wartung und Reparaturen: neue Kacheln im Startbild
        FakeService svc2;
        svc2.result.findings = {mk_finding("rule.a", Severity::Warning, false), mk_finding("rule.b", Severity::Warning, true)};
        App a(svc2);
        start_open(a, 4);  // Kachel 4: Mehr
        CHECK(a.screen() == App::Screen::Maintenance, "Wartung: Kachel oeffnet den Bereich");
        a.render(cv);
        press(a, {Button::Down, Button::Down, Button::Cross});  // Regeln aktualisieren (dritter Eintrag)
        CHECK(a.screen() == App::Screen::RulesUpdate, "Wartung: dritter Eintrag oeffnet das Regel-Update");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Maintenance, "Wartung: Kreis fuehrt aus dem Unterbildschirm zurueck in die Wartung");
        press(a, {Button::Up, Button::Cross});  // Selbsttest (zweiter Eintrag)
        CHECK(a.screen() == App::Screen::SelfTest, "Wartung: zweiter Eintrag oeffnet den Selbsttest");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Maintenance, "Wartung: aus dem Selbsttest zurueck in die Wartung");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Start, "Wartung: Kreis fuehrt ins Startbild");

        // Reparaturen: ohne Check-up erst pruefen, dann die Liste; nur der Befund mit Fix steht darin
        more_open(a, 0);  // Mehr: erster Eintrag, Reparaturen
        CHECK(a.screen() == App::Screen::Running, "Reparaturen: ohne Check-up wird erst geprueft");
        a.render(cv);
        a.update();
        CHECK(a.screen() == App::Screen::Repairs, "Reparaturen: nach dem Check-up die Liste");
        a.render(cv);
        const int plans = svc2.plans;
        press(a, {Button::Cross});
        CHECK(a.screen() == App::Screen::FixPreview && svc2.plans == plans + 1, "Reparaturen: Kreuz zeigt die Vorschau des gewaehlten Befunds");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Repairs, "Reparaturen: Abbrechen fuehrt zurueck in die Liste");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Maintenance, "Reparaturen: Kreis fuehrt zurueck zu Mehr");
    }
    {  // Befundliste: seitenweise
        FakeService big;
        for (int i = 0; i < 25; ++i) big.result.findings.push_back(mk_finding("rule." + std::to_string(i), Severity::Warning, false));
        App a(big);
        run_check_via_ui(a, cv);
        press(a, {Button::L1});
        CHECK(a.selected() == 0, "Liste: L1 auf der ersten Seite bleibt oben");
        press(a, {Button::R1});
        CHECK(a.selected() == 6, "Liste: R1 blaettert eine Seite (6 Zeilen)");
        a.render(cv);
        press(a, {Button::Down});
        press(a, {Button::R1});
        CHECK(a.selected() == 13, "Liste: R1 behaelt die Zeile auf der Seite bei");
        for (int i = 0; i < 10; ++i) a.handle(Button::R1);
        CHECK(a.selected() == 24, "Liste: R1 endet beim letzten Befund");
        a.render(cv);
        press(a, {Button::L1});
        CHECK(a.selected() == 18, "Liste: L1 geht eine Seite zurueck");
        for (int i = 0; i < 10; ++i) a.handle(Button::L1);
        CHECK(a.selected() == 0, "Liste: L1 endet beim ersten Befund");
        a.render(cv);
        press(a, {Button::Cross});
        CHECK(a.screen() == App::Screen::Detail && a.selected() == 0, "Liste: Kreuz oeffnet weiter den gewaehlten Befund");
    }
    {  // Kurze Liste: L1/R1 springen zum Anfang/Ende
        App a(svc);
        run_check_via_ui(a, cv);
        press(a, {Button::R1});
        CHECK(a.selected() == 2, "Liste: R1 in einer kurzen Liste springt zum Ende");
        press(a, {Button::L1});
        CHECK(a.selected() == 0, "Liste: L1 in einer kurzen Liste springt zum Anfang");
    }
    {  // Verlauf: seitenweise; die gewaehlte Zeile bestimmt, was rueckgaengig gemacht wird
        FakeService h;
        for (int i = 0; i < 14; ++i) {
            TxnInfo t = mk_history()[1];  // "undone"
            t.txn = "T" + std::to_string(i);
            t.state = i == 7 ? "applied" : "undone";  // die UI zeigt neueste zuerst: Index 7 steht an Position 6
            h.hist.push_back(t);
        }
        App a(h);
        start_open(a, 2);
        press(a, {Button::Square});
        CHECK(a.screen() == App::Screen::History, "Verlauf offen");
        press(a, {Button::R1, Button::Cross});
        CHECK(a.screen() == App::Screen::UndoConfirm, "Verlauf: R1 blaettert eine Seite (6 Zeilen) auf die 'applied'-Zeile");
        press(a, {Button::Cross});
        CHECK(h.undos == 1 && h.last_undo == "T7", "Verlauf: zurueckgenommen wird die gewaehlte Transaktion");
    }
    {  // Beschriftungen aller neuen Hinweise existieren in beiden Sprachen
        FakeService big;
        for (int i = 0; i < 25; ++i) big.result.findings.push_back(mk_finding("rule." + std::to_string(i), Severity::Info, true));
        for (int i = 0; i < 9; ++i) big.hist.push_back(mk_history()[1]);
        for (Lang l : {Lang::De, Lang::En}) {
            App a(big, l);
            run_check_via_ui(a, cv);
            a.render(cv);
            press(a, {Button::Cross});
            a.render(cv);
            press(a, {Button::Circle, Button::Circle});
            start_open(a, 2);
            a.render(cv);
        }
        CHECK(Strings::missing().empty(), "Hinweise: 'Seite' und 'Blaettern' gibt es in beiden Sprachen");
    }
    {  // Sicherheit: die Richtungstasten (also auch der Stick) bestaetigen und aendern nichts
        App a(svc);
        run_check_via_ui(a, cv);
        press(a, {Button::Triangle});
        CHECK(a.screen() == App::Screen::FixPreview, "Vorschau offen");
        PadNav n;
        Buttons out;
        n.stick(0, 30000, 0, out);
        n.stick(30000, 0, 10, out);
        n.stick(0, -30000, 20, out);
        n.poll(1000, out);
        for (Button b : out) a.handle(b);
        CHECK(a.screen() == App::Screen::FixPreview && svc.applies == 0, "Stick: bestaetigt keine Reparatur");
    }
}

// ---- Fehlercodes (Nachschlagen) ----------------------------------------------------

// n Codes; Code 0 hat viele lange Schritte (die Detailansicht muss scrollen), die uebrigen je einen kurzen.
ErrorCodeSet mk_errors(int n) {
    ErrorCodeSet s;
    s.db_version = "t";
    for (int i = 0; i < n; ++i) {
        ErrorCode c;
        char id[32];
        std::snprintf(id, sizeof id, "CE-1000%02d-1", i);
        c.id = id;
        c.title_de = "Titel " + c.id + " mit Umlauten äöü";
        c.title_en = "Title " + c.id;
        c.text_de = "Deutsche Erklärung zu " + c.id + ". Sie hat mehrere Sätze, damit der Umbruch greift. Dieser Satz ist der dritte.";
        c.text_en = "English explanation for " + c.id + ". It has several sentences so that wrapping applies. This is the third sentence.";
        const int steps = i == 0 ? 12 : 1;
        for (int k = 1; k <= steps; ++k) {
            c.steps_de.push_back("Schritt " + std::to_string(k) + ": ein längerer Satz, der sicher auf mehrere Zeilen umbricht, weil er viel Text enthält und die Zeile nur begrenzt breit ist.");
            c.steps_en.push_back("Step " + std::to_string(k) + ": a longer sentence that surely wraps onto several lines because it contains a lot of text and the line is only so wide.");
        }
        if (i == 1) {
            c.notes_de = {"Hinweis eins"};
            c.notes_en = {"Note one"};
            c.more_sources = {"https://example.org/weitere"};
        }
        c.source = "https://example.org/" + c.id;
        c.level = i % 3 == 2 ? "community" : "doc";
        s.codes.push_back(std::move(c));
    }
    return s;
}

std::uint64_t canvas_hash(const Canvas& c) {  // FNV-1a ueber alle Pixel
    std::uint64_t h = 1469598103934665603ull;
    const std::uint32_t* d = c.data();
    for (int i = 0; i < c.width() * c.height(); ++i) {
        h ^= d[i];
        h *= 1099511628211ull;
    }
    return h;
}

// Zeichnet das Zeichen mit der Schrift; sieht das Bild aus wie das Ersatzzeichen "?", fehlt das Glyph.
bool glyph_missing(const Font& f, const std::string& utf8) {
    if (utf8 == "?") return false;
    Canvas a(80, 60), b(80, 60);
    a.clear(rgb(0, 0, 0));
    b.clear(rgb(0, 0, 0));
    f.draw(a, 4, 4, utf8, rgb(255, 255, 255));
    f.draw(b, 4, 4, "?", rgb(255, 255, 255));
    return canvas_hash(a) == canvas_hash(b);
}

// Scrollt in der Detailansicht ganz nach unten und liefert die dort erreichte Zeile (0: der Text passt ohne Scrollen).
int scroll_to_end(App& a) {
    for (int i = 0; i < 300; ++i) a.handle(Button::Down);
    return a.error_scroll();
}

void open_error_codes_via_ui(App& a) { more_open(a, 5); }

void error_codes_flow_tests() {
    FakeService svc;
    svc.errors = mk_errors(12);
    Canvas cv(App::kWidth, App::kHeight);
    Strings::missing().clear();

    {  // vom Start erreichbar: Runter, Rechts, L1/R1; an den Raendern bleibt die Auswahl stehen
        App a(svc);
        open_error_codes_via_ui(a);
        CHECK(a.screen() == App::Screen::ErrorCodes && svc.error_loads >= 1, "Fehlercodes: Mehr, sechster Eintrag oeffnet die Liste");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Maintenance, "Fehlercodes: Kreis zurueck zu Mehr");
        press(a, {Button::Circle, Button::Up, Button::Cross});
        CHECK(a.screen() == App::Screen::Running, "Fehlercodes: Hoch bis zum Statusfeld, dort startet Kreuz den Check-up");
    }
    {  // Liste: Auswahl, Blaettern, Details, zurueck
        App a(svc);
        open_error_codes_via_ui(a);
        CHECK(a.error_selected() == 0, "Fehlercodes: Auswahl beginnt oben");
        press(a, {Button::Up});
        CHECK(a.error_selected() == 0, "Fehlercodes: oben bleibt die Auswahl oben");
        press(a, {Button::Down, Button::Down, Button::Down});
        CHECK(a.error_selected() == 3, "Fehlercodes: Runter waehlt den naechsten Code");
        a.render(cv);
        press(a, {Button::R1});
        CHECK(a.error_selected() > 3 && a.error_selected() <= 11, "Fehlercodes: R1 blaettert eine Seite weiter");
        press(a, {Button::R1});
        CHECK(a.error_selected() == 11, "Fehlercodes: R1 springt zum letzten Code");
        a.render(cv);
        press(a, {Button::Down, Button::Down});
        CHECK(a.error_selected() == 11, "Fehlercodes: unten bleibt die Auswahl unten");
        press(a, {Button::L1});
        CHECK(a.error_selected() < 11 && a.error_selected() >= 0, "Fehlercodes: L1 blaettert eine Seite zurueck");
        press(a, {Button::L1, Button::L1});
        CHECK(a.error_selected() == 0, "Fehlercodes: L1 springt zum ersten Code");

        press(a, {Button::Down, Button::Down, Button::Cross});
        CHECK(a.screen() == App::Screen::ErrorCodeDetail && a.error_selected() == 2 && a.error_scroll() == 0, "Fehlercodes: Kreuz zeigt die Details des gewaehlten Codes");
        a.render(cv);
        press(a, {Button::Right});
        CHECK(a.screen() == App::Screen::ErrorCodeDetail && a.error_selected() == 3, "Fehlercodes: Rechts blaettert zum naechsten Code");
        press(a, {Button::R1, Button::R1});
        CHECK(a.error_selected() == 5, "Fehlercodes: R1 blaettert ebenfalls");
        press(a, {Button::Left, Button::L1, Button::L1, Button::L1, Button::L1, Button::L1, Button::L1, Button::L1});
        CHECK(a.error_selected() == 0, "Fehlercodes: Links/L1 blaettern bis zum ersten Code und nicht weiter");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::ErrorCodes && a.error_selected() == 0, "Fehlercodes: Kreis in den Details geht zur Liste");
        press(a, {Button::Down, Button::Down, Button::Down, Button::Cross, Button::Right, Button::Circle});
        CHECK(a.screen() == App::Screen::ErrorCodes && a.error_selected() == 4, "Fehlercodes: die Liste behaelt die beim Blaettern erreichte Auswahl");
        a.render(cv);
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Maintenance && !a.quit_requested(), "Fehlercodes: Kreis in der Liste geht zurueck zu Mehr");
    }
    {  // Scrollen in den Details: nur wenn der Text nicht passt, stoppt am Ende, springt beim Blaettern zurueck
        App a(svc);
        open_error_codes_via_ui(a);
        press(a, {Button::Cross});
        CHECK(a.screen() == App::Screen::ErrorCodeDetail && a.error_selected() == 0, "Scrollen: Code mit vielen Schritten offen");
        a.render(cv);
        const std::uint64_t top = canvas_hash(cv);
        press(a, {Button::Up});
        CHECK(a.error_scroll() == 0, "Scrollen: oben bleibt die Ansicht oben");
        press(a, {Button::Down});
        CHECK(a.error_scroll() == 1, "Scrollen: Runter schiebt den Text um eine Zeile");
        a.render(cv);
        CHECK(canvas_hash(cv) != top, "Scrollen: die Anzeige aendert sich");
        const int end = scroll_to_end(a);
        CHECK(end > 5, "Scrollen: ein langer Eintrag laesst sich bis zum Ende scrollen (" + std::to_string(end) + ")");
        press(a, {Button::Down});
        CHECK(a.error_scroll() == end, "Scrollen: am Ende ist Schluss");
        a.render(cv);
        press(a, {Button::Up});
        CHECK(a.error_scroll() == end - 1, "Scrollen: Hoch scrollt zurueck");
        for (int i = 0; i < 300; ++i) a.handle(Button::Up);
        CHECK(a.error_scroll() == 0, "Scrollen: bis ganz nach oben");
        scroll_to_end(a);
        press(a, {Button::Right});
        CHECK(a.error_selected() == 1 && a.error_scroll() == 0, "Scrollen: Blaettern beginnt wieder oben");
        CHECK(scroll_to_end(a) == 0, "Scrollen: ein kurzer Eintrag scrollt nicht");
        press(a, {Button::Left});
        CHECK(a.error_selected() == 0 && a.error_scroll() == 0, "Scrollen: zurueck zum langen Code beginnt oben");
    }
    {  // Nur lesen: weder Reparatur noch Check-up noch Bericht noch Update, egal welche Taste
        FakeService s2;
        s2.errors = mk_errors(5);
        s2.result.findings = {mk_finding("a.crit", Severity::Critical, true)};
        s2.plan = mk_plan();
        App a(s2);
        open_error_codes_via_ui(a);
        for (Button b : {Button::Triangle, Button::Square, Button::Options, Button::Left, Button::Right}) a.handle(b);
        CHECK(a.screen() == App::Screen::ErrorCodes, "Nur lesen: Dreieck, Quadrat, Options, Links, Rechts aendern in der Liste nichts");
        press(a, {Button::Cross});
        for (Button b : {Button::Options, Button::Cross}) a.handle(b);
        CHECK(a.screen() == App::Screen::ErrorCodeDetail, "Nur lesen: Options und Kreuz aendern in den Details nichts");
        press(a, {Button::Triangle});  // vermerkt den Code nur im Speicher fuer den Bericht
        CHECK(a.screen() == App::Screen::ErrorCodeDetail && a.reported_error() == a.selected_error_id(), "Nur lesen: Dreieck vermerkt den Code fuer den Bericht, sonst nichts");
        press(a, {Button::Square});  // QR-Code der Quelle: reine Anzeige
        CHECK(a.screen() == App::Screen::ErrorCodeSource, "Nur lesen: Quadrat zeigt die Quelle als QR-Code");
        a.render(cv);
        press(a, {Button::Triangle, Button::Square, Button::Cross, Button::Options});
        CHECK(a.screen() == App::Screen::ErrorCodeSource, "Nur lesen: in der Quellenansicht tun Dreieck, Quadrat, Kreuz und Options nichts");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::ErrorCodeDetail, "Nur lesen: Kreis geht aus der Quellenansicht zum Eintrag");
        a.render(cv);
        CHECK(s2.checks == 0 && s2.plans == 0 && s2.applies == 0 && s2.undos == 0 && s2.reports == 0 && s2.update_checks == 0 && s2.installs == 0 &&
                  s2.rollbacks == 0 && s2.downloads == 0,
              "Nur lesen: der Dienst wurde nie zum Pruefen, Reparieren, Berichten oder Laden benutzt");
    }
    {  // keine Datei geladen: Hinweis statt Liste, nichts kaputt
        FakeService empty;
        App a(empty);
        open_error_codes_via_ui(a);
        CHECK(a.screen() == App::Screen::ErrorCodes, "Leer: Liste oeffnet sich");
        a.render(cv);
        press(a, {Button::Down, Button::Up, Button::L1, Button::R1, Button::Cross});
        CHECK(a.screen() == App::Screen::ErrorCodes && a.error_selected() == 0, "Leer: Kreuz und Blaettern tun nichts");
        a.render(cv);
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Maintenance, "Leer: Kreis zurueck zu Mehr");
    }
    {  // beide Sprachen: andere Anzeige, keine fehlenden Texte
        App de(svc, Lang::De), en(svc, Lang::En);
        open_error_codes_via_ui(de);
        open_error_codes_via_ui(en);
        de.render(cv);
        const std::uint64_t list_de = canvas_hash(cv);
        en.render(cv);
        CHECK(list_de != canvas_hash(cv), "Sprachen: die Liste unterscheidet sich");
        press(de, {Button::Down, Button::Cross});  // Code 1: mit Hinweis und weiterer Quelle
        press(en, {Button::Down, Button::Cross});
        de.render(cv);
        const std::uint64_t detail_de = canvas_hash(cv);
        en.render(cv);
        CHECK(detail_de != canvas_hash(cv), "Sprachen: die Details unterscheiden sich");
        // Community-Eintrag (Code 2) und Eintrag mit vielen Schritten (Code 0) in beiden Sprachen, auch am Ende der Scroll-Strecke
        for (Lang l : {Lang::De, Lang::En}) {
            App a(svc, l);
            open_error_codes_via_ui(a);
            press(a, {Button::Down, Button::Down, Button::Cross});
            a.render(cv);
            scroll_to_end(a);
            a.render(cv);
            press(a, {Button::Left, Button::Left});
            a.render(cv);
            scroll_to_end(a);
            a.render(cv);
        }
    }
    CHECK(Strings::missing().empty(), "Fehlercodes: alle gezeichneten Texte existieren in beiden Sprachen (" + (Strings::missing().empty() ? std::string() : Strings::missing().front()) + ")");
    Strings::missing().clear();

    // Texte der Bildschirme und der Startkarte: in beiden Sprachen vorhanden und nicht leer
    for (const char* key : {"start.errors", "start.errors_sub", "errors.title", "errors.empty", "errors.empty_sub", "errors.readonly", "errors.steps", "errors.steps_none",
                            "errors.notes", "errors.community", "errors.community_note", "errors.source_more", "errors.level.doc", "errors.level.community",
                            "errors.position", "errors.scroll"})
        for (Lang l : {Lang::De, Lang::En}) {
            const auto& S = Strings::get(l);
            CHECK(S.has(key) && !S(key).empty(), std::string("Fehlercodes: Text vorhanden: ") + key + (l == Lang::De ? " (de)" : " (en)"));
        }
    CHECK(Strings::get(Lang::De).fmt("errors.position", {{"i", "3"}, {"n", "20"}}) == "Code 3 von 20", "Fehlercodes: Positionsangabe (de)");
    CHECK(Strings::get(Lang::En).fmt("errors.position", {{"i", "3"}, {"n", "20"}}) == "Code 3 of 20", "Fehlercodes: Positionsangabe (en)");
    Strings::missing().clear();
}

// Mit der echten Datei und dem echten Dienst: jeder Code laesst sich in beiden Sprachen oeffnen, durchscrollen und zeichnen,
// ohne dass auf der (beschreibbaren) Konsole etwas geschieht; alle Zeichen der Texte gibt es in der Schrift.
// Code-Eingabe in der Fehlercode-Liste (Quadrat): Hoch/Runter waehlt die Ziffer, Kreuz uebernimmt, die Liste springt mit.
void error_search_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    const ErrorCodeSet codes = load_error_codes_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/error_codes.json");
    TempCopy t("b8_pos");
    const auto before = full_tree(t.dir);
    auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
    LocalService svc(*platform, rules, [] { return std::string("20261113T120000Z"); });
    svc.set_error_codes(codes);
    Canvas cv(App::kWidth, App::kHeight);
    Strings::missing().clear();

    // tippt die Zeichen von `digits`: Hoch bis zur Ziffer, Kreuz uebernimmt
    auto type = [](App& a, const std::string& digits) {
        for (char ch : digits) {
            const std::string alpha = a.error_input_group() == 6 ? "0123456789ABCDEF" : "0123456789";
            const int want = static_cast<int>(alpha.find(ch));
            int guard = 0;
            while (a.error_input_digit() != want && guard++ < 20) press(a, {Button::Up});
            press(a, {Button::Cross});
        }
    };
    for (Lang l : {Lang::De, Lang::En, Lang::Fr, Lang::It, Lang::Es}) {
        App a(svc, l);
        open_error_codes_via_ui(a);
        CHECK(!a.error_input_active(), "Code-Eingabe: beim Oeffnen der Liste zu");
        a.render(cv);
        press(a, {Button::Square});
        CHECK(a.error_input_active() && a.error_input_text() == "1" && a.error_input_group() == 0, "Code-Eingabe: Quadrat oeffnet sie (Gruppe alle, Ziffer 1)");
        a.render(cv);
        const std::uint64_t open_hash = canvas_hash(cv);
        type(a, "107863");
        CHECK(a.selected_error_id() == "CE-107863-5", "Code-Eingabe: 107863 waehlt CE-107863-5 (" + a.selected_error_id() + ")");
        CHECK(a.error_input_text() == "107863", "Code-Eingabe: Text nach sechs Ziffern");
        a.render(cv);
        CHECK(canvas_hash(cv) != open_hash, "Code-Eingabe: Anzeige aendert sich");
        press(a, {Button::Cross});  // voll: nichts mehr
        CHECK(a.error_input_text() == "107863", "Code-Eingabe: nach sechs Ziffern kommt keine weitere dazu");
        press(a, {Button::Left, Button::Left, Button::Left});
        CHECK(a.error_input_text() == "1070", "Code-Eingabe: Links nimmt drei Ziffern zurueck (107 und die Ziffer 0 zur Wahl)");
        press(a, {Button::Triangle});
        CHECK(a.screen() == App::Screen::ErrorCodeDetail && !a.error_input_active(), "Code-Eingabe: Dreieck zeigt den Eintrag");
        a.render(cv);
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::ErrorCodes && !a.error_input_active(), "Code-Eingabe: zurueck zur Liste, Eingabe zu");
    }
    {  // Gruppen und Hex-Codes
        App a(svc, Lang::De);
        open_error_codes_via_ui(a);
        press(a, {Button::Square, Button::R1});
        CHECK(a.error_input_group() == 1, "Code-Eingabe: R1 -> Gruppe CE");
        type(a, "100028");
        CHECK(a.selected_error_id() == "CE-100028-1", "Code-Eingabe: CE 100028");
        press(a, {Button::L1});  // zurueck auf alle
        CHECK(a.error_input_group() == 0, "Code-Eingabe: L1 -> alle");
        press(a, {Button::L1});  // wieder um: 0x
        CHECK(a.error_input_group() == 6, "Code-Eingabe: L1 von alle -> 0x");
        press(a, {Button::Circle});
        press(a, {Button::Square});
        CHECK(a.error_input_group() == 6, "Code-Eingabe: neu geoeffnet, Gruppe bleibt");
        type(a, "80551618");
        CHECK(a.selected_error_id() == "0x80551618", "Code-Eingabe: Hex-Code 0x80551618 (" + a.selected_error_id() + ")");
        a.render(cv);
        // ohne Treffer bleibt die Auswahl
        press(a, {Button::Left, Button::Left, Button::Left, Button::Left, Button::Left, Button::Left, Button::Left, Button::Left});
        press(a, {Button::R1, Button::R1});  // 0x -> alle -> CE
        type(a, "999");
        const std::string kept = a.selected_error_id();
        type(a, "9");
        CHECK(a.selected_error_id() == kept, "Code-Eingabe: kein Treffer laesst die Auswahl stehen");
        a.render(cv);
        press(a, {Button::Triangle});
        CHECK(a.screen() == App::Screen::ErrorCodes || a.screen() == App::Screen::ErrorCodeDetail, "Code-Eingabe: Dreieck ohne Treffer bleibt harmlos");
    }
    {  // Gruppenwechsel von 0x nach alle: Hex-Buchstaben bleiben nicht stehen (Review 13. Nov. 2026)
        App a(svc, Lang::De);
        open_error_codes_via_ui(a);
        press(a, {Button::Square, Button::L1});
        CHECK(a.error_input_group() == 6, "Code-Eingabe: L1 von alle nach 0x");
        type(a, "809F");
        press(a, {Button::R1});
        CHECK(a.error_input_group() == 0 && a.error_input_text().find('F') == std::string::npos, "Code-Eingabe: Hex-Buchstaben verschwinden beim Wechsel in eine dezimale Gruppe");
    }
    {  // ohne Fehlercode-Datei: Quadrat oeffnet kein unsichtbares Eingabefeld
        LocalService empty_svc(*platform, rules, [] { return std::string("20261113T120000Z"); });
        App a(empty_svc, Lang::De);
        open_error_codes_via_ui(a);
        press(a, {Button::Square});
        CHECK(!a.error_input_active(), "Code-Eingabe: bei leerer Liste bleibt sie zu");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Maintenance, "Code-Eingabe: bei leerer Liste geht der erste Kreis zurueck (zu Mehr)");
    }
    CHECK(Strings::missing().empty(), "Code-Eingabe: keine fehlenden Texte in fuenf Sprachen");
    Strings::missing().clear();
    CHECK(full_tree(t.dir) == before, "Code-Eingabe: nichts geschrieben");
}

void error_codes_real_data_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    const ErrorCodeSet codes = load_error_codes_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/error_codes.json");
    CHECK(codes.codes.size() >= 150, "Fehlercodes (Datei): mindestens die 150 belegten Codes");

    TempCopy t("b8_pos");
    const auto before = full_tree(t.dir);
    auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
    LocalService svc(*platform, rules, [] { return std::string("20261108T120000Z"); });
    CHECK(svc.error_codes().codes.empty(), "Fehlercodes (Datei): ohne set_error_codes ist die Liste leer");
    svc.set_error_codes(codes);
    CHECK(svc.error_codes().codes.size() == codes.codes.size(), "Fehlercodes (Datei): LocalService liefert die gesetzten Codes");

    Canvas cv(App::kWidth, App::kHeight);
    Strings::missing().clear();
    std::set<std::string> scrolling_codes;  // deutsche Anzeige: Eintraege, deren Text nicht auf einen Bildschirm passt
    for (Lang l : {Lang::De, Lang::En}) {
        App a(svc, l);
        open_error_codes_via_ui(a);
        CHECK(a.screen() == App::Screen::ErrorCodes, "Fehlercodes (Datei): Liste offen");
        a.render(cv);
        for (int i = 0; i < 60 && a.error_selected() != static_cast<int>(codes.codes.size()) - 1; ++i) press(a, {Button::R1});
        a.render(cv);
        CHECK(a.error_selected() == static_cast<int>(codes.codes.size()) - 1, "Fehlercodes (Datei): R1 bis zum letzten Code");
        for (int i = 0; i < 60 && a.error_selected() != 0; ++i) press(a, {Button::L1});
        CHECK(a.error_selected() == 0, "Fehlercodes (Datei): L1 bis zum ersten Code");
        press(a, {Button::Cross});
        for (std::size_t i = 0; i < codes.codes.size(); ++i) {
            CHECK(a.screen() == App::Screen::ErrorCodeDetail && a.error_selected() == static_cast<int>(i), "Fehlercodes (Datei): Detail " + codes.codes[i].id);
            a.render(cv);
            const std::uint64_t top = canvas_hash(cv);
            const int end = scroll_to_end(a);
            a.render(cv);
            if (end > 0) {
                CHECK(canvas_hash(cv) != top, "Fehlercodes (Datei): Scrollen aendert die Anzeige bei " + codes.codes[i].id);
                if (l == Lang::De) scrolling_codes.insert(codes.codes[i].id);
            }
            for (int k = 0; k < end; k += std::max(end / 3, 1)) {  // einige Zwischenstaende
                for (int j = 0; j < 300; ++j) a.handle(Button::Up);
                for (int j = 0; j < k; ++j) a.handle(Button::Down);
                a.render(cv);
            }
            press(a, {Button::Right});
        }
        CHECK(a.error_selected() == static_cast<int>(codes.codes.size()) - 1, "Fehlercodes (Datei): Rechts bleibt beim letzten Code stehen");
        press(a, {Button::Circle, Button::Circle});
        CHECK(a.screen() == App::Screen::Maintenance, "Fehlercodes (Datei): zurueck zu Mehr");
    }
    CHECK(scrolling_codes.count("CE-108262-9") && !scrolling_codes.count("CE-100028-1"), "Fehlercodes (Datei): der laengste Eintrag (Safe Mode) scrollt, ein kurzer nicht");
    CHECK(Strings::missing().empty(), "Fehlercodes (Datei): keine fehlenden Texte in beiden Sprachen");
    Strings::missing().clear();
    CHECK(full_tree(t.dir) == before, "Fehlercodes (Datei): auf der Konsole wurde nichts geschrieben, auch mit beschreibbarer Plattform");

    // Alle Zeichen der Texte muessen in der eingebauten Schrift vorkommen, sonst erscheint "?" mitten im Hinweis.
    std::set<std::string> glyphs;
    auto collect = [&](const std::string& s) {
        for (std::size_t i = 0; i < s.size();) {
            const std::size_t start = i;
            next_codepoint(s, i);
            glyphs.insert(s.substr(start, i - start));
        }
    };
    for (const auto& c : codes.codes) {
        for (const auto* s : {&c.id, &c.title_de, &c.title_en, &c.text_de, &c.text_en, &c.source}) collect(*s);
        for (const auto* v : {&c.steps_de, &c.steps_en, &c.notes_de, &c.notes_en, &c.more_sources})
            for (const auto& s : *v) collect(s);
    }
    std::string missing;
    for (const auto& g : glyphs)
        for (auto id : {Font::Id::Small, Font::Id::Body})
            if (g != " " && glyph_missing(Font::get(id), g)) missing += g + " ";
    CHECK(missing.empty(), "Fehlercodes (Datei): alle Zeichen gibt es in der Schrift (fehlen: " + missing + ")");
}

// ---- Verweis aus einem Befund auf den Fehlercode-Eintrag -----------------------------------------------------------------------

Finding finding_mentioning(const std::string& id, const std::string& code) {
    Finding f = mk_finding(id, Severity::Warning, false);
    f.text_de += " Fehler " + code + " tritt auf.";
    f.text_en += " Error " + code + " occurs.";
    return f;
}

void error_link_tests() {
    FakeService svc;
    svc.errors = mk_errors(12);  // CE-100000-1 bis CE-100011-1
    svc.result.findings = {finding_mentioning("a.known", "CE-100007-1"), finding_mentioning("b.unknown", "CE-999999-9"), mk_finding("c.plain", Severity::Info, false),
                           finding_mentioning("d.glued", "XCE-100003-1"), finding_mentioning("e.longer", "CE-100003-12"), finding_mentioning("f.dashed", "CE-100003-1-2")};
    Canvas cv(App::kWidth, App::kHeight);
    Strings::missing().clear();

    {  // Quadrat im Detail oeffnet den Eintrag, Kreis kommt zum Befund zurueck
        App a(svc);
        run_check_via_ui(a, cv);
        CHECK(a.screen() == App::Screen::Findings && a.finding_count() == 6, "Verweis: Check-up liefert die Befunde");
        press(a, {Button::Square});
        CHECK(a.screen() == App::Screen::Report, "Verweis: Quadrat in der Liste bleibt der Bericht");
        press(a, {Button::Circle, Button::Cross});
        CHECK(a.screen() == App::Screen::Detail && a.selected() == 0, "Verweis: Befund mit Code offen");
        a.render(cv);
        press(a, {Button::Square});
        CHECK(a.screen() == App::Screen::ErrorCodeDetail && a.error_selected() == 7 && a.error_scroll() == 0, "Verweis: Quadrat zeigt den Eintrag zu CE-100007-1");
        a.render(cv);
        press(a, {Button::Left, Button::L1, Button::Right, Button::R1});
        CHECK(a.error_selected() == 7, "Verweis: im verlinkten Eintrag wird nicht geblaettert");
        press(a, {Button::Down, Button::Up});
        CHECK(a.screen() == App::Screen::ErrorCodeDetail && a.error_scroll() == 0, "Verweis: Scrollen geht (kurzer Eintrag bleibt oben)");
        press(a, {Button::Cross, Button::Options});
        CHECK(a.screen() == App::Screen::ErrorCodeDetail, "Verweis: Kreuz und Options tun im Eintrag nichts");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Detail && a.selected() == 0, "Verweis: Kreis geht zurueck zum Befund");
        a.render(cv);
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Findings, "Verweis: Kreis im Befund geht zur Liste");

        // Befunde ohne passenden Code: Quadrat tut nichts
        for (int i = 1; i < 6; ++i) {
            press(a, {Button::Down, Button::Cross});
            CHECK(a.screen() == App::Screen::Detail && a.selected() == i, "Verweis: Befund " + std::to_string(i) + " offen");
            a.render(cv);
            press(a, {Button::Square});
            CHECK(a.screen() == App::Screen::Detail, "Verweis: Befund " + std::to_string(i) + " ohne bekannten Code, Quadrat tut nichts");
            press(a, {Button::Circle});
        }

        // Aus der Liste geoeffnete Eintraege blaettern wieder, auch nach einem Verweis
        press(a, {Button::Circle});
        open_error_codes_via_ui(a);
        press(a, {Button::Cross});
        CHECK(a.screen() == App::Screen::ErrorCodeDetail && a.error_selected() == 0, "Verweis: Eintrag aus der Liste offen");
        press(a, {Button::Right});
        CHECK(a.error_selected() == 1, "Verweis: aus der Liste geoeffnete Eintraege blaettern weiter");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::ErrorCodes, "Verweis: Kreis geht dort zur Liste");
    }
    {  // Spiel-Detail: Quadrat schlaegt den Fehlercode des gewaehlten Grundes nach; ohne Code tut es nichts; Kreis fuehrt Befund -> Spiel zurueck
        FakeService s2;
        s2.errors = svc.errors;
        s2.result.findings = {finding_mentioning("a.known", "CE-100007-1"), finding_mentioning("b.unknown", "CE-999999-9")};
        medic::GameInfo g;
        g.titleid = "PPSA01234";
        g.name = "Testspiel";
        g.findings = {0, 1};
        s2.game_list = {g};
        App a(s2);
        run_check_via_ui(a, cv);
        press(a, {Button::Circle});
        start_open(a, 1);
        press(a, {Button::Cross});
        CHECK(a.screen() == App::Screen::GameDetail, "Spiel-Verweis: Einzelansicht offen");
        a.render(cv);
        press(a, {Button::Square});
        CHECK(a.screen() == App::Screen::ErrorCodeDetail && a.error_selected() == 7, "Spiel-Verweis: Quadrat zeigt den Eintrag zu CE-100007-1");
        press(a, {Button::Circle, Button::Circle});
        CHECK(a.screen() == App::Screen::GameDetail, "Spiel-Verweis: Kreis, Kreis kommt zum Spiel zurueck");
        press(a, {Button::Down, Button::Square});
        CHECK(a.screen() == App::Screen::GameDetail, "Spiel-Verweis: Grund ohne bekannten Code, Quadrat tut nichts");
        a.render(cv);
    }
    {  // Beide Sprachen, Anzeige: mit Nachschlagewerk gibt es Zeile und Taste, ohne nicht; unbekannter Code aendert nichts
        FakeService without;
        without.result = svc.result;  // gleiche Befunde, aber kein Nachschlagewerk geladen
        for (Lang l : {Lang::De, Lang::En}) {
            App with_errors(svc, l), no_errors(without, l);
            run_check_via_ui(with_errors, cv);
            run_check_via_ui(no_errors, cv);
            press(with_errors, {Button::Cross});
            press(no_errors, {Button::Cross});
            with_errors.render(cv);
            const std::uint64_t h_with = canvas_hash(cv);
            no_errors.render(cv);
            CHECK(h_with != canvas_hash(cv), "Verweis: mit Nachschlagewerk zeigt der Befund Zeile und Taste fuer den Code");
            press(with_errors, {Button::Right});  // unbekannter Code CE-999999-9
            press(no_errors, {Button::Right});
            with_errors.render(cv);
            const std::uint64_t h_unknown = canvas_hash(cv);
            no_errors.render(cv);
            CHECK(h_unknown == canvas_hash(cv), "Verweis: ein unbekannter Code wird nicht verlinkt");
            press(no_errors, {Button::Square});
            CHECK(no_errors.screen() == App::Screen::Detail, "Verweis: ohne Nachschlagewerk tut Quadrat nichts");
        }
    }
    CHECK(Strings::missing().empty(), "Verweis: alle gezeichneten Texte existieren in beiden Sprachen (" + (Strings::missing().empty() ? std::string() : Strings::missing().front()) + ")");
    Strings::missing().clear();
    for (const char* key : {"common.lookup", "detail.error_code"})
        for (Lang l : {Lang::De, Lang::En}) CHECK(Strings::get(l).has(key) && !Strings::get(l)(key).empty(), std::string("Verweis: Text vorhanden: ") + key);
    CHECK(Strings::get(Lang::De).fmt("detail.error_code", {{"code", "CE-1"}}).find("CE-1") != std::string::npos, "Verweis: Platzhalter {code}");
    Strings::missing().clear();
}

// Mit echten Regeln und echter Datei: die Befunde, deren Text einen Fehlercode nennt, fuehren zum passenden Eintrag.
void error_link_real_data_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    const ErrorCodeSet codes = load_error_codes_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/error_codes.json");
    Canvas cv(App::kWidth, App::kHeight);
    Strings::missing().clear();
    const std::pair<const char*, const char*> cases[] = {{"smp10_pos_leak", "CE-108262-9"}, {"c1_pos", "CE-105733-9"}};
    for (const auto& [fixture, code] : cases) {
        for (Lang l : {Lang::De, Lang::En}) {
            TempCopy t(fixture);
            const auto before = full_tree(t.dir);
            auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
            LocalService svc(*platform, rules, [] { return std::string("20261108T120000Z"); });
            svc.set_error_codes(codes);
            App a(svc, l);
            run_check_via_ui(a, cv);
            CHECK(a.finding_count() == 1, std::string("Verweis (Datei): ") + fixture + ": ein Befund");
            press(a, {Button::Cross});
            a.render(cv);
            press(a, {Button::Square});
            CHECK(a.screen() == App::Screen::ErrorCodeDetail && a.error_selected() >= 0 && codes.codes[static_cast<std::size_t>(a.error_selected())].id == code,
                  std::string("Verweis (Datei): ") + fixture + " fuehrt zu " + code);
            a.render(cv);
            press(a, {Button::Circle});
            CHECK(a.screen() == App::Screen::Detail, std::string("Verweis (Datei): ") + fixture + ": zurueck zum Befund");
            {  // der Check-up legt nur die Fakten-Datei neu an (last_facts.json, nur auf der Konsole zum Nachsehen)
                auto after = full_tree(t.dir);
                after.erase("fs/data/ps5medic/last_facts.json");
                CHECK(after == before, std::string("Verweis (Datei): ") + fixture + ": nichts geschrieben");
            }
        }
    }
    CHECK(Strings::missing().empty(), "Verweis (Datei): keine fehlenden Texte");
    Strings::missing().clear();
}

// ---- Quelle als QR, Vermerk fuer den Bericht, Kontext, Scrollen, Update der Fehlercodes ------------------------------------------

void error_source_tests() {
    FakeService svc;
    svc.errors = mk_errors(12);
    svc.errors.codes[2].source = "https://example.org/" + std::string(3200, 'x');  // zu lang fuer einen QR-Code
    Canvas cv(App::kWidth, App::kHeight);
    Strings::missing().clear();

    App a(svc);
    open_error_codes_via_ui(a);
    press(a, {Button::Cross});
    a.render(cv);
    const std::uint64_t detail = canvas_hash(cv);
    press(a, {Button::Square});
    CHECK(a.screen() == App::Screen::ErrorCodeSource && a.error_source_index() == 0, "Quelle: Quadrat zeigt die Hauptquelle als QR-Code");
    a.render(cv);
    CHECK(canvas_hash(cv) != detail, "Quelle: die Anzeige unterscheidet sich vom Eintrag");
    press(a, {Button::Left, Button::Right, Button::L1, Button::R1});
    CHECK(a.screen() == App::Screen::ErrorCodeSource && a.error_source_index() == 0, "Quelle: mit nur einer Quelle blaettern Links/Rechts nichts");
    press(a, {Button::Circle});
    CHECK(a.screen() == App::Screen::ErrorCodeDetail && a.selected_error_id() == svc.errors.codes[0].id, "Quelle: Kreis geht zum Eintrag zurueck");

    press(a, {Button::Right, Button::Square});  // Code 1 hat eine weitere Quelle
    CHECK(a.screen() == App::Screen::ErrorCodeSource && a.error_source_index() == 0, "Quelle: Code mit weiterer Quelle beginnt bei der ersten");
    a.render(cv);
    const std::uint64_t first = canvas_hash(cv);
    press(a, {Button::Right});
    CHECK(a.error_source_index() == 1, "Quelle: Rechts zeigt die weitere Quelle");
    a.render(cv);
    CHECK(canvas_hash(cv) != first, "Quelle: andere Adresse, anderer QR-Code");
    press(a, {Button::Right, Button::R1});
    CHECK(a.error_source_index() == 1, "Quelle: nach der letzten bleibt es stehen");
    press(a, {Button::Left});
    CHECK(a.error_source_index() == 0, "Quelle: Links geht zur vorigen");
    press(a, {Button::Right, Button::Circle, Button::Square});
    CHECK(a.screen() == App::Screen::ErrorCodeSource && a.error_source_index() == 0, "Quelle: beim erneuten Oeffnen wieder die erste");
    press(a, {Button::Circle});

    press(a, {Button::Right, Button::Square});  // Code 2: Adresse zu lang fuer den QR-Code
    CHECK(a.screen() == App::Screen::ErrorCodeSource, "Quelle: zu lange Adresse oeffnet die Ansicht trotzdem");
    a.render(cv);
    press(a, {Button::Circle});

    // Aus einem Befund heraus: Kreis geht Schritt fuer Schritt zurueck.
    FakeService fsvc;
    fsvc.errors = mk_errors(12);
    fsvc.result.findings = {finding_mentioning("a.known", "CE-100007-1")};
    App b(fsvc);
    run_check_via_ui(b, cv);
    press(b, {Button::Cross, Button::Square, Button::Square});
    CHECK(b.screen() == App::Screen::ErrorCodeSource, "Quelle: auch aus einem verlinkten Eintrag");
    press(b, {Button::Circle});
    CHECK(b.screen() == App::Screen::ErrorCodeDetail, "Quelle: Kreis zum verlinkten Eintrag");
    press(b, {Button::Circle});
    CHECK(b.screen() == App::Screen::Detail, "Quelle: danach zum Befund");

    // Beide Sprachen
    for (Lang l : {Lang::De, Lang::En}) {
        App c(svc, l);
        open_error_codes_via_ui(c);
        press(c, {Button::Cross, Button::Right, Button::Square, Button::Right});
        c.render(cv);
    }
    CHECK(Strings::missing().empty(), "Quelle: alle gezeichneten Texte existieren in beiden Sprachen (" + (Strings::missing().empty() ? std::string() : Strings::missing().front()) + ")");
    Strings::missing().clear();
}

void error_report_mark_tests() {
    FakeService svc;
    svc.errors = mk_errors(12);
    svc.result.findings = {mk_finding("a.info", Severity::Info, false)};
    Canvas cv(App::kWidth, App::kHeight);
    Strings::missing().clear();

    App a(svc);
    open_error_codes_via_ui(a);
    press(a, {Button::Cross});
    const std::string id0 = a.selected_error_id();
    a.render(cv);
    const std::uint64_t plain = canvas_hash(cv);
    press(a, {Button::Triangle});
    CHECK(a.reported_error() == id0 && svc.reported == id0 && svc.reported_calls == 1, "Bericht: Dreieck vermerkt den Code (nur im Dienst, es wird nichts geschrieben)");
    a.render(cv);
    CHECK(canvas_hash(cv) != plain, "Bericht: der Eintrag zeigt den Vermerk (andere Taste, andere Kopfzeile)");
    press(a, {Button::Right});
    CHECK(a.reported_error() == id0 && a.selected_error_id() != id0, "Bericht: der Vermerk bleibt beim Blaettern bestehen");
    a.render(cv);
    press(a, {Button::Left, Button::Triangle});
    CHECK(a.reported_error().empty() && svc.reported.empty() && svc.reported_calls == 2, "Bericht: noch einmal Dreieck nimmt den Vermerk zurueck");
    press(a, {Button::Triangle, Button::Right, Button::Triangle});
    CHECK(a.reported_error() == a.selected_error_id() && svc.reported == a.reported_error(), "Bericht: es gibt nur einen vermerkten Code, ein anderer ersetzt ihn");
    CHECK(svc.reports == 0, "Bericht: Vermerken schreibt keinen Bericht");

    // Berichtsbildschirm nennt den Code
    press(a, {Button::Circle, Button::Circle, Button::Circle, Button::Up, Button::Up, Button::Up});
    run_check_via_ui(a, cv);
    press(a, {Button::Square});
    CHECK(a.screen() == App::Screen::Report, "Bericht: Bericht geoeffnet");
    a.render(cv);
    const std::uint64_t with_code = canvas_hash(cv);
    FakeService other;
    other.result = svc.result;
    App b(other);
    run_check_via_ui(b, cv);
    press(b, {Button::Square});
    b.render(cv);
    CHECK(with_code != canvas_hash(cv), "Bericht: der Bildschirm nennt den vermerkten Code");
    for (Lang l : {Lang::De, Lang::En}) {
        App c(svc, l);
        open_error_codes_via_ui(c);
        press(c, {Button::Cross, Button::Triangle});
        c.render(cv);
        press(c, {Button::Circle, Button::Circle, Button::Circle, Button::Up, Button::Up, Button::Up});
        run_check_via_ui(c, cv);
        press(c, {Button::Square});
        c.render(cv);
    }
    CHECK(Strings::missing().empty(), "Bericht: alle gezeichneten Texte existieren in beiden Sprachen");
    Strings::missing().clear();
}

// Mit dem echten Dienst: der vermerkte Code steht im Bericht (Markdown und Kurzfassung), in beiden Sprachen.
void error_report_service_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    const ErrorCodeSet codes = load_error_codes_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/error_codes.json");
    TempCopy t("b8_pos");
    auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
    LocalService svc(*platform, rules, [] { return std::string("20261108T120000Z"); });
    svc.set_error_codes(codes);
    Canvas cv(App::kWidth, App::kHeight);
    App app(svc);
    open_error_codes_via_ui(app);
    for (int i = 0; i < 80 && app.selected_error_id() != "CE-100028-1"; ++i) press(app, {Button::Down});
    press(app, {Button::Cross, Button::Triangle});
    CHECK(app.reported_error() == "CE-100028-1", "Bericht (Dienst): CE-100028-1 vermerkt");
    press(app, {Button::Circle, Button::Circle, Button::Circle, Button::Up, Button::Up, Button::Up});
    run_check_via_ui(app, cv);
    press(app, {Button::Square});
    CHECK(app.screen() == App::Screen::Report, "Bericht (Dienst): Bericht erstellt");
    const std::string path = t.dir.string() + "/fs" + report_path_for("20261108T120000Z");
    const std::string de = slurp(path);
    CHECK(de.find("## Gemeldeter Fehlercode") != std::string::npos && de.find("`CE-100028-1`") != std::string::npos && de.find("Nicht genug freier Platz auf der SSD") != std::string::npos,
          "Bericht (Dienst): der deutsche Bericht nennt Code und Titel");
    const ReportResult en = svc.make_report(ReportLang::En);
    CHECK(slurp(path).find("## Reported error code") != std::string::npos && slurp(path).find("Not enough free space on the SSD") != std::string::npos,
          "Bericht (Dienst): der englische Bericht nennt Code und Titel");
    CHECK(en.qr_text.find("Error code CE-100028-1") != std::string::npos, "Bericht (Dienst): die Kurzfassung fuer den QR-Code nennt den Code");
    CHECK(svc.make_report(ReportLang::De).qr_text.find("Fehlercode CE-100028-1") != std::string::npos, "Bericht (Dienst): Kurzfassung deutsch");

    // Zurueckgenommen: nichts davon im Bericht
    press(app, {Button::Circle, Button::Circle});  // Report -> Findings -> Start
    open_error_codes_via_ui(app);
    for (int i = 0; i < 80 && app.selected_error_id() != "CE-100028-1"; ++i) press(app, {Button::Down});
    press(app, {Button::Cross, Button::Triangle});
    CHECK(app.reported_error().empty(), "Bericht (Dienst): Vermerk zurueckgenommen");
    const ReportResult none = svc.make_report(ReportLang::De);
    CHECK(none.qr_text.find("Fehlercode") == std::string::npos && slurp(path).find("Gemeldeter Fehlercode") == std::string::npos, "Bericht (Dienst): ohne Vermerk steht kein Fehlercode im Bericht");

    // Unbekannte Kennung (z. B. Datei ausgetauscht): ignoriert
    svc.set_reported_error("CE-999999-9");
    CHECK(svc.make_report(ReportLang::De).qr_text.find("CE-999999-9") == std::string::npos, "Bericht (Dienst): eine unbekannte Kennung kommt nicht in den Bericht");
}

// "Was Medic gerade sieht": aus den Fakten des letzten Check-ups, nur lesend.
void error_context_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    const ErrorCodeSet codes = load_error_codes_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/error_codes.json");
    auto kinds = [](const CodeContext& c) {
        std::vector<std::string> v;
        for (const auto& l : c.lines) v.push_back(l.kind);
        return v;
    };
    auto line = [](const CodeContext& c, const std::string& kind) -> const ContextLine* {
        for (const auto& l : c.lines)
            if (l.kind == kind) return &l;
        return nullptr;
    };
    auto context_for = [&](const std::string& fixture, const std::string& id, bool run_check) {
        TempCopy t(fixture);
        auto platform = make_snapshot_platform(t.dir.string());
        LocalService svc(*platform, rules);
        svc.set_error_codes(codes);
        if (run_check) svc.run_check();
        return svc.code_context(*codes.find(id));
    };

    {  // Hinweise zu Controller-Werkzeugen: der Einstieg des Controller-Tests sieht selbst nach, auch ohne Check-up
        auto notes = [&](const std::string& fixture, bool run_check) {
            TempCopy t(fixture);
            auto platform = make_snapshot_platform(t.dir.string());
            LocalService svc(*platform, rules);
            if (run_check) svc.run_check();
            std::string r;
            for (const auto& n : svc.pad_tool_notes()) r += n.kind + (n.args.count("v") ? "=" + n.args.at("v") : std::string()) + ";";
            return r;
        };
        CHECK(notes("pad_omnipad_old_pos", true) == "omnipad;omnipad_old=1.7.0;", "Controller-Hinweise: alter OmniPad CE nennt die Fassung");
        CHECK(notes("pad_omnipad_new_neg", true) == "omnipad;", "Controller-Hinweise: aktueller OmniPad CE ohne Altfassungs-Hinweis");
        CHECK(notes("pad_hearbridge_neg", true) == "hearbridge;", "Controller-Hinweise: HearBridge");
        CHECK(notes("pad_poords4_neg", true) == "poords4;", "Controller-Hinweise: PoorDS4");
        CHECK(notes("pad_omnipad_old_pos", false) == "omnipad;omnipad_old=1.7.0;", "Controller-Hinweise: OmniPad CE auch ohne Check-up");
        CHECK(notes("pad_poords4_neg", false) == "poords4;", "Controller-Hinweise: PoorDS4 auch ohne Check-up (Controller-Test direkt nach dem Start)");
        CHECK(notes("g1_pos", false).empty(), "Controller-Hinweise: ohne Check-up und ohne Werkzeuge nichts");
        {  // nach dem Check-up eingerichtet bzw. entfernt: es zaehlt der Stand beim Oeffnen, nicht der des Check-ups
            TempCopy t("pad_poords4_neg");
            auto platform = make_snapshot_platform(t.dir.string());
            LocalService svc(*platform, rules);
            svc.run_check();
            fs::rename(t.dir / "fs/data/poords4", t.dir / "fs/data/poords4-weg");
            CHECK(svc.pad_tool_notes().empty(), "Controller-Hinweise: PoorDS4 nach dem Check-up entfernt, kein Hinweis mehr");
            fs::rename(t.dir / "fs/data/poords4-weg", t.dir / "fs/data/poords4");
            CHECK(svc.pad_tool_notes().size() == 1, "Controller-Hinweise: PoorDS4 wieder da, Hinweis wieder da");
        }
        CHECK(notes("g1_pos", true).empty(), "Controller-Hinweise: ohne Werkzeuge nichts");
    }
    {  // vor dem ersten Check-up gibt es nichts zu zeigen
        const CodeContext c = context_for("g1_pos", "CE-107520-5", false);
        CHECK(!c.available && c.lines.empty(), "Kontext: ohne Check-up nichts verfuegbar");
    }
    {  // Eintraege ohne context zeigen nie etwas
        const CodeContext c = context_for("g1_pos", "CE-108255-1", true);
        CHECK(!c.available && c.lines.empty(), "Kontext: Eintrag ohne context bleibt leer");
    }
    {  // Firmware und Titel, die eine neuere Firmware verlangen
        const CodeContext c = context_for("g1_pos", "CE-107520-5", true);
        CHECK(c.available && kinds(c) == std::vector<std::string>({"fw", "need_backport"}), "Kontext: Spiel-Code zeigt Firmware und betroffene Titel");
        const ContextLine* f = line(c, "fw");
        const ContextLine* n = line(c, "need_backport");
        CHECK(f && f->args.at("fw") == "12.00" && n && n->args.at("list") == "PPSA00001 (13.60)" && n->args.at("fw") == "12.00", "Kontext: 12.00 und PPSA00001 (13.60)");
        const CodeContext none = context_for("g1_neg", "CE-107520-5", true);
        CHECK(kinds(none) == std::vector<std::string>({"fw", "need_backport_none"}), "Kontext: ohne betroffene Titel steht das da");
        const CodeContext bp = context_for("g1_neg_backport", "CE-107520-5", true);
        CHECK(kinds(bp) == std::vector<std::string>({"fw", "need_backport_none"}), "Kontext: mit Backport-Ordner gilt der Titel als versorgt");
        const CodeContext half = context_for("g1_pos_backport_halb", "CE-107520-5", true);
        const ContextLine* hn = line(half, "need_backport");
        CHECK(hn && hn->args.at("list") == "PPSA00001 (13.60)", "Kontext: ein halber Backport (Module ueber der Firmware) steht in der Liste der betroffenen Titel");
    }
    {  // Speicher: freier Platz je grossem Laufwerk
        const CodeContext c = context_for("g1_pos", "CE-100028-1", true);
        const ContextLine* s = line(c, "storage");
        CHECK(c.available && s && s->args.at("mount") == "/data" && s->args.at("free") == "465.7 GiB" && s->args.at("total") == "838.2 GiB" && s->args.at("pct") == "56",
              "Kontext: freier Platz /data mit GiB und Prozent");
    }
    {  // Laufwerke: nur echte USB-/Erweiterungs-Laufwerke, Platzhalter (winzige tmpfs) zaehlen nicht
        for (bool ro : {false, true}) {
            TempCopy t("g1_neg");
            json sys = {{"fw", "12.00"}, {"model", "CFI-TEST"},
                        {"storage", json::array({{{"mount", "/data"}, {"total", 900000000000LL}, {"free", 500000000000LL}},
                                                 {{"mount", "/mnt/usb0"}, {"total", 512000000000LL}, {"free", 100000000000LL}, {"fstype", "exfatfs"}, {"ro", ro}},
                                                 {{"mount", "/mnt/usb1"}, {"total", 2097152}, {"free", 0}, {"fstype", "tmpfs"}}})}};
            std::ofstream(t.dir / "system.json", std::ios::binary | std::ios::trunc) << sys.dump();
            auto platform = make_snapshot_platform(t.dir.string());
            LocalService svc(*platform, rules);
            svc.set_error_codes(codes);
            svc.run_check();
            const CodeContext c = svc.code_context(*codes.find("CE-109737-7"));
            const ContextLine* d = line(c, ro ? "drive_ro" : "drive");
            CHECK(c.lines.size() == 1 && d && d->args.at("mount") == "/mnt/usb0" && d->args.at("fstype") == "exfatfs" && d->args.at("total") == "476.8 GiB",
                  std::string("Kontext: Laufwerk /mnt/usb0 exfatfs, ohne den Platzhalter") + (ro ? " (schreibgeschuetzt)" : ""));
        }
        const CodeContext none = context_for("g1_pos", "CE-100006-7", true);
        CHECK(kinds(none) == std::vector<std::string>({"drive_none"}), "Kontext: ohne Laufwerk steht das da");
    }
    {  // ShadowMount+: Version und Befund zum Speicherleck
        const CodeContext leak = context_for("smp10_pos_leak", "CE-108262-9", true);
        CHECK(kinds(leak) == std::vector<std::string>({"smp", "smp_leak"}) && line(leak, "smp")->args.at("v") == "1.7beta10", "Kontext: ShadowMount+ 1.7beta10 ist vom Leck betroffen");
        const CodeContext fine = context_for("smp10_neg_beta11", "CE-108262-9", true);
        CHECK(kinds(fine) == std::vector<std::string>({"smp", "smp_no_leak"}), "Kontext: 1.7beta11 ohne Befund zum Leck");
        const CodeContext missing = context_for("g1_pos", "CE-108262-9", true);
        CHECK(kinds(missing) == std::vector<std::string>({"smp_missing"}), "Kontext: ohne ShadowMount+-Version steht das da");
    }

    // Anzeige: mit Check-up andere Seite als ohne, in beiden Sprachen ohne fehlende Texte
    Strings::missing().clear();
    Canvas cv(App::kWidth, App::kHeight);
    for (Lang l : {Lang::De, Lang::En}) {
        TempCopy t("g1_pos");
        auto platform = make_snapshot_platform(t.dir.string());
        LocalService svc(*platform, rules);
        svc.set_error_codes(codes);
        App a(svc, l);
        open_error_codes_via_ui(a);
        for (int i = 0; i < 80 && a.selected_error_id() != "CE-107520-5"; ++i) press(a, {Button::Down});
        press(a, {Button::Cross});
        for (int i = 0; i < 40; ++i) a.handle(Button::Down);
        a.render(cv);
        const std::uint64_t without = canvas_hash(cv);
        press(a, {Button::Circle, Button::Circle, Button::Circle, Button::Up, Button::Up, Button::Up});
        run_check_via_ui(a, cv);
        press(a, {Button::Circle});  // Findings -> Start
        open_error_codes_via_ui(a);
        for (int i = 0; i < 80 && a.selected_error_id() != "CE-107520-5"; ++i) press(a, {Button::Down});
        press(a, {Button::Cross});
        for (int i = 0; i < 40; ++i) a.handle(Button::Down);
        a.render(cv);
        CHECK(canvas_hash(cv) != without, "Kontext: nach dem Check-up zeigt der Eintrag den Zustand der Konsole");
    }
    CHECK(Strings::missing().empty(), "Kontext: alle gezeichneten Texte existieren in beiden Sprachen (" + (Strings::missing().empty() ? std::string() : Strings::missing().front()) + ")");
    Strings::missing().clear();
    {  // jede Kontextart hat in beiden Sprachen ihren Text
        for (const char* kind : {"fw", "storage", "storage_none", "drive", "drive_ro", "drive_none", "smp", "smp_missing", "smp_leak", "smp_no_leak", "need_backport", "need_backport_none"})
            for (Lang l : {Lang::De, Lang::En}) CHECK(Strings::get(l).has(std::string("ctx.") + kind), std::string("Kontext: Text ctx.") + kind);
    }
    Strings::missing().clear();
}

// Beim Halten von Hoch/Runter scrollt der Text schneller; einzelne Druecke bleiben eine Zeile.
void error_scroll_accel_tests() {
    FakeService svc;
    svc.errors = mk_errors(12);
    for (int k = 13; k <= 40; ++k) {  // ein sehr langer Eintrag, damit das Beschleunigen nicht am Ende haengen bleibt
        svc.errors.codes[0].steps_de.push_back("Schritt " + std::to_string(k) + ": noch ein Satz, der auf mehrere Zeilen umbricht und viel Text enthaelt, damit der Eintrag lang wird.");
        svc.errors.codes[0].steps_en.push_back("Step " + std::to_string(k) + ": another sentence that wraps onto several lines and contains a lot of text so that the entry gets long.");
    }
    auto open_long = [&](App& a) {
        open_error_codes_via_ui(a);
        press(a, {Button::Cross});
    };
    App probe(svc);
    open_long(probe);
    const int end = scroll_to_end(probe);
    CHECK(end >= 24, "Scrollen: der Pruefling ist lang genug (" + std::to_string(end) + ")");

    {  // einzeln, mit Pause dazwischen: genau eine Zeile je Druck
        App a(svc);
        open_long(a);
        for (int i = 0; i < 10; ++i) {
            a.handle(Button::Down);
            for (int k = 0; k < 30; ++k) a.update();
        }
        CHECK(a.error_scroll() == 10, "Scrollen: zehn einzelne Druecke = zehn Zeilen");
    }
    {  // gehalten (Wiederholung etwa alle 7 Bilder): 1, 1, 1, 1, dann 2, dann 3 ...
        App a(svc);
        open_long(a);
        for (int i = 0; i < 10; ++i) {
            a.handle(Button::Down);
            for (int k = 0; k < 7; ++k) a.update();
        }
        CHECK(a.error_scroll() == 18, "Scrollen: zehn Wiederholungen beschleunigen auf 18 Zeilen (" + std::to_string(a.error_scroll()) + ")");
        a.handle(Button::Up);
        CHECK(a.error_scroll() == 17, "Scrollen: eine Richtungsaenderung beginnt wieder mit einer Zeile");
        for (int k = 0; k < 30; ++k) a.update();
        a.handle(Button::Down);
        CHECK(a.error_scroll() == 18, "Scrollen: nach einer Pause wieder eine Zeile");
        for (int i = 0; i < 100; ++i) {
            a.handle(Button::Down);
            for (int k = 0; k < 7; ++k) a.update();
        }
        CHECK(a.error_scroll() == end, "Scrollen: beschleunigt, aber nie ueber das Ende hinaus");
        for (int i = 0; i < 100; ++i) {
            a.handle(Button::Up);
            for (int k = 0; k < 7; ++k) a.update();
        }
        CHECK(a.error_scroll() == 0, "Scrollen: beschleunigt zurueck bis ganz oben, nie darueber");
    }
}

// ---- Update der Fehlercode-Datei im Bildschirm Regel-Update ---------------------------------------------------------------------

void codes_update_flow_tests() {
    Canvas cv(App::kWidth, App::kHeight);
    Strings::missing().clear();
    auto go_to_update = [](App& a) {
        more_open(a, 2);
    };
    auto ready = [](const std::string& v, std::size_t n) {
        RuleUpdateOffer o;
        o.state = RuleUpdateOffer::State::Ready;
        o.new_version = v;
        o.new_rule_count = n;
        o.auth = "signature";
        o.signed_by = "0123456789abcdef";
        o.sha256 = std::string(64, 'a');
        return o;
    };
    FakeService base;
    base.errors = mk_errors(5);
    base.result.findings = {mk_finding("a.crit", Severity::Critical, false)};

    {  // nur Fehlercodes bereit
        FakeService svc = base;
        svc.codes_offer = ready("2026.12.10", 7);
        svc.errors_after_codes_install = mk_errors(3);
        App a(svc);
        run_check_via_ui(a, cv);
        press(a, {Button::Circle});
        go_to_update(a);
        CHECK(a.screen() == App::Screen::RulesUpdate, "Codes-Flow: Regel-Update offen");
        a.render(cv);
        press(a, {Button::Cross});
        CHECK(svc.codes_installs == 1 && svc.installs == 0, "Codes-Flow: Kreuz installiert nur die Fehlercodes");
        a.render(cv);
        press(a, {Button::Cross});
        CHECK(a.screen() == App::Screen::Maintenance, "Codes-Flow: Kreuz kommt zurueck");
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Start && a.finding_count() == 1, "Codes-Flow: Fehlercodes aendern die Befunde nicht");
        open_error_codes_via_ui(a);
        CHECK(a.selected_error_id() == svc.errors_after_codes_install.codes[0].id && a.error_selected() == 0, "Codes-Flow: die neue Liste gilt sofort");
    }
    {  // beides bereit
        FakeService svc = base;
        svc.offer = ready("2026.12.20", 60);
        svc.codes_offer = ready("2026.12.10", 7);
        App a(svc);
        run_check_via_ui(a, cv);
        CHECK(a.finding_count() == 1, "Codes-Flow: Befund vorhanden");
        press(a, {Button::Circle});
        go_to_update(a);
        a.render(cv);
        press(a, {Button::Cross});
        CHECK(svc.installs == 1 && svc.codes_installs == 1 && a.finding_count() == 0, "Codes-Flow: Regeln und Fehlercodes zusammen, die alten Befunde sind danach veraltet");
        a.render(cv);
    }
    {  // Regeln gehen, Fehlercodes scheitern: Fehlerbildschirm, Regeln gelten trotzdem
        FakeService svc = base;
        svc.offer = ready("2026.12.20", 60);
        svc.codes_offer = ready("2026.12.10", 7);
        svc.codes_install_result = {false, "write_failed", "", ""};
        App a(svc);
        run_check_via_ui(a, cv);
        press(a, {Button::Circle});
        go_to_update(a);
        press(a, {Button::Cross});
        a.render(cv);
        CHECK(svc.installs == 1 && svc.codes_installs == 1 && a.finding_count() == 0, "Codes-Flow: gescheiterte Fehlercodes machen die installierten Regeln nicht rueckgaengig");
        press(a, {Button::Cross});
        CHECK(a.screen() == App::Screen::Maintenance, "Codes-Flow: Fehlerbildschirm schliesst mit Kreuz");
    }
    {  // Regeln scheitern, Fehlercodes gehen
        FakeService svc = base;
        svc.offer = ready("2026.12.20", 60);
        svc.install_result = {false, "verify_failed", "", ""};
        svc.codes_offer = ready("2026.12.10", 7);
        App a(svc);
        run_check_via_ui(a, cv);
        press(a, {Button::Circle});
        go_to_update(a);
        press(a, {Button::Cross});
        a.render(cv);
        CHECK(a.finding_count() == 1, "Codes-Flow: scheiternde Regeln lassen die Befunde stehen");
    }
    {  // Fehlercodes abgelehnt: angezeigt, nichts zu installieren
        FakeService svc = base;
        svc.codes_offer.state = RuleUpdateOffer::State::Rejected;
        svc.codes_offer.reason = "sig_invalid";
        svc.codes_offer.old_version = "2026.11.10";
        App a(svc);
        go_to_update(a);
        a.render(cv);
        press(a, {Button::Cross});
        CHECK(svc.codes_installs == 0 && svc.installs == 0 && a.screen() == App::Screen::RulesUpdate, "Codes-Flow: abgelehnte Datei wird nicht installiert");
    }
    {  // Zuruecknehmen: nur wo es etwas gibt
        FakeService svc = base;
        svc.codes_offer.can_rollback = true;
        svc.codes_offer.installed_version = "2026.12.10";
        App a(svc);
        go_to_update(a);
        a.render(cv);
        press(a, {Button::Triangle});
        a.render(cv);
        press(a, {Button::Cross});
        CHECK(svc.codes_rollbacks == 1 && svc.rollbacks == 0, "Codes-Flow: Rollback nur fuer die Fehlercodes");
        a.render(cv);
        FakeService both = base;
        both.offer.can_rollback = both.codes_offer.can_rollback = true;
        both.offer.installed_version = both.codes_offer.installed_version = "2026.12.10";
        App b(both);
        go_to_update(b);
        press(b, {Button::Triangle, Button::Cross});
        CHECK(both.rollbacks == 1 && both.codes_rollbacks == 1, "Codes-Flow: sind beide zuruecknehmbar, wird beides zurueckgenommen");
    }
    {  // nichts da: die Anleitung wie bisher
        FakeService svc = base;
        App a(svc);
        go_to_update(a);
        a.render(cv);
        press(a, {Button::Cross});
        CHECK(a.screen() == App::Screen::RulesUpdate && svc.installs == 0 && svc.codes_installs == 0, "Codes-Flow: ohne Angebot tut Kreuz nichts");
    }
    {  // Download: Fehlercodes nur teilweise geholt
        FakeService svc = base;
        svc.url = "http://192.0.2.10:8000/regeln/";
        svc.download_result.ok = true;
        svc.download_result.codes_error = "http_status";
        svc.download_result.codes_file = "error_codes.json.sig";
        svc.offer = ready("2026.12.20", 60);
        App a(svc);
        go_to_update(a);
        press(a, {Button::Square, Button::Cross});
        a.render(cv);
        a.update();
        a.render(cv);
        CHECK(a.screen() == App::Screen::RulesUpdate && svc.downloads == 1, "Codes-Flow: Download gelaufen");
        for (const char* err : {"net_timeout", "write_failed"}) {
            svc.download_result.codes_error = err;
            press(a, {Button::Circle, Button::Cross, Button::Square, Button::Cross});
            a.render(cv);
            a.update();
            a.render(cv);
        }
    }
    CHECK(Strings::missing().empty(), "Codes-Flow: alle gezeichneten Texte existieren in beiden Sprachen (" + (Strings::missing().empty() ? std::string() : Strings::missing().front()) + ")");
    Strings::missing().clear();
    for (Lang l : {Lang::De, Lang::En}) {  // in beiden Sprachen
        FakeService svc = base;
        svc.offer = ready("2026.12.20", 60);
        svc.codes_offer = ready("2026.12.10", 7);
        svc.codes_offer.can_rollback = svc.offer.can_rollback = true;
        App a(svc, l);
        go_to_update(a);
        a.render(cv);
        press(a, {Button::Triangle});
        a.render(cv);
        press(a, {Button::Circle, Button::Cross});
        a.render(cv);
        press(a, {Button::Cross});
        a.render(cv);
    }
    CHECK(Strings::missing().empty(), "Codes-Flow: auch auf Englisch");
    Strings::missing().clear();
}

// Echter Dienst, echte Dateien: Datei-Update, Rollback und Download mit Signatur ueber die Oberflaeche.
void codes_update_service_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    const std::string codes_path = std::string(MEDIC_SOURCE_DIR) + "/knowledge/error_codes.json";
    const ErrorCodeSet shipped = load_error_codes_from_file(codes_path);
    json cj = json::parse(slurp(codes_path));
    cj["db_version"] = "2026.12.31";
    const std::string new_text = cj.dump(2) + "\n";
    auto spit = [](const fs::path& p, const std::string& t) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary | std::ios::trunc) << t;
    };
    auto clock = [] { return std::string("20261109T170000Z"); };
    auto go_to_update = [](App& a) {
        more_open(a, 2);
    };
    Canvas cv(App::kWidth, App::kHeight);
    Strings::missing().clear();

    {  // Datei-Update mit Pruefsumme, danach Rollback
        TempCopy t("b2_pos");
        spit(t.dir / "fs/data/ps5medic/knowledge/update/error_codes.json", new_text);
        spit(t.dir / "fs/data/ps5medic/knowledge/update/error_codes.json.sha256", sha256_hex(new_text) + "  error_codes.json\n");
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        LocalService svc(*platform, rules, clock);
        svc.set_error_codes(shipped);
        const auto offer = svc.check_codes_update();
        CHECK(offer.state == RuleUpdateOffer::State::Ready && offer.new_version == "2026.12.31" && offer.old_version == shipped.db_version && offer.old_rule_count == shipped.codes.size(),
              "Codes-E2E: Angebot kennt alte und neue Fehlercodes");
        CHECK(svc.check_rule_update().state == RuleUpdateOffer::State::None, "Codes-E2E: das Regel-Angebot bleibt leer");
        App a(svc);
        go_to_update(a);
        a.render(cv);
        press(a, {Button::Cross});
        a.render(cv);
        CHECK(slurp(t.dir / "fs/data/ps5medic/knowledge/error_codes.json") == new_text && svc.error_codes().db_version == "2026.12.31", "Codes-E2E: Kreuz installiert, die neuen Fehlercodes gelten sofort");
        CHECK(!fs::exists(t.dir / "fs/data/ps5medic/knowledge/rules.json"), "Codes-E2E: die Regeln bleiben unberuehrt");
        press(a, {Button::Cross, Button::Cross});  // zurueck nach Mehr, wieder oeffnen
        CHECK(svc.check_codes_update().can_rollback, "Codes-E2E: Rollback moeglich");
        a.render(cv);
        press(a, {Button::Triangle});
        a.render(cv);
        press(a, {Button::Cross});
        a.render(cv);
        CHECK(!fs::exists(t.dir / "fs/data/ps5medic/knowledge/error_codes.json") && svc.error_codes().db_version == shipped.db_version, "Codes-E2E: Rollback legt die Datei beiseite, die mitgelieferten Fehlercodes gelten wieder");
    }
    {  // Download mit Signatur: Regeln und Fehlercodes zusammen
        json nj = json::parse(slurp(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json"));
        nj["db_version"] = "2026.12.30";
        const std::string rules_text = nj.dump(2) + "\n";
        medic::Ed25519Seed seed;
        seed.fill(0x66);
        const medic::Ed25519KeyPair key = medic::ed25519_keypair_from_seed(seed);
        const std::vector<medic::TrustedKey> trusted = {medic::make_trusted_key(key.pk)};
        const std::string base = "http://192.0.2.10:8000/regeln/";
        TempCopy t("b2_pos");
        spit(t.dir / "fs/data/ps5medic/config.ini", "update_url=" + base + "\nrule_hint=off\n");  // der Hinweis-Abruf hat einen eigenen Test (rule_hint_tests)
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        LocalService svc(*platform, rules, clock);
        svc.set_error_codes(shipped);
        ScriptedHttp http;
        http.files[base + "rules.json"] = rules_text;
        http.files[base + "rules.json.sig"] = medic::make_signature_file(key, rules_text);
        http.files[base + "error_codes.json"] = new_text;
        http.files[base + "error_codes.json.sig"] = medic::make_signature_file(key, new_text);
        svc.set_http_client(&http);
        svc.set_trusted_keys(trusted);
        App a(svc);
        go_to_update(a);
        press(a, {Button::Square});
        a.render(cv);
        CHECK(http.asked.empty(), "Codes-E2E: die Rueckfrage allein benutzt das Netz nicht");
        press(a, {Button::Cross});
        a.render(cv);
        a.update();
        CHECK(http.asked.size() == 4 && http.asked[2] == base + "error_codes.json" && http.asked[3] == base + "error_codes.json.sig", "Codes-E2E: vier Abrufe, nur zur eingetragenen Adresse");
        a.render(cv);
        CHECK(svc.check_codes_update().state == RuleUpdateOffer::State::Ready && svc.check_codes_update().auth == "signature", "Codes-E2E: die geholten Fehlercodes sind mit Signatur geprueft");
        press(a, {Button::Cross});
        a.render(cv);
        CHECK(svc.run_check().rules_version == "2026.12.30" && svc.error_codes().db_version == "2026.12.31", "Codes-E2E: ein Kreuz installiert beides, beide gelten sofort");
        CHECK(slurp(t.dir / "fs/data/ps5medic/knowledge/error_codes.json") == new_text, "Codes-E2E: die Datei liegt im Wissensordner");
    }
    {  // untergeschobene Datei: ungueltige Signatur wird abgelehnt, nichts installiert
        medic::Ed25519Seed seed;
        seed.fill(0x66);
        const medic::Ed25519KeyPair key = medic::ed25519_keypair_from_seed(seed);
        medic::Ed25519Seed other_seed;
        other_seed.fill(0x77);
        const medic::Ed25519KeyPair other = medic::ed25519_keypair_from_seed(other_seed);
        const std::string base = "http://192.0.2.10:8000/regeln/";
        json nj = json::parse(slurp(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json"));
        nj["db_version"] = "2026.12.30";
        const std::string rules_text = nj.dump(2) + "\n";
        TempCopy t("b2_pos");
        spit(t.dir / "fs/data/ps5medic/config.ini", "update_url=" + base + "\nrule_hint=off\n");  // der Hinweis-Abruf hat einen eigenen Test (rule_hint_tests)
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        LocalService svc(*platform, rules, clock);
        svc.set_error_codes(shipped);
        ScriptedHttp http;
        http.files[base + "rules.json"] = rules_text;
        http.files[base + "rules.json.sig"] = medic::make_signature_file(key, rules_text);
        http.files[base + "error_codes.json"] = new_text;
        http.files[base + "error_codes.json.sig"] = medic::make_signature_file(other, new_text);  // falscher Schluessel
        svc.set_http_client(&http);
        svc.set_trusted_keys({medic::make_trusted_key(key.pk)});
        App a(svc);
        go_to_update(a);
        press(a, {Button::Square, Button::Cross});
        a.render(cv);
        a.update();
        a.render(cv);
        CHECK(svc.check_codes_update().state != RuleUpdateOffer::State::Ready && !fs::exists(t.dir / "fs/data/ps5medic/knowledge/update/error_codes.json"),
              "Codes-E2E: Fehlercodes mit fremdem Schluessel werden schon beim Herunterladen abgelehnt");
        CHECK(svc.check_rule_update().state == RuleUpdateOffer::State::Ready, "Codes-E2E: die gueltig signierten Regeln bleiben angeboten");
        press(a, {Button::Cross});
        a.render(cv);
        CHECK(svc.error_codes().db_version == shipped.db_version && !fs::exists(t.dir / "fs/data/ps5medic/knowledge/error_codes.json"), "Codes-E2E: die abgelehnte Datei wird nicht installiert");
    }
    CHECK(Strings::missing().empty(), "Codes-E2E: keine fehlenden Texte");
    Strings::missing().clear();
}

// Jeder Text der UI (beide Sprachen) besteht nur aus Zeichen, die es in der eingebauten Schrift gibt.
void i18n_glyph_tests() {
    std::string missing;
    std::set<std::string> glyphs;
    for (Lang l : {Lang::De, Lang::En}) {
        const auto& S = Strings::get(l);
        for (const auto& k : S.keys()) {
            const std::string s = S(k);
            for (std::size_t i = 0; i < s.size();) {
                const std::size_t start = i;
                next_codepoint(s, i);
                glyphs.insert(s.substr(start, i - start));
            }
        }
    }
    for (const auto& g : glyphs)
        for (auto id : {Font::Id::Small, Font::Id::Body})
            if (g != " " && glyph_missing(Font::get(id), g)) missing += g + " ";
    CHECK(missing.empty(), "i18n: alle Zeichen der Texte gibt es in der Schrift (fehlen: " + missing + ")");
}

// Ohne Befunde heisst "keine Befunde" nur dann "in Ordnung", wenn alle Pruefbereiche gelesen wurden (gruener Titel); sonst neutral und mit der Liste.
void coverage_ui_tests() {
    const Color ok_green = rgb(76, 208, 138);  // kOk in app.cpp
    auto has_color = [](const Canvas& c, Color col) {
        for (int y = 0; y < c.height(); y += 2)
            for (int x = 0; x < c.width(); x += 2)
                if (c.at(x, y) == col) return true;
        return false;
    };
    auto screen_after_check = [&](bool all_tested, Canvas& cv, Canvas& start_cv) {
        FakeService svc;
        svc.result.fw = "12.00";
        svc.result.model = "CFI-7021";
        svc.result.rules_version = "t";
        svc.result.coverage = {{"boot_log", "Startverlauf", "Boot history", true}, {"error_history", "Fehlerverlauf", "Error history", all_tested}};
        App app(svc);
        run_check_via_ui(app, cv);
        CHECK(app.screen() == App::Screen::Findings && app.finding_count() == 0, "Abdeckung: Check ohne Befunde");
        app.render(cv);
        press(app, {Button::Circle});
        app.render(start_cv);
    };
    Canvas clean(App::kWidth, App::kHeight), clean_start(App::kWidth, App::kHeight), partial(App::kWidth, App::kHeight), partial_start(App::kWidth, App::kHeight);
    screen_after_check(true, clean, clean_start);
    screen_after_check(false, partial, partial_start);
    CHECK(has_color(clean, ok_green) && has_color(clean_start, ok_green), "Abdeckung: voll gedeckt -> gruener Titel und gruene Startzeile");
    CHECK(!has_color(partial, ok_green) && !has_color(partial_start, ok_green), "Abdeckung: nicht alles gelesen -> nichts in Gruen (kein 'in Ordnung')");
    bool differs = false;
    for (int y = 0; y < partial.height() && !differs; y += 2)
        for (int x = 0; x < partial.width(); x += 2)
            if (partial.at(x, y) != clean.at(x, y)) {
                differs = true;
                break;
            }
    CHECK(differs, "Abdeckung: die Befundliste zeigt den Unterschied");
}

// Nach einer erfolgreichen Reparatur prueft die App erneut und sagt, ob der Befund noch gemeldet wird (Orange = weiterhin gemeldet).
void redetect_ui_tests() {
    const Color warn = rgb(255, 179, 71);  // kWarn in app.cpp
    auto has_color = [](const Canvas& c, Color col) {
        for (int y = 0; y < c.height(); y += 2)
            for (int x = 0; x < c.width(); x += 2)
                if (c.at(x, y) == col) return true;
        return false;
    };
    for (const bool fixed : {true, false}) {
        FakeService svc;
        svc.result.fw = "12.00";
        svc.result.model = "CFI-7021";
        svc.result.rules_version = "t";
        svc.result.findings = {mk_finding("a.crit", Severity::Critical, true)};
        svc.plan = mk_plan();
        svc.plan.rule_id = "a.crit";
        Canvas cv(App::kWidth, App::kHeight);
        App app(svc);
        run_check_via_ui(app, cv);
        press(app, {Button::Triangle, Button::Cross});
        const std::string tag = fixed ? "Re-Detect (behoben): " : "Re-Detect (besteht weiter): ";
        CHECK(app.screen() == App::Screen::FixDone && svc.applies == 1 && svc.checks == 1, tag + "Reparatur angewendet, noch keine zweite Pruefung");
        app.render(cv);
        CHECK(svc.checks == 1 && !has_color(cv, warn), tag + "'Pruefe erneut' ist gezeichnet, die Pruefung laeuft erst danach");
        if (fixed) svc.result.findings.clear();  // die Konsole meldet den Befund nach der Reparatur nicht mehr
        app.update();
        CHECK(svc.checks == 2 && app.screen() == App::Screen::FixDone, tag + "erneute Pruefung genau einmal");
        app.render(cv);
        CHECK(has_color(cv, warn) == !fixed, tag + (fixed ? "kein Orange: nichts mehr gemeldet" : "Orange: wird weiterhin gemeldet"));
        app.update();
        CHECK(svc.checks == 2, tag + "keine weitere Pruefung");
        press(app, {Button::Cross});
        CHECK(app.screen() == App::Screen::Findings && svc.checks == 2 && app.finding_count() == (fixed ? 0 : 1), tag + "Kreuz zeigt die frische Befundliste ohne neue Pruefung");
    }
}

// Die Detailansicht nennt die Verlaesslichkeit des Befunds: Gruen = hoch, Orange = niedrig, dazu der Grund der Regel.
void confidence_ui_tests() {
    const Color ok = rgb(76, 208, 138), warn = rgb(255, 179, 71);  // kOk, kWarn in app.cpp
    auto has_color = [](const Canvas& c, Color col) {
        for (int y = 0; y < c.height(); y += 1)
            for (int x = 0; x < c.width(); x += 2)
                if (c.at(x, y) == col) return true;
        return false;
    };
    auto detail = [&](const Confidence& conf, Canvas& cv) {
        FakeService svc;
        svc.result.fw = "12.00";
        svc.result.model = "CFI-7021";
        svc.result.rules_version = "t";
        Finding f = mk_finding("a.info", Severity::Info, false);  // Hinweis ohne Reparatur: keine anderen gruenen/orangen Stellen
        f.confidence = conf;
        svc.result.findings = {f};
        App app(svc);
        run_check_via_ui(app, cv);
        press(app, {Button::Cross});
        CHECK(app.screen() == App::Screen::Detail, "Verlaesslichkeit: Details offen");
        app.render(cv);
    };
    Canvas high(App::kWidth, App::kHeight), low(App::kWidth, App::kHeight), mid(App::kWidth, App::kHeight), mid_reason(App::kWidth, App::kHeight);
    detail({"high", "doc", "", ""}, high);
    detail({"low", "derived", "", ""}, low);
    detail({"medium", "community", "", ""}, mid);
    detail({"medium", "community", "Das ist der Grund dieser Regel fuer die Verlaesslichkeit.", "This is the rule's reason for the confidence."}, mid_reason);
    CHECK(has_color(high, ok) && !has_color(high, warn), "Verlaesslichkeit: hoch in Gruen");
    CHECK(has_color(low, warn) && !has_color(low, ok), "Verlaesslichkeit: niedrig in Orange");
    CHECK(!has_color(mid, ok) && !has_color(mid, warn), "Verlaesslichkeit: mittel in neutraler Farbe");
    auto differs = [](const Canvas& a, const Canvas& b) {
        for (int y = 0; y < a.height(); y += 2)
            for (int x = 0; x < a.width(); x += 2)
                if (a.at(x, y) != b.at(x, y)) return true;
        return false;
    };
    CHECK(differs(mid, mid_reason), "Verlaesslichkeit: der Grund der Regel erscheint in den Details");
    CHECK(differs(high, low), "Verlaesslichkeit: Stufen sind unterscheidbar");
}

// Verlauf: der Dienst schreibt jede Pruefung in history.jsonl und vergleicht mit der letzten; die Details zeigen Dringlichkeit und Verlauf.
void history_ui_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    TempCopy t("b8_pos");
    auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
    int tick = 0;
    LocalService svc(*platform, rules, [&] { return std::string("20261111T1") + std::to_string(10 + tick++) + "00Z"; });
    const auto r1 = svc.run_check();
    CHECK(!r1.findings.empty() && r1.findings[0].status.empty() && r1.resolved.empty(), "Verlauf: erste Pruefung ohne Vergleich");
    const auto r2 = svc.run_check();
    CHECK(r2.findings.size() == r1.findings.size() && r2.findings[0].status == "recurring" && r2.findings[0].seen_runs == 2, "Verlauf: zweite Pruefung meldet denselben Befund als wiederkehrend");
    CHECK(load_history(platform->fs()).size() == 2, "Verlauf: beide Pruefungen stehen in history.jsonl");
    const auto rep = svc.make_report(ReportLang::De);
    CHECK(rep.saved, "Verlauf: Bericht gespeichert");
    std::string body;
    platform->fs().read_file(rep.path, body);
    CHECK(body.find("Verlauf: seit 11.11.2026 (2 Prüfungen in Folge)") != std::string::npos, "Verlauf: der Bericht nennt die Folge");

    auto differs = [](const Canvas& a, const Canvas& b) {
        for (int y = 0; y < a.height(); y += 2)
            for (int x = 0; x < a.width(); x += 2)
                if (a.at(x, y) != b.at(x, y)) return true;
        return false;
    };
    auto detail = [&](const std::string& status, int runs, Canvas& cv) {
        FakeService fk;
        fk.result.fw = "12.00";
        fk.result.model = "CFI-7021";
        fk.result.rules_version = "t";
        Finding f = mk_finding("a.warn", Severity::Warning, false);
        f.status = status;
        f.first_seen = "20261105T080000Z";
        f.seen_runs = runs;
        fk.result.findings = {f};
        App app(fk);
        run_check_via_ui(app, cv);
        press(app, {Button::Cross});
        app.render(cv);
    };
    Canvas none(App::kWidth, App::kHeight), fresh(App::kWidth, App::kHeight), rec(App::kWidth, App::kHeight);
    detail("", 0, none);
    detail("new", 1, fresh);
    detail("recurring", 4, rec);
    CHECK(differs(none, fresh) && differs(fresh, rec) && differs(none, rec), "Verlauf: die Details zeigen neu und wiederkehrend verschieden");
    {  // vorlaeufig: confirm_runs 2 bei einer Pruefung sieht anders aus als sofort bestaetigt
        auto pending = [&](int confirm, Canvas& cv) {
            FakeService fk;
            fk.result.fw = "12.00";
            fk.result.model = "CFI-7021";
            fk.result.rules_version = "t";
            Finding f = mk_finding("a.info", Severity::Info, false);
            f.status = "new";
            f.seen_runs = 1;
            f.confirm_runs = confirm;
            fk.result.findings = {f};
            App app(fk);
            run_check_via_ui(app, cv);
            press(app, {Button::Cross});
            app.render(cv);
        };
        Canvas sure(App::kWidth, App::kHeight), prov(App::kWidth, App::kHeight);
        pending(1, sure);
        pending(2, prov);
        CHECK(differs(sure, prov), "Verlauf: ein vorlaeufiger Befund wird in den Details als vorlaeufig gezeigt");
    }
}

// Selbsttest in der UI: Liste, Hinweis vor dem Lauf, ein Test je update(), Abbruch nach dem laufenden Test, nur Schnelltests.
// Nutzer-Tests in der UI: Pad-Tasten und Anzeige-Muster; Ergebnisse gehen an den Dienst, nie ohne Zutun als "bestanden".
void usertest_ui_tests() {
    Canvas cv(App::kWidth, App::kHeight);
    auto open_list = [&](App& a) { more_open(a, 1); };
    // Controller-Test (Kachel auf der Startseite): Auswertung im Kern (tests/test_padtest.cpp), hier der Bildschirm: Einstieg, Schritte ueber pad_sample, Zusammenfassung, Eintrag.
    struct PadDriver {
        App& app;
        std::uint32_t now = 1000;
        Canvas cv{App::kWidth, App::kHeight};
        void feed(const medic::PadSample& smp, int ms = 16) {
            app.pad_sample(smp, now);
            now += static_cast<std::uint32_t>(ms);
        }
        void hold(const medic::PadSample& smp, int total_ms) {
            for (int e = 0; e < total_ms; e += 16) feed(smp);
        }
        void look() { app.render(cv); }  // jeder Schritt wird auch gezeichnet (kein Absturz, kein Ueberlauf)
    };
    auto pad_neutral = [] {
        medic::PadSample smp;
        smp.extra = true;
        return smp;
    };
    {   // Einstieg: die Kachel oeffnet den Test, Kreis geht zur Startseite zurueck, nichts eingetragen; im Selbsttest oeffnet L1 ihn nicht mehr
        FakeService svc;
        App a(svc);
        start_open(a, 3);
        CHECK(a.screen() == App::Screen::PadTest, "Controller-Test: die Kachel auf der Startseite oeffnet ihn");
        a.render(cv);
        press(a, {Button::Circle});
        CHECK(a.screen() == App::Screen::Start && svc.recorded.empty(), "Controller-Test: Kreis im Einstieg geht zur Startseite zurueck, nichts eingetragen");
        open_list(a);
        press(a, {Button::L1});
        CHECK(a.screen() == App::Screen::SelfTest, "Selbsttest: L1 oeffnet den Controller-Test nicht mehr (er liegt auf der Startseite)");
    }
    {   // Hinweise zu Controller-Werkzeugen im Einstieg (21. Dez. 2026): Texte in allen fuenf Sprachen, Anzeige ohne Ueberlauf (nur Zeichnen)
        for (Lang l : {Lang::De, Lang::En, Lang::Fr, Lang::It, Lang::Es})
            for (const char* key : {"padtest.tool.omnipad", "padtest.tool.omnipad_old", "padtest.tool.hearbridge", "padtest.tool.poords4"}) {
                const auto& S = Strings::get(l);
                CHECK(S.has(key) && !S(key).empty(), std::string("Controller-Test: Hinweistext vorhanden: ") + key);
            }
        CHECK(Strings::get(Lang::De).fmt("padtest.tool.omnipad_old", {{"v", "1.7.0"}}).find("1.7.0") != std::string::npos, "Controller-Test: Fassung im Hinweis eingesetzt");
        struct NoteService : FakeService {
            std::vector<ContextLine> pad_tool_notes() override { return {{"omnipad", {}}, {"omnipad_old", {{"v", "1.7.0"}}}, {"hearbridge", {}}, {"poords4", {}}}; }
        };
        for (Lang l : {Lang::De, Lang::En, Lang::Fr, Lang::It, Lang::Es}) {
            NoteService svc;
            App a(svc, l);
            start_open(a, 3);
            a.render(cv);
            CHECK(a.screen() == App::Screen::PadTest, "Controller-Test: Einstieg mit Werkzeug-Hinweisen zeichnet");
        }
    }
    {   // Akkustand: Texte in allen fuenf Sprachen, Anzeige im Einstieg und in der Zusammenfassung (nur Zeichnen: kein Absturz), vor dem Test nichts Unbekanntes
        for (Lang l : {Lang::De, Lang::En, Lang::Fr, Lang::It, Lang::Es})
            for (const char* key : {"padtest.battery", "padtest.battery_charging", "padtest.battery_full", "padtest.battery_low"}) {
                const std::string t = Strings::get(l).fmt(key, {{"pct", "64"}});
                CHECK(Strings::get(l).has(key) && t.find("64") != std::string::npos && t.find("{pct}") == std::string::npos, std::string("Controller-Test: Akkutext ") + key + " (" + lang_code(l) + ")");
            }
        FakeService svc;
        App a(svc);
        start_open(a, 3);
        PadDriver d{a};
        for (const auto& st : {std::pair<int, int>{64, 0}, {64, 1}, {100, 2}, {12, 0}, {12, 1}, {-1, -1}}) {  // Prozent, Status
            medic::PadSample smp = pad_neutral();
            smp.battery_pct = st.first;
            smp.battery_state = st.second;
            d.feed(smp);
            d.look();  // Einstieg
        }
        press(a, {Button::Cross});  // Start
        medic::PadSample smp = pad_neutral();
        smp.battery_pct = 12;
        smp.battery_state = 0;
        d.feed(smp);
        for (int i = 0; i < 2; ++i) {  // Kreis zweimal beendet den Tasten-Schritt
            medic::PadSample circle = smp;
            circle.buttons = medic::kPadCircle;
            d.feed(circle);
            d.feed(smp);
        }
        for (int i = 1; i < medic::PadTest::kStageCount; ++i) press(a, {Button::Triangle});  // die uebrigen Schritte ueberspringen: Zusammenfassung
        d.feed(smp);
        d.look();
        CHECK(a.screen() == App::Screen::PadTest, "Controller-Test: Zusammenfassung mit Akkustand wird gezeichnet");
    }
    {   // alle sechs Schritte, dann eintragen
        FakeService svc;
        App a(svc);
        start_open(a, 3);
        press(a, {Button::Cross});  // Einstieg, Start
        PadDriver d{a};
        d.feed(pad_neutral());
        d.look();
        const std::uint32_t bits[medic::PadTest::kButtons] = {medic::kPadCross, medic::kPadCircle, medic::kPadSquare, medic::kPadTriangle, medic::kPadL1,   medic::kPadR1,
                                                              medic::kPadL2,    medic::kPadR2,     medic::kPadL3,     medic::kPadR3,       medic::kPadOptions, medic::kPadTouch,
                                                              medic::kPadUp,    medic::kPadDown,   medic::kPadLeft,   medic::kPadRight};
        for (int i = 0; i < medic::PadTest::kButtons; ++i) {
            medic::PadSample smp = pad_neutral();
            smp.buttons = bits[i];
            d.feed(smp);
            d.feed(pad_neutral());
            if (i == 7) d.look();
        }
        d.look();
        press(a, {Button::Down, Button::Square});  // Richtungen und Quadrat sind im Tasten-Schritt keine Bedienung
        CHECK(a.screen() == App::Screen::PadTest, "Controller-Test: Tasten-Schritt reagiert nicht auf Tasten als Bedienung");
        press(a, {Button::Cross});  // weiter: Sticks in Ruhe
        d.hold(pad_neutral(), 5000);
        d.look();
        press(a, {Button::Cross});  // weiter: Rundlauf
        for (int deg = 0; deg < 360; deg += 2) {
            const double ang = deg * 3.14159265358979 / 180.0;
            medic::PadSample smp = pad_neutral();
            smp.lx = smp.rx = static_cast<std::uint8_t>(std::lround(128 + 127 * std::cos(ang)));
            smp.ly = smp.ry = static_cast<std::uint8_t>(std::lround(128 + 127 * std::sin(ang)));
            d.feed(smp);
        }
        d.look();
        press(a, {Button::Cross});  // weiter: Trigger
        for (int v = 0; v <= 255; v += 5) {
            medic::PadSample smp = pad_neutral();
            smp.l2 = smp.r2 = static_cast<std::uint8_t>(v);
            d.feed(smp);
        }
        d.feed(pad_neutral());
        d.look();
        press(a, {Button::Cross});  // weiter: Touchpad
        for (int r = 0; r < medic::PadTest::kRows; ++r)
            for (int cc = 0; cc < medic::PadTest::kCols; ++cc) {
                medic::PadSample smp = pad_neutral();
                smp.touch_count = 1;
                smp.finger[0].x = cc * 320 + 160;
                smp.finger[0].y = r * 360 + 180;
                d.feed(smp);
            }
        medic::PadSample two = pad_neutral();
        two.touch_count = 2;
        two.finger[0].x = 300;
        two.finger[0].y = 300;
        two.finger[1].x = 1500;
        two.finger[1].y = 700;
        d.feed(two);
        d.look();
        press(a, {Button::Cross});  // weiter: Bewegung
        medic::PadSample rest = pad_neutral();
        rest.vb[2] = 9.8f;
        d.hold(rest, 4000);
        d.look();
        medic::PadSample moved = rest;
        moved.va[0] = 2.5f;
        moved.vb[0] = 5.0f;
        d.feed(moved);
        d.look();
        press(a, {Button::Cross});  // weiter: Zusammenfassung
        a.render(cv);
        CHECK(a.screen() == App::Screen::PadTest && svc.recorded.empty(), "Controller-Test: in der Zusammenfassung ist noch nichts eingetragen");
        press(a, {Button::Cross});
        CHECK(a.screen() == App::Screen::Start && svc.recorded.size() == 1 && svc.recorded[0].id == "hw.pad.buttons" && svc.recorded[0].status == TestStatus::Passed && svc.recorded[0].reason.empty(),
              "Controller-Test: alle Schritte ok = bestanden, eingetragen");
    }
    {   // Kreis zweimal im Tasten-Schritt, die uebrigen Schritte ueberspringen: Warnung mit fehlenden Tasten
        FakeService svc;
        App a(svc);
        start_open(a, 3);
        press(a, {Button::Cross});
        PadDriver d{a};
        d.feed(pad_neutral());
        for (int i = 0; i < 2; ++i) {
            medic::PadSample smp = pad_neutral();
            smp.buttons = medic::kPadCircle;
            d.feed(smp);
            d.feed(pad_neutral());
        }
        d.look();
        press(a, {Button::Triangle, Button::Triangle, Button::Triangle, Button::Triangle, Button::Triangle});  // Sticks, Rundlauf, Trigger, Touchpad, Bewegung
        a.render(cv);
        press(a, {Button::Cross});
        CHECK(a.screen() == App::Screen::Start && svc.recorded.size() == 1 && svc.recorded[0].status == TestStatus::Warn && svc.recorded[0].reason == "buttons_missing",
              "Controller-Test: fehlende Tasten = Warnung (buttons_missing), eingetragen");
    }
    {   // Kreis mitten im Test: zurueck ohne Eintrag
        FakeService svc;
        App a(svc);
        start_open(a, 3);
        press(a, {Button::Cross});
        PadDriver d{a};
        d.feed(pad_neutral());
        d.feed(pad_neutral());
        for (int i = 0; i < 2; ++i) {
            medic::PadSample smp = pad_neutral();
            smp.buttons = medic::kPadCircle;
            d.feed(smp);
            d.feed(pad_neutral());
        }
        CHECK(a.screen() == App::Screen::PadTest, "Controller-Test: Kreis zweimal beendet nur den Tasten-Schritt");
        {  // wie auf der Konsole: der Dienst reicht erst den Messwert, dann das Tastenereignis desselben Drucks weiter (Pruefung 1. Dez. 2026)
            FakeService s2;
            App a2(s2);
            start_open(a2, 3);
            press(a2, {Button::Cross});
            PadDriver d2{a2};
            d2.feed(pad_neutral());
            medic::PadSample circ = pad_neutral();
            circ.buttons = medic::kPadCircle;
            d2.feed(circ);
            press(a2, {Button::Circle});  // erster Druck: im Tasten-Schritt ohne Wirkung
            d2.feed(pad_neutral());
            a2.pad_sample(circ, d2.now);  // zweiter Druck: der Messwert beendet den Schritt ...
            press(a2, {Button::Circle});  // ... und das Ereignis dazu kommt im selben Durchlauf
            CHECK(a2.screen() == App::Screen::PadTest && s2.recorded.empty(), "Controller-Test: der zweite Kreis beendet den Tasten-Schritt und verlaesst den Test nicht");
            d2.now += 16;
            d2.feed(pad_neutral());
            press(a2, {Button::Circle});  // ein spaeterer, eigener Druck bricht ab
            CHECK(a2.screen() == App::Screen::Start, "Controller-Test: ein spaeterer Kreis bricht wie bisher ab");
        }
        press(a, {Button::Circle});  // jetzt in Sticks in Ruhe: Kreis bricht ab
        CHECK(a.screen() == App::Screen::Start && svc.recorded.empty(), "Controller-Test: Kreis in einem Schritt bricht ab, nichts eingetragen");
    }
    {   // ohne Controller-Zustand steht ein Hinweis im Einstieg; Quadrat in der Zusammenfassung beginnt von vorn
        FakeService svc;
        App a(svc);
        start_open(a, 3);
        a.render(cv);  // Einstieg ohne Zustand (Hinweis)
        press(a, {Button::Cross});
        PadDriver d{a};
        d.feed(pad_neutral());
        for (int i = 0; i < 2; ++i) {
            medic::PadSample smp = pad_neutral();
            smp.buttons = medic::kPadCircle;
            d.feed(smp);
            d.feed(pad_neutral());
        }
        press(a, {Button::Triangle, Button::Triangle, Button::Triangle, Button::Triangle, Button::Triangle});  // alle weiteren Schritte ueberspringen
        a.render(cv);
        press(a, {Button::Square});
        a.render(cv);
        CHECK(a.screen() == App::Screen::PadTest && svc.recorded.empty(), "Controller-Test: Quadrat in der Zusammenfassung beginnt von vorn, nichts eingetragen");
        press(a, {Button::Circle});  // im ersten Schritt zaehlt Kreis als Taste, ohne Wirkung
        CHECK(a.screen() == App::Screen::PadTest, "Controller-Test: Kreis im Tasten-Schritt ist eine Taste, keine Bedienung");
    }
    {   // Anzeige: sechs Muster, dann Urteil
        FakeService svc;
        App a(svc);
        open_list(a);
        press(a, {Button::R1});
        for (int i = 0; i < 6; ++i) {
            a.render(cv);
            press(a, {Button::Cross});
        }
        a.render(cv);
        CHECK(a.screen() == App::Screen::UserTest && svc.recorded.empty(), "Nutzer-Test: nach den Mustern kommt die Frage, noch kein Ergebnis");
        press(a, {Button::Triangle});
        CHECK(a.screen() == App::Screen::SelfTest && svc.recorded.size() == 1 && svc.recorded[0].id == "hw.display.pattern" && svc.recorded[0].status == TestStatus::Warn && svc.recorded[0].reason == "user_reported", "Nutzer-Test: Auffaelligkeit = Warnung (user_reported)");
        FakeService s2;
        App b(s2);
        open_list(b);
        press(b, {Button::R1, Button::Cross, Button::Cross, Button::Cross, Button::Cross, Button::Cross, Button::Cross, Button::Circle});
        CHECK(s2.recorded.size() == 1 && s2.recorded[0].status == TestStatus::Skipped && s2.recorded[0].reason == "unknown", "Nutzer-Test: keine Antwort (Kreis) = skipped, weiss nicht");
        FakeService s3;
        App d(s3);
        open_list(d);
        press(d, {Button::R1, Button::Cross, Button::Circle});
        CHECK(d.screen() == App::Screen::SelfTest && s3.recorded.empty(), "Nutzer-Test: Abbruch waehrend der Muster traegt nichts ein");
        FakeService s4;
        App e(s4);
        open_list(e);
        press(e, {Button::R1, Button::Cross, Button::Cross, Button::Cross, Button::Cross, Button::Cross, Button::Cross, Button::Cross});
        CHECK(s4.recorded.size() == 1 && s4.recorded[0].status == TestStatus::Passed, "Nutzer-Test: 'nichts aufgefallen' = bestanden (Urteil des Nutzers)");
    }
}

// Screenshot-Hook: ohne Anforderung passiert nichts; mit Anforderung genau ein neues PNG im eigenen Ordner, die Anforderung ist danach weg.
void shot_hook_tests() {
    const fs::path dir = fs::temp_directory_path() / ("medic-shot-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    const std::string request = (dir / "devloop-shot").string(), folder = (dir / "screenshots").string();
    Canvas cv(64, 48);
    cv.clear(rgb(10, 20, 30));
    std::string path;
    CHECK(!serve_shot_request(cv, request, folder, &path) && !fs::exists(folder), "Hook: ohne Anforderung passiert nichts (kein Ordner, kein Bild)");
    std::ofstream(request) << "x";
    CHECK(serve_shot_request(cv, request, folder, &path), "Hook: mit Anforderung wird ein Bild geschrieben");
    CHECK(!fs::exists(request), "Hook: die Anforderung ist danach entfernt");
    std::ifstream in(path, std::ios::binary);
    char sig[8] = {};
    in.read(sig, 8);
    CHECK(path.find(folder) == 0 && std::string(sig + 1, 3) == "PNG" && fs::file_size(path) > 64 * 48 * 3, "Hook: gueltige PNG-Datei im eigenen Ordner");
    CHECK(!serve_shot_request(cv, request, folder, &path), "Hook: eine Anforderung bedient genau ein Bild");
    for (int i = 0; i < kShotMaxFiles; ++i) std::ofstream((fs::path(folder) / ("alt" + std::to_string(i) + ".png")).string()) << "x";
    std::ofstream(request) << "x";
    CHECK(!serve_shot_request(cv, request, folder, &path) && !fs::exists(request), "Hook: liegen schon zu viele Bilder im Ordner, wird nichts mehr geschrieben");
    std::error_code ec;
    fs::remove_all(dir, ec);
}

void selftest_ui_tests() {
    FakeService svc;
    Canvas cv(App::kWidth, App::kHeight);
    App a(svc);
    more_open(a, 1);
    CHECK(a.screen() == App::Screen::SelfTest, "Selbsttest-UI: Mehr, zweiter Eintrag oeffnet den Selbsttest");
    a.render(cv);
    press(a, {Button::Cross});  // Hinweis vor dem Lauf
    a.render(cv);
    CHECK(a.screen() == App::Screen::SelfTest, "Selbsttest-UI: Kreuz zeigt zuerst den Hinweis");
    press(a, {Button::Circle});
    press(a, {Button::Square});  // nur Schnelltests: laeuft sofort
    a.render(cv);
    int guard = 0;
    while (guard++ < 40) {  // jedes update() macht einen Schritt, danach wird gezeichnet
        a.update();
        a.render(cv);
    }
    const std::size_t quick = std::count_if(selftest_registry().begin(), selftest_registry().end(), [](const TestDef& d) { return d.tier == TestTier::Quick; });
    CHECK(svc.selftest_begins == 1 && svc.selftest_runs == static_cast<int>(quick) && svc.selftest_ends == 1 && !svc.last_cancelled, "Selbsttest-UI: Marker einmal, nur die Schnelltests laufen, Ende gemeldet");
    for (const auto& r : svc.last_results) CHECK(r.status != TestStatus::Passed || r.id.rfind("hw.storage.read", 0) != 0, "Selbsttest-UI: der Lesetest lief bei 'nur Schnelltests' nicht");
    press(a, {Button::Circle});
    CHECK(a.screen() == App::Screen::Maintenance, "Selbsttest-UI: Kreis zurueck zu Mehr");

    // Alle Tests, Abbruch nach dem ersten
    FakeService svc2;
    App b(svc2);
    more_open(b, 1);
    press(b, {Button::Cross, Button::Cross});  // oeffnen, Hinweis, starten
    b.render(cv);
    b.update();  // Marker
    b.render(cv);
    b.update();  // erster Test
    b.render(cv);
    press(b, {Button::Circle});
    b.render(cv);
    for (int i = 0; i < 12; ++i) {
        b.update();
        b.render(cv);
    }
    CHECK(svc2.selftest_runs == 1 && svc2.selftest_ends == 1 && svc2.last_cancelled, "Selbsttest-UI: Kreis bricht nach dem laufenden Test ab");
    int cancelled = 0;
    for (const auto& r : svc2.last_results) cancelled += r.status == TestStatus::Cancelled ? 1 : 0;
    CHECK(cancelled == static_cast<int>(svc2.last_results.size()) - 1 && !svc2.last_results.empty(), "Selbsttest-UI: der Rest steht als abgebrochen im Ergebnis, nie als bestanden");

    // Gruendlich: nur ueber Dreieck und Bestaetigung; Standard laesst Last und Schreiben aus
    FakeService svc3;
    App c(svc3);
    more_open(c, 1);
    press(c, {Button::Cross, Button::Cross});  // Standard: Hinweis, starten
    for (int i = 0; i < 40; ++i) {
        c.render(cv);
        c.update();
    }
    int standard = 0, thorough = 0;
    int run_all = 0;
    for (const auto& d : selftest_registry()) {
        if (d.tier == TestTier::User) continue;  // Nutzer-Tests laufen nie im Ablauf
        (d.tier == TestTier::Thorough ? thorough : standard) += 1;
        ++run_all;
    }
    CHECK(svc3.selftest_runs == standard && thorough > 0, "Selbsttest-UI: Standard startet keine Last- und Schreibtests");
    FakeService svc4;
    App d4(svc4);
    more_open(d4, 1);
    press(d4, {Button::Triangle});  // Gruendlich: Hinweis, noch nichts gestartet
    d4.render(cv);
    CHECK(svc4.selftest_begins == 0 && svc4.selftest_runs == 0, "Selbsttest-UI: Gruendlich zeigt zuerst den Hinweis, es laeuft nichts");
    press(d4, {Button::Circle});
    press(d4, {Button::Triangle, Button::Cross});
    for (int i = 0; i < 60; ++i) {
        d4.render(cv);
        d4.update();
    }
    CHECK(svc4.selftest_runs == run_all, "Selbsttest-UI: Gruendlich nach Bestaetigung laeuft alle Tests (ohne Nutzer-Tests)");

    // Marker nicht schreibbar: Tests mit Last oder Schreiben laufen nicht (ein Absturz bliebe sonst unbemerkt), die anderen schon; Speicherfehler wird gemeldet
    FakeService svc5;
    svc5.begin_ok = false;
    svc5.end_ok = false;
    App d5(svc5);
    more_open(d5, 1);
    press(d5, {Button::Triangle});
    press(d5, {Button::Circle});
    press(d5, {Button::Triangle, Button::Cross});
    for (int i = 0; i < 80; ++i) {
        d5.render(cv);
        d5.update();
    }
    int risky = 0, marker_skipped = 0;
    for (const auto& d : selftest_registry())
        if (d.tier != TestTier::User && (d.risk == "load" || d.risk == "write")) ++risky;
    for (const auto& r : svc5.last_results) marker_skipped += (r.status == TestStatus::Skipped && r.reason == "marker_unwritable") ? 1 : 0;
    CHECK(risky > 0 && marker_skipped == risky && svc5.selftest_runs == run_all - risky, "Selbsttest-UI: ohne Marker laufen Last- und Schreibtests nicht, der Rest laeuft");
    d5.render(cv);
    CHECK(svc5.selftest_ends == 1 && d5.screen() == App::Screen::SelfTest, "Selbsttest-UI: Ende meldet das Speichern, die Seite bleibt bedienbar");
}

// Einmal-Hinweise (Marc, 30. Nov. 2026): Ereignisse (Neustart ohne Herunterfahren, Fehlerverlauf, Abstuerze) nur einmal zeigen, danach nur Neues
void once_tests() {
    {  // Merkliste
        Finding a, b, c;
        a.rule_id = "x.event";
        a.once = true;
        a.evidence_path = "x.events[].ts";
        a.evidence = {"t1", "t2"};
        b.rule_id = "x.state";
        b.evidence = {"s"};
        c.rule_id = "x.noev";
        c.once = true;
        SeenMap seen;
        std::vector<Finding> v = {a, b, c};
        CHECK(apply_once(v, seen) && v.size() == 3 && seen["x.events[].ts"].size() == 2 && seen["x.noev"].size() == 1, "Einmal-Hinweise: beim ersten Mal alles sichtbar, Belege gemerkt");
        v = {a, b, c};
        CHECK(!apply_once(v, seen) && v.size() == 1 && v[0].rule_id == "x.state", "Einmal-Hinweise: beim zweiten Mal nur der Zustand, keine Ereignisse");
        a.evidence = {"t3", "t1", "t2"};
        v = {a, b};
        CHECK(apply_once(v, seen) && v.size() == 2 && v[0].evidence == std::vector<std::string>{"t3"}, "Einmal-Hinweise: ein neues Ereignis erscheint, nur mit dem neuen Beleg");
        v = {a};
        CHECK(!apply_once(v, seen) && v.empty(), "Einmal-Hinweise: und auch das nur einmal");
        {  // zwei Regeln mit demselben Beleg teilen sich die Liste (sys.unclean_boot und sys.unclean_boot_history)
            Finding h = a;
            h.rule_id = "x.event_history";
            v = {h};
            CHECK(!apply_once(v, seen) && v.empty(), "Einmal-Hinweise: eine zweite Regel mit demselben Beleg zeigt das Ereignis nicht noch einmal");
            SeenMap s2;
            v = {a, h};
            CHECK(apply_once(v, s2) && v.size() == 1 && v[0].rule_id == "x.event", "Einmal-Hinweise: im selben Check-up nimmt die erste Regel das Ereignis");
            SeenMap old = {{"x.event", {"t1", "t2", "t3"}}};  // Liste einer Testfassung, die je Regel-ID merkte
            v = {a};
            CHECK(!apply_once(v, old) && v.empty(), "Einmal-Hinweise: eine Liste je Regel-ID gilt weiter");
        }
        CHECK(once_key("CE-1 - NPXS40087 - 43x, 2026-11-30T13:05:29Z") == "CE-1 - NPXS40087, 2026-11-30T13:05:29Z" && once_key("a - 12x") == "a" &&
                  once_key("a - 12 x, b") == "a - 12 x, b" && once_key("2026-11-30T13:05:29Z") == "2026-11-30T13:05:29Z",
              "Einmal-Hinweise: Schluessel ohne Zaehler");
        CHECK(once_count("CE-1 - NPXS40087 - 43x, 2026-11-30T13:05:29Z") == 43 && once_count("a - 12x") == 12 && once_count("a - 12 x, b") == -1 && once_count("t1") == -1,
              "Einmal-Hinweise: Zaehler eines Eintrags");
        Finding e1;
        e1.rule_id = "x.err";
        e1.once = true;
        e1.evidence_path = "x.pairs[].label";
        e1.evidence = {"CE-1 - NPXS40087 - 43x, 2026-11-30T13:05:29Z"};
        v = {e1};
        apply_once(v, seen);
        e1.evidence = {"CE-1 - NPXS40087 - 42x, 2026-11-30T13:05:29Z"};
        v = {e1};
        CHECK(!apply_once(v, seen) && v.empty(), "Einmal-Hinweise: sinkt nur der Zaehler (alter Eintrag verworfen), ist nichts neu (.52, 30. Nov. 2026)");
        e1.evidence = {"CE-1 - NPXS40087 - 43x, 2026-11-30T13:05:29Z"};
        v = {e1};
        CHECK(!apply_once(v, seen) && v.empty(), "Einmal-Hinweise: derselbe Zaehler wie schon gezeigt ist nichts Neues");
        e1.evidence = {"CE-1 - NPXS40087 - 45x, 2026-11-30T13:05:29Z"};
        v = {e1};
        CHECK(apply_once(v, seen) && v.size() == 1, "Einmal-Hinweise: steigt der Zaehler bei gleichem Zeitpunkt (Uhr zurueckgestellt), ist das neu");
        e1.evidence = {"CE-1 - NPXS40087 - 45x, 2026-11-30T18:00:00Z"};
        v = {e1};
        CHECK(apply_once(v, seen) && v.size() == 1, "Einmal-Hinweise: ein neues Auftreten am selben Tag ist neu");
        SeenMap legacy = {{"x.pairs[].label", {"CE-1 - NPXS40087, 2026-11-30T13:05:29Z"}}};  // ohne Zaehler gemerkt (Testfassung): der Zaehler macht nichts neu
        e1.evidence = {"CE-1 - NPXS40087 - 42x, 2026-11-30T13:05:29Z"};
        v = {e1};
        CHECK(!apply_once(v, legacy) && v.empty(), "Einmal-Hinweise: ohne Zaehler gemerkt bleibt gemerkt");
        SeenMap big;
        for (int i = 0; i < 400; ++i) {
            Finding e = a;
            e.evidence = {"e" + std::to_string(i)};
            std::vector<Finding> one = {e};
            apply_once(one, big);
        }
        CHECK(big["x.events[].ts"].size() == kSeenPerRule && big["x.events[].ts"].back() == "e399", "Einmal-Hinweise: je Gruppe nur die juengsten Eintraege");
    }
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    {
        int n = 0;
        for (const auto& r : rules.rules) n += r.once ? 1 : 0;
        const auto is_once = [&](const char* id) {
            for (const auto& r : rules.rules)
                if (r.id == id) return r.once && r.fix.empty() && r.confirm_runs == 1;
            return false;
        };
        CHECK(n >= 7 && is_once("sys.unclean_boot") && is_once("sys.unclean_boot_history") && is_once("errors.recurring_system_app") && is_once("kraken.game_crashed"),
              "Einmal-Hinweise: die Ereignis-Regeln, ohne Reparatur");
    }
    const auto has = [](const CheckResult& r, const char* id) {
        return std::any_of(r.findings.begin(), r.findings.end(), [&](const Finding& f) { return f.rule_id == id; });
    };
    const auto unclean = [](const CheckResult& r) {
        return std::find_if(r.findings.begin(), r.findings.end(), [](const Finding& f) { return f.rule_id == "sys.unclean_boot"; });
    };
    {
        TempCopy t("e2_pos");
        auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
        int tick = 0;
        LocalService svc(*platform, rules, [&] { return std::string("20261130T1") + std::to_string(10 + tick++) + "00Z"; });
        const auto r1 = svc.run_check();
        const auto u1 = unclean(r1);
        CHECK(u1 != r1.findings.end() && u1->once && u1->evidence.size() == 3 && u1->evidence[0] > u1->evidence[2] && !fs::exists(t.dir / "fs/data/ps5medic/seen.json"),
              "Einmal-Hinweise: erster Check-up zeigt die Neustarts (neueste zuerst); gemerkt wird erst mit der Anzeige");
        CHECK(has(svc.run_check(), "sys.unclean_boot"), "Einmal-Hinweise: wurde der Check-up nie angezeigt, erscheinen sie beim naechsten wieder");
        svc.commit_events();
        CHECK(fs::exists(t.dir / "fs/data/ps5medic/seen.json"), "Einmal-Hinweise: nach der Anzeige gemerkt");
        const auto r2 = svc.run_check();
        svc.commit_events();
        CHECK(!has(r2, "sys.unclean_boot"), "Einmal-Hinweise: der naechste Check-up zeigt sie nicht mehr");
        CHECK(std::find(r2.resolved.begin(), r2.resolved.end(), "sys.unclean_boot") == r2.resolved.end(), "Einmal-Hinweise: ein schon gezeigtes Ereignis gilt nicht als behoben");
        {  // Bericht und Support-Paket zeigen weiter alles
            const ReportResult rep = svc.make_report(ReportLang::De);
            const std::string content = rep.saved && fs::exists(t.dir / "fs" / rep.path.substr(1)) ? slurp(t.dir / "fs" / rep.path.substr(1)) : std::string();
            CHECK(content.find("sys.unclean_boot") != std::string::npos && content.find("2026-11-09") != std::string::npos,
                  "Einmal-Hinweise: der Bericht nennt die Neustarts auch dann, wenn die Befundliste sie schon gezeigt hat");
        }
        {
            const auto list = svc.checks();
            StoredCheck newer, older;
            CHECK(list.size() == 3 && svc.load_check(list[0].id, newer) && svc.load_check(list[2].id, older) && older.findings.size() == r1.findings.size(),
                  "Einmal-Hinweise: der erste Check-up bleibt gespeichert, wie er gezeigt wurde");
            const auto it = std::find_if(older.findings.begin(), older.findings.end(), [](const Finding& f) { return f.rule_id == "sys.unclean_boot"; });
            CHECK(it != older.findings.end() && it->once, "Einmal-Hinweise: once steht im gespeicherten Check-up");
            const CheckDiff d = compare_checks(newer, older);
            CHECK(std::none_of(d.resolved.begin(), d.resolved.end(), [](const Finding& f) { return f.rule_id == "sys.unclean_boot"; }), "Einmal-Hinweise: im Vergleich nicht behoben");
            // ein Check-up aus 0.6.1 kennt once nicht: der Dienst traegt es beim Laden nach
            const fs::path file = t.dir / "fs/data/ps5medic/checks" / (list[2].id + ".json");
            std::string text = slurp(file);
            const std::string flag = "\"once\": true";
            CHECK(text.find(flag) != std::string::npos, "Einmal-Hinweise: Schreibweise des Feldes in der Datei");
            for (std::size_t at = text.find(flag); at != std::string::npos; at = text.find(flag)) text.replace(at, flag.size(), "\"x\": 1");
            std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
            StoredCheck old2;
            CHECK(svc.load_check(list[2].id, old2), "Einmal-Hinweise: alter Check-up laedt");
            const CheckDiff d2 = compare_checks(newer, old2);
            CHECK(std::none_of(d2.resolved.begin(), d2.resolved.end(), [](const Finding& f) { return f.rule_id == "sys.unclean_boot"; }),
                  "Einmal-Hinweise: auch gegen einen Check-up aus 0.6.1 nicht behoben");
        }
        std::ofstream(t.dir / "fs/system_data/priv/vshlog/vshlog.0.txt", std::ios::app) << "Wed, 11 Nov 2026 06:19:27 +0000 Boot up (build#1, MAIN_SOC)\n"
                                                                                           "Wed, 11 Nov 2026 08:19:27 +0000 Boot up (build#1, POWER_BUTTON)\n";
        const auto r3 = svc.run_check();
        svc.commit_events();
        const auto u3 = unclean(r3);
        CHECK(u3 != r3.findings.end() && u3->evidence.size() == 1 && u3->evidence[0].rfind("2026-11-11", 0) == 0, "Einmal-Hinweise: ein neuer Neustart erscheint, nur er");
        {  // Nachpruefung nach einer Reparatur: der eben gezeigte Hinweis bleibt stehen, bis ein neuer Check-up laeuft
            const auto rr = svc.run_recheck();
            svc.commit_events();
            const auto ur = unclean(rr);
            CHECK(ur != rr.findings.end() && ur->evidence == u3->evidence, "Einmal-Hinweise: nach einer Reparatur steht der Hinweis noch da");
            const auto rr2 = svc.run_recheck();  // noch eine Reparatur
            svc.commit_events();
            const auto ur2 = unclean(rr2);
            CHECK(ur2 != rr2.findings.end() && ur2->status == u3->status && ur2->seen_runs == u3->seen_runs && ur2->first_seen == u3->first_seen,
                  "Einmal-Hinweise: uebernommen zaehlt nicht als erneut festgestellt (Verlauf und Dringlichkeit bleiben)");
            const auto hist = load_history(platform->fs());
            CHECK(!hist.empty() && std::none_of(hist.back().findings.begin(), hist.back().findings.end(), [](const auto& f) { return f.first == "sys.unclean_boot"; }),
                  "Einmal-Hinweise: ein uebernommener Hinweis steht nicht im Verlauf der Nachpruefung");
        }
        CHECK(svc.dismiss_event("sys.unclean_boot") && !svc.dismiss_event("sys.unclean_boot"), "Einmal-Hinweise: Erledigt nimmt ihn aus dem Check-up");
        CHECK(!has(svc.run_recheck(), "sys.unclean_boot"), "Einmal-Hinweise: erledigt bleibt auch bei der Nachpruefung weg");
        CHECK(!has(svc.run_check(), "sys.unclean_boot"), "Einmal-Hinweise: danach wieder nichts");
        svc.commit_events();
        // Wochen spaeter ohne neues Ereignis: die Neustarts liegen ausserhalb der 14 Tage, sys.unclean_boot_history trifft zu, zeigt sie aber nicht noch einmal
        std::ofstream(t.dir / "fs/system_data/priv/vshlog/vshlog.0.txt", std::ios::app) << "Wed, 11 Nov 2026 09:00:00 +0000 Shutdown\n"
                                                                                           "Tue, 08 Dec 2026 08:00:00 +0000 Boot up (build#1, MAIN_SOC)\n"
                                                                                           "Tue, 08 Dec 2026 09:00:00 +0000 Shutdown\n";
        const auto r4 = svc.run_check();
        CHECK(!has(r4, "sys.unclean_boot") && !has(r4, "sys.unclean_boot_history"), "Einmal-Hinweise: dieselben Neustarts kommen nicht als zweiter Hinweis wieder");
    }
    {  // ohne Schreibzugriff wird nichts gemerkt und nichts weggelassen (PC, Bericht aus einem Snapshot)
        TempCopy t2("e2_pos");
        auto ro = make_snapshot_platform(t2.dir.string(), /*writable=*/false);
        LocalService s2(*ro, rules, [] { return std::string("20261130T120000Z"); });
        const bool first = has(s2.run_check(), "sys.unclean_boot");
        s2.commit_events();
        CHECK(first && has(s2.run_check(), "sys.unclean_boot"), "Einmal-Hinweise: ohne Schreibzugriff immer sichtbar");
    }
    {  // Oberflaeche: nie ausgeblendet (auch wenn die Regel in 0.6.1 ausgeblendet wurde), Options heisst Erledigt
        FakeService es;
        Finding ev = mk_finding("e.event", Severity::Warning, false);
        ev.once = true;
        es.result.findings = {mk_finding("e.warn", Severity::Warning, false), ev};
        es.ign = ::medic::set_hidden({}, "e.event", Severity::Warning, "20261116T120000Z", true);
        App a(es);
        Canvas c(App::kWidth, App::kHeight);
        run_check_via_ui(a, c);
        CHECK(a.finding_count() == 2 && es.commits == 1, "Einmal-Hinweise: eine frueher ausgeblendete Ereignis-Regel ist sichtbar; die Anzeige meldet 'gesehen'");
        press(a, {Button::Down, Button::Options});
        CHECK(a.finding_count() == 1 && es.dismissed == std::vector<std::string>{"e.event"} && es.ign.size() == 1 && es.ign[0].active,
              "Einmal-Hinweise: Options nimmt den Hinweis aus der Liste und blendet nichts aus");
        press(a, {Button::Options});
        CHECK(a.finding_count() == 0 && es.ign.size() == 2, "Einmal-Hinweise: ein gewoehnlicher Befund wird weiter ausgeblendet");
    }
}

void checks_archive_tests() {
    const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
    auto count_files = [](const fs::path& dir) {
        int n = 0;
        if (fs::exists(dir))
            for (auto& e : fs::directory_iterator(dir)) n += e.is_regular_file() ? 1 : 0;
        return n;
    };
    TempCopy t("b8_pos");
    auto platform = make_snapshot_platform(t.dir.string(), /*writable=*/true);
    int tick = 0;
    LocalService svc(*platform, rules, [&] { return std::string("20261111T1") + std::to_string(10 + tick++) + "00Z"; });
    CHECK(svc.checks().empty(), "Check-ups: anfangs keine gespeichert");
    const auto r1 = svc.run_check();
    const auto r2 = svc.run_check();
    const auto r3 = svc.run_check();
    CHECK(count_files(t.dir / "fs/data/ps5medic/checks") == 3, "Check-ups: jeder Check-up ist eine eigene Datei");
    const auto list = svc.checks();
    CHECK(list.size() == 3, "Check-ups: drei in der Liste");
    CHECK(list.size() == 3 && list[0].ts > list[1].ts && list[1].ts > list[2].ts, "Check-ups: neueste zuerst");
    CHECK(list.size() == 3 && list[0].total == static_cast<int>(r3.findings.size()) && list[0].fw == r3.fw && list[0].rules_version == r3.rules_version, "Check-ups: Zusammenfassung stimmt");
    StoredCheck sc;
    CHECK(list.size() == 3 && svc.load_check(list[0].id, sc) && sc.findings.size() == r3.findings.size() && sc.findings[0].rule_id == r3.findings[0].rule_id &&
              sc.findings[0].text_de == r3.findings[0].text_de && sc.findings[0].text_en == r3.findings[0].text_en && sc.findings[0].evidence == r3.findings[0].evidence &&
              sc.findings[0].fix == r3.findings[0].fix && sc.findings[0].severity == r3.findings[0].severity && sc.findings[0].status == r3.findings[0].status &&
              sc.findings[0].seen_runs == r3.findings[0].seen_runs && sc.coverage.size() == r3.coverage.size(),
          "Check-ups: ein geladener Check-up gleicht dem gemeldeten (Text, Beleg, Reparatur, Verlauf)");
    CHECK(list.size() == 3 && svc.load_check(list[2].id, sc) && sc.findings[0].status.empty(), "Check-ups: der erste Check-up hat keinen Vergleich (damals)");
    CHECK(!svc.load_check("../etc", sc) && !svc.load_check("gibt-es-nicht", sc) && !svc.load_check("", sc), "Check-ups: ungueltige oder fehlende id wird abgelehnt");
    // gleiche Zeit: nie ueberschreiben
    StoredCheck dup;
    dup.ts = list[2].ts;
    dup.fw = "dup";
    std::string id;
    CHECK(save_check(*platform, dup, &id) && id != list[2].ts && count_files(t.dir / "fs/data/ps5medic/checks") == 4, "Check-ups: gleiche Zeit ueberschreibt nichts");
    StoredCheck orig;
    CHECK(load_check(platform->fs(), list[2].id, orig) && orig.fw != "dup", "Check-ups: die alte Datei ist unveraendert");
    // beschaedigte Datei wird uebersprungen
    std::ofstream(t.dir / "fs/data/ps5medic/checks/20261111T125900Z.json", std::ios::binary) << "{kaputt";
    auto p2 = make_snapshot_platform(t.dir.string(), true);
    CHECK(list_checks(p2->fs()).size() == 4, "Check-ups: beschaedigte Datei wird uebersprungen");
    auto ro = make_snapshot_platform(t.dir.string(), false);
    CHECK(!save_check(*ro, dup), "Check-ups: ohne Schreibzugriff wird nichts gespeichert");
    {  // Loeschen (Marc, 28. Nov. 2026): einzeln, alle bis auf die juengsten und eine Grenze beim Speichern; nur Check-up-Dateien im eigenen Ordner
        TempCopy t2("b8_pos");  // eigene Kopie: die Tests danach brauchen die Check-ups von t
        fs::copy(t.dir / "fs/data/ps5medic", t2.dir / "fs/data/ps5medic", fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        const fs::path dir = t2.dir / "fs/data/ps5medic/checks";
        auto p3 = make_snapshot_platform(t2.dir.string(), true);
        auto ro = make_snapshot_platform(t2.dir.string(), false);
        const auto before = list_checks(p3->fs());
        const int files = count_files(dir);
        CHECK(before.size() == 4 && files == 5, "Check-ups loeschen: Ausgangslage (4 lesbare, 1 beschaedigte Datei)");
        CHECK(delete_check(*p3, before.back().id) && count_files(dir) == files - 1 && list_checks(p3->fs()).size() == before.size() - 1, "Check-ups loeschen: einzelner Check-up ist weg");
        CHECK(!delete_check(*p3, before.back().id), "Check-ups loeschen: ein schon geloeschter laesst sich nicht noch einmal loeschen");
        CHECK(!delete_check(*p3, "../history") && !delete_check(*p3, "") && !delete_check(*p3, "a/b"), "Check-ups loeschen: ungueltige id wird abgelehnt");
        CHECK(!delete_check(*ro, before.front().id) && count_files(dir) == files - 1, "Check-ups loeschen: ohne Schreibzugriff bleibt alles");
        std::ofstream(dir / "notiz.txt") << "x";
        IFileSystemRW* rw = p3->fs_rw();
        CHECK(rw && !rw->remove_check_file("/data/ps5medic/history.jsonl") && !rw->remove_check_file("/data/ps5medic/checks/../history.jsonl") &&
                  !rw->remove_check_file("/data/ps5medic/checks/notiz.txt") && !rw->remove_check_file("/data/homebrew/a.json") && !rw->remove_check_file("/data/ps5medic/checks") &&
                  fs::exists(t2.dir / "fs/data/ps5medic/history.jsonl") && fs::exists(dir / "notiz.txt"),
              "Check-ups loeschen: nur .json-Dateien im Ordner checks, nichts anderes");
        CHECK(!is_check_file_path("/data/ps5medic/checks/.json") && is_check_file_path("/data/ps5medic/checks/20261111T110000Z_2.json"), "Check-ups loeschen: Pfadpruefung");
        const int k = delete_checks_except_newest(*p3, 1);
        const auto after = list_checks(p3->fs());
        CHECK(k == files - 2, "Check-ups loeschen: alle bis auf den neuesten geloescht (Zahl) " + std::to_string(k));
        CHECK(after.size() == 1 && after[0].id == before.front().id, "Check-ups loeschen: der neueste bleibt");
        CHECK(fs::exists(dir / "notiz.txt") && fs::exists(t2.dir / "fs/data/ps5medic/history.jsonl"), "Check-ups loeschen: fremde Dateien und history.jsonl bleiben");
        CHECK(delete_checks_except_newest(*p3, 1) == 0, "Check-ups loeschen: nichts mehr zu loeschen");
        for (std::size_t i = 0; i < kChecksKeepAuto + 3; ++i) {
            StoredCheck s;
            char ts[32];
            std::snprintf(ts, sizeof ts, "20261201T10%04dZ", static_cast<int>(i));
            s.ts = ts;
            save_check(*p3, s);
        }
        {  // Uhr zurueckgestellt: der neue Check-up hat den aeltesten Namen, bleibt aber (Pruefung 28. Nov. 2026)
            StoredCheck old;
            old.ts = "20200101T000000Z";
            std::string oid;
            CHECK(save_check(*p3, old, &oid) && fs::exists(dir / (oid + ".json")), "Check-ups loeschen: der gerade gespeicherte bleibt, auch wenn die Uhr zurueckgestellt ist");
        }
        const auto capped = list_checks(p3->fs());
        CHECK(capped.size() == kChecksKeepAuto + 1 && capped.front().ts == "20261201T100052Z" && capped.back().ts == "20200101T000000Z",
              "Check-ups loeschen: beim Speichern bleiben nur die juengsten kChecksKeepAuto");
        int tick2 = 0;
        LocalService svc2(*p3, rules, [&] { return std::string("20261202T1") + std::to_string(10 + tick2++) + "00Z"; });
        CHECK(svc2.delete_older_checks(kChecksKeepManual) == static_cast<int>(kChecksKeepAuto + 1 - kChecksKeepManual) && svc2.checks().size() == kChecksKeepManual &&
                  svc2.delete_check(svc2.checks().front().id) && svc2.checks().size() == kChecksKeepManual - 1,
              "Check-ups loeschen: ueber den Dienst (aeltere, dann einzeln)");
    }

    // Vergleich
    StoredCheck a, b;
    auto fnd = [](const char* id, Severity sev) {
        Finding f;
        f.rule_id = id;
        f.severity = sev;
        return f;
    };
    a.findings = {fnd("r.both", Severity::Warning), fnd("r.new", Severity::Critical)};
    b.findings = {fnd("r.both", Severity::Warning), fnd("r.gone", Severity::Info)};
    const CheckDiff d = compare_checks(a, b);
    CHECK(d.added.size() == 1 && d.added[0].rule_id == "r.new" && d.resolved.size() == 1 && d.resolved[0].rule_id == "r.gone" && d.unchanged.size() == 1 && d.unchanged[0].rule_id == "r.both", "Vergleich: neu, behoben, unveraendert");
    CHECK(compare_checks(a, a).added.empty() && compare_checks(a, a).resolved.empty(), "Vergleich: gleicher Check-up ohne Unterschiede");
    {  // "Behoben durch Reparatur X": nur Reparaturen zwischen den beiden Check-ups, abgeschlossen und nicht zurueckgenommen
        auto tx = [](const char* txn, const char* ts, const char* fix, const char* rule, const char* state) {
            TxnInfo x;
            x.txn = txn;
            x.ts = ts;
            x.fix = fix;
            x.rule = rule;
            x.state = state;
            return x;
        };
        const std::vector<TxnInfo> j = {tx("t1", "20261116T090000Z", "smp_set_key", "r.a", "applied"),      tx("t2", "20261115T090000Z", "chmod_program_files", "r.b", "applied"),
                                        tx("t3", "20261116T093000Z", "autoload_fix_missing", "r.c", "undone"), tx("t4", "20261116T200000Z", "smp_set_key", "r.d", "applied"),
                                        tx("t5", "20261116T080000Z", "smp_set_key", "r.e", "applied"),         tx("t6", "20261116T091500Z", "quarantine_leftovers", "r.e", "applied"),
                                        tx("t7", "20261116T094500Z", "smp_set_key", "r.f", "aborted")};
        const auto links = repairs_between(j, {"r.a", "r.b", "r.c", "r.d", "r.e", "r.f", "r.x"}, "20261115T100000Z", "20261116T100000Z");
        std::map<std::string, std::string> by;
        for (const auto& l : links) by[l.rule_id] = l.fix + "/" + l.txn;
        CHECK(by.size() == 2 && by["r.a"] == "smp_set_key/t1" && by["r.e"] == "quarantine_leftovers/t6",
              "Verknuepfung: nur Reparaturen im Zeitfenster; zurueckgenommen, abgebrochen, vor oder nach dem Fenster zaehlen nicht; die juengste je Regel");
        CHECK(repairs_between(j, {"r.a"}, "", "20261116T100000Z").empty(), "Verknuepfung: ohne frueheren Check-up keine Behauptung");
        CHECK(repairs_between(j, {"r.d"}, "20261116T100000Z", "").size() == 1, "Verknuepfung: ohne obere Grenze zaehlt auch eine spaetere Reparatur");
    }
    {  // Schweregradwechsel und Einrichtung
        StoredCheck n2, o2;
        n2.findings = {fnd("r.up", Severity::Warning), fnd("r.same", Severity::Info)};
        o2.findings = {fnd("r.up", Severity::Info), fnd("r.same", Severity::Info)};
        n2.fw = "12.00";
        o2.fw = "12.00";
        n2.rules_version = "2026.11.54";
        o2.rules_version = "2026.11.53";
        n2.setup = {{"smp.version", "1.7beta12"}, {"games.count", "9"}, {"ampr.versions", "0.4.1"}};
        o2.setup = {{"smp.version", "1.7beta11"}, {"games.count", "9"}, {"kstuff.file_version", "1.7.1"}};
        const CheckDiff d2 = compare_checks(n2, o2);
        CHECK(d2.severity_changed.size() == 1 && d2.severity_changed[0].now.rule_id == "r.up" && d2.severity_changed[0].before == Severity::Info &&
                  d2.unchanged.size() == 1 && d2.unchanged[0].rule_id == "r.same" && d2.added.empty() && d2.resolved.empty(),
              "Vergleich: Schweregradwechsel steht nicht unter unveraendert");
        std::map<std::string, std::pair<std::string, std::string>> sc;
        for (const auto& c : d2.setup_changed) sc[c.key] = {c.from, c.to};
        CHECK(sc.size() == 4 && sc["rules_version"] == std::make_pair(std::string("2026.11.53"), std::string("2026.11.54")) && sc["smp.version"].second == "1.7beta12" &&
                  sc["ampr.versions"].first.empty() && sc["kstuff.file_version"].second.empty() && !sc.count("games.count") && !sc.count("fw"),
              "Vergleich: geaenderte Einrichtung, neu und weggefallen, Gleiches nicht");
        StoredCheck legacy = o2;  // alte Datei ohne Einrichtungsdaten: deren setup-Eintraege sind nicht "neu"
        legacy.setup.clear();
        legacy.rules_version = n2.rules_version;
        CHECK(compare_checks(n2, legacy).setup_changed.empty(), "Vergleich: alte Datei ohne Einrichtung meldet keine Einrichtungsaenderung");
        auto plr = make_snapshot_platform(t.dir.string(), true);
        StoredCheck rt = n2;
        rt.ts = "20261111T130500Z";
        std::string rid;
        StoredCheck back;
        const std::map<std::string, std::string> want_setup(n2.setup.begin(), n2.setup.end());
        const bool rt_ok = save_check(*plr, rt, &rid) && load_check(plr->fs(), rid, back);
        const std::map<std::string, std::string> got_setup(back.setup.begin(), back.setup.end());
        CHECK(rt_ok && got_setup == want_setup, "Check-ups: die Einrichtung bleibt beim Speichern und Laden erhalten");
    }

    // Oberflaeche: Liste, ansehen, nie reparieren, zurueck zum aktuellen, Vergleich
    {
        auto pl = make_snapshot_platform(t.dir.string(), true);
        LocalService s2(*pl, rules, [&] { return std::string("20261111T1") + std::to_string(10 + tick++) + "00Z"; });
        App app(s2);
        Canvas cv(App::kWidth, App::kHeight), cv2(App::kWidth, App::kHeight);
        run_check_via_ui(app, cv);  // frischer Check-up
        CHECK(app.screen() == App::Screen::Findings, "Check-up-Verlauf: aktueller Check-up da");
        const std::size_t live_n = app.finding_count();
        {  // Support-Paket aus dem Bericht: schreibt ZIP und Schluessel als neue Dateien im eigenen Ordner, nie ueberschreiben
            press(app, {Button::Square});
            CHECK(app.screen() == App::Screen::Report, "Support: Bericht offen");
            const std::size_t before = count_files(t.dir / "fs/data/ps5medic/support");
            press(app, {Button::Triangle});
            app.render(cv);
            CHECK(count_files(t.dir / "fs/data/ps5medic/support") == before + 2, "Support: ZIP und Schluessel liegen im Support-Ordner");
            press(app, {Button::Triangle});  // zweiter Druck tut nichts
            CHECK(count_files(t.dir / "fs/data/ps5medic/support") == before + 2, "Support: kein zweites Paket durch erneutes Druecken");
            press(app, {Button::Circle});
            CHECK(app.screen() == App::Screen::Findings, "Support: Kreis fuehrt zurueck");
            // Ausblenden ueber den echten Dienst: Datei entsteht, Warnung ja, kritisch nein
            CHECK(s2.set_hidden("r.test", Severity::Warning, true) && std::filesystem::exists(t.dir / "fs/data/ps5medic/ignored.json") && s2.ignored().size() == 1 && s2.ignored()[0].rule_id == "r.test",
                  "Ausblenden: der Dienst speichert die Ausblendung in ignored.json");
            CHECK(!s2.set_hidden("r.crit", Severity::Critical, true) && s2.ignored().size() == 1, "Ausblenden: der Dienst lehnt kritische Befunde ab");
            CHECK(s2.set_hidden("r.test", Severity::Warning, false) && !s2.ignored().empty() && !s2.ignored()[0].active, "Ausblenden: Wieder anzeigen macht den Eintrag inaktiv");
        }
        press(app, {Button::Circle});
        start_open(app, 2);
        CHECK(app.screen() == App::Screen::CheckList, "Check-up-Verlauf: Start -> Verlauf zeigt die Check-ups");
        app.render(cv);
        // Nur der aktuellste Check-up ist sichtbar; darunter die Zeile "Fruehere Check-ups". Weiter als bis dorthin geht es zugeklappt nicht;
        // Kreuz auf dieser Zeile klappt auf (der Bildschirm bleibt), erst danach sind die aelteren waehlbar
        press(app, {Button::Down, Button::Down});
        app.render(cv);
        press(app, {Button::Cross});
        CHECK(app.screen() == App::Screen::CheckList, "Check-up-Verlauf: Kreuz auf der Zeile Fruehere klappt nur auf");
        app.render(cv);
        press(app, {Button::Down, Button::Down});
        press(app, {Button::Cross});
        CHECK(app.screen() == App::Screen::Findings, "Check-up-Verlauf: Kreuz zeigt den gewaehlten Check-up");
        app.render(cv);
        press(app, {Button::Triangle});
        CHECK(app.screen() == App::Screen::Findings, "Check-up-Verlauf: im alten Stand wird nie repariert (Dreieck tut nichts)");
        press(app, {Button::Square});
        CHECK(app.screen() == App::Screen::Findings, "Check-up-Verlauf: im alten Stand kein Bericht");
        press(app, {Button::Cross});
        CHECK(app.screen() == App::Screen::Detail, "Check-up-Verlauf: Details des alten Stands");
        app.render(cv2);
        press(app, {Button::Triangle});
        CHECK(app.screen() == App::Screen::Detail, "Check-up-Verlauf: auch im Detail keine Reparatur");
        press(app, {Button::Circle, Button::Circle});
        CHECK(app.screen() == App::Screen::CheckList && app.finding_count() == live_n, "Check-up-Verlauf: Kreis bringt den aktuellen Check-up zurueck");
        press(app, {Button::Triangle});
        CHECK(app.screen() == App::Screen::CheckCompare, "Check-up-Verlauf: Dreieck vergleicht mit dem davor");
        app.render(cv);
        press(app, {Button::Down, Button::Up, Button::R1, Button::L1, Button::Circle});
        CHECK(app.screen() == App::Screen::CheckList, "Check-up-Verlauf: Kreis aus dem Vergleich");
        press(app, {Button::Square});
        CHECK(app.screen() == App::Screen::History, "Check-up-Verlauf: Quadrat zeigt die Reparaturen");
        press(app, {Button::Circle});
        CHECK(app.screen() == App::Screen::CheckList, "Check-up-Verlauf: Kreis aus den Reparaturen zurueck zur Liste");
        press(app, {Button::Circle});
        CHECK(app.screen() == App::Screen::Start, "Check-up-Verlauf: Kreis zurueck zum Start");
        // Loeschen mit Rueckfrage (Options): Kreis bricht ab, Kreuz loescht den gewaehlten Check-up; die Liste bleibt offen
        start_open(app, 2);
        const std::size_t n_before = s2.checks().size();
        press(app, {Button::Options});
        app.render(cv);
        press(app, {Button::Down, Button::Triangle, Button::L1});  // waehrend der Rueckfrage tun andere Tasten nichts
        CHECK(app.screen() == App::Screen::CheckList && s2.checks().size() == n_before, "Check-up-Verlauf: Rueckfrage vor dem Loeschen, andere Tasten tun nichts");
        press(app, {Button::Circle});
        CHECK(app.screen() == App::Screen::CheckList && s2.checks().size() == n_before, "Check-up-Verlauf: Kreis bricht das Loeschen ab");
        press(app, {Button::Options, Button::Cross});
        app.render(cv);
        CHECK(app.screen() == App::Screen::CheckList && s2.checks().size() + 1 == n_before, "Check-up-Verlauf: Kreuz loescht den gewaehlten Check-up");
        // Alle auf einmal (Marc, 19. Dez. 2026): in der Rueckfrage wechselt Quadrat zu "Alle loeschen", Kreis bricht auch dort ab, Kreuz loescht alle
        CHECK(s2.checks().size() > 1, "Check-up-Verlauf: fuer 'Alle loeschen' liegen mehrere Check-ups");
        press(app, {Button::Options, Button::Square});
        app.render(cv);
        write_png((std::filesystem::temp_directory_path() / "medic_checks_delete_all.png").string(), cv, 2);  // Sichtpruefung der Rueckfrage
        press(app, {Button::Circle});
        CHECK(s2.checks().size() + 1 == n_before, "Check-up-Verlauf: Kreis bricht auch 'Alle loeschen' ab");
        press(app, {Button::Options, Button::Square, Button::Cross});
        app.render(cv);
        CHECK(app.screen() == App::Screen::CheckList && s2.checks().empty(), "Check-up-Verlauf: Quadrat und Kreuz loeschen alle Check-ups");
        press(app, {Button::Down, Button::Cross, Button::Options, Button::Triangle});
        app.render(cv);
        CHECK(app.screen() == App::Screen::CheckList, "Check-up-Verlauf: nach dem Loeschen aller bleibt die leere Liste bedienbar");
        press(app, {Button::Circle});
    }
    // leere Liste und unlesbarer Eintrag
    {
        FakeService fk;
        App app(fk);
        Canvas cv(App::kWidth, App::kHeight);
        start_open(app, 2);
        app.render(cv);
        press(app, {Button::Cross, Button::Triangle, Button::Down, Button::Up, Button::R1, Button::L1});
        CHECK(app.screen() == App::Screen::CheckList, "Check-up-Verlauf: leere Liste, Tasten tun nichts");
    }
}

void games_tests() {
    using json = nlohmann::json;
    // Kern: Fakten und Befunde -> eine Zeile je Titel (nur synthetische Namen und IDs)
    {
        Facts f;
        f.set("fw.version", "12.00");
        f.set("games.fw", json::array({{{"titleid", "PPSA00001"}, {"name", "Testspiel Eins"}, {"required_fw", "13.60"}, {"sdk_fw", "12.00"}, {"backport", false}},
                                       {{"titleid", "PPSA00002"}, {"name", "PPSA00002"}, {"required_fw", "11.60"}, {"sdk_fw", ""}, {"backport", true}}}));
        f.set("games.need_backport", json::array({{{"titleid", "PPSA00001"}, {"required_fw", "13.60"}, {"desc", "PPSA00001: 13.60"}}}));
        f.set("smp.titles", json::array({{{"titleid", "PPSA00001"}, {"path", "/mnt/usb0/Eins.exfat"}, {"root", "/mnt/usb0"}, {"level", 1}, {"dup_count", 2}, {"active", true}},
                                         {{"titleid", "PPSA00001"}, {"path", "/mnt/usb0/PPSA00001-Ordner"}, {"root", "/mnt/usb0"}, {"level", 1}, {"dup_count", 2}, {"active", false}}}));
        f.set("smp.images", json::array({{{"name", "Eins.exfat"}, {"ext", ".exfat"}, {"path", "/mnt/usb0/Eins.exfat"}}}));
        f.set("appdb.entries", json::array({{{"titleid", "PPSA00002"}, {"path", "/user/app/PPSA00002"}}}));
        f.set("appdb.orphans", json::array());
        f.set("appdb.unregistered", json::array({{{"titleid", "PPSA00001"}, {"path", "/user/app/PPSA00001"}}}));
        f.set("errors.pairs", json::array({{{"code", "CE-00000-0"}, {"titleid", "PPSA00002"}, {"count", 3}, {"last", "2026-11-10"}}, {{"code", "CE-00000-0"}, {"titleid", ""}, {"count", 9}, {"last", ""}}}));
        f.set("savedata.foreign", json::array({{{"titleid", "PPSA00002"}, {"name", "Slot1"}}, {{"titleid", "PPSA00002"}, {"name", "Slot2"}}}));
        f.set("games.eboot_problems", json::array({{{"titleid", "PPSA00002"}}}));
        f.set("smp.log.lines", json::array({"[A] ohne Titel", "[REG] FAIL PPSA00002 0x80F50005", "[B] PPSA00001 ok"}));
        Finding warn;
        warn.rule_id = "t.warn";
        warn.severity = Severity::Warning;
        warn.evidence = {"PPSA00001: 13.60"};
        Finding crit;
        crit.rule_id = "t.crit";
        crit.severity = Severity::Critical;
        crit.evidence = {"Pfad /user/app/x", "PPSA00099 steht nur hier"};
        Finding other;
        other.rule_id = "t.none";
        other.evidence = {"kein Titel"};
        const auto games = collect_game_infos(f, {warn, crit, other});
        CHECK(games.size() == 3, "Spiele: drei Titel (zwei aus Fakten, einer nur aus einer Evidenz)");
        CHECK(games.size() == 3 && games[0].titleid == "PPSA00099" && games[0].worst == Severity::Critical && games[0].findings == std::vector<std::size_t>{1}, "Spiele: kritischster Titel zuerst, Befund-Index stimmt");
        CHECK(games.size() == 3 && games[1].titleid == "PPSA00001" && games[1].worst == Severity::Warning && games[1].findings == std::vector<std::size_t>{0}, "Spiele: Warnung vor Titel ohne Befund");
        CHECK(games.size() == 3 && games[2].titleid == "PPSA00002" && games[2].findings.empty(), "Spiele: Titel ohne Befund zuletzt");
        const auto& g1 = games[1];
        CHECK(g1.name == "Testspiel Eins" && g1.required_fw == "13.60" && g1.needs_backport && g1.backport == 0 && g1.installed == 1, "Spiele: Name, Firmware, Backport");
        CHECK(g1.sources.size() == 2 && g1.sources[0].kind == "image" && g1.sources[0].active && g1.sources[1].kind == "folder" && g1.sources[1].dup_count == 2, "Spiele: Quellen mit Art, Nutzung und Duplikat");
        CHECK(g1.registered == 0, "Spiele: Ordner ohne Eintrag in der Systemdatenbank");
        const auto& g2 = games[2];
        CHECK(g2.name.empty() && g2.registered == 1 && g2.backport == 1 && !g2.needs_backport, "Spiele: Name nur wenn bekannt, Eintrag vorhanden");
        CHECK(g2.errors.size() == 1 && g2.errors[0].count == 3 && g2.errors[0].last == "2026-11-10", "Spiele: Fehler der Konsole nur des Titels (Fehler ohne Titel zaehlen nicht)");
        CHECK(g2.foreign_saves == 2 && g2.eboot_bad && !g2.case_mismatch, "Spiele: Spielstaende und Dateipruefung");
        CHECK(g2.log_lines.size() == 1 && g2.log_lines[0].find("PPSA00002") != std::string::npos && g1.log_lines.size() == 1, "Spiele: Logzeilen mit der Titel-ID");
        // Ohne gelesene Systemdatenbank bleibt die Registrierung unbekannt
        Facts g;
        g.set("fw.version", "12.00");
        g.set("games.fw", json::array({{{"titleid", "PPSA00003"}, {"name", "PPSA00003"}, {"required_fw", ""}, {"sdk_fw", ""}, {"backport", false}}}));
        const auto only = collect_game_infos(g, {});
        CHECK(only.size() == 1 && only[0].registered == -1 && only[0].findings.empty(), "Spiele: Registrierung unbekannt, wenn die Systemdatenbank nicht gelesen wurde");
        CHECK(collect_game_infos(Facts{}, {}).empty(), "Spiele: ohne Fakten keine Titel");
        // Nicht eingehaengter Titel: der Name kommt aus der param.json des Quellordners (smp.titles); ein eingehaengter behaelt seinen
        Facts s;
        s.set("smp.titles", json::array({{{"titleid", "PPSA00004"}, {"path", "/data/homebrew/PPSA00004"}, {"root", "/data/homebrew"}, {"level", 1}, {"dup_count", 1}, {"active", false}, {"name", "Quellname"}},
                                         {{"titleid", "PPSA00005"}, {"path", "/data/homebrew/PPSA00005"}, {"root", "/data/homebrew"}, {"level", 1}, {"dup_count", 1}, {"active", false}}}));
        const auto src = collect_game_infos(s, {});
        CHECK(src.size() == 2 && src[0].name == "Quellname" && src[1].name.empty(), "Spiele: Name aus dem Quellordner, sonst leer");
        // Namen aus den Metadaten der Konsole: appmeta, Systemanwendungen (auch mit BOM), PS4-param.sfo; ein Name, der nur die Kennung wiederholt, zaehlt nicht
        {
            TempCopy tmp("b8_pos");
            auto put = [&](const std::string& rel, const std::string& content) {
                const auto path = tmp.dir / "fs" / rel;
                fs::create_directories(path.parent_path());
                std::ofstream(path, std::ios::binary) << content;
            };
            const auto pj = [](const std::string& n) { return "{\"localizedParameters\":{\"defaultLanguage\":\"en-US\",\"en-US\":{\"titleName\":\"" + n + "\"}}}"; };
            put("user/appmeta/PPSA00009/param.json", pj("Metaname"));
            put("system_ex/app/NPXS40074/sce_sys/param.json", "\xEF\xBB\xBF" + pj("Remote Play"));
            put("system_ex/app/NPXS40099/sce_sys/param.json", pj("NPXS40099"));
            put("user/app/FMGR88888/sce_sys/param.json", pj("Dateimanager"));
            std::string sfo("\0PSF", 4);
            sfo += std::string("\x01\x01\x00\x00", 4);
            auto u32 = [](std::uint32_t v) { return std::string(reinterpret_cast<const char*>(&v), 4); };
            sfo += u32(20 + 16) + u32(20 + 16 + 6) + u32(1);  // Schluesseltabelle, Datentabelle, 1 Eintrag
            sfo += std::string("\x00\x00\x04\x02", 4) + u32(5) + u32(5) + u32(0);  // key_off 0, fmt utf8, len 5, max 5, data_off 0
            sfo += std::string("TITLE\0", 6) + std::string("Alt\0\0", 5);
            put("system_data/priv/appmeta/CUSA00007/param.sfo", sfo);
            put("user/appmeta/CUSA00007/icon0.png", "x");
            auto pl = make_snapshot_platform(tmp.dir.string(), false);
            const Facts nf = collect_all(*pl);
            const json* nm = nf.get("titles.names");
            CHECK(nm && nm->is_object() && (*nm)["PPSA00009"] == "Metaname" && (*nm)["NPXS40074"] == "Remote Play" && (*nm)["FMGR88888"] == "Dateimanager", "Namen: appmeta, Systemanwendung mit BOM, /user/app");
            CHECK(nm && !nm->contains("NPXS40099") && (*nm)["CUSA00007"] == "Alt", "Namen: Kennung als Name zaehlt nicht, PS4-param.sfo wird gelesen");
        }
    }

    // Oberflaeche mit dem echten Kern gegen eine Fixture mit Spielen (synthetisch)
    {
        const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
        auto platform = make_snapshot_platform(std::string(MEDIC_SOURCE_DIR) + "/tests/fixtures/g1_pos");
        LocalService svc(*platform, rules, [] { return std::string("20261111T120000Z"); });
        CHECK(svc.games().empty(), "Spiele: vor dem Check-up nichts");
        App app(svc);
        Canvas cv(App::kWidth, App::kHeight);
        start_open(app, 1);  // Kachel 1: Spiele
        CHECK(app.screen() == App::Screen::Running, "Spiele: ohne Check-up wird erst geprueft");
        app.render(cv);
        app.update();
        CHECK(app.screen() == App::Screen::GameList, "Spiele: nach dem Check-up die Liste");
        app.render(cv);
        const auto games = svc.games();
        CHECK(!games.empty(), "Spiele: Liste hat Titel");
        press(app, {Button::Down, Button::Up, Button::R1, Button::L1});
        CHECK(app.screen() == App::Screen::GameList, "Spiele: Tasten in der Liste");
        press(app, {Button::Cross});
        CHECK(app.screen() == App::Screen::GameDetail, "Spiele: Kreuz oeffnet den Titel");
        app.render(cv);
        press(app, {Button::R1, Button::L1, Button::Down, Button::Up});
        CHECK(app.screen() == App::Screen::GameDetail, "Spiele: Tasten in der Einzelansicht");
        app.render(cv);
        const bool has_finding = !games.empty() && !games[0].findings.empty();
        CHECK(has_finding, "Spiele: der erste Titel hat einen Befund (Firmware-Anforderung)");
        press(app, {Button::Cross});
        CHECK(app.screen() == (has_finding ? App::Screen::Detail : App::Screen::GameDetail), "Spiele: Kreuz oeffnet den Befund");
        app.render(cv);
        press(app, {Button::Circle});
        CHECK(app.screen() == App::Screen::GameDetail, "Spiele: Kreis aus dem Befund zurueck zum Titel");
        press(app, {Button::Circle});
        CHECK(app.screen() == App::Screen::GameList, "Spiele: Kreis zurueck zur Liste");
        press(app, {Button::Circle});
        CHECK(app.screen() == App::Screen::Start, "Spiele: Kreis zurueck zum Start");
        press(app, {Button::Cross});  // Start-Auswahl steht noch auf Spiele: jetzt ohne neuen Check-up
        CHECK(app.screen() == App::Screen::GameList, "Spiele: mit vorhandenem Check-up gleich die Liste");
        press(app, {Button::Circle, Button::Up, Button::Square});
        CHECK(app.screen() == App::Screen::Running, "Spiele: Quadrat im Startbild prueft weiter");
    }
    // Ausblenden und Spiele: die Indizes der Spiele gehoeren zur sichtbaren Befundliste (sonst zeigte "Betrifft" den falschen Befund)
    {
        const RuleSet rules = load_rules_from_file(std::string(MEDIC_SOURCE_DIR) + "/knowledge/rules.json");
        TempCopy tc("g1_pos");
        auto pl = make_snapshot_platform(tc.dir.string(), true);
        LocalService svc(*pl, rules, [] { return std::string("20261111T120000Z"); });
        const CheckResult r = svc.run_check();
        const auto before = svc.games();
        int hide_at = -1;
        for (std::size_t i = 0; i < r.findings.size() && hide_at < 0; ++i)
            if (can_hide(r.findings[i].severity)) hide_at = static_cast<int>(i);
        CHECK(!before.empty() && hide_at >= 0, "Ausblenden/Spiele: Ausgangslage (ein ausblendbarer Befund, Spiele da)");
        if (hide_at >= 0 && !before.empty()) {
            const Finding hidden = r.findings[static_cast<std::size_t>(hide_at)];
            CHECK(svc.set_hidden(hidden.rule_id, hidden.severity, true), "Ausblenden/Spiele: Befund ausgeblendet");
            std::vector<Finding> visible;
            for (const auto& f : r.findings)
                if (f.rule_id != hidden.rule_id) visible.push_back(f);
            bool aligned = true;
            for (const auto& g : svc.games()) {
                std::set<std::string> now, want;
                for (const std::size_t idx : g.findings) {
                    if (idx >= visible.size()) aligned = false;
                    else now.insert(visible[idx].rule_id);
                }
                for (const auto& b : before)
                    if (b.titleid == g.titleid)
                        for (const std::size_t idx : b.findings)
                            if (r.findings[idx].rule_id != hidden.rule_id) want.insert(r.findings[idx].rule_id);
                if (now != want) aligned = false;
            }
            CHECK(aligned, "Ausblenden/Spiele: die Befund-Indizes der Spiele gehoeren zur sichtbaren Liste");
        }
    }
    // Leere Liste
    {
        FakeService fk;
        App app(fk);
        Canvas cv(App::kWidth, App::kHeight);
        start_open(app, 1);
        app.render(cv);
        app.update();
        CHECK(app.screen() == App::Screen::GameList, "Spiele: leere Liste wird gezeigt");
        app.render(cv);
        press(app, {Button::Cross, Button::Down, Button::Up, Button::R1, Button::L1});
        CHECK(app.screen() == App::Screen::GameList, "Spiele: leere Liste, Tasten tun nichts");
    }
}

void start_nav_tests() {
    // Steuerkreuz auf dem Startbildschirm: Hoch von jeder Kachel fuehrt gleich zum Statusfeld, Runter zur Kachel, von der man kam
    {
        FakeService fk;
        App app(fk);
        press(app, {Button::Down, Button::Down, Button::Down, Button::Down, Button::Up, Button::Cross});  // Kachel 4 (Mehr), dann hoch, Kreuz
        CHECK(app.screen() == App::Screen::Running, "Start: Hoch von einer Kachel erreicht das Statusfeld (ohne Ergebnis: Check-up)");
    }
    {
        FakeService fk;
        App app(fk);
        press(app, {Button::Down, Button::Down, Button::Down, Button::Down, Button::Up, Button::Down, Button::Cross});
        CHECK(app.screen() == App::Screen::Maintenance, "Start: Runter aus dem Statusfeld geht zur Kachel zurueck, von der man kam (Mehr)");
    }
    {
        FakeService fk;
        App app(fk);
        press(app, {Button::Down, Button::Down, Button::Down, Button::Up, Button::Down, Button::Cross});
        CHECK(app.screen() == App::Screen::PadTest, "Start: Runter aus dem Statusfeld geht auch zur dritten Kachel zurueck (Controller-Test)");
        press(app, {Button::Circle, Button::Down, Button::Down, Button::Cross});
        CHECK(app.screen() == App::Screen::Maintenance, "Start: Runter ueber die letzte Kachel hinaus bleibt bei Mehr");
    }
    {
        FakeService fk;
        App app(fk);
        press(app, {Button::Down, Button::Cross});  // erste Kachel nach Runter: Spiele
        CHECK(app.screen() != App::Screen::Maintenance && app.screen() != App::Screen::CheckList, "Start: Runter aus dem Statusfeld waehlt die erste Kachel");
    }
    {  // Quadrat prueft jederzeit neu
        FakeService fk;
        App app(fk);
        press(app, {Button::Square});
        CHECK(app.screen() == App::Screen::Running, "Start: Quadrat startet den Check-up");
    }
    {  // Zuruecksetzen (Dreieck im Startbild): Anzeige leer, naechster Check-up beginnt bei Null; Zeitstempel und Laufnummer im Kopf
        FakeService fk;
        fk.result.ts = "20261118T103207Z";
        fk.result.findings.push_back(mk_finding("a.rule", Severity::Warning, false));
        App app(fk);
        Canvas cv(App::kWidth, App::kHeight);
        press(app, {Button::Square});
        app.update();
        app.render(cv);
        app.update();
        CHECK(app.screen() == App::Screen::Findings && app.finding_count() == 1, "Reset: nach dem Check-up stehen die Befunde da");
        app.render(cv);
        press(app, {Button::Circle});
        CHECK(app.screen() == App::Screen::Start, "Reset: zurueck im Startbild");
        press(app, {Button::Triangle});
        app.render(cv);
        CHECK(app.screen() == App::Screen::Start && app.finding_count() == 0 && fk.checks == 1, "Reset: Dreieck leert die Anzeige, ohne zu pruefen");
        press(app, {Button::Cross});
        CHECK(app.screen() == App::Screen::Running, "Reset: danach startet das Kreuz einen neuen Check-up");
        app.update();
        app.render(cv);
        app.update();
        CHECK(fk.checks == 2 && app.finding_count() == 1, "Reset: der neue Check-up liest neu (zweiter Lauf am Dienst)");
        CHECK(Strings::missing().empty(), "Reset: kein Text fehlt");
    }
    {  // Bericht aus "Mehr" ohne Check-up: erst pruefen, dann der Bericht; Kreis fuehrt zurueck nach "Mehr"
        FakeService fk;
        App app(fk);
        Canvas cv(App::kWidth, App::kHeight);
        more_open(app, 4);
        CHECK(app.screen() == App::Screen::Running, "Bericht ohne Check-up: es wird erst geprueft (kein gruenes 'in Ordnung' ohne Pruefung)");
        app.update();
        app.render(cv);
        app.update();
        CHECK(app.screen() == App::Screen::Report, "Bericht ohne Check-up: nach dem Check-up der Bericht");
        press(app, {Button::Circle});
        CHECK(app.screen() == App::Screen::Maintenance, "Bericht aus Mehr: Kreis fuehrt zurueck nach Mehr");
        press(app, {Button::Circle});
        CHECK(app.screen() == App::Screen::Start, "Mehr: Kreis fuehrt ins Startbild");
    }
}

void splash_tests() {
    // Startbild: jede Taste, der Ablauf der Zeit fuehren zum Startbildschirm
    {
        FakeService fk;
        Canvas img(App::kWidth, App::kHeight);
        img.clear(rgb(10, 20, 30));
        Canvas cv(App::kWidth, App::kHeight);
        {
            App app(fk);
            app.show_splash(img);
            CHECK(app.screen() == App::Screen::Splash, "Startbild: wird gezeigt");
            app.render(cv);
            CHECK(cv.at(100, 100) == rgb(10, 20, 30), "Startbild: das Bild fuellt den Bildschirm");
            app.handle(Button::Down);
            CHECK(app.screen() == App::Screen::Start, "Startbild: eine Taste ueberspringt es");
        }
        {
            App app(fk);
            app.show_splash(img);
            for (int i = 0; i < 200 && app.screen() == App::Screen::Splash; ++i) app.update();
            CHECK(app.screen() == App::Screen::Start, "Startbild: nach einigen Sekunden der Startbildschirm");
        }
    }
}

void icon_tests() {
    // Jedes Symbol malt in jeder Groesse sichtbar und innerhalb seines Feldes; Akzentfarbe und Hauptfarbe kommen vor (wo das Symbol einen Akzent hat)
    const Color bg = rgb(0, 0, 0), main_c = rgb(255, 0, 0), acc_c = rgb(0, 0, 255);
    bool all_visible = true, inside_field = true;
    int with_accent = 0;
    for (int i = 0; i <= static_cast<int>(Icon::Pad); ++i)
        for (int size : {24, 48, 96}) {
            Canvas c(size + 40, size + 40);
            c.clear(bg);
            draw_icon(c, static_cast<Icon>(i), (size + 40) / 2, (size + 40) / 2, size, main_c, acc_c);
            int painted = 0, blue = 0, outside = 0;
            for (int y = 0; y < size + 40; ++y)
                for (int x = 0; x < size + 40; ++x) {
                    const Color px = c.at(x, y);
                    if ((px & 0xFFFFFF) == 0) continue;
                    ++painted;
                    if ((px & 0xFF) > 60) ++blue;
                    if (x < 20 || y < 20 || x >= 20 + size || y >= 20 + size) ++outside;
                }
            all_visible = all_visible && painted > size;  // mehr als ein Strich der Laenge "Feld"
            inside_field = inside_field && outside == 0;
            if (size == 96 && blue > 0) ++with_accent;
        }
    CHECK(all_visible, "Symbole: jedes Symbol ist in 24, 48 und 96 Punkten sichtbar");
    CHECK(inside_field, "Symbole: nichts ausserhalb des Feldes");
    CHECK(with_accent >= 15, "Symbole: viele Symbole nutzen die Akzentfarbe");
    Canvas c(200, 200);
    c.clear(rgb(0, 0, 0));
    draw_icon_badge(c, Icon::Gear, 20, 20, 100, rgb(60, 160, 255));
    CHECK(c.at(70, 24) != rgb(0, 0, 0) && c.at(70, 24) != c.at(70, 112) && c.at(5, 5) == rgb(0, 0, 0), "Symbolfeld: Verlauf von oben nach unten, nichts ausserhalb");
    CHECK(c.at(60, 20 + 100 + 10) == rgb(0, 0, 0), "Symbolfeld: begrenzt");
    CHECK((lighten(rgb(100, 100, 100), 128) & 0xFF) > 100 && (darken(rgb(100, 100, 100), 128) & 0xFF) < 100, "Symbole: heller und dunkler");
    // Verlaeufe und Linienzug
    Canvas g(40, 40);
    g.fill_vgradient(0, 0, 40, 40, rgb(0, 0, 0), rgb(200, 200, 200));
    CHECK((g.at(5, 0) & 0xFF) == 0 && (g.at(5, 39) & 0xFF) == 200 && (g.at(5, 20) & 0xFF) > 80 && (g.at(5, 20) & 0xFF) < 120, "Canvas: senkrechter Verlauf");
    Canvas l(40, 40);
    l.clear(rgb(0, 0, 0));
    l.stroke_polyline({{5, 20}, {35, 20}}, 4, rgb(255, 255, 255));
    CHECK((l.at(20, 20) & 0xFF) == 255 && (l.at(20, 5) & 0xFF) == 0, "Canvas: Linienzug");
    // Die Oberflaeche zeichnet reproduzierbar: zwei Bilder desselben Zustands sind gleich (Hintergrund aus dem Zwischenspeicher)
    FakeService fake;
    App app(fake);
    Canvas a(App::kWidth, App::kHeight), b(App::kWidth, App::kHeight);
    app.render(a);
    app.render(b);
    CHECK(a.at(10, 10) == b.at(10, 10) && a.at(App::kWidth / 2, 400) == b.at(App::kWidth / 2, 400) && std::equal(a.data(), a.data() + 4096, b.data()), "UI: Hintergrund wird reproduzierbar gezeichnet");
}

}  // namespace

void ui_tests() {
    canvas_tests();
    test_system_language();
    font_tests();
    i18n_tests();
    png_tests();
    screen_flow_tests();
    coverage_ui_tests();
    redetect_ui_tests();
    confidence_ui_tests();
    check_progress_tests();
    game_detail_rich_tests();
    selftest_ui_tests();
    checks_archive_tests();
    once_tests();
    games_tests();
    start_nav_tests();
    splash_tests();
    icon_tests();
    shot_hook_tests();
    usertest_ui_tests();
    history_ui_tests();
    edge_tests();
    end_to_end_tests();
    undo_in_new_session_tests();
    report_service_tests();
    rules_update_flow_tests();
    rules_update_service_tests();
    rules_download_flow_tests();
    rules_download_service_tests();
    rule_hint_tests();
    pad_nav_tests();
    shoulder_and_stick_flow_tests();
    error_codes_flow_tests();
    error_codes_real_data_tests();
    error_search_tests();
    error_link_tests();
    error_link_real_data_tests();
    error_source_tests();
    error_report_mark_tests();
    error_report_service_tests();
    error_context_tests();
    error_scroll_accel_tests();
    codes_update_flow_tests();
    codes_update_service_tests();
    i18n_glyph_tests();
}
