// SPDX-License-Identifier: GPL-3.0-or-later
// Vollbild-App: Bildschirme, Eingabe und Darstellung. Plattformunabhaengig (rendert auf eine Canvas, 1920x1080).
// Ablauf: handle() fuer jede Taste, update() einmal pro Bild, render() zeichnet den aktuellen Bildschirm.
//
// Sicherheitsregel: Geschrieben wird nur ueber IMedicService::apply_fix/undo, und nur nach der Bestaetigung
// (Kreuz) auf dem Vorschau- bzw. Rueckgaengig-Bildschirm. Einzige Ausnahme: die Quadrat-Taste in der Befundliste
// legt einen Bericht nach /data/ps5medic/reports/ ab (IMedicService::make_report); sonst loest keine Taste Schreiben aus.
// Das Regel-Update (Einstellungen) schreibt ebenfalls nur nach Kreuz auf dem Angebot bzw. auf der Rueckfrage.
// Die Fehlercodes (Start) sind ein reines Nachschlagewerk: sie zeigen Text, kein Knopf dort loest etwas aus.
#pragma once
#include "medic/diff.hpp"
#include "medic/padtest.hpp"
#include "medic/qr.hpp"
#include "medic_ui/canvas.hpp"
#include "medic_ui/i18n.hpp"
#include "medic_ui/input.hpp"
#include "medic_ui/service.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace medic::ui {

class App {
public:
    enum class Screen { Start, Running, Findings, Detail, FixPreview, FixDone, History, UndoConfirm, Settings, Report, RulesUpdate, ErrorCodes, ErrorCodeDetail, ErrorCodeSource, SelfTest, UserTest, PadTest, CheckList, CheckCompare, GameList, GameDetail, Hidden, Repairs, Maintenance, Splash };

    static constexpr int kWidth = 1920, kHeight = 1080;
    static constexpr int kStartTiles = 4;  // Kacheln der Startseite: Spiele, Verlauf, Controller-Test, Mehr
    static constexpr int kMaintItems = 7;  // Reparaturen, Selbsttest, Regeln, Backups/Rueckgaengig, Bericht, Fehlercodes, Einstellungen

    explicit App(IMedicService& svc, Lang lang = Lang::De);
    ~App();  // wartet auf den Abruf des Regel-Hinweises, falls er noch laeuft (App.cpp: HintJob)

    void handle(Button b);
    void update();
    void render(Canvas& c) const;

    // Startbild: wird einige Sekunden gezeigt (jede Taste ueberspringt es), danach der Startbildschirm.
    void show_splash(const Canvas& image);
    // Der Host zeichnet und sendet auf Aufruf ein Bild; die App ruft das zwischen den Pruefbereichen eines Check-ups, damit der Fortschritt
    // sichtbar wird, obwohl der Check-up am Stueck laeuft.
    void set_redraw_hook(std::function<void()> h) { redraw_ = std::move(h); }
    // Hintergrundbild fuer alle Bildschirme (wird abgedunkelt, damit Text lesbar bleibt); ohne Bild gilt der einfache Verlauf.
    void set_background(const Canvas& image);
    // Das ganze Abbild des Controllers (Tasten, Sticks, Trigger, Touchpad, Bewegung) fuer den Controller-Test; der Host ruft es mit jedem Pad-Zustand.
    // now_ms ist eine laufende Uhr in Millisekunden. Ausserhalb des Controller-Tests wird der Zustand nur gemerkt.
    void pad_sample(const medic::PadSample& s, std::uint32_t now_ms);

    Screen screen() const { return screen_; }
    Lang lang() const { return lang_; }
    std::size_t finding_count() const { return result_.findings.size(); }
    int selected() const { return sel_; }
    bool quit_requested() const { return quit_; }  // Kreis auf dem Startbildschirm
    // Nur der laufende Selbsttest laesst sich mit Kreis abbrechen (der Abbruch wirkt nach dem laufenden Test). Nach einer langen Operation reicht der Dienst
    // Kreis aus der Wartezeit nur dann an die App weiter; sonst spraengen Kreis-Tasten, die waehrend eines nicht unterbrechbaren Check-ups gedrueckt wurden,
    // nachher durch die Bildschirme bis zum Beenden.
    bool cancellable() const { return screen_ == Screen::SelfTest && st_state_ == StState::Running; }
    // Aendert sich das Bild auch ohne Tastendruck (laufende Vorgaenge, Messwerte des Controllers)? Sonst darf der Dienst selten zeichnen.
    bool animating() const {
        return screen_ == Screen::Splash || screen_ == Screen::Running || screen_ == Screen::SelfTest || screen_ == Screen::PadTest || pending_check_ || pending_download_ ||
               verify_ == Verify::Pending || (hint_ && !hint_collected_);  // der Hinweis auf neue Regeln kommt ohne Tastendruck
    }
    bool rules_news() const { return rules_news_; }  // Startbildschirm zeigt "Neue Regeln verfuegbar" (Tests)
    int error_selected() const { return err_sel_; }  // Fehlercodes: gewaehlter Eintrag
    int error_scroll() const { return err_scroll_; } // Fehlercodes, Detail: erste sichtbare Textzeile
    std::string selected_error_id() const { return current_error() ? current_error()->id : std::string(); }
    const std::string& reported_error() const { return reported_error_; }  // fuer den Bericht vermerkter Code (leer: keiner)
    int error_source_index() const { return err_src_; }                     // Fehlercodes, Quelle: welche Quelle der QR-Code zeigt
    bool error_input_active() const { return err_input_; }                  // Fehlercodes: Code-Eingabe offen (Quadrat)
    std::string error_input_text() const;                                   // eingegebene Zeichen samt der gerade gewaehlten (ohne Gruppe)
    int error_input_group() const { return err_group_; }                    // 0 = alle, 1 CE, 2 NP, 3 NW, 4 WS, 5 WV, 6 0x
    int error_input_digit() const { return err_digit_; }                    // Index der gerade gewaehlten Ziffer im Zeichenvorrat

private:
    struct Preview {  // Darstellung einer geplanten Aenderung
        std::vector<medic::DiffLine> changed;  // nur + und - Zeilen (WriteFile)
        bool diff_ok = true;
        medic::BackupInfo backup;  // was apply_plan davon sichert (nur Anzeige)
    };
    enum class DoneKind { Fix, Undo };

    void start_check();
    void reset_view();  // Anzeige leeren: kein Ergebnis mehr im Speicher (Verlauf, Backups und ausgeblendete Befunde bleiben)
    void begin_fix(int index, Screen origin);
    // Befunde ausblenden: all_findings_ = alle Befunde des Check-ups, result_.findings = die sichtbaren, hidden_ = die ausgeblendeten (Reihenfolge wie im Check-up)
    void adopt_findings();         // nach einem Check-up: Liste der Ausblendungen laden und aufteilen
    void refilter();               // result_.findings/hidden_ aus all_findings_ und ignore_ neu bilden
    void hide_current(bool from_detail);
    void restore_hidden(int index);
    void draw_hidden(Canvas& c) const;
    void handle_impl(Button b);
    std::vector<int> repair_indices() const;
    void open_repairs();
    void open_maintenance();
    void draw_repairs(Canvas& c) const;
    void draw_maintenance(Canvas& c) const;
    void move_selection(int& sel, int& top, int count, int visible, int delta);
    void page_selection(int& sel, int& top, int count, int visible, int dir);
    void open_history();
    void open_checks();
    void open_stored(int index);
    void leave_stored();
    void open_compare(int index);
    void delete_checks_confirmed();
    void open_compare_latest();
    std::vector<medic::RepairLink> cmp_repairs_;  // behobene Regeln des Vergleichs, die eine Reparatur dieser App behoben hat
    bool cmp_from_findings_ = false;  // Vergleich kam direkt aus dem Befund-Bildschirm (Kreis fuehrt dorthin zurueck)
    void open_games();
    void open_report();
    void open_rules_update();
    void open_error_codes();
    void open_error_for_finding();
    int linked_error_index() const;
    int error_scroll_max() const;
    const medic::ErrorCode* current_error() const;
    void refresh_error_context();
    void open_error_source();
    void handle_error_input(Button b);
    int error_match() const;          // Index des ersten Codes zur Eingabe, sonst -1
    void error_input_apply();         // Auswahl der Liste auf den Treffer setzen
    int error_input_max() const;
    const char* error_alphabet() const;
    void draw_error_input(Canvas& c) const;
    void open_selftest();
    void start_selftest(int tier_limit);  // 0 Schnell, 1 Standard, 2 Gruendlich
    void step_selftest();
    void scroll_error_detail(int dir);
    void install_updates();
    void rollback_updates();
    void finish_updates();

    void draw_chrome(Canvas& c) const;
    void draw_hints(Canvas& c, const std::vector<std::pair<PadGlyph, std::string>>& hints) const;
    void draw_start(Canvas& c) const;
    void draw_running(Canvas& c) const;
    CheckResult run_check_with_progress();
    void draw_findings(Canvas& c) const;
    void draw_detail(Canvas& c) const;
    void draw_fix_preview(Canvas& c) const;
    void draw_fix_done(Canvas& c) const;
    void draw_history(Canvas& c) const;
    void draw_undo_confirm(Canvas& c) const;
    void draw_checklist(Canvas& c) const;
    void draw_compare(Canvas& c) const;
    void draw_gamelist(Canvas& c) const;
    void draw_gamedetail(Canvas& c) const;
    void draw_settings(Canvas& c) const;
    void apply_look() const;                 // Kontrast, Schriftgroesse und Zeitzone der Einstellungen setzen (vor Zeichnen und Eingabe)
    void load_settings();                    // Einstellungen und Sicherungsgroesse neu vom Dienst holen
    void settings_change(int row, int dir);  // Einstellung der gewaehlten Zeile aendern (dir = -1/+1, bei Zeitzone Schritte)
    void settings_step_offset(int minutes);
    void draw_report(Canvas& c) const;
    void draw_rules_update(Canvas& c) const;
    void draw_error_codes(Canvas& c) const;
    void draw_error_detail(Canvas& c) const;
    void draw_error_source(Canvas& c) const;
    void draw_selftest(Canvas& c) const;
    void draw_usertest(Canvas& c) const;
    void open_usertest();
    void handle_usertest(Button b);
    void finish_usertest(medic::TestStatus st, const std::string& reason);
    void draw_padtest(Canvas& c) const;
    void open_padtest();
    void handle_padtest(Button b);
    void leave_padtest(bool save);

    std::string finding_text(const medic::Finding& f) const;
    std::string rule_title(const std::string& id, const std::string& text) const;  // Kurztitel der Regel (Standard: erster Satz des Textes)
    std::string finding_title(const medic::Finding& f) const;
    std::string finding_desc(const medic::Finding& f) const;
    void refresh_game_names();
    std::string annotate_titles(const std::string& text) const;
    std::string affected_text(std::size_t finding_index) const;
    std::string fix_name(const std::string& id) const;
    // Meldung der Fix-Engine (deutsch) in der Sprache der Oberflaeche; fr/it/es: Englisch (wie die Hinweise der Fixes)
    std::string core_message(const std::string& de) const;
    std::string core_text(const std::string& en) const;
    const medic::Finding* current_finding() const;

    IMedicService& svc_;
    mutable std::unique_ptr<Canvas> bg_;  // Hintergrund (Verlauf, Lichtflecken), einmal gezeichnet
    Lang lang_;
    std::unique_ptr<Canvas> splash_;
    std::unique_ptr<Canvas> bgimage_;
    int splash_until_ = 0;
    Screen screen_ = Screen::Start;
    int tick_ = 0;
    bool quit_ = false;
    std::function<void()> redraw_;
    // Lange Arbeit (Reparatur, Rueckgaengig, Regel-Download, Nachpruefung) in einem eigenen Faden ausfuehren und dabei alle 300 ms ein Bild senden
    // (Lebenszeichen fuer die App, Hinweis "Bitte warten"). Ohne Zeichen-Hook (PC-Tests) laeuft sie wie bisher am Stueck. Die Arbeit darf nur den
    // Dienst und eigene lokale Variablen benutzen; render() liest dabei nur den Zustand der App.
    void run_busy(const std::function<void()>& work);
    bool busy_ = false;
    std::map<std::string, std::string> title_names_;       // Titel-Kennung -> Name (nur bekannte)
    std::vector<std::vector<std::string>> finding_games_;  // je Befund die betroffenen Spiele (Name und Kennung)
    double check_progress_ = 0;  // 0 bis 1 waehrend des Check-ups

    medic::AppSettings cfg_;  // Einstellungen (config.ini), beim Start und nach jeder Aenderung geladen
    medic::BackupUsage backup_;
    int set_sel_ = 0;         // Einstellungen: gewaehlte Zeile
    bool set_saved_ = true;              // false: die letzte Aenderung konnte nicht gespeichert werden (Hinweis in den Einstellungen)
    bool settings_from_hidden_ = false;  // die Liste ausgeblendeter Befunde wurde aus den Einstellungen geoeffnet (Kreis fuehrt dorthin zurueck)
    bool look_checked_ = false;          // Check-up beim Start (Einstellung) hoechstens einmal je Sitzung pruefen

    // Hinweis auf neue Regeln (Entscheidung von Marc, 21. Dez. 2026; libmedic/rule_latest.hpp): einmal je Sitzung, nach dem Startbild, holt ein
    // Hintergrund-Thread latest.json; nur mit Regel-Download UND "Auf neue Regeln hinweisen" an. Fehler bleiben still.
    struct HintJob;
    std::unique_ptr<HintJob> hint_;
    bool hint_tried_ = false;      // der Abruf wurde (versucht) gestartet
    bool hint_collected_ = false;  // das Ergebnis liegt in hint_latest_
    medic::RuleLatest hint_latest_;
    bool rules_news_ = false;      // laut hint_latest_ gibt es neuere Regeln oder Fehlercodes als die laufenden
    void start_rule_hint();
    void collect_rule_hint();

    int start_sel_ = 0;
    int start_small_ = 1;  // kleine Kachel (1..4), von der man zur grossen hochgegangen ist: Ziel von Runter

    bool has_result_ = false;
    int check_runs_ = 0;           // Check-ups seit dem Start bzw. dem letzten Zuruecksetzen (zeigt, dass ein Check-up neu lief)
    bool reset_notice_ = false;    // Startbild: Hinweis "Anzeige zurueckgesetzt" bis zum naechsten Check-up
    CheckResult result_;
    bool pending_check_ = false;
    mutable bool running_rendered_ = false;  // der Bildschirm "Pruefe..." muss mindestens einmal gezeichnet worden sein
    int sel_ = 0, top_ = 0;
    int prev_top_ = 0;  // Reparatur-Vorschau: erste angezeigte Aenderung (blaettern)
    mutable int prev_page_ = 2;  // Anzahl der Aenderungen auf der zuletzt gezeichneten Seite (L1/R1 springen so weit)

    medic::FixPlan plan_;
    std::vector<Preview> previews_;
    Screen fix_origin_ = Screen::Findings;

    DoneKind done_kind_ = DoneKind::Fix;
    bool done_ok_ = false;
    std::string done_text_;  // Transaktions-ID bzw. Fehlermeldung

    // Erneute Pruefung nach einer erfolgreichen Reparatur ("Re-Detect"): laeuft erst, wenn "Pruefe erneut ..." einmal gezeichnet war, und sagt,
    // ob die Regel des reparierten Befunds noch gemeldet wird. Nur im Speicher; die Reparatur selbst ist im Journal.
    enum class Verify { None, Pending, Fixed, Persists };
    Verify verify_ = Verify::None;
    std::string verify_rule_;
    mutable bool verify_rendered_ = false;

    std::vector<medic::TxnInfo> hist_;
    int hist_sel_ = 0, hist_top_ = 0;
    medic::TxnInfo undo_target_;

    // Archiv der Check-ups: Liste, ein gespeicherter Check-up im Befund-Bildschirm ("viewing_old_": nur ansehen, nie reparieren) und Vergleich
    std::vector<medic::CheckSummary> chk_;
    int chk_sel_ = 0, chk_top_ = 0;
    bool chk_expanded_ = false;  // Check-up-Verlauf: fruehere Check-ups aufgeklappt
    bool chk_unreadable_ = false;
    int chk_confirm_ = 0;     // Loeschen bestaetigen: 1 = den gewaehlten Check-up, 2 = alle bis auf die juengsten medic::kChecksKeepManual, 3 = alle (Marc, 19. Dez. 2026)
    int chk_del_index_ = -1;  // bei 1: welcher Eintrag
    std::string chk_msg_;     // Ergebnis des letzten Loeschens (leer = nichts zu melden)
    bool chk_msg_ok_ = true;
    bool viewing_old_ = false;
    std::string view_ts_;
    CheckResult live_result_;  // der aktuelle Check-up dieser Sitzung, solange ein alter angezeigt wird
    bool live_has_ = false;
    int live_sel_ = 0, live_top_ = 0;
    medic::StoredCheck cmp_new_, cmp_old_;
    medic::CheckDiff cmp_diff_;
    int cmp_top_ = 0;

    // Pro Spiel: Liste der Titel (aus dem letzten Check-up dieser Sitzung) und die Einzelansicht; aus der Einzelansicht oeffnet Kreuz einen Befund
    // im Detail-Bildschirm ("detail_from_game_": Kreis geht dorthin zurueck)
    std::vector<medic::GameInfo> games_;
    int game_sel_ = 0, game_top_ = 0, gd_sel_ = 0, gd_top_ = 0;
    bool detail_from_game_ = false;
    int rep_sel_ = 0, rep_top_ = 0;     // Reparaturen: Auswahl in der Liste der reparierbaren Befunde
    int maint_sel_ = 0;                  // Wartung: gewaehlter Eintrag
    bool maint_origin_ = false;          // ein Unterbildschirm wurde aus der Wartung geoeffnet: Kreis fuehrt dorthin zurueck
    bool after_check_repairs_ = false;   // Reparaturen ohne Check-up gewaehlt: nach dem Check-up direkt die Liste zeigen
    bool after_check_report_ = false;  // Bericht ohne Check-up gewaehlt: nach dem Check-up direkt den Bericht zeigen
    bool after_check_games_ = false;  // Spiele ohne Check-up gewaehlt: nach dem Check-up direkt die Liste zeigen

    // Selbsttest: List (letzte Ergebnisse), Confirm (Hinweis vor dem Lauf), Running (ein Test je update()), Done
    enum class StState { List, Confirm, Running, Done };
    StState st_state_ = StState::List;
    std::vector<medic::TestDef> st_defs_;
    std::vector<medic::TestResult> st_last_;                  // zuletzt gespeichertes oder gerade beendetes Ergebnis
    std::vector<medic::TestResult> st_run_;                   // Ergebnisse des laufenden Laufs
    std::vector<std::size_t> st_ids_;                         // Indizes (in st_defs_) der Tests dieses Laufs
    std::size_t st_next_ = 0;
    bool st_cancel_ = false, st_begun_ = false, st_item_started_ = false, st_abort_sent_ = false;
    bool st_marker_ok_ = true, st_save_failed_ = false;  // Marker nicht schreibbar / Ergebnis nicht gespeichert
    int st_tier_ = 1;           // gewaehlte Stufe: 0 Schnell, 1 Standard, 2 Gruendlich
    double st_progress_ = 0;    // Fortschritt des laufenden Tests (0 bis 1)

    // Nutzer-Test Anzeige (Farbflaechen, dann Urteil)
    int ut_color_ = 0;
    bool ut_asking_ = false;
    // Controller-Test (Kachel auf der Startseite): Auswertung im Kern (medic::PadTest), hier Zustand der Oberflaeche
    medic::PadTest pt_;
    bool pt_intro_ = true, pt_has_sample_ = false;
    std::uint32_t pt_now_ = 0;
    // Der Kreis-Druck, der den Tasten-Schritt beendet hat, kommt im selben Durchlauf des Dienstes noch als Tastenereignis an (gleiche Zeit des Messwerts):
    // er darf den Test nicht verlassen
    bool pt_circle_exit_pending_ = false;
    std::uint32_t pt_circle_exit_at_ = 0;
    std::vector<ContextLine> pt_notes_;  // Hinweise zu Controller-Werkzeugen (Einstieg des Controller-Tests), beim Oeffnen geholt
    int pt_battery_pct_ = -1, pt_battery_state_ = -1;  // Akkustand aus dem letzten Pad-Abbild (-1 = unbekannt); gilt auch vor dem Start des Tests
    mutable bool st_rendered_ = false;  // die Fortschrittsanzeige muss vor jedem Test gezeichnet worden sein

    enum class UpdateStage { Offer, ConfirmRollback, ConfirmDownload, Downloading, DownloadFail, DoneOk, DoneFail };
    medic::RuleUpdateOffer offer_;
    medic::RuleUpdateResult update_result_;
    medic::RuleUpdateOffer codes_offer_;     // dasselbe fuer die Fehlercode-Datei (error_codes.json)
    medic::RuleUpdateResult codes_result_;
    bool rules_attempted_ = false, codes_attempted_ = false;  // was die letzte Installation bzw. Zuruecknahme betraf
    UpdateStage update_stage_ = UpdateStage::Offer;
    bool update_was_rollback_ = false;
    std::string download_url_;  // Adresse aus config.ini, beim Oeffnen der Rueckfrage gelesen
    medic::RuleDownloadResult download_result_;
    bool downloaded_ = false;   // das angezeigte Angebot stammt aus einem Download auf diesem Bildschirm
    bool pending_download_ = false;
    mutable bool download_rendered_ = false;  // "Lade herunter ..." muss einmal gezeichnet worden sein, bevor der Abruf blockiert

    medic::ErrorCodeSet errors_;  // beim Oeffnen vom Dienst geholt
    int err_sel_ = 0, err_top_ = 0;
    int err_scroll_ = 0;  // Detail: Index der ersten sichtbaren Textzeile
    CodeContext err_ctx_;          // "Was Medic gerade sieht" zum gewaehlten Code (beim Oeffnen geholt)
    std::string reported_error_;   // per Dreieck fuer den Bericht vermerkt
    int err_src_ = 0;              // Quelle (0 = Hauptquelle, danach more_sources), deren QR-Code gezeigt wird
    medic::QrCode src_qr_;
    bool src_qr_ok_ = false;
    int scroll_dir_ = 0, scroll_streak_ = 0, last_scroll_tick_ = -1000;  // Scrollen beschleunigt beim Halten
    bool err_input_ = false;       // Code-Eingabe: Hoch/Runter waehlt die Ziffer, Kreuz uebernimmt, die Liste springt mit
    int err_group_ = 0, err_digit_ = 1;
    std::string err_typed_;
    bool err_from_finding_ = false;  // Code kam per Quadrat aus einem Befund: Kreis geht dorthin zurueck, kein Blaettern

    std::vector<medic::Finding> all_findings_, hidden_;
    std::vector<medic::IgnoreEntry> ignore_;
    int hid_sel_ = 0, hid_top_ = 0;
    ReportResult report_;
    SupportResult support_;       // Ergebnis des Support-Pakets dieser Berichtsansicht
    bool support_done_ = false;
    medic::QrCode qr_;       // einmal beim Oeffnen kodiert, nicht in jedem Bild
    bool qr_ok_ = false;
    // Quadrat im Bericht wechselt den QR-Code zwischen dem Bericht und der Adresse der Issue-Vorlage (medic::kIssueUrl), wo man ihn einfuegt
    bool report_issue_qr_ = false;
    medic::QrCode issue_qr_;
    bool issue_qr_ok_ = false;
};

}  // namespace medic::ui
