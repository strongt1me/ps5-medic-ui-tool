// SPDX-License-Identifier: GPL-3.0-or-later
// Oberflaeche: Selbsttest, Nutzertests (Bildschirm) und Controller-Test.
#include "app_internal.hpp"

namespace medic::ui {

using namespace app_detail;

void App::open_selftest() {
    st_defs_ = svc_.selftest_defs();
    st_last_ = svc_.selftest_last();
    st_state_ = StState::List;
    screen_ = Screen::SelfTest;
}

void App::start_selftest(int tier_limit) {
    st_tier_ = tier_limit;
    st_ids_.clear();
    for (std::size_t i = 0; i < st_defs_.size(); ++i)
        if (static_cast<int>(st_defs_[i].tier) <= tier_limit) st_ids_.push_back(i);
    st_run_.assign(st_ids_.size(), medic::TestResult{});
    for (std::size_t i = 0; i < st_ids_.size(); ++i) st_run_[i].id = st_defs_[st_ids_[i]].id;
    st_next_ = 0;
    st_cancel_ = st_begun_ = st_item_started_ = st_abort_sent_ = false;
    st_marker_ok_ = true;
    st_save_failed_ = false;
    st_progress_ = 0;
    st_rendered_ = false;
    st_state_ = StState::Running;
}

// Ein Schritt je update(): erst der Marker, dann ein Test nach dem anderen, jeder in kleinen Schritten (Fortschritt, Abbruch jederzeit); nach jedem
// Schritt wird neu gezeichnet. Kreis meldet den Abbruch an den laufenden Test; der Rest steht danach als abgebrochen im Ergebnis.
void App::step_selftest() {
    if (!st_begun_) {
        std::vector<std::string> ids;
        for (std::size_t i : st_ids_) ids.push_back(st_defs_[i].id);
        st_marker_ok_ = svc_.selftest_begin(ids);  // ohne Marker bleibt ein abgestuerzter Lauf unbemerkt: Tests mit Last oder Schreiben laufen dann nicht
        st_begun_ = true;
        st_rendered_ = false;
        return;
    }
    if (st_cancel_ && !st_abort_sent_ && st_item_started_) {
        svc_.selftest_abort();
        st_abort_sent_ = true;
    }
    if (st_next_ >= st_run_.size() || (st_cancel_ && !st_item_started_)) {
        for (std::size_t i = st_next_; i < st_run_.size(); ++i) {  // Rest: abgebrochen, mit Grund, nie "bestanden"
            st_run_[i].status = medic::TestStatus::Cancelled;
            st_run_[i].reason = "cancelled";
        }
        st_save_failed_ = !svc_.selftest_end(st_run_, st_cancel_);
        {  // wie der Dienst: Ergebnisse frueherer Laeufe bleiben stehen, soweit dieser Lauf den Test nicht enthielt
            std::vector<medic::TestResult> merged = st_run_;
            for (const auto& old : st_last_)
                if (std::none_of(merged.begin(), merged.end(), [&](const medic::TestResult& x) { return x.id == old.id; })) merged.push_back(old);
            st_last_ = std::move(merged);
        }
        st_state_ = StState::Done;
        return;
    }
    if (!st_item_started_ && !st_marker_ok_ && (st_defs_[st_ids_[st_next_]].risk == "load" || st_defs_[st_ids_[st_next_]].risk == "write")) {
        st_run_[st_next_].status = medic::TestStatus::Skipped;
        st_run_[st_next_].reason = "marker_unwritable";
        ++st_next_;
        st_rendered_ = false;
        return;
    }
    if (!st_item_started_) {
        svc_.selftest_start(st_run_[st_next_].id);
        st_item_started_ = true;
        st_progress_ = 0;
    }
    const SelftestStep info = svc_.selftest_step();
    st_progress_ = info.progress;
    if (info.done) {
        st_run_[st_next_] = info.result;
        st_run_[st_next_].id = st_defs_[st_ids_[st_next_]].id;
        ++st_next_;
        st_item_started_ = false;
        st_abort_sent_ = false;
        st_progress_ = 0;
    }
    st_rendered_ = false;
}

void App::draw_selftest(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    auto status_color = [](medic::TestStatus st) {
        switch (st) {
            case medic::TestStatus::Passed: return kOk;
            case medic::TestStatus::Warn: return kWarn;
            case medic::TestStatus::Failed:
            case medic::TestStatus::Error: return kCrit;
            default: return kDim;
        }
    };
    title_icon(c, Icon::Checklist, kTintTeal, S("selftest.title"));

    if (st_state_ == StState::Confirm) {
        int total = 0;
        bool reads = false;
        for (const auto& d : st_defs_) {
            if (static_cast<int>(d.tier) > st_tier_) continue;
            total += d.est_seconds;
            reads = reads || d.risk == "read";
        }
        glass_panel(c, M, 230, W - 2 * M, 460, 24);
        draw_icon_badge(c, st_tier_ >= 2 ? Icon::Flame : Icon::Checklist, M + 48, 254, 72, st_tier_ >= 2 ? kTintOrange : kTintTeal);
        body().draw(c, M + 144, 254 + (72 - body().line_height()) / 2, S(st_tier_ >= 2 ? "selftest.confirm_title_thorough" : "selftest.confirm_title"), st_tier_ >= 2 ? kWarn : kText);
        int y = 346;
        for (auto& l : wrap_text(body(), S.fmt(st_tier_ >= 2 ? "selftest.confirm_thorough" : (reads ? "selftest.confirm_read" : "selftest.confirm_none"), {{"s", std::to_string(total)}}), W - 2 * M - 96, 9)) {
            body().draw(c, M + 48, y, l, kDim);
            y += body().line_height() + 6;
        }
        draw_hints(c, {{PadGlyph::Cross, S("selftest.start")}, {PadGlyph::Circle, S("common.back")}});
        return;
    }

    if (st_state_ == StState::Running) {
        const std::size_t n = st_run_.size();
        glass_panel(c, M, 230, W - 2 * M, 330, 24);
        const std::size_t shown = std::min(st_next_, n ? n - 1 : 0);
        const std::string name = n ? pick_text(lang_, st_defs_[st_ids_[shown]].name_de, st_defs_[st_ids_[shown]].name_en, "selftests", st_defs_[st_ids_[shown]].id, "name") : std::string();
        {
            const auto look = test_look(n ? st_defs_[st_ids_[shown]].id : std::string());
            draw_icon_badge(c, look.first, M + 48, 256, 120, look.second);
        }
        body().draw(c, M + 204, 270, S.fmt("selftest.running", {{"i", std::to_string(std::min(st_next_ + 1, n))}, {"n", std::to_string(n)}}), kText);
        small().draw(c, M + 204, 330, name, kDim);
        const int bw = W - 2 * M - 96;
        c.fill_round_rect(M + 48, 400, bw, 20, 10, kLine);
        if (n) c.fill_round_rect(M + 48, 400, std::max(20, static_cast<int>(bw * (static_cast<double>(st_next_) + st_progress_) / static_cast<double>(n))), 20, 10, kAccent);
        if (st_cancel_) small().draw(c, M + 48, 450, S("selftest.cancelling"), kWarn);
        draw_hints(c, {{PadGlyph::Circle, S("selftest.abort")}});
        return;
    }

    // Liste: letztes Ergebnis je Test (bei Done das frische)
    int y = 230;
    {  // Hinweis: normal eine Zeile (die franzoesische Fassung ist dafuer gekuerzt); in grosser Schrift reicht die Zeile nicht, dann zwei Zeilen und die Liste rutscht nach
        const int sw = W - 2 * M - 8;
        const std::string sub_text = S("selftest.sub");
        if (small().width(sub_text) <= sw) small().draw(c, M + 4, 196, sub_text, kDim, sw);
        else {
            const auto lines = wrap_text(small(), sub_text, sw, 2);
            for (std::size_t k = 0; k < lines.size(); ++k) small().draw(c, M + 4, 196 + static_cast<int>(k) * (small().line_height() + 2), lines[k], kDim, sw);
            if (lines.size() > 1) y += static_cast<int>(lines.size() - 1) * (small().line_height() + 2) + 6;  // die erste Zeile steht schon auf der Hoehe der einzeiligen Fassung
        }
    }
    int passed = 0, warn = 0, failed = 0, skipped = 0;
    for (const auto& d : st_defs_) {
        const medic::TestResult* r = nullptr;
        for (const auto& x : st_last_)
            if (x.id == d.id) r = &x;
        const medic::TestStatus st = r ? r->status : medic::TestStatus::NotRun;
        if (st == medic::TestStatus::Passed) ++passed;
        else if (st == medic::TestStatus::Warn) ++warn;
        else if (st == medic::TestStatus::Failed || st == medic::TestStatus::Error) ++failed;
        else if (st == medic::TestStatus::Skipped) ++skipped;
        const bool big = Font::large();  // grosse Schrift: eine Zeile je Test (Name links, Angabe daneben), sonst waere die Liste zu hoch
        const int rh = big ? 54 : 58, step = big ? 58 : 63;
        glass_panel(c, M, y, W - 2 * M, rh, 14);
        {
            const auto look = test_look(d.id);
            draw_icon_badge(c, look.first, M + 12, y + (rh - 48) / 2, 48, look.second);
        }
        const std::string tname = pick_text(lang_, d.name_de, d.name_en, "selftests", d.id, "name");
        if (big) body().draw(c, M + 80, y + (rh - body().line_height()) / 2, elide(body(), tname, 780), kText);
        else body().draw(c, M + 80, y + 0, tname, kText, W - 2 * M - 480);
        std::string sub = S(d.tier == medic::TestTier::Quick ? "selftest.tier_quick" : (d.tier == medic::TestTier::Standard ? "selftest.tier_standard" : (d.tier == medic::TestTier::Thorough ? "selftest.tier_thorough" : "selftest.tier_user"))) + " · " + S.fmt("selftest.est", {{"s", std::to_string(d.est_seconds)}});
        if (r && !r->reason.empty()) sub += " · " + (S.has("selftest.reason." + r->reason) ? S("selftest.reason." + r->reason) : r->reason);
        const std::string label = S(std::string("selftest.status.") + medic::to_string(st));
        const int bx = W - M - 32 - (small().width(label) + 24);
        if (big) small().draw(c, M + 80 + 800, y + (rh - small().line_height()) / 2, elide(small(), sub, bx - 28 - 24 - (M + 80 + 800)), kDim);
        else small().draw(c, M + 80, y + 29, elide(small(), sub, W - 2 * M - 480), kDim);
        draw_badge(c, bx, y + (rh - 34) / 2, label, status_color(st));
        draw_icon(c, status_icon(st), bx - 28, y + rh / 2, 30, status_color(st), status_color(st));
        y += step;
    }
    // Die Meldung rechts braucht ihren Platz: die Zusammenfassung links endet davor (sonst liefen beide ineinander)
    const std::string save_failed = st_save_failed_ ? S("selftest.save_failed") : std::string();
    const int sum_room = W - 2 * M - 8 - (save_failed.empty() ? 0 : small().width(save_failed) + 24);
    if (!st_last_.empty())
        small().draw(c, M + 4, y + 6, elide(small(), S.fmt("selftest.summary", {{"p", std::to_string(passed)}, {"w", std::to_string(warn)}, {"f", std::to_string(failed)}, {"s", std::to_string(skipped)}}), sum_room), kDim);
    else small().draw(c, M + 4, y + 6, elide(small(), S("selftest.none_yet"), sum_room), kDim);
    if (st_save_failed_) text_right(c, small(), W - M, y + 6, save_failed, kWarn);
    draw_hints(c, {{PadGlyph::Cross, S("selftest.all")}, {PadGlyph::Square, S("selftest.quick")}, {PadGlyph::Triangle, S("selftest.thorough")}, {PadGlyph::Shoulders, S("selftest.user")}, {PadGlyph::Circle, S("common.back")}});
}

void App::open_usertest() {
    ut_color_ = 0;
    ut_asking_ = false;
    screen_ = Screen::UserTest;
}

void App::finish_usertest(medic::TestStatus st, const std::string& reason) {
    medic::TestResult r;
    r.id = "hw.display.pattern";
    r.status = st;
    r.reason = reason;
    if (st != medic::TestStatus::NotRun) {
        svc_.selftest_record(r);
        bool found = false;
        for (auto& x : st_last_)
            if (x.id == r.id) {
                x = r;
                found = true;
            }
        if (!found) st_last_.push_back(r);
    }
    screen_ = Screen::SelfTest;
}

// Anzeige: Kreuz blaettert durch sechs Farbflaechen, dann das Urteil (Kreuz nichts aufgefallen, Dreieck Auffaelligkeit, Kreis weiss nicht = uebersprungen).
void App::handle_usertest(Button b) {
    if (!ut_asking_) {
        if (b == Button::Cross) {
            if (++ut_color_ >= 6) ut_asking_ = true;
        } else if (b == Button::Circle) {
            screen_ = Screen::SelfTest;  // abgebrochen: kein Ergebnis
        }
        return;
    }
    if (b == Button::Cross) finish_usertest(medic::TestStatus::Passed, "");
    else if (b == Button::Triangle) finish_usertest(medic::TestStatus::Warn, "user_reported");
    else if (b == Button::Circle) finish_usertest(medic::TestStatus::Skipped, "unknown");
}

void App::draw_usertest(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    if (!ut_asking_) {
        // Vollbild-Farbflaechen (ruhig, ohne Blinken): schwarz, weiss, rot, gruen, blau, Verlauf
        const Color cols[5] = {rgb(0, 0, 0), rgb(255, 255, 255), rgb(255, 0, 0), rgb(0, 255, 0), rgb(0, 0, 255)};
        if (ut_color_ < 5) {
            c.clear(cols[ut_color_]);
        } else {
            c.clear(rgb(0, 0, 0));
            for (int x = 0; x < W; ++x) {
                const int v = x * 255 / (W - 1);
                c.fill_rect(x, 0, 1, H / 3, rgb(v, v, v));
                c.fill_rect(x, H / 3, 1, H / 3, rgb(v, 0, 0));
                c.fill_rect(x, 2 * H / 3, 1, H - 2 * H / 3, rgb(0, 0, v));
            }
        }
        const Color hint = ut_color_ == 1 ? rgb(0, 0, 0) : rgb(255, 255, 255);
        small().draw(c, 40, H - 60, S.fmt("usertest.display_hint", {{"i", std::to_string(ut_color_ + 1)}, {"n", "6"}}), hint);
        return;
    }
    title_icon(c, Icon::Display, kTintGreen, S("usertest.display_title"));
    glass_panel(c, M, 230, W - 2 * M, 330, 24);
    int y = 270;
    for (auto& l : wrap_text(body(), S("usertest.display_question"), W - 2 * M - 96, 6)) {
        body().draw(c, M + 48, y, l, kText);
        y += body().line_height() + 6;
    }
    draw_hints(c, {{PadGlyph::Cross, S("usertest.nothing")}, {PadGlyph::Triangle, S("usertest.noticed")}, {PadGlyph::Circle, S("usertest.dontknow")}});
}

// ---- Controller-Test (Kachel auf der Startseite) ----------------------------------------------------------------------------------------------------------------
// Die Auswertung steht in medic::PadTest (Kern, am PC getestet); hier nur Eingabe und Darstellung. Die Tasten kommen als rohes Abbild (pad_sample), nicht als
// Button-Ereignisse: im Tasten-Schritt ist jede Taste selbst ein Pruefpunkt, die Bedienung (Kreuz weiter, Dreieck ueberspringen, Kreis abbrechen) gilt erst danach.

void App::open_padtest() {
    pt_.reset();
    pt_intro_ = true;
    pt_battery_pct_ = pt_battery_state_ = -1;
    pt_notes_ = svc_.pad_tool_notes();
    screen_ = Screen::PadTest;
}

void App::pad_sample(const medic::PadSample& s, std::uint32_t now_ms) {
    pt_has_sample_ = true;
    pt_now_ = now_ms;
    pt_battery_pct_ = s.battery_pct;
    pt_battery_state_ = s.battery_state;
    if (screen_ != Screen::PadTest || pt_intro_) return;
    pt_.feed(s, now_ms);
    if (pt_.stage() == medic::PadTest::Stage::Buttons && pt_.circle_exit_requested()) {  // Kreis zweimal: Tasten-Schritt endet mit dem, was da ist
        pt_.next();
        // Derselbe Druck kommt gleich noch als Tastenereignis (der Dienst reicht erst den Messwert, dann die Taste weiter): er gehoert zu diesem
        // Schritt und darf den Test nicht verlassen (Pruefung 1. Dez. 2026: "zweimal Kreis" warf den Nutzer auf die Startseite)
        pt_circle_exit_pending_ = true;
        pt_circle_exit_at_ = now_ms;
    }
}

void App::leave_padtest(bool save) {
    if (save) {
        const medic::TestResult r = pt_.result("");
        if (r.status != medic::TestStatus::Skipped) {  // nichts getestet traegt nichts ein
            svc_.selftest_record(r);
            bool found = false;
            for (auto& x : st_last_)
                if (x.id == r.id) {
                    x = r;
                    found = true;
                }
            if (!found) st_last_.push_back(r);
        }
    }
    pt_.reset();
    pt_intro_ = true;
    screen_ = Screen::Start;  // zurueck zur Kachel, von der der Test kam (start_sel_ bleibt)
}

void App::handle_padtest(Button b) {
    using St = medic::PadTest::Stage;
    if (pt_intro_) {
        if (b == Button::Cross) {
            pt_.reset();
            pt_intro_ = false;
        } else if (b == Button::Circle) {
            screen_ = Screen::Start;
        }
        return;
    }
    const St st = pt_.stage();
    if (st == St::Summary) {
        if (b == Button::Cross) leave_padtest(true);
        else if (b == Button::Circle) leave_padtest(false);
        else if (b == Button::Square) pt_.reset();  // nochmal
        return;
    }
    if (st == St::Buttons) {  // jede Taste ist ein Pruefpunkt; erst wenn alle da sind, geht es mit Kreuz weiter (sonst: Kreis zweimal)
        if (pt_.stage_done() && b == Button::Cross) pt_.next();
        else if (!pt_has_sample_ && b == Button::Circle) leave_padtest(false);  // ohne rohe Pad-Werte (Ausweich-Payload ps5medicui.elf) gibt es "Kreis zweimal" nicht
        return;
    }
    if (b == Button::Circle && pt_circle_exit_pending_) {  // der Kreis, der den Tasten-Schritt eben beendet hat?
        pt_circle_exit_pending_ = false;
        if (pt_now_ == pt_circle_exit_at_) return;  // ja: seither kam kein neuer Messwert (der Dienst reicht Messwert und Taste im selben Durchlauf weiter)
    }
    if (b == Button::Cross) pt_.next();
    else if (b == Button::Triangle) pt_.skip();
    else if (b == Button::Circle) leave_padtest(false);
}

namespace {

// Kreis als Linienzug (Mitte, Radius, Strichstaerke)
void ring(Canvas& c, float cx, float cy, float r, float w, Color col) {
    std::vector<std::pair<float, float>> pts;
    constexpr int kSeg = 96;
    for (int i = 0; i <= kSeg; ++i) {
        const float a = static_cast<float>(i) * 6.2831853f / kSeg;
        pts.emplace_back(cx + r * std::cos(a), cy + r * std::sin(a));
    }
    c.stroke_polyline(pts, w, col);
}

const char* const kPadStageKeys[medic::PadTest::kStageCount] = {"buttons", "stick_rest", "stick_circle", "triggers", "touchpad", "motion"};
const char* const kPadButtonKeys[medic::PadTest::kButtons] = {"usertest.btn.cross", "usertest.btn.circle", "usertest.btn.square", "usertest.btn.triangle", "usertest.btn.l1", "usertest.btn.r1",
                                                              "padtest.btn.l2",      "padtest.btn.r2",      "padtest.btn.l3",       "padtest.btn.r3",       "usertest.btn.options", "padtest.btn.touch",
                                                              "usertest.btn.up",     "usertest.btn.down",   "usertest.btn.left",    "usertest.btn.right"};

std::string pct_text(double v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%.1f", v);
    std::string s = buf;
    return s;
}

}  // namespace

void App::draw_padtest(Canvas& c) const {
    using St = medic::PadTest::Stage;
    using Vd = medic::PadTest::Verdict;
    const auto& S = Strings::get(lang_);
    title_icon(c, Icon::Pad, kTintGreen, S("padtest.title"));

    // Akkustand als Textzeile (leer, wenn unbekannt). Status 1 = laedt, 2 = voll (so im HID-Bericht des DualSense; auf der Konsole noch nicht bestaetigt); unter 20 % ohne Laden = niedrig.
    auto battery_line = [&](bool& low) -> std::string {
        low = false;
        if (pt_battery_pct_ < 0) return {};
        const bool charging = pt_battery_state_ == 1, full = pt_battery_state_ == 2;
        low = pt_battery_pct_ < 20 && !charging && !full;
        return S.fmt(charging ? "padtest.battery_charging" : (full ? "padtest.battery_full" : (low ? "padtest.battery_low" : "padtest.battery")), {{"pct", std::to_string(pt_battery_pct_)}});
    };

    if (pt_intro_) {
        glass_panel(c, M, 230, W - 2 * M, 480, 24);
        int y = 262;
        for (const auto& l : wrap_text(body(), S("padtest.intro"), W - 2 * M - 96, 9)) {
            body().draw(c, M + 48, y, l, kText);
            y += body().line_height() + 6;
        }
        if (!pt_has_sample_) {
            y += 10;
            for (const auto& l : wrap_text(small(), S("padtest.intro_none"), W - 2 * M - 96, 2)) {
                small().draw(c, M + 48, y, l, kWarn);
                y += small().line_height() + 2;
            }
        }
        bool blow = false;
        if (const std::string bl = battery_line(blow); !bl.empty()) {
            body().draw(c, M + 48, y + 14, bl, blow ? kWarn : kText);
            y += body().line_height() + 14;
        }
        // Hinweise zu Werkzeugen, die Controller oder Bluetooth beeinflussen (nur, was der letzte Check-up erkannt hat); ohne Platz im Rahmen entfallen sie
        y += 14;
        for (const auto& n : pt_notes_) {
            const std::string key = "padtest.tool." + n.kind;
            if (!S.has(key)) continue;
            std::string text = S(key);
            for (const auto& [name, value] : n.args)
                for (std::size_t pos = text.find("{" + name + "}"); pos != std::string::npos; pos = text.find("{" + name + "}", pos + value.size())) text.replace(pos, name.size() + 2, value);
            for (const auto& l : wrap_text(small(), text, W - 2 * M - 96, 3)) {
                if (y + small().line_height() > 700) break;
                small().draw(c, M + 48, y, l, kDim);
                y += small().line_height() + 2;
            }
            y += 6;
        }
        draw_hints(c, {{PadGlyph::Cross, S("padtest.start")}, {PadGlyph::Circle, S("common.back")}});
        return;
    }

    auto vcolor = [&](Vd v) { return v == Vd::Ok ? kOk : (v == Vd::Warn ? kWarn : (v == Vd::Skipped ? kDim : kLine)); };
    const medic::PadTest::Stage stage = pt_.stage();

    if (stage == St::Summary) {
        small().draw(c, M + 4, 192, S("padtest.summary_sub"), kDim);
        const int gap = 10, rh = std::max(84, body().line_height() + small().line_height() + 26);
        int y = 226;
        for (int i = 0; i < medic::PadTest::kStageCount; ++i) {
            const auto& r = pt_.result_of(i);
            const bool ok = r.verdict == Vd::Ok, warn = r.verdict == Vd::Warn;
            card(c, M, y, W - 2 * M, rh, false);
            c.fill_round_rect(M, y + 14, 8, rh - 28, 4, vcolor(r.verdict));
            draw_icon(c, ok ? Icon::Ok : (warn ? Icon::Warning : Icon::Skip), M + 52, y + rh / 2, 44, vcolor(r.verdict), vcolor(r.verdict));
            body().draw(c, M + 100, y + 10, S(std::string("padtest.stage.") + kPadStageKeys[i]), kText);
            std::string detail;
            switch (i) {
                case 0: detail = S.fmt(warn ? "padtest.hint.buttons_missing" : "padtest.sum.buttons", {{"n", std::to_string(pt_.buttons_pressed())}, {"m", std::to_string(medic::PadTest::kButtons - pt_.buttons_pressed())}}); break;
                case 1:
                    detail = S.fmt(warn ? "padtest.hint.stick_drift" : "padtest.sum.stick_rest",
                                   {{"l", pct_text(pt_.rest_offset_pct(0))}, {"r", pct_text(pt_.rest_offset_pct(1))}, {"dz", std::to_string(std::max(pt_.rest_deadzone_pct(0), pt_.rest_deadzone_pct(1)))}});
                    break;
                case 2: detail = S.fmt(warn ? "padtest.hint.stick_range" : "padtest.sum.stick_circle", {{"a", std::to_string(pt_.sectors_reached(0))}, {"b", std::to_string(pt_.sectors_reached(1))}}); break;
                case 3: detail = S.fmt(warn ? "padtest.hint.trigger_range" : "padtest.sum.triggers", {{"a", std::to_string(pt_.trigger_max(0))}, {"b", std::to_string(pt_.trigger_max(1))}}); break;
                case 4: detail = S.fmt(warn ? "padtest.hint." + r.reason : "padtest.sum.touchpad", {{"n", std::to_string(pt_.cells_touched())}}); break;
                default: detail = S(warn ? "padtest.hint." + r.reason : "padtest.sum.motion"); break;
            }
            if (r.verdict == Vd::Skipped || r.verdict == Vd::Pending) detail = S("padtest.hint." + (r.reason.empty() ? std::string("not_tested") : r.reason));
            small().draw(c, M + 100, y + 10 + body().line_height() + 2, elide(small(), detail, W - 2 * M - 140), warn ? kWarn : kDim);
            y += rh + gap;
        }
        bool blow = false;
        if (const std::string bl = battery_line(blow); !bl.empty()) small().draw(c, M + 4, y + 2, bl, blow ? kWarn : kDim);
        draw_hints(c, {{PadGlyph::Cross, S("padtest.save")}, {PadGlyph::Square, S("padtest.repeat")}, {PadGlyph::Circle, S("padtest.discard")}});
        return;
    }

    // Kopf: Schrittanzeige, Punkte, Anweisung (die Zusammenfassung, Stufe kStageCount, ist oben schon abgezweigt; begrenzt, damit kPadStageKeys nie ueberlaeuft)
    const int si = std::clamp(pt_.stage_index(), 0, medic::PadTest::kStageCount - 1);
    small().draw(c, M + 4, 192, S.fmt("padtest.step", {{"i", std::to_string(si + 1)}, {"n", std::to_string(medic::PadTest::kStageCount)}, {"name", S(std::string("padtest.stage.") + kPadStageKeys[si])}}), kDim);
    for (int i = 0; i < medic::PadTest::kStageCount; ++i) {
        const int px = W - M - (medic::PadTest::kStageCount - i) * 52;
        const Color col = i == si ? kAccent : vcolor(pt_.result_of(i).verdict);
        c.fill_round_rect(px, 198, 42, 12, 6, col);
    }
    int y0 = 222;
    for (const auto& l : wrap_text(small(), S(std::string("padtest.i.") + kPadStageKeys[si]), W - 2 * M - 8, 2)) {
        small().draw(c, M + 4, y0, l, kText);
        y0 += small().line_height() + 2;
    }
    y0 += 18;
    const int area_bottom = 948;
    const medic::PadSample& cur = pt_.sample();
    const bool done = pt_.stage_done();

    switch (stage) {
        case St::Buttons: {
            const int cols = 4, gap = 18, cw = (W - 2 * M - (cols - 1) * gap) / cols;
            const int ch = std::min(126, (area_bottom - y0 - 44 - 3 * gap) / 4);
            for (int i = 0; i < medic::PadTest::kButtons; ++i) {
                const int x = M + (i % cols) * (cw + gap), y = y0 + (i / cols) * (ch + gap);
                const bool on = pt_.button_pressed(i);
                c.fill_round_rect(x, y, cw, ch, 16, on ? kOk : kPanel);
                body().draw(c, x + 28, y + (ch - body().line_height()) / 2, elide(body(), S(kPadButtonKeys[i]), cw - 110), on ? kBg : kText);
                draw_icon(c, on ? Icon::Ok : Icon::Circle, x + cw - 44, y + ch / 2, 36, on ? kBg : kLine, on ? kBg : kLine);
            }
            small().draw(c, M + 4, y0 + 4 * (ch + gap) - gap + 12, S.fmt("padtest.count_buttons", {{"n", std::to_string(pt_.buttons_pressed())}, {"m", std::to_string(medic::PadTest::kButtons)}}), kDim);
            break;
        }
        case St::StickRest:
        case St::StickCircle: {
            const bool rest = stage == St::StickRest;
            const int gap = 24, pw = (W - 2 * M - gap) / 2, ph = area_bottom - y0;
            for (int k = 0; k < 2; ++k) {
                const int px = M + k * (pw + gap);
                glass_panel(c, px, y0, pw, ph, 20);
                body().draw(c, px + 28, y0 + 14, S(k == 0 ? "padtest.left" : "padtest.right"), kText);
                const float R = static_cast<float>(std::min(150, (ph - 14 - body().line_height() - 3 * (small().line_height() + 4) - 90) / 2));
                const float cx = static_cast<float>(px + pw / 2), cy = static_cast<float>(y0 + 14 + body().line_height() + 24) + R + 24;
                const int sx = k == 0 ? cur.lx : cur.rx, sy = k == 0 ? cur.ly : cur.ry;
                const float dx = (static_cast<float>(sx) - 128.0f) / 127.0f, dy = (static_cast<float>(sy) - 128.0f) / 127.0f;
                int ty = static_cast<int>(cy + R) + 36;  // darunter: Text
                if (rest) {
                    // Vergroesserung: der aeussere Ring ist 25 % des Hubs, die Ringe darin 5 % (gruen) und 10 % (orange)
                    ring(c, cx, cy, R, 3, kLine);
                    ring(c, cx, cy, R * 0.4f, 3, kOk);
                    ring(c, cx, cy, R * 0.2f, 3, kWarn);
                    c.fill_rect(static_cast<int>(cx) - 1, static_cast<int>(cy - R), 2, static_cast<int>(2 * R), rgba(255, 255, 255, 25));
                    c.fill_rect(static_cast<int>(cx - R), static_cast<int>(cy) - 1, static_cast<int>(2 * R), 2, rgba(255, 255, 255, 25));
                    float ox = dx * 4.0f * R, oy = dy * 4.0f * R;  // 100 % Hub = 4 Radien
                    const float ol = std::sqrt(ox * ox + oy * oy);
                    if (ol > R) {
                        ox *= R / ol;
                        oy *= R / ol;
                    }
                    c.fill_disc(cx + ox, cy + oy, 11, kAccent);
                    if (pt_.rest_measured()) {
                        const double v = pt_.rest_offset_pct(k);
                        const std::string lab = medic::PadTest::drift_label(v);
                        const Color col = v < 5.0 ? kOk : (v < 10.0 ? kWarn : kCrit);
                        body().draw(c, px + 28, ty, S.fmt("padtest.rest_value", {{"pct", pct_text(v)}, {"label", S("padtest.drift." + lab)}}), col);
                        ty += body().line_height() + 4;
                        if (v >= 5.0) small().draw(c, px + 28, ty, S.fmt("padtest.deadzone", {{"pct", std::to_string(pt_.rest_deadzone_pct(k))}}), kDim);
                    } else {
                        const double prog = pt_.measure_progress();
                        small().draw(c, px + 28, ty, S(prog > 0 ? "padtest.measuring" : "padtest.release"), kDim);
                        c.fill_round_rect(px + 28, ty + small().line_height() + 10, pw - 56, 14, 7, kPanel);
                        c.fill_round_rect(px + 28, ty + small().line_height() + 10, static_cast<int>((pw - 56) * prog), 14, 7, kAccent);
                        if (pt_.rest_restarts() > 0) small().draw(c, px + 28, ty + small().line_height() + 34, S.fmt("padtest.restarts", {{"n", std::to_string(pt_.rest_restarts())}}), kWarn);
                    }
                } else {
                    ring(c, cx, cy, R, 3, kLine);
                    for (int s = 0; s < medic::PadTest::kSectors; ++s) {
                        const float a = (static_cast<float>(s) + 0.5f) * 6.2831853f / medic::PadTest::kSectors;
                        const float r0 = R + 12, r1 = R + 34;
                        c.stroke_polyline({{cx + r0 * std::cos(a), cy + r0 * std::sin(a)}, {cx + r1 * std::cos(a), cy + r1 * std::sin(a)}}, 6, pt_.sector_reached(k, s) ? kOk : kLine);
                    }
                    c.fill_disc(cx + dx * R, cy + dy * R, 11, kAccent);
                    const int n = pt_.sectors_reached(k);
                    body().draw(c, px + 28, ty, S.fmt("padtest.sectors", {{"n", std::to_string(n)}, {"m", std::to_string(medic::PadTest::kSectors)}}), n >= 68 ? kOk : kText);
                    ty += body().line_height() + 4;
                    if (n > 0) small().draw(c, px + 28, ty, S.fmt("padtest.radius", {{"pct", std::to_string(static_cast<int>(std::lround(pt_.circle_avg_radius(k) * 100)))}}), kDim);
                }
            }
            break;
        }
        case St::Triggers: {
            const int bx = M + 150, bw = W - 2 * M - 150 - 330, bh = 50;
            for (int k = 0; k < 2; ++k) {
                const int y = y0 + 30 + k * 170;
                const int v = k == 0 ? cur.l2 : cur.r2;
                glass_panel(c, M, y - 24, W - 2 * M, 124, 18);
                body().draw(c, M + 32, y + (bh - body().line_height()) / 2, k == 0 ? "L2" : "R2", kText);
                c.fill_round_rect(bx, y, bw, bh, 12, kPanel);
                c.fill_round_rect(bx, y, std::max(0, bw * v / 255), bh, 12, kAccent);
                const int mx = bx + bw * pt_.trigger_max(k) / 255;
                c.fill_rect(mx - 2, y - 8, 4, bh + 16, kWarn);
                text_right(c, body(), W - M - 32, y + (bh - body().line_height()) / 2, std::to_string(v), kText);
                small().draw(c, bx, y + bh + 10, S.fmt("padtest.trigger_max", {{"v", std::to_string(pt_.trigger_max(k))}}) + (pt_.trigger_released(k) ? "  ·  " + S("padtest.released") : std::string()),
                             pt_.trigger_released(k) ? kOk : kDim);
            }
            if (!cur.extra) small().draw(c, M + 4, y0 + 380, S("padtest.hint.not_supported"), kWarn);
            break;
        }
        case St::Touchpad: {
            const int pw = std::min(1000, W - 2 * M - 360), phh = pw * 9 / 16, cw = pw / medic::PadTest::kCols, chh = phh / medic::PadTest::kRows;
            for (int r = 0; r < medic::PadTest::kRows; ++r)
                for (int cc = 0; cc < medic::PadTest::kCols; ++cc) {
                    const bool on = pt_.cell_touched(cc, r);
                    c.fill_round_rect(M + cc * cw + 3, y0 + r * chh + 3, cw - 6, chh - 6, 10, on ? kOk : kPanel);
                }
            for (int i = 0; i < std::min(2, cur.touch_count); ++i) c.fill_disc(static_cast<float>(M + cur.finger[i].x * pw / 1920), static_cast<float>(y0 + cur.finger[i].y * phh / 1080), 18, i == 0 ? kAccent : kWarn);
            const int tx = M + pw + 40;
            body().draw(c, tx, y0 + 10, S.fmt("padtest.cells", {{"n", std::to_string(pt_.cells_touched())}, {"m", std::to_string(medic::PadTest::kCols * medic::PadTest::kRows)}}), pt_.cells_touched() == 18 ? kOk : kText);
            draw_icon(c, pt_.saw_two_fingers() ? Icon::Ok : Icon::Circle, tx + 18, y0 + 10 + body().line_height() + 38, 32, pt_.saw_two_fingers() ? kOk : kLine, pt_.saw_two_fingers() ? kOk : kLine);
            small().draw(c, tx + 50, y0 + 10 + body().line_height() + 24, S("padtest.two_fingers"), pt_.saw_two_fingers() ? kOk : kDim);
            if (!cur.extra) small().draw(c, tx, y0 + 200, S("padtest.hint.not_supported"), kWarn);
            break;
        }
        case St::Motion: {
            const auto phase = pt_.motion_phase();
            small().draw(c, M + 4, y0, S(phase == medic::PadTest::MotionPhase::Settle ? "padtest.motion.settle" : (phase == medic::PadTest::MotionPhase::Rest ? "padtest.motion.rest" : "padtest.motion.move")),
                         phase == medic::PadTest::MotionPhase::Move ? kOk : kText);
            const int by = y0 + small().line_height() + 8;
            c.fill_round_rect(M + 4, by, W - 2 * M - 8, 14, 7, kPanel);
            c.fill_round_rect(M + 4, by, static_cast<int>((W - 2 * M - 8) * pt_.measure_progress()), 14, 7, phase == medic::PadTest::MotionPhase::Move ? kOk : kAccent);
            const int gap = 24, pw = (W - 2 * M - gap) / 2, py = by + 36, ph = area_bottom - py;
            const int ag = pt_.accel_group();  // 1 = erste Gruppe ist die Beschleunigung, 2 = zweite, 0 = unbekannt
            for (int k = 0; k < 2; ++k) {
                const int px = M + k * (pw + gap);
                glass_panel(c, px, py, pw, ph, 20);
                const bool is_accel = ag != 0 && (k + 1) == ag;
                const std::string name = ag == 0 ? S(k == 0 ? "padtest.sensor1" : "padtest.sensor2") : S(is_accel ? "padtest.motion_accel" : "padtest.motion_gyro");
                body().draw(c, px + 28, py + 14, name, kText);
                const float* v = k == 0 ? cur.va : cur.vb;
                static const char* const axis[3] = {"x", "y", "z"};
                for (int i = 0; i < 3; ++i) {
                    char buf[40];
                    std::snprintf(buf, sizeof buf, "%s  %+.2f", axis[i], static_cast<double>(v[i]));
                    small().draw(c, px + 28, py + 24 + body().line_height() + i * (small().line_height() + 6), buf, kDim);
                }
                const int yy = py + 24 + body().line_height() + 3 * (small().line_height() + 6) + 16;
                const double prog = ag == 0 ? 0.0 : (is_accel ? pt_.motion_accel_progress() : pt_.motion_gyro_progress());
                const bool moved = ag != 0 && (is_accel ? pt_.motion_accel_moved() : pt_.motion_gyro_moved());
                c.fill_round_rect(px + 28, yy, pw - 56, 20, 10, kPanel);
                c.fill_round_rect(px + 28, yy, static_cast<int>((pw - 56) * prog), 20, 10, moved ? kOk : kAccent);
                if (moved) small().draw(c, px + 28, yy + 30, S("padtest.detected"), kOk);
            }
            if (!cur.extra) small().draw(c, M + 4, area_bottom - small().line_height(), S("padtest.hint.not_supported"), kWarn);
            break;
        }
        case St::Summary: break;
    }
    if (done) small().draw(c, M + 4, area_bottom + 2, S("padtest.stage_done"), kOk);
    if (stage == St::Buttons) {
        std::vector<std::pair<PadGlyph, std::string>> hints;
        if (done) hints.emplace_back(PadGlyph::Cross, S("padtest.next"));
        hints.emplace_back(PadGlyph::Circle, S("padtest.circle2"));
        draw_hints(c, hints);
    } else {
        draw_hints(c, {{PadGlyph::Cross, S("padtest.next")}, {PadGlyph::Triangle, S("padtest.skip")}, {PadGlyph::Circle, S("padtest.exit")}});
    }
}

}  // namespace medic::ui
