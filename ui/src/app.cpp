// SPDX-License-Identifier: GPL-3.0-or-later
// Oberflaeche: Zustand, Tastenlogik, Ablauf (update) und Auswahl des Bildschirms (render). Gezeichnet wird in app_*.cpp.
#include "app_internal.hpp"

#include <atomic>
#include <chrono>
#include <exception>
#include <thread>

#include <pthread.h>

namespace medic::ui {

using namespace app_detail;

namespace app_detail {
// Veraenderliche Anzeige-Werte (app_internal.hpp): Kontrast und Zeitzone werden vor jedem Zeichnen gesetzt
Color kLine = rgb(42, 52, 66);                          // Linien, unbenutzte Schaltflaechen (Einstellung Kontrast: heller)
Color kText = rgb(232, 237, 242), kDim = rgb(141, 153, 168);  // Text, Nebentext (Einstellung Kontrast: heller)
int g_utc_offset_min = 0;
}  // namespace app_detail

App::App(IMedicService& svc, Lang lang) : svc_(svc), lang_(lang) {
    errors_ = svc_.error_codes();
    Lang saved;
    if (lang_from_code(svc_.language(), saved)) lang_ = saved;  // die in config.ini gespeicherte Sprache hat Vorrang vor dem Standard
    load_settings();
}

// Der Abruf von latest.json laeuft in einem eigenen Thread (8 MB Stapel wie run_busy), damit der Start nie wartet. Der Thread liest nur Einstellungen und
// holt zwei kleine Dateien (LocalService::fetch_rule_latest); er schreibt nichts. Das Ergebnis liest der Hauptthread erst nach join.
struct App::HintJob {
    IMedicService* svc = nullptr;
    pthread_t th{};
    bool started = false, joined = false;
    std::atomic<bool> done{false};
    medic::RuleLatest result;
    void join() {
        if (started && !joined) {
            pthread_join(th, nullptr);
            joined = true;
        }
    }
    ~HintJob() { join(); }
};

App::~App() = default;

void App::start_rule_hint() {
    hint_tried_ = true;
    if (!cfg_.rule_download || !cfg_.rule_hint) return;  // ohne Erlaubnis kein Netzzugriff
    if (!redraw_) {  // ohne Anzeige (Tests, Vorschau am PC) gleich und ohne Thread, wie run_busy
        hint_latest_ = svc_.fetch_rule_latest();
        hint_collected_ = true;
        return;
    }
    auto job = std::make_unique<HintJob>();
    job->svc = &svc_;
    auto body = [](void* arg) -> void* {
        HintJob& j = *static_cast<HintJob*>(arg);
        try {
            j.result = j.svc->fetch_rule_latest();
        } catch (...) {  // jeder Fehler bleibt still
        }
        j.done = true;
        return nullptr;
    };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 8u << 20);
    job->started = pthread_create(&job->th, &attr, body, job.get()) == 0;
    pthread_attr_destroy(&attr);
    if (job->started) hint_ = std::move(job);  // kein Thread: kein Hinweis (der Regel-Download bleibt wie er ist)
}

void App::collect_rule_hint() {
    if (hint_ && !hint_collected_ && hint_->done.load()) {
        hint_->join();
        hint_latest_ = hint_->result;
        hint_collected_ = true;
    }
    rules_news_ = hint_collected_ && cfg_.rule_download && cfg_.rule_hint && svc_.rules_news(hint_latest_);
}

void App::apply_look() const {
    apply_contrast(cfg_.high_contrast);
    Font::set_large(cfg_.large_text);
    g_utc_offset_min = cfg_.utc_offset_min;
}

void App::load_settings() {
    cfg_ = svc_.settings();
    backup_ = svc_.backup_usage();
    apply_look();
}

std::string App::finding_text(const medic::Finding& f) const { return pick_text(lang_, f.text_de, f.text_en, "rules", f.rule_id, "text"); }

// Kurztitel einer Regel (ui/i18n: rule.title.<id>). Fehlt er (neue Regel aus einem Update), dient der erste Satz des Textes; ohne Text die Kennung.
std::string App::rule_title(const std::string& id, const std::string& text) const {
    const auto& S = Strings::get(lang_);
    const std::string key = "rule.title." + id;
    if (S.has(key)) return S(key);
    std::string t = text.empty() ? id : text;
    for (std::size_t i = 8; i + 1 < t.size(); ++i)
        if ((t[i] == '.' || t[i] == ':' || t[i] == ';') && t[i + 1] == ' ') {
            t.resize(i);
            break;
        }
    return t;
}

std::string App::finding_title(const medic::Finding& f) const { return rule_title(f.rule_id, finding_text(f)); }

// Erklaerung unter dem Titel. Dient der erste Satz des Textes als Titel (Regel ohne Kurztitel), steht er nicht noch einmal darunter.
std::string App::finding_desc(const medic::Finding& f) const {
    const std::string text = finding_text(f);
    if (Strings::get(lang_).has("rule.title." + f.rule_id)) return text;
    const std::string title = rule_title(f.rule_id, text);
    if (text.rfind(title, 0) != 0) return text;
    std::size_t i = title.size();
    while (i < text.size() && (text[i] == '.' || text[i] == ':' || text[i] == ';' || text[i] == ' ')) ++i;
    return text.substr(i);
}

// Namen der Spiele aus dem letzten Check-up (nur was die Konsole verraet: param.json der installierten Titel) und die Spiele je Befund.
void App::refresh_game_names() {
    title_names_.clear();
    finding_games_.assign(result_.findings.size(), {});
    for (const auto& g : svc_.games()) {
        if (!g.name.empty() && g.name != g.titleid) title_names_[g.titleid] = g.name;
        const std::string label = game_label(Strings::get(lang_), g) + " (" + g.titleid + ")";
        for (const std::size_t idx : g.findings)
            if (idx < finding_games_.size()) finding_games_[idx].push_back(label);
    }
}

// Haengt hinter jede Titel-Kennung (PPSA12345, CUSA12345, NPXS12345 ...) den Namen des Spiels. Unbekannte Namen bleiben aus; NPXS sind Systemanwendungen.
std::string App::annotate_titles(const std::string& text) const {
    const auto& S = Strings::get(lang_);
    std::string out;
    std::size_t i = 0;
    const std::size_t n = text.size();
    auto upper = [](char ch) { return ch >= 'A' && ch <= 'Z'; };
    auto digit = [](char ch) { return ch >= '0' && ch <= '9'; };
    auto alnum = [&](char ch) { return upper(ch) || digit(ch) || (ch >= 'a' && ch <= 'z'); };
    while (i < n) {
        bool match = i + 9 <= n && (i == 0 || !alnum(text[i - 1])) && (i + 9 == n || !alnum(text[i + 9]));
        for (std::size_t k = 0; match && k < 9; ++k) match = k < 4 ? upper(text[i + k]) : digit(text[i + k]);
        if (!match) {
            out += text[i++];
            continue;
        }
        const std::string id = text.substr(i, 9);
        out += id;
        i += 9;
        if (text.compare(i, 2, " (") == 0) {  // schon beschriftet, ausser es folgt nur eine Versionsangabe wie "(13.60)" (Liste need_backport)
            std::size_t k = i + 2;
            bool version = k < n && digit(text[k]);
            for (; version && k < n && text[k] != ')'; ++k)
                if (!digit(text[k]) && text[k] != '.') version = false;
            if (!version) continue;
        }
        const auto it = title_names_.find(id);
        if (it != title_names_.end()) out += " (" + it->second + ")";
        else if (id.compare(0, 4, "NPXS") == 0) out += " (" + S("title.system_app") + ")";
    }
    return out;
}

// "Betrifft: Spiel A, Spiel B und 2 weitere" fuer den Befund mit diesem Index; leer, wenn er kein Spiel betrifft.
std::string App::affected_text(std::size_t finding_index) const {
    const auto& S = Strings::get(lang_);
    if (viewing_old_ || finding_index >= finding_games_.size() || finding_games_[finding_index].empty()) return {};
    const auto& v = finding_games_[finding_index];
    std::string list;
    for (std::size_t i = 0; i < v.size() && i < 2; ++i) list += (list.empty() ? "" : ", ") + v[i];
    if (v.size() > 2) list = S.fmt("detail.affects_more", {{"list", list}, {"n", std::to_string(v.size() - 2)}});
    return S.fmt("detail.affects", {{"list", list}});
}

std::string App::core_message(const std::string& de) const {
    if (lang_ == Lang::De) return de;
    return core_text(medic::core_message_en(de));
}

// Englischer Text der Fix-Engine in der Sprache der Oberflaeche (fr/it/es: Fragmenttabelle, sonst Englisch)
std::string App::core_text(const std::string& en) const { return lang_ == Lang::En || lang_ == Lang::De ? en : medic::core_text_l10n(en, lang_code(lang_)); }

std::string App::fix_name(const std::string& id) const {
    const auto& S = Strings::get(lang_);
    const std::string key = "fix." + id;
    return S.has(key) ? S(key) : id;
}

const medic::Finding* App::current_finding() const {
    if (sel_ < 0 || sel_ >= static_cast<int>(result_.findings.size())) return nullptr;
    return &result_.findings[static_cast<std::size_t>(sel_)];
}

// ---- Logik ------------------------------------------------------------------

void App::start_check() {
    detail_from_game_ = false;
    screen_ = Screen::Running;
    pending_check_ = true;
    running_rendered_ = false;
    check_progress_ = 0;
}

// Leert alles, was von einem Check-up im Speicher haengt, damit der naechste Check-up von Null beginnt und man sieht, was er neu findet.
// Nichts auf der Konsole wird geaendert: Verlauf, gespeicherte Check-ups, Backups und die Liste der ausgeblendeten Befunde bleiben.
void App::reset_view() {
    has_result_ = false;
    result_ = CheckResult{};
    all_findings_.clear();
    hidden_.clear();
    games_.clear();
    finding_games_.clear();
    title_names_.clear();
    sel_ = top_ = 0;
    game_sel_ = game_top_ = gd_sel_ = gd_top_ = 0;
    verify_ = Verify::None;
    detail_from_game_ = false;
    after_check_games_ = after_check_repairs_ = after_check_report_ = false;
    check_runs_ = 0;
    reset_notice_ = true;
    start_sel_ = 0;
}

void App::move_selection(int& sel, int& top, int count, int visible, int delta) {
    if (count <= 0) {
        sel = top = 0;
        return;
    }
    sel = std::clamp(sel + delta, 0, count - 1);
    if (sel < top) top = sel;
    if (sel >= top + visible) top = sel - visible + 1;
    top = std::clamp(top, 0, std::max(count - visible, 0));
}

// L1/R1: eine ganze Seite weiter bzw. zurueck. Der Ausschnitt springt um eine Seite, die Auswahl bleibt in der Zeile
// auf der Seite (an den Enden wird begrenzt).
void App::page_selection(int& sel, int& top, int count, int visible, int dir) {
    if (count <= 0) {
        sel = top = 0;
        return;
    }
    const int max_top = std::max(count - visible, 0);
    const int new_top = std::clamp(top + dir * visible, 0, max_top);
    if (new_top == top) {  // schon auf der ersten bzw. letzten Seite: zum Anfang bzw. Ende springen
        sel = dir > 0 ? std::min(top + visible, count) - 1 : top;
        return;
    }
    sel = std::clamp(sel + (new_top - top), 0, count - 1);
    top = new_top;
    if (sel < top) sel = top;
    if (sel >= top + visible) sel = std::min(top + visible - 1, count - 1);
}

// Zeilen der Check-up-Liste: 0 = aktuellster Check-up (gross), 1 = "Fruehere Check-ups" (auf-/zuklappen), danach (aufgeklappt) die aelteren.

void App::open_history() {
    hist_ = svc_.history();
    std::reverse(hist_.begin(), hist_.end());  // neueste zuerst
    hist_sel_ = hist_top_ = 0;
    screen_ = Screen::History;
}

void App::open_checks() {
    chk_ = svc_.checks();
    chk_sel_ = chk_top_ = 0;
    chk_expanded_ = false;
    chk_unreadable_ = false;
    chk_confirm_ = 0;
    chk_msg_.clear();
    screen_ = Screen::CheckList;
}

// Zeigt einen gespeicherten Check-up im Befund-Bildschirm: Der aktuelle bleibt zur Seite (live_result_) und kommt mit Kreis zurueck.
void App::open_stored(int index) {
    if (index < 0 || index >= static_cast<int>(chk_.size())) return;
    medic::StoredCheck sc;
    chk_unreadable_ = !svc_.load_check(chk_[static_cast<std::size_t>(index)].id, sc);
    if (chk_unreadable_) return;
    detail_from_game_ = false;  // ein Detail aus dem Verlauf kehrt zur Befundliste zurueck, nicht zu einem Spiel des aktuellen Laufs
    if (!viewing_old_) {
        live_result_ = result_;
        live_has_ = has_result_;
        live_sel_ = sel_;
        live_top_ = top_;
    }
    result_ = CheckResult{};
    result_.fw = sc.fw;
    result_.model = sc.model;
    result_.rules_version = sc.rules_version;
    result_.findings = sc.findings;
    result_.coverage = sc.coverage;
    result_.resolved = sc.resolved;
    result_.metrics = sc.metrics;
    has_result_ = true;
    viewing_old_ = true;
    view_ts_ = sc.ts;
    sel_ = top_ = 0;
    screen_ = Screen::Findings;
}

void App::leave_stored() {
    detail_from_game_ = false;
    if (viewing_old_) {
        result_ = live_result_;
        has_result_ = live_has_;
        sel_ = live_sel_;
        top_ = live_top_;
        live_result_ = CheckResult{};
    }
    viewing_old_ = false;
    view_ts_.clear();
    screen_ = Screen::CheckList;
}

// Vergleich des gewaehlten Check-ups mit dem naechstaelteren in der Liste
void App::open_compare(int index) {
    if (index < 0 || index + 1 >= static_cast<int>(chk_.size())) return;
    chk_unreadable_ = !svc_.load_check(chk_[static_cast<std::size_t>(index)].id, cmp_new_) || !svc_.load_check(chk_[static_cast<std::size_t>(index) + 1].id, cmp_old_);
    if (chk_unreadable_) return;
    cmp_diff_ = medic::compare_checks(cmp_new_, cmp_old_);
    {  // Welche behobenen Regeln hat eine Reparatur dieser App behoben? (Journal; zwischen den beiden Check-ups)
        std::vector<std::string> gone;
        for (const auto& f : cmp_diff_.resolved) gone.push_back(f.rule_id);
        cmp_repairs_ = medic::repairs_between(svc_.history(), gone, cmp_old_.ts, cmp_new_.ts);
    }
    cmp_top_ = 0;
    screen_ = Screen::CheckCompare;
}

// Direkter Vergleich des jetzigen Check-ups mit dem davor (aus dem Befund-Bildschirm); mit Kreis zurueck zur Befundliste.
void App::open_compare_latest() {
    chk_ = svc_.checks();
    chk_sel_ = chk_top_ = 0;
    chk_expanded_ = false;
    // Der jetzige Check-up muss gespeichert sein und einen Vorgaenger haben (chk_[0] ist es nicht, wenn das Speichern scheiterte oder er geloescht wurde)
    int index = -1;
    for (std::size_t i = 0; i < chk_.size(); ++i)
        if (!result_.ts.empty() && chk_[i].ts == result_.ts) {
            index = static_cast<int>(i);
            break;
        }
    if (index < 0 || index + 1 >= static_cast<int>(chk_.size())) return;
    open_compare(index);
    if (screen_ == Screen::CheckCompare) cmp_from_findings_ = true;
}

void App::adopt_findings() {
    all_findings_ = result_.findings;
    ignore_ = svc_.ignored();
    refilter();
}

void App::refilter() {
    result_.findings.clear();
    hidden_.clear();
    // Ereignis-Hinweise (once) sind nie ausgeblendet: wer die Regel in einer frueheren Fassung ausgeblendet hat, weil sie bei jedem Check-up wiederkam,
    // saehe sonst kein neues Ereignis mehr (der Dienst zaehlt in games() genauso)
    for (const auto& f : all_findings_) (!f.once && medic::is_hidden(f.rule_id, f.severity, ignore_) ? hidden_ : result_.findings).push_back(f);
    const int n = static_cast<int>(result_.findings.size());
    sel_ = std::clamp(sel_, 0, std::max(n - 1, 0));
    top_ = std::clamp(top_, 0, std::max(n - kListVisible, 0));  // voller Ausschnitt: sonst blieb nach dem Entfernen des letzten Eintrags ein leerer Platz
    const int hn = static_cast<int>(hidden_.size());
    hid_sel_ = std::clamp(hid_sel_, 0, std::max(hn - 1, 0));
    hid_top_ = std::clamp(hid_top_, 0, std::max(hn - kHidVisible, 0));
}

// Loescht nach der Rueckfrage (chk_confirm_) und laedt die Liste neu; die Auswahl bleibt moeglichst an derselben Stelle.
void App::delete_checks_confirmed() {
    const auto& S = Strings::get(lang_);
    const int mode = chk_confirm_;
    chk_confirm_ = 0;
    if (mode == 1) {
        if (chk_del_index_ < 0 || chk_del_index_ >= static_cast<int>(chk_.size())) return;
        chk_msg_ok_ = svc_.delete_check(chk_[static_cast<std::size_t>(chk_del_index_)].id);
        chk_msg_ = S(chk_msg_ok_ ? "checks.deleted_one" : "checks.delete_failed");
    } else {
        const int k = svc_.delete_older_checks(mode == 3 ? 0 : medic::kChecksKeepManual);
        chk_msg_ok_ = k > 0;
        chk_msg_ = k > 0 ? S.fmt("checks.deleted_n", {{"n", std::to_string(k)}}) : S("checks.delete_failed");
    }
    chk_ = svc_.checks();
    const int n = static_cast<int>(chk_.size()), rows = chk_row_count(n, chk_expanded_);
    if (n <= 1) chk_expanded_ = false;
    chk_sel_ = std::clamp(chk_sel_, 0, std::max(chk_row_count(n, chk_expanded_) - 1, 0));
    chk_top_ = std::clamp(chk_top_, 0, std::max(rows - 1, 0));
    if (chk_top_ > chk_sel_) chk_top_ = chk_sel_;
}

// Den gewaehlten Befund ausblenden (nur Warnungen und Hinweise, nie im Stand eines alten Check-ups)
void App::hide_current(bool from_detail) {
    if (viewing_old_ || sel_ < 0 || sel_ >= static_cast<int>(result_.findings.size())) return;
    const medic::Finding f = result_.findings[static_cast<std::size_t>(sel_)];
    if (f.once) {  // Ereignis-Hinweis: nur aus diesem Check-up nehmen ("Erledigt"), nicht die Regel ausblenden (ein neues Ereignis soll wieder erscheinen)
        if (!svc_.dismiss_event(f.rule_id)) return;
        const auto same = [&](const medic::Finding& x) { return x.once && x.rule_id == f.rule_id; };
        all_findings_.erase(std::remove_if(all_findings_.begin(), all_findings_.end(), same), all_findings_.end());
    } else {
        if (!medic::can_hide(f.severity)) return;
        if (!svc_.set_hidden(f.rule_id, f.severity, true)) return;
        ignore_ = svc_.ignored();
    }
    refilter();
    refresh_game_names();  // "Betrifft: ..." haengt an der Stelle in der Befundliste, die sich gerade verschoben hat
    if (from_detail) screen_ = Screen::Findings;
}

void App::restore_hidden(int index) {
    if (index < 0 || index >= static_cast<int>(hidden_.size())) return;
    const medic::Finding f = hidden_[static_cast<std::size_t>(index)];
    if (!svc_.set_hidden(f.rule_id, f.severity, false)) return;
    ignore_ = svc_.ignored();
    refilter();
    refresh_game_names();
    if (hidden_.empty()) {  // nichts mehr ausgeblendet: dorthin zurueck, woher die Liste geoeffnet wurde
        screen_ = settings_from_hidden_ ? Screen::Settings : Screen::Findings;
        settings_from_hidden_ = false;
    }
}

void App::open_games() {
    games_ = svc_.games();
    game_sel_ = game_top_ = gd_sel_ = gd_top_ = 0;
    screen_ = Screen::GameList;
}

void App::open_report() {
    if (!has_result_) {  // ohne Check-up gibt es nichts zu berichten: erst pruefen, dann den Bericht zeigen
        after_check_report_ = true;
        start_check();
        return;
    }
    support_ = SupportResult{};
    support_done_ = false;
    report_ = svc_.make_report(medic::report_lang_from_code(lang_code(lang_)));
    qr_ok_ = medic::qr_encode(report_.qr_text, qr_);
    report_issue_qr_ = false;
    if (!issue_qr_ok_) issue_qr_ok_ = medic::qr_encode(medic::kIssueUrl, issue_qr_);
    screen_ = Screen::Report;
}

void App::open_error_codes() {
    errors_ = svc_.error_codes();
    err_sel_ = err_top_ = err_scroll_ = 0;
    err_from_finding_ = false;
    err_input_ = false;
    screen_ = Screen::ErrorCodes;
}

const char* App::error_alphabet() const { return err_group_ == kErrGroupCount - 1 ? "0123456789ABCDEF" : "0123456789"; }
int App::error_input_max() const { return err_group_ == kErrGroupCount - 1 ? 8 : 6; }

std::string App::error_input_text() const {
    if (static_cast<int>(err_typed_.size()) >= error_input_max()) return err_typed_;
    return err_typed_ + error_alphabet()[err_digit_];
}

int App::error_match() const {
    const std::string cand = error_input_text();
    for (std::size_t i = 0; i < errors_.codes.size(); ++i) {
        const std::string& id = errors_.codes[i].id;
        const bool hex = is_hex_id(id);
        if (err_group_ == 0 ? hex : id.compare(0, 2, kErrGroups[err_group_]) != 0) continue;
        if (error_key(id).compare(0, cand.size(), cand) == 0) return static_cast<int>(i);
    }
    return -1;
}

void App::error_input_apply() {
    const int idx = error_match();
    if (idx < 0) return;
    const int n = static_cast<int>(errors_.codes.size());
    err_sel_ = idx;
    err_top_ = std::clamp(idx - (kErrVisible - 1) / 2, 0, std::max(n - kErrVisible, 0));
}

// Hoch/Runter waehlt die Ziffer (die Liste springt sofort zum Code), Kreuz oder Rechts uebernimmt sie, Links nimmt die letzte zurueck
// (leer: Eingabe schliessen), L1/R1 wechselt die Gruppe, Dreieck zeigt den Treffer, Kreis schliesst. Nur Anzeige: nichts wird geaendert.
void App::handle_error_input(Button b) {
    const int len = static_cast<int>(std::string(error_alphabet()).size());
    if (b == Button::Up || b == Button::Down) {
        err_digit_ = (err_digit_ + (b == Button::Up ? 1 : len - 1)) % len;
        error_input_apply();
    } else if (b == Button::Cross || b == Button::Right) {
        if (static_cast<int>(err_typed_.size()) < error_input_max()) {
            err_typed_ += error_alphabet()[err_digit_];
            err_digit_ = 0;
        }
        error_input_apply();
    } else if (b == Button::Left) {
        if (err_typed_.empty()) {
            err_input_ = false;
        } else {
            err_typed_.pop_back();
            err_digit_ = 0;
            error_input_apply();
        }
    } else if (b == Button::L1 || b == Button::R1) {
        err_group_ = (err_group_ + (b == Button::R1 ? 1 : kErrGroupCount - 1)) % kErrGroupCount;
        if (static_cast<int>(err_typed_.size()) > error_input_max()) err_typed_.resize(static_cast<std::size_t>(error_input_max()));
        for (std::size_t i = 0; i < err_typed_.size();)  // Hex-Buchstaben passen nicht in die dezimalen Gruppen
            if (std::string(error_alphabet()).find(err_typed_[i]) == std::string::npos) err_typed_.erase(i, 1);
            else ++i;
        err_digit_ = std::min(err_digit_, static_cast<int>(std::string(error_alphabet()).size()) - 1);
        error_input_apply();
    } else if (b == Button::Triangle) {
        if (error_match() >= 0) {
            error_input_apply();
            err_input_ = false;
            err_scroll_ = 0;
            err_from_finding_ = false;
            refresh_error_context();
            screen_ = Screen::ErrorCodeDetail;
        }
    } else if (b == Button::Circle) {
        err_input_ = false;
    }
}

// Nennt der Text des gewaehlten Befunds einen Fehlercode aus dem Nachschlagewerk, dessen Index (sonst -1).
int App::linked_error_index() const {
    const medic::Finding* f = current_finding();
    return f ? find_error_index(errors_, finding_text(*f)) : -1;
}

// Quadrat im Befund-Detail: den Eintrag zum genannten Fehlercode lesen. Nur Anzeige; Kreis kommt zum Befund zurueck.
void App::open_error_for_finding() {
    const int idx = linked_error_index();
    if (idx < 0) return;
    const int n = static_cast<int>(errors_.codes.size());
    err_sel_ = idx;
    err_top_ = std::clamp(idx - (kErrVisible - 1) / 2, 0, std::max(n - kErrVisible, 0));
    err_scroll_ = 0;
    err_from_finding_ = true;
    refresh_error_context();
    screen_ = Screen::ErrorCodeDetail;
}

// Angaben der Konsole zum gewaehlten Code (nur lesen, aus dem letzten Check-up) und Zustand des Scrollens neu setzen.
void App::refresh_error_context() {
    err_ctx_ = current_error() ? svc_.code_context(*current_error()) : CodeContext{};
    for (auto& line : err_ctx_.lines)
        for (auto& kv : line.args) kv.second = annotate_titles(kv.second);
    scroll_streak_ = 0;
}

// Quadrat im Detail: Quelle als QR-Code. Medic ruft die Adresse nie selbst auf; das Handy liest sie.
void App::open_error_source() {
    const medic::ErrorCode* e = current_error();
    if (!e) return;
    err_src_ = 0;
    src_qr_ok_ = medic::qr_encode(e->source, src_qr_);
    screen_ = Screen::ErrorCodeSource;
}

// Hoch/Runter im Detail: eine Zeile pro Druck, beim Halten (Wiederholungen kommen im Abstand weniger Bilder) bis zu vier Zeilen.
void App::scroll_error_detail(int dir) {
    constexpr int kRepeatTicks = 12;
    if (dir != scroll_dir_ || tick_ - last_scroll_tick_ > kRepeatTicks) scroll_streak_ = 0;
    else ++scroll_streak_;
    scroll_dir_ = dir;
    last_scroll_tick_ = tick_;
    const int step = 1 + std::min(scroll_streak_ / 4, 3);
    err_scroll_ = std::clamp(err_scroll_ + dir * step, 0, error_scroll_max());
}

const medic::ErrorCode* App::current_error() const {
    if (err_sel_ < 0 || err_sel_ >= static_cast<int>(errors_.codes.size())) return nullptr;
    return &errors_.codes[static_cast<std::size_t>(err_sel_)];
}

void App::open_rules_update() {
    offer_ = svc_.check_rule_update();
    codes_offer_ = svc_.check_codes_update();
    update_stage_ = UpdateStage::Offer;
    downloaded_ = false;
    screen_ = Screen::RulesUpdate;
}

// Installiert, was geprueft und angeboten ist (Regeln und/oder Fehlercodes). Aufgerufen nur nach Kreuz auf dem Angebot.
void App::install_updates() {
    rules_attempted_ = offer_.state == medic::RuleUpdateOffer::State::Ready;
    codes_attempted_ = codes_offer_.state == medic::RuleUpdateOffer::State::Ready;
    run_busy([&] {
        update_result_ = rules_attempted_ ? svc_.install_rule_update() : medic::RuleUpdateResult{};
        codes_result_ = codes_attempted_ ? svc_.install_codes_update() : medic::RuleUpdateResult{};
    });
    update_was_rollback_ = false;
    finish_updates();
}

// Nimmt die letzte Installation zurueck, je Datei nur wenn es dort etwas zuruckzunehmen gibt. Nur nach Kreuz auf der Rueckfrage.
void App::rollback_updates() {
    rules_attempted_ = offer_.can_rollback;
    codes_attempted_ = codes_offer_.can_rollback;
    update_result_ = rules_attempted_ ? svc_.rollback_rule_update() : medic::RuleUpdateResult{};
    codes_result_ = codes_attempted_ ? svc_.rollback_codes_update() : medic::RuleUpdateResult{};
    update_was_rollback_ = true;
    finish_updates();
}

// Nach einer Installation oder einem Rollback der Regeln gelten andere Regeln: die bisherigen Befunde sind veraltet.
// Neue Fehlercodes ersetzen die geladene Liste (die Auswahl dort beginnt wieder oben).
void App::finish_updates() {
    const bool rules_ok = rules_attempted_ && update_result_.ok;
    const bool codes_ok = codes_attempted_ && codes_result_.ok;
    update_stage_ = (!rules_attempted_ || update_result_.ok) && (!codes_attempted_ || codes_result_.ok) ? UpdateStage::DoneOk : UpdateStage::DoneFail;
    if (codes_ok) {
        errors_ = svc_.error_codes();
        err_sel_ = err_top_ = err_scroll_ = 0;
    }
    if (rules_ok) {
        has_result_ = false;
        result_ = CheckResult{};
        all_findings_.clear();
        hidden_.clear();
        sel_ = top_ = 0;
    }
}

void App::begin_fix(int index, Screen origin) {
    if (viewing_old_) return;  // nie auf dem Stand eines alten Check-ups reparieren
    if (index < 0 || index >= static_cast<int>(result_.findings.size())) return;
    const medic::Finding& f = result_.findings[static_cast<std::size_t>(index)];
    if (f.fix.empty()) return;
    plan_ = svc_.plan_fix(f);
    previews_.assign(plan_.changes.size(), Preview{});
    for (std::size_t i = 0; i < plan_.changes.size(); ++i) {
        const auto& ch = plan_.changes[i];
        if (ch.kind != medic::Change::Kind::WriteFile) {
            previews_[i].backup = medic::backup_info(ch, false, 0);
            continue;
        }
        const std::string old_text = svc_.read_text(ch.path);
        previews_[i].backup = medic::backup_info(ch, ch.check_base ? ch.base_existed : !old_text.empty(), old_text.size());
        std::vector<medic::DiffLine> all;
        previews_[i].diff_ok = medic::diff_lines(old_text, ch.content, all);
        for (auto& d : all)
            if (d.tag != ' ') previews_[i].changed.push_back(d);
        if (!previews_[i].diff_ok) previews_[i].changed.push_back({'!', Strings::get(lang_)("preview.too_big")});  // sonst stuende dort nichts und die Datei wuerde trotzdem geschrieben
    }
    fix_origin_ = origin;
    prev_top_ = 0;
    prev_page_ = 2;
    screen_ = Screen::FixPreview;
}

void App::handle(Button b) {
    apply_look();
    const Screen before = screen_;
    handle_impl(b);
    apply_look();  // eine geaenderte Einstellung gilt sofort, auch fuer Messungen der naechsten Eingabe
    if (screen_ == Screen::Findings && before != Screen::Findings) maint_origin_ = false;  // wer in den Befunden landet, kommt nicht mehr aus "Mehr" (sonst fuehrt Kreis im Bericht dorthin statt zu den Befunden)
    // Ein aus "Mehr" geoeffneter Bildschirm fuehrt mit Kreis zurueck dorthin, nicht ins Startbild
    if (maint_origin_ && before != screen_ && screen_ == Screen::Start) {
        maint_origin_ = false;
        screen_ = Screen::Maintenance;
    }
}

void App::handle_impl(Button b) {
    if (screen_ == Screen::Splash) {  // jede Taste ueberspringt das Startbild
        screen_ = Screen::Start;
        return;
    }
    switch (screen_) {
        case Screen::Start:
            // Das Statusfeld (0) liegt ueber den vier Kacheln (1 Spiele, 2 Verlauf, 3 Controller-Test, 4 Mehr), die nebeneinander liegen: Hoch von einer
            // Kachel fuehrt zum Statusfeld, Runter vom Statusfeld wieder zu der Kachel, von der man gekommen ist (start_small_).
            if (b == Button::Up) {
                if (start_sel_ >= 1) start_small_ = start_sel_;
                start_sel_ = 0;
            } else if (b == Button::L1) start_sel_ = std::max(start_sel_ - 1, 0);
            else if (b == Button::Down && start_sel_ == 0) start_sel_ = std::clamp(start_small_, 1, kStartTiles);
            else if (b == Button::Down || b == Button::R1) {
                start_sel_ = std::min(start_sel_ + 1, kStartTiles);
            } else if (b == Button::Left && start_sel_ >= 2) --start_sel_;
            else if (b == Button::Right && start_sel_ >= 1 && start_sel_ < kStartTiles) ++start_sel_;
            else if (b == Button::Triangle) {  // Anzeige zuruecksetzen: der naechste Check-up beginnt bei Null
                if (has_result_) reset_view();
            } else if (b == Button::Square) {  // jederzeit neu pruefen
                start_small_ = 1;
                start_check();
            } else if (b == Button::Cross) {
                if (start_sel_ == 0) {
                    if (has_result_ && (!result_.findings.empty() || !hidden_.empty())) {
                        screen_ = Screen::Findings;  // der naechste Schritt: die Befunde ansehen (und dort reparieren); auch wenn nur ausgeblendete da sind
                    } else {
                        start_small_ = 1;  // sonst (noch nichts geprueft oder alles in Ordnung): pruefen
                        start_check();
                    }
                } else if (start_sel_ == 1) {
                    if (has_result_) open_games();
                    else {  // ohne Check-up gibt es nichts zu zeigen: erst pruefen, dann die Liste
                        after_check_games_ = true;
                        start_check();
                    }
                } else if (start_sel_ == 2) open_checks();
                else if (start_sel_ == 3) open_padtest();
                else open_maintenance();
            } else if (b == Button::Circle) quit_ = true;
            break;
        case Screen::Repairs: {
            const std::vector<int> idx = repair_indices();
            const int n = static_cast<int>(idx.size());
            if (b == Button::Up) move_selection(rep_sel_, rep_top_, n, kRepVisible, -1);
            else if (b == Button::Down) move_selection(rep_sel_, rep_top_, n, kRepVisible, 1);
            else if (b == Button::L1) page_selection(rep_sel_, rep_top_, n, kRepVisible, -1);
            else if (b == Button::R1) page_selection(rep_sel_, rep_top_, n, kRepVisible, 1);
            else if (b == Button::Cross) {
                if (rep_sel_ >= 0 && rep_sel_ < n) {
                    sel_ = idx[static_cast<std::size_t>(rep_sel_)];
                    top_ = std::clamp(sel_ - kListVisible + 1, 0, std::max(static_cast<int>(result_.findings.size()) - kListVisible, 0));
                    begin_fix(sel_, Screen::Repairs);
                }
            } else if (b == Button::Circle) screen_ = Screen::Start;
            break;
        }
        case Screen::Maintenance:
            if (b == Button::Up) maint_sel_ = std::max(maint_sel_ - 1, 0);
            else if (b == Button::Down) maint_sel_ = std::min(maint_sel_ + 1, kMaintItems - 1);
            else if (b == Button::Cross) {
                maint_origin_ = true;
                if (maint_sel_ == 0) open_repairs();
                else if (maint_sel_ == 1) open_selftest();
                else if (maint_sel_ == 2) open_rules_update();
                else if (maint_sel_ == 3) open_history();
                else if (maint_sel_ == 4) open_report();
                else if (maint_sel_ == 5) open_error_codes();
                else {
                    backup_ = svc_.backup_usage();  // seit dem Start kann eine Reparatur eine Sicherung angelegt haben
                    screen_ = Screen::Settings;
                }
            } else if (b == Button::Circle) screen_ = Screen::Start;
            break;
        case Screen::Running:
            break;  // nicht unterbrechbar (dauert Sekunden)
        case Screen::Splash:
            break;  // oben behandelt: jede Taste ueberspringt das Startbild
        case Screen::Findings:
            if (b == Button::Up) move_selection(sel_, top_, static_cast<int>(result_.findings.size()), kListVisible, -1);
            else if (b == Button::Down) move_selection(sel_, top_, static_cast<int>(result_.findings.size()), kListVisible, 1);
            else if (b == Button::L1) page_selection(sel_, top_, static_cast<int>(result_.findings.size()), kListVisible, -1);
            else if (b == Button::R1) page_selection(sel_, top_, static_cast<int>(result_.findings.size()), kListVisible, 1);
            else if (b == Button::Cross) {
                if (result_.findings.empty()) {
                    if (!viewing_old_) start_check();
                } else {
                    detail_from_game_ = false;  // aus der Liste geoeffnet: Kreis fuehrt zur Liste zurueck, Options gilt
                    screen_ = Screen::Detail;
                }
            } else if (b == Button::Triangle) begin_fix(sel_, Screen::Findings);
            else if (b == Button::Left) {
                if (!viewing_old_) open_compare_latest();
            } else if (b == Button::Right) {
                if (!viewing_old_ && !hidden_.empty()) {
                    hid_sel_ = hid_top_ = 0;
                    screen_ = Screen::Hidden;
                }
            } else if (b == Button::Options) hide_current(false);
            else if (b == Button::Square) {
                if (!viewing_old_) open_report();
            } else if (b == Button::Circle) {
                if (viewing_old_) leave_stored();
                else screen_ = Screen::Start;
            }
            break;
        case Screen::Detail:
            // Zum vorherigen/naechsten Befund blaettern, ohne zur Liste zurueckzugehen (Steuerkreuz/Stick links-rechts oder L1/R1).
            if (b == Button::Left || b == Button::L1) move_selection(sel_, top_, static_cast<int>(result_.findings.size()), kListVisible, -1);
            else if (b == Button::Right || b == Button::R1) move_selection(sel_, top_, static_cast<int>(result_.findings.size()), kListVisible, 1);
            else if (b == Button::Triangle) {
                if (!viewing_old_) begin_fix(sel_, Screen::Detail);
            }
            else if (b == Button::Square) open_error_for_finding();
            else if (b == Button::Options) {
                if (!detail_from_game_) hide_current(true);  // aus dem Spiel-Detail nicht: dort steht ein Befund fuer genau ein Spiel
            } else if (b == Button::Circle) {
                screen_ = detail_from_game_ ? Screen::GameDetail : Screen::Findings;
                detail_from_game_ = false;
            }
            break;
        case Screen::FixPreview:
            if (b == Button::Up || b == Button::L1) {  // viele Aenderungen: blaettern (Kreuz wendet immer ALLE an, die Vorschau muss sie zeigen koennen); L1/R1 springen eine Seite
                prev_top_ = std::max(0, prev_top_ - (b == Button::L1 ? prev_page_ : 1));
            } else if (b == Button::Down || b == Button::R1) {
                prev_top_ = std::min(std::max(static_cast<int>(plan_.changes.size()) - 1, 0), prev_top_ + (b == Button::R1 ? prev_page_ : 1));
            } else if (b == Button::Cross && !plan_.empty()) {
                medic::ApplyResult r;
                run_busy([&] { r = svc_.apply_fix(plan_); });
                detail_from_game_ = false;
                done_kind_ = DoneKind::Fix;
                done_ok_ = r.ok;
                done_text_ = r.ok ? r.txn : core_message(r.error);
                verify_ = r.ok ? Verify::Pending : Verify::None;  // nach einer Reparatur erneut pruefen
                verify_rule_ = plan_.rule_id;
                verify_rendered_ = false;
                screen_ = Screen::FixDone;
            } else if (b == Button::Circle) screen_ = fix_origin_;
            break;
        case Screen::FixDone:
            if (done_kind_ == DoneKind::Fix) {
                if (b == Button::Cross) {
                    // Ist die erneute Pruefung schon gelaufen, sind die Befunde frisch; sonst (noch nicht gezeichnet) wie bisher neu pruefen.
                    if (verify_ == Verify::Fixed || verify_ == Verify::Persists) screen_ = Screen::Findings;
                    else if (verify_ != Verify::Pending) start_check();  // steht die Nachpruefung noch aus, laeuft sie gleich von selbst
                }
                // Waehrend die Nachpruefung aussteht, wirkt auch Kreis nicht: sonst entfiele sie, und der reparierte Befund stuende weiter in der Liste
                else if (b == Button::Circle && verify_ != Verify::Pending) screen_ = Screen::Start;
            } else if (b == Button::Cross || b == Button::Circle) {
                open_history();
            }
            break;
        case Screen::CheckList: {
            const int n = static_cast<int>(chk_.size()), rows = chk_row_count(n, chk_expanded_), ent = chk_entry_of_row(chk_sel_, n);
            if (chk_confirm_) {  // Loeschen bestaetigen: Kreuz loescht, Kreis bricht ab, Quadrat wechselt von "diesen" zu "alle"; andere Tasten tun nichts
                if (b == Button::Cross) delete_checks_confirmed();
                else if (b == Button::Circle) chk_confirm_ = 0;
                else if (b == Button::Square && chk_confirm_ == 1 && n > 1) chk_confirm_ = 3;
                break;
            }
            if (b == Button::Options) {  // auf einem Check-up: diesen loeschen; auf "Fruehere Check-ups": alle bis auf die juengsten loeschen
                chk_msg_.clear();
                if (n > 0 && ent >= 0) {
                    chk_confirm_ = 1;
                    chk_del_index_ = ent;
                } else if (n > static_cast<int>(medic::kChecksKeepManual)) {
                    chk_confirm_ = 2;
                }
                break;
            }
            if (b == Button::Up) move_selection(chk_sel_, chk_top_, rows, kChkRows, -1);
            else if (b == Button::Down) move_selection(chk_sel_, chk_top_, rows, kChkRows, 1);
            else if (b == Button::L1) page_selection(chk_sel_, chk_top_, rows, kChkRows, -1);
            else if (b == Button::R1) page_selection(chk_sel_, chk_top_, rows, kChkRows, 1);
            else if (b == Button::Cross) {
                if (n > 1 && ent < 0) {  // "Fruehere Check-ups": auf- bzw. zuklappen, die Auswahl bleibt auf dieser Zeile
                    chk_expanded_ = !chk_expanded_;
                    chk_sel_ = 1;
                    chk_top_ = 0;
                } else {
                    open_stored(ent);
                }
            } else if (b == Button::Triangle) open_compare(ent);
            else if (b == Button::Square) open_history();
            else if (b == Button::Circle) screen_ = Screen::Start;
            break;
        }
        case Screen::GameList:
            if (b == Button::Up) move_selection(game_sel_, game_top_, static_cast<int>(games_.size()), kGameVisible, -1);
            else if (b == Button::Down) move_selection(game_sel_, game_top_, static_cast<int>(games_.size()), kGameVisible, 1);
            else if (b == Button::L1) page_selection(game_sel_, game_top_, static_cast<int>(games_.size()), kGameVisible, -1);
            else if (b == Button::R1) page_selection(game_sel_, game_top_, static_cast<int>(games_.size()), kGameVisible, 1);
            else if (b == Button::Cross) {
                if (!games_.empty()) {
                    gd_sel_ = gd_top_ = 0;
                    screen_ = Screen::GameDetail;
                }
            } else if (b == Button::Circle) screen_ = Screen::Start;
            break;
        case Screen::GameDetail: {
            const int n = game_sel_ >= 0 && game_sel_ < static_cast<int>(games_.size()) ? static_cast<int>(games_[static_cast<std::size_t>(game_sel_)].findings.size()) : 0;
            if (b == Button::Up) move_selection(gd_sel_, gd_top_, n, gd_visible(), -1);
            else if (b == Button::Down) move_selection(gd_sel_, gd_top_, n, gd_visible(), 1);
            else if (b == Button::L1 || b == Button::R1 || b == Button::Left || b == Button::Right) {  // vorheriges bzw. naechstes Spiel
                move_selection(game_sel_, game_top_, static_cast<int>(games_.size()), kGameVisible, (b == Button::L1 || b == Button::Left) ? -1 : 1);
                gd_sel_ = gd_top_ = 0;
            } else if (b == Button::Cross) {
                if (n > 0) {
                    const std::size_t idx = games_[static_cast<std::size_t>(game_sel_)].findings[static_cast<std::size_t>(gd_sel_)];
                    if (idx < result_.findings.size()) {
                        sel_ = static_cast<int>(idx);
                        top_ = std::clamp(sel_ - kListVisible + 1, 0, std::max(static_cast<int>(result_.findings.size()) - kListVisible, 0));
                        detail_from_game_ = true;
                        screen_ = Screen::Detail;
                    }
                }
            } else if (b == Button::Square) {  // Fehlercode des gewaehlten Grundes nachschlagen (Kreis kommt zum Befund, dort wieder zum Spiel)
                if (n > 0) {
                    const std::size_t idx = games_[static_cast<std::size_t>(game_sel_)].findings[static_cast<std::size_t>(gd_sel_)];
                    if (idx < result_.findings.size() && find_error_index(errors_, finding_text(result_.findings[idx])) >= 0) {
                        sel_ = static_cast<int>(idx);
                        top_ = std::clamp(sel_ - kListVisible + 1, 0, std::max(static_cast<int>(result_.findings.size()) - kListVisible, 0));
                        detail_from_game_ = true;
                        screen_ = Screen::Detail;
                        open_error_for_finding();
                    }
                }
            } else if (b == Button::Circle) screen_ = Screen::GameList;
            break;
        }
        case Screen::Hidden: {
            const int hn = static_cast<int>(hidden_.size());
            if (b == Button::Up) move_selection(hid_sel_, hid_top_, hn, kHidVisible, -1);
            else if (b == Button::Down) move_selection(hid_sel_, hid_top_, hn, kHidVisible, 1);
            else if (b == Button::L1) page_selection(hid_sel_, hid_top_, hn, kHidVisible, -1);
            else if (b == Button::R1) page_selection(hid_sel_, hid_top_, hn, kHidVisible, 1);
            else if (b == Button::Cross) restore_hidden(hid_sel_);
            else if (b == Button::Circle) {
                screen_ = settings_from_hidden_ ? Screen::Settings : Screen::Findings;
                settings_from_hidden_ = false;
            }
            break;
        }
        case Screen::CheckCompare: {
            const auto extra = [](std::size_t n) { return n ? static_cast<int>(n) + 1 : 0; };  // Kopfzeile + Eintraege, nur wenn es welche gibt
            const int rows = static_cast<int>(cmp_diff_.added.size() + cmp_diff_.resolved.size() + cmp_diff_.unchanged.size()) + 3 + extra(cmp_diff_.severity_changed.size()) + extra(cmp_diff_.setup_changed.size());
            const int max_top = std::max(rows - kCmpVisible, 0);
            if (b == Button::Up) cmp_top_ = std::max(cmp_top_ - 1, 0);
            else if (b == Button::Down) cmp_top_ = std::min(cmp_top_ + 1, max_top);
            else if (b == Button::L1) cmp_top_ = std::max(cmp_top_ - kCmpVisible, 0);
            else if (b == Button::R1) cmp_top_ = std::min(cmp_top_ + kCmpVisible, max_top);
            else if (b == Button::Circle) {
                screen_ = cmp_from_findings_ ? Screen::Findings : Screen::CheckList;
                cmp_from_findings_ = false;
            }
            break;
        }
        case Screen::History:
            if (b == Button::Up) move_selection(hist_sel_, hist_top_, static_cast<int>(hist_.size()), kHistVisible, -1);
            else if (b == Button::Down) move_selection(hist_sel_, hist_top_, static_cast<int>(hist_.size()), kHistVisible, 1);
            else if (b == Button::L1) page_selection(hist_sel_, hist_top_, static_cast<int>(hist_.size()), kHistVisible, -1);
            else if (b == Button::R1) page_selection(hist_sel_, hist_top_, static_cast<int>(hist_.size()), kHistVisible, 1);
            else if (b == Button::Cross) {
                // "incomplete" (Stromausfall/Abbruch mitten im Fix): die Engine rollt anhand des Journals zurueck.
                if (hist_sel_ >= 0 && hist_sel_ < static_cast<int>(hist_.size()) && undoable(hist_[static_cast<std::size_t>(hist_sel_)].state)) {
                    undo_target_ = hist_[static_cast<std::size_t>(hist_sel_)];
                    screen_ = Screen::UndoConfirm;
                }
            } else if (b == Button::Circle) {
                if (maint_origin_) screen_ = Screen::Start;
                else open_checks();
            }
            break;
        case Screen::UndoConfirm:
            if (b == Button::Cross) {
                medic::UndoResult r;
                run_busy([&] { r = svc_.undo(undo_target_.txn); });
                if (r.ok && !viewing_old_) has_result_ = false;  // der letzte Check-up zeigt den Stand vor dem Rueckgaengig: neu pruefen lassen
                done_kind_ = DoneKind::Undo;
                done_ok_ = r.ok;
                done_text_ = r.ok ? undo_target_.txn : core_message(r.error);
                verify_ = Verify::None;
                screen_ = Screen::FixDone;
            } else if (b == Button::Circle) screen_ = Screen::History;
            break;
        case Screen::Settings:
            set_saved_ = true;
            if (b == Button::Up) set_sel_ = std::max(set_sel_ - 1, 0);
            else if (b == Button::Down) set_sel_ = std::min(set_sel_ + 1, kSetRows - 1);
            else if (b == Button::Left || b == Button::Right || b == Button::Cross) {
                if (set_sel_ == kSetHidden) {
                    if (b == Button::Cross && has_result_ && !hidden_.empty()) {  // Liste der ausgeblendeten Befunde; dort lassen sie sich wieder anzeigen
                        hid_sel_ = hid_top_ = 0;
                        settings_from_hidden_ = true;
                        screen_ = Screen::Hidden;
                    }
                } else if (set_sel_ != kSetBackups) settings_change(set_sel_, b == Button::Left ? -1 : 1);
            } else if ((b == Button::L1 || b == Button::R1) && set_sel_ == kSetZone) settings_step_offset(b == Button::L1 ? -15 : 15);
            else if (b == Button::Circle) screen_ = Screen::Start;
            break;
        case Screen::RulesUpdate:
            switch (update_stage_) {
                case UpdateStage::Offer:
                    if (b == Button::Cross && (offer_.state == medic::RuleUpdateOffer::State::Ready || codes_offer_.state == medic::RuleUpdateOffer::State::Ready)) {
                        install_updates();
                    } else if (b == Button::Triangle && (offer_.can_rollback || codes_offer_.can_rollback)) {
                        update_stage_ = UpdateStage::ConfirmRollback;
                    } else if (b == Button::Square && cfg_.rule_download) {
                        download_url_ = svc_.rule_update_url();
                        update_stage_ = UpdateStage::ConfirmDownload;
                    } else if (b == Button::Circle) {
                        screen_ = Screen::Start;  // aus "Mehr" geoeffnet: handle() fuehrt von dort zurueck nach "Mehr"
                    }
                    break;
                case UpdateStage::ConfirmDownload:
                    if (b == Button::Cross && !download_url_.empty()) {
                        update_stage_ = UpdateStage::Downloading;
                        pending_download_ = true;
                        download_rendered_ = false;
                    } else if (b == Button::Circle) {
                        update_stage_ = UpdateStage::Offer;
                    }
                    break;
                case UpdateStage::Downloading:
                    break;  // nicht unterbrechbar (hoechstens ein paar Sekunden)
                case UpdateStage::DownloadFail:
                    if (b == Button::Cross || b == Button::Circle) update_stage_ = UpdateStage::Offer;
                    break;
                case UpdateStage::ConfirmRollback:
                    if (b == Button::Cross) {
                        rollback_updates();
                    } else if (b == Button::Circle) {
                        update_stage_ = UpdateStage::Offer;
                    }
                    break;
                case UpdateStage::DoneOk:
                case UpdateStage::DoneFail:
                    if (b == Button::Cross || b == Button::Circle) screen_ = Screen::Start;
                    break;
            }
            break;
        case Screen::Report:
            if (b == Button::Circle) {
                if (maint_origin_) {  // aus "Mehr" geoeffnet: Kreis fuehrt dorthin zurueck
                    maint_origin_ = false;
                    screen_ = Screen::Maintenance;
                } else screen_ = Screen::Findings;
            }
            else if (b == Button::Triangle && !support_done_) {  // Support-Paket: schreibt nur neue Dateien im eigenen Ordner
                support_ = svc_.make_support();
                support_done_ = true;
            } else if (b == Button::Square) report_issue_qr_ = !report_issue_qr_;  // nur Anzeige: Bericht oder Adresse der Issue-Vorlage
            break;
        case Screen::ErrorCodes:  // Nachschlagen: nur lesen, keine Taste loest etwas aus
            if (err_input_) {
                handle_error_input(b);
                break;
            }
            if (b == Button::Square) {  // Code eingeben: die Liste springt zum Code (ohne Codes nichts zu finden, kein Eingabefeld)
                if (errors_.codes.empty()) break;
                err_input_ = true;
                err_typed_.clear();
                err_digit_ = 1;
            } else if (b == Button::Up) move_selection(err_sel_, err_top_, static_cast<int>(errors_.codes.size()), kErrVisible, -1);
            else if (b == Button::Down) move_selection(err_sel_, err_top_, static_cast<int>(errors_.codes.size()), kErrVisible, 1);
            else if (b == Button::L1) page_selection(err_sel_, err_top_, static_cast<int>(errors_.codes.size()), kErrVisible, -1);
            else if (b == Button::R1) page_selection(err_sel_, err_top_, static_cast<int>(errors_.codes.size()), kErrVisible, 1);
            else if (b == Button::Cross) {
                if (current_error()) {
                    err_scroll_ = 0;
                    err_from_finding_ = false;
                    refresh_error_context();
                    screen_ = Screen::ErrorCodeDetail;
                }
            } else if (b == Button::Circle) screen_ = Screen::Start;
            break;
        case Screen::ErrorCodeDetail:
            // Hoch/Runter scrollt den Text, Links/Rechts und L1/R1 blaettern zum vorherigen/naechsten Code.
            if (b == Button::Up || b == Button::Down) {
                scroll_error_detail(b == Button::Down ? 1 : -1);
            } else if (!err_from_finding_ && (b == Button::Left || b == Button::L1 || b == Button::Right || b == Button::R1)) {
                const int before = err_sel_;
                move_selection(err_sel_, err_top_, static_cast<int>(errors_.codes.size()), kErrVisible, (b == Button::Left || b == Button::L1) ? -1 : 1);
                if (err_sel_ != before) {
                    err_scroll_ = 0;
                    refresh_error_context();
                }
            } else if (b == Button::Square) {
                open_error_source();
            } else if (b == Button::Triangle) {  // fuer den Bericht vermerken bzw. wieder entfernen (nur im Speicher, geschrieben wird erst beim Bericht)
                if (const medic::ErrorCode* e = current_error()) {
                    reported_error_ = reported_error_ == e->id ? std::string() : e->id;
                    svc_.set_reported_error(reported_error_);
                }
            } else if (b == Button::Circle) {
                screen_ = err_from_finding_ ? Screen::Detail : Screen::ErrorCodes;
                err_from_finding_ = false;
            }
            break;
        case Screen::SelfTest:
            if (st_state_ == StState::List || st_state_ == StState::Done) {
                if (b == Button::Cross) {
                    st_tier_ = 1;
                    st_state_ = StState::Confirm;
                } else if (b == Button::Triangle) {
                    st_tier_ = 2;
                    st_state_ = StState::Confirm;
                } else if (b == Button::Square) start_selftest(0);
                else if (b == Button::R1) open_usertest();
                else if (b == Button::Circle) screen_ = Screen::Start;
            } else if (st_state_ == StState::Confirm) {
                if (b == Button::Cross) start_selftest(st_tier_);
                else if (b == Button::Circle) st_state_ = StState::List;
            } else if (b == Button::Circle) {
                st_cancel_ = true;  // wirkt nach dem laufenden Test
            }
            break;
        case Screen::UserTest: handle_usertest(b); break;
        case Screen::PadTest: handle_padtest(b); break;
        case Screen::ErrorCodeSource:  // QR-Code der Quelle: nur Anzeige
            if (const medic::ErrorCode* e = current_error()) {
                const int n = static_cast<int>(error_sources(*e).size());
                if ((b == Button::Left || b == Button::L1 || b == Button::Right || b == Button::R1) && n > 1) {
                    err_src_ = std::clamp(err_src_ + ((b == Button::Left || b == Button::L1) ? -1 : 1), 0, n - 1);
                    src_qr_ok_ = medic::qr_encode(error_sources(*e)[static_cast<std::size_t>(err_src_)], src_qr_);
                }
            }
            if (b == Button::Circle) screen_ = Screen::ErrorCodeDetail;
            break;
    }
}

void App::set_background(const Canvas& image) {
    bgimage_ = std::make_unique<Canvas>(image.width(), image.height());
    bgimage_->copy_from(image);
    bg_.reset();  // wird beim naechsten Zeichnen neu gebaut
}

void App::show_splash(const Canvas& image) {
    splash_ = std::make_unique<Canvas>(image.width(), image.height());
    splash_->copy_from(image);
    splash_until_ = tick_ + 80;  // etwa 2,7 Sekunden bei rund 30 Bildern/s
    screen_ = Screen::Splash;
}

void App::run_busy(const std::function<void()>& work) {
    if (!redraw_) {
        work();
        return;
    }
    busy_ = true;
    struct Job {
        const std::function<void()>* work;
        std::atomic<bool> done{false};
        std::exception_ptr err;
    } job;
    job.work = &work;
    // Eigener Stapel von 8 MB: Auf der PS5 ist der Standardstapel neuer Threads klein; der Regel-Download (TLS, Signatur, Pruefung der Texte)
    // brachte den Dienst dort zum Absturz (an der .52 am 20. Dez. 2026), auf dem Hauptthread lief er.
    auto body = [](void* arg) -> void* {
        Job& j = *static_cast<Job*>(arg);
        try {
            (*j.work)();
        } catch (...) {
            j.err = std::current_exception();
        }
        j.done = true;
        return nullptr;
    };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 8u << 20);
    pthread_t worker;
    const bool started = pthread_create(&worker, &attr, body, &job) == 0;
    pthread_attr_destroy(&attr);
    if (!started) {  // kein Thread: wie frueher auf dem Hauptthread, ohne laufende Anzeige
        busy_ = false;
        work();
        return;
    }
    std::atomic<bool>& done = job.done;
    redraw_();  // "Bitte warten" sofort zeigen
    auto last = std::chrono::steady_clock::now();
    while (!done) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        if (std::chrono::steady_clock::now() - last >= std::chrono::milliseconds(300) && !done) {
            ++tick_;  // die Punkte hinter "Bitte warten" laufen mit
            redraw_();
            last = std::chrono::steady_clock::now();
        }
    }
    pthread_join(worker, nullptr);
    busy_ = false;
    if (job.err) std::rethrow_exception(job.err);
}

CheckResult App::run_check_with_progress() {
    check_progress_ = 0;
    svc_.set_progress([this](double v) {
        check_progress_ = std::clamp(v, 0.0, 1.0);
        ++tick_;  // die Punkte hinter "Pruefe" laufen mit
        if (redraw_) redraw_();
    });
    CheckResult r = svc_.run_check();
    svc_.set_progress(nullptr);
    return r;
}

void App::update() {
    apply_look();
    ++tick_;
    if (screen_ == Screen::Splash && tick_ >= splash_until_) screen_ = Screen::Start;
    if (!hint_tried_ && screen_ != Screen::Splash) start_rule_hint();
    collect_rule_hint();
    if (!look_checked_ && screen_ != Screen::Splash) {  // Einstellung "Check-up beim Start": einmal je Sitzung, nur vom Startbildschirm aus
        look_checked_ = true;
        if (cfg_.autostart_check && screen_ == Screen::Start && !has_result_ && !pending_check_) start_check();
    }
    if (pending_check_ && running_rendered_) {  // erst ausfuehren, wenn "Pruefe..." sichtbar war
        pending_check_ = false;
        result_ = run_check_with_progress();
        svc_.commit_events();  // der Check-up wird jetzt angezeigt: seine Ereignis-Hinweise gelten als gesehen
        has_result_ = true;
        ++check_runs_;
        reset_notice_ = false;
        adopt_findings();
        refresh_game_names();
        sel_ = top_ = 0;
        screen_ = Screen::Findings;
        if (after_check_games_) {
            after_check_games_ = false;
            open_games();
        }
        if (after_check_repairs_) {
            after_check_repairs_ = false;
            open_repairs();
        }
        if (after_check_report_) {
            after_check_report_ = false;
            open_report();
        }
    }
    if (screen_ == Screen::SelfTest && st_state_ == StState::Running && st_rendered_) step_selftest();
    if (verify_ == Verify::Pending && verify_rendered_ && screen_ == Screen::FixDone) {  // Re-Detect nach der Reparatur
        CheckResult rechecked;
        run_busy([&] { rechecked = svc_.run_recheck(); });
        result_ = std::move(rechecked);  // Ereignis-Hinweise des Check-ups davor bleiben stehen
        svc_.commit_events();
        has_result_ = true;
        ++check_runs_;
        const bool still = std::any_of(result_.findings.begin(), result_.findings.end(), [&](const medic::Finding& f) { return f.rule_id == verify_rule_; });  // vor dem Ausblenden: auch eine ausgeblendete Regel zaehlt
        adopt_findings();
        refresh_game_names();
        sel_ = top_ = 0;
        verify_ = still ? Verify::Persists : Verify::Fixed;
    }
    if (pending_download_ && download_rendered_) {  // erst ausfuehren, wenn "Lade herunter ..." sichtbar war
        pending_download_ = false;
        if (hint_) hint_->join();  // der Abruf des Hinweises und der Download teilen sich den Netz-Client: nacheinander
        medic::RuleDownloadResult dl;
        run_busy([&] { dl = svc_.download_rule_update(); });
        download_result_ = std::move(dl);
        if (download_result_.ok) {
            offer_ = svc_.check_rule_update();  // Echtheit, Schema und Version prueft der Kern, nicht der Download
            codes_offer_ = svc_.check_codes_update();
            downloaded_ = true;
            update_stage_ = UpdateStage::Offer;
        } else {
            update_stage_ = UpdateStage::DownloadFail;
        }
    }
}

// ---- Darstellung ------------------------------------------------------------

void App::render(Canvas& c) const {
    apply_look();
    if (!bg_ || bg_->width() != c.width() || bg_->height() != c.height()) {  // Hintergrund einmal bauen: Verlauf und zwei weiche Lichtflecken
        bg_ = std::make_unique<Canvas>(c.width(), c.height());
        build_background(*bg_, bgimage_ && bgimage_->width() == c.width() && bgimage_->height() == c.height() ? bgimage_.get() : nullptr);
    }
    if (screen_ == Screen::Splash && splash_) {
        c.copy_from(*splash_);
        return;
    }
    c.copy_from(*bg_);
    draw_chrome(c);
    switch (screen_) {
        case Screen::Start: draw_start(c); break;
        case Screen::Running: running_rendered_ = true; draw_running(c); break;
        case Screen::Findings: draw_findings(c); break;
        case Screen::Detail: draw_detail(c); break;
        case Screen::FixPreview: draw_fix_preview(c); break;
        case Screen::FixDone:
            if (verify_ == Verify::Pending) verify_rendered_ = true;
            draw_fix_done(c);
            break;
        case Screen::History: draw_history(c); break;
        case Screen::UndoConfirm: draw_undo_confirm(c); break;
        case Screen::CheckList: draw_checklist(c); break;
        case Screen::CheckCompare: draw_compare(c); break;
        case Screen::Hidden: draw_hidden(c); break;
        case Screen::Repairs: draw_repairs(c); break;
        case Screen::Maintenance: draw_maintenance(c); break;
        case Screen::GameList: draw_gamelist(c); break;
        case Screen::GameDetail: draw_gamedetail(c); break;
        case Screen::Splash: break;  // unten: das Bild ersetzt alles
        case Screen::Settings: draw_settings(c); break;
        case Screen::Report: draw_report(c); break;
        case Screen::RulesUpdate: draw_rules_update(c); break;
        case Screen::ErrorCodes: draw_error_codes(c); break;
        case Screen::ErrorCodeDetail: draw_error_detail(c); break;
        case Screen::ErrorCodeSource: draw_error_source(c); break;
        case Screen::SelfTest:
            if (st_state_ == StState::Running) st_rendered_ = true;
            draw_selftest(c);
            break;
        case Screen::UserTest: draw_usertest(c); break;
        case Screen::PadTest: draw_padtest(c); break;
    }
    if (busy_) {  // lange Arbeit laeuft (run_busy): Hinweis ueber dem Bildschirm, die Punkte zeigen, dass der Dienst lebt
        const auto& S = Strings::get(lang_);
        const int w = 760, h = 150, x = (c.width() - w) / 2, y = (c.height() - h) / 2;
        c.fill_rect(0, 0, c.width(), c.height(), rgba(0, 0, 0, 110));
        glass_panel(c, x, y, w, h, 24);
        title().draw(c, x + 48, y + 46, S("common.busy") + std::string(static_cast<std::size_t>(tick_ % 4), '.'), kText);
    }
}

}  // namespace medic::ui
