// SPDX-License-Identifier: GPL-3.0-or-later
// Oberflaeche: Rahmen und Hinweisleiste, Start, Reparaturen, Mehr, Laufanzeige, Befundliste, Bericht.
#include "app_internal.hpp"

namespace medic::ui {

using namespace app_detail;

void App::draw_chrome(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    if (screen_ != Screen::Start) {  // das Startbild zeigt Emblem und Name gross in der Mitte
        draw_icon_badge(c, Icon::Medic, M, 24, 66, kTintBlue);
        title().draw(c, M + 90, 28, S("app.title"), kText);
        small().draw(c, M + 90 + title().width(S("app.title")) + 18, 50, std::string("v") + medic::kMedicVersion, kDim);  // Versionsangabe der App neben dem Titel
    }
    std::string sys = has_result_ && !result_.fw.empty() ? S.fmt("header.system", {{"fw", result_.fw}, {"model", result_.model}})
                                                          : (has_result_ ? S("header.unknown") : std::string());
    if (result_.model.empty()) {  // ohne Modell bliebe "Firmware 12.00 · " mit haengendem Trenner stehen
        while (!sys.empty() && sys.back() == ' ') sys.pop_back();
        if (sys.size() >= 2 && sys.compare(sys.size() - 2, 2, "\xC2\xB7") == 0) sys.erase(sys.size() - 2);
        while (!sys.empty() && sys.back() == ' ') sys.pop_back();
    }
    int right = W - M;
    if (!sys.empty()) {
        const int w = small().width(sys);
        c.fill_round_rect(W - M - w - 64, 36, w + 64, 44, 22, rgba(255, 255, 255, 14));
        draw_icon(c, Icon::Gamepad, W - M - w - 64 + 28, 58, 26, kDim, kDim);
        small().draw(c, W - M - w - 18, 44, sys, kDim);
        right = W - M - w - 64 - 16;
    }
    if (viewing_old_) {  // ein gespeicherter Check-up: gut sichtbar, damit man ihn nie fuer den aktuellen haelt
        const std::string t = S.fmt("checks.old_banner", {{"ts", pretty_ts(view_ts_, lang_)}});
        const int w = small().width(t) + 64;
        c.fill_round_rect(right - w, 36, w, 44, 22, rgba(255, 179, 71, 40));
        draw_icon(c, Icon::History, right - w + 28, 58, 26, kWarn, kWarn);
        small().draw(c, right - w + 50, 44, t, kWarn);
    }
    if (!viewing_old_ && has_result_ && result_.ts.size() >= 15 && result_.ts[8] == 'T') {  // wann der angezeigte Check-up lief und der wievielte es ist
        const std::string shifted = medic::shift_timestamp(result_.ts, g_utc_offset_min);
        std::string t = S.fmt("header.checked", {{"time", shifted.substr(9, 2) + ":" + shifted.substr(11, 2) + ":" + shifted.substr(13, 2)}, {"n", std::to_string(check_runs_)}});
        if (g_utc_offset_min != 0)  // der Text nennt "UTC" fest: durch die gewaehlte Zeitzone ersetzen
            for (std::size_t p = t.find("UTC"); p != std::string::npos; p = t.find("UTC", p + utc_label().size())) t.replace(p, 3, utc_label());
        const int w = small().width(t) + 64;
        c.fill_round_rect(right - w, 36, w, 44, 22, rgba(255, 255, 255, 14));
        draw_icon(c, Icon::Stethoscope, right - w + 28, 58, 26, kDim, kDim);
        small().draw(c, right - w + 50, 44, t, kDim);
    }
    if (screen_ != Screen::Start) {
        c.fill_rect(M, 112, W - 2 * M, 2, kLine);
        c.fill_rect(M, 112, 160, 2, kAccent);
    }
}

void App::draw_hints(Canvas& c, const std::vector<std::pair<PadGlyph, std::string>>& hints) const {
    int x = M;
    const int y = H - 92;
    c.fill_round_rect(40, H - 108, W - 80, 80, 22, rgba(255, 255, 255, 12));
    // Lange Beschriftungen (Franzoesisch, Italienisch): Abstand verkleinern, damit nichts rechts abgeschnitten wird; reicht das nicht, kleinere Schrift
    const int avail = W - 2 * M;
    int sum = 0;
    for (const auto& h : hints) sum += 54 + body().width(h.second);
    const int n = static_cast<int>(hints.size());
    const bool tiny = n > 1 && sum + 24 * (n - 1) > avail;
    if (tiny) {
        sum = 0;
        for (const auto& h : hints) sum += 54 + small().width(h.second);
    }
    const int gap = n > 1 ? std::clamp((avail - sum) / (n - 1), 20, 56) : 56;
    const Font& f = tiny ? small() : body();
    for (const auto& [g, label] : hints) {
        Color col = kText;
        switch (g) {
            case PadGlyph::Cross: col = rgb(110, 168, 254); break;
            case PadGlyph::Circle: col = rgb(255, 107, 107); break;
            case PadGlyph::Square: col = rgb(229, 139, 200); break;
            case PadGlyph::Triangle: col = rgb(94, 212, 160); break;
            default: col = rgb(200, 208, 218); break;
        }
        c.draw_pad_glyph(g, x + 22, y + 22, 44, col);
        f.draw(c, x + 54, y + (44 - f.line_height()) / 2, label, kText);
        x += 54 + f.width(label) + gap;
    }
}


void App::draw_start(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    const int cx = W / 2;

    // Kopf: Emblem, Name mit farbigem "Medic", Leitsatz und Version
    draw_emblem(c, cx, 232, 96);
    {
        const std::string a = "PS5 ", b = "Medic";
        const int tw = title().width(a) + title().width(b), tx = cx - tw / 2, ty = 346;
        title().draw(c, tx, ty, a, rgb(255, 255, 255));
        title().draw(c, tx + title().width(a), ty, b, rgb(64, 176, 255));
        const std::string sub = S("start.tagline") + "   v" + medic::kMedicVersion;
        small().draw(c, cx - small().width(sub) / 2, ty + title().line_height() + 2, sub, kDim);
    }

    // Statusfeld: sagt in einem Satz, wie es um die Konsole steht, und bietet den naechsten Schritt an ("Was jetzt?"). Die Ueberschrift folgt dem schlimmsten Befund.
    const bool large = Font::large();  // grosse Schrift: Statusfeld und Kacheln etwas hoeher, Knopf breiter
    const int hw = 1340, hx = cx - hw / 2, hy = 470, hh = large ? 252 : 220;
    {
        const bool sel0 = start_sel_ == 0;
        int crit = 0, warn = 0, info = 0, fixable = 0;
        for (const auto& f : result_.findings) {
            if (f.severity == medic::Severity::Critical) ++crit;
            else if (f.severity == medic::Severity::Warning) ++warn;
            else ++info;
            if (!f.fix.empty() && !is_hint_fix(f.fix)) ++fixable;
        }
        const int untested = has_result_ ? static_cast<int>(std::count_if(result_.coverage.begin(), result_.coverage.end(), [](const medic::CoverageResult& r) { return !r.tested; })) : 0;
        Icon icon = Icon::Stethoscope;
        Color tint = kTintBlue, subcol = kDim;
        std::string head, sub, sub2, button;
        Color sub2col = kDim;
        if (!has_result_) {
            head = S("start.h_none");
            sub = S("start.check_sub");
            button = S("start.check");
        } else if (result_.findings.empty() && !hidden_.empty()) {  // nichts Sichtbares, aber ausgeblendete Befunde: nie "Alles in Ordnung" in Gruen
            icon = Icon::Info;
            tint = kTintBlue;
            head = S("start.h_hidden_only");
            sub = S.fmt("start.last_hidden_only", {{"n", std::to_string(hidden_.size())}});
            button = S("start.view");
        } else if (result_.findings.empty()) {
            const bool partial = result_.incomplete || untested > 0;  // nicht alles gelesen: nie "in Ordnung" in Gruen
            icon = partial ? Icon::Info : Icon::Ok;
            tint = partial ? kTintBlue : kTintGreen;
            head = S(result_.incomplete ? "start.h_incomplete" : untested ? "start.h_clean_partial" : "start.h_ok");
            sub = S(result_.incomplete ? "start.last_incomplete" : untested ? "start.last_clean_partial" : "start.last_clean");
            button = S("start.rerun");
        } else {
            const medic::Severity worst = crit ? medic::Severity::Critical : warn ? medic::Severity::Warning : medic::Severity::Info;
            icon = sev_icon(worst);
            tint = sev_color(worst);
            head = S(crit ? "start.h_crit" : warn ? "start.h_warn" : "start.h_info");
            sub = S.fmt("start.last_summary", {{"n", std::to_string(result_.findings.size())}, {"crit", std::to_string(crit)}, {"warn", std::to_string(warn)}, {"info", std::to_string(info)}});
            if (fixable > 0) {
                sub2 = S.fmt("start.fixable", {{"n", std::to_string(fixable)}});
                sub2col = kOk;
            }
            button = S("start.view");
        }
        if (has_result_ && untested > 0 && sub2.empty() && !(result_.incomplete && result_.findings.empty())) sub2 = S.fmt("start.not_tested", {{"n", std::to_string(untested)}});
        if (!has_result_ && reset_notice_) {
            sub2 = S("start.reset_done");
            sub2col = kOk;
        }
        if (has_result_ && !result_.history_saved) {  // der seltene Fehlerfall hat Vorrang vor allen anderen Zeilen
            sub2 = S("start.history_failed");
            sub2col = kWarn;
        }

        card(c, hx, hy, hw, hh, sel0);
        c.glow(hx + 100, hy + hh / 2, 90, tint, sel0 ? 90 : 55);
        draw_icon_badge(c, icon, hx + 40, hy + (hh - 120) / 2, 120, tint);
        const int tx = hx + 200, bw = large ? 470 : 400, bh = 88, bx = hx + hw - 40 - bw, by = hy + (hh - bh) / 2, tw = bx - 30 - tx;
        title().draw(c, tx, hy + 32, elide(title(), head, tw), icon == Icon::Ok ? kOk : kText);
        int ty = hy + 32 + title().line_height() + 6;
        for (const auto& l : wrap_text(body(), sub, tw, sub2.empty() ? 3 : 2)) {
            body().draw(c, tx, ty, l, subcol);
            ty += body().line_height() + 2;
        }
        if (!sub2.empty()) {
            const int room = std::clamp((hy + hh - 20 - (ty + 4)) / (small().line_height() + 2), 1, 3);
            int sy = ty + 4;
            for (const auto& l : wrap_text(small(), sub2, tw, room)) {
                small().draw(c, tx, sy, l, sub2col);
                sy += small().line_height() + 2;
            }
        }

        // Hauptknopf: der naechste Schritt, mit dem Tastensymbol, das ihn ausloest
        if (sel0) c.glow(bx + bw / 2, by + bh / 2, 260, rgb(60, 140, 255), 60);
        c.fill_round_rect_vgradient(bx, by, bw, bh, 24, sel0 ? rgb(88, 170, 255) : rgb(50, 96, 168), sel0 ? rgb(38, 92, 210) : rgb(26, 54, 108));
        if (sel0) c.stroke_round_rect(bx, by, bw, bh, 24, 3, rgb(210, 232, 255));
        c.draw_pad_glyph(PadGlyph::Cross, bx + 46, by + bh / 2, 44, rgb(255, 255, 255));
        const int lw2 = bw - 90 - 20;
        const std::string label = elide(body(), button, lw2);
        body().draw(c, bx + 90 + (lw2 - body().width(label)) / 2, by + (bh - body().line_height()) / 2, label, rgb(255, 255, 255));
    }

    // Hinweis auf neue Regeln (Abruf beim Start, rule_latest.hpp): eine Zeile zwischen Statusfeld und Kacheln, dazu ein Punkt an "Mehr"
    {
        const int gap_top = hy + hh, gap_bottom = large ? 750 : 730, lh = small().line_height();
        if (rules_news_ && gap_bottom - gap_top >= lh + 6) small().draw(c, hx + 8, gap_top + (gap_bottom - gap_top - lh) / 2, elide(small(), S("start.rules_news"), hw - 16), kAccent);
    }

    // Vier Kacheln: Spiele, Verlauf, Controller-Test und "Mehr" (alles andere: Reparaturen, Selbsttest, Regeln, Backups, Fehlercodes, Einstellungen)
    const int gap = 22, cw = (hw - (kStartTiles - 1) * gap) / kStartTiles, ty0 = large ? 750 : 730, th = large ? 200 : 176, badge = 64, inset = 22;
    const char* keys[kStartTiles][2] = {{"start.games", "start.games_sub"}, {"start.history", "start.history_sub"}, {"start.pad", "start.pad_sub"}, {"start.more", "start.more_sub"}};
    const Icon icons[kStartTiles] = {Icon::Gamepad, Icon::History, Icon::Pad, Icon::Gear};
    const Color tints[kStartTiles] = {kTintPink, kTintViolet, kTintGreen, kTintSlate};
    for (int i = 0; i < kStartTiles; ++i) {
        const bool sel = start_sel_ == i + 1;
        const int x = hx + i * (cw + gap);
        card(c, x, ty0, cw, th, sel);
        c.glow(x + inset + badge / 2, ty0 + th / 2, 50, tints[i], sel ? 90 : 55);
        draw_icon_badge(c, icons[i], x + inset, ty0 + (th - badge) / 2, badge, tints[i]);
        const bool news = rules_news_ && i == kStartTiles - 1;  // "Mehr": dort liegt "Regeln aktualisieren"
        if (news) c.fill_disc(static_cast<float>(x + inset + badge - 4), static_cast<float>(ty0 + (th - badge) / 2 + 4), 11.f, kAccent);
        const int tx = x + inset + badge + 16, tw = cw - (tx - x) - 14;
        body().draw(c, tx, ty0 + 24, elide(body(), S(keys[i][0]), tw), kText);
        int ty = ty0 + 24 + body().line_height() + 4;
        for (const auto& l : wrap_text(small(), S(news ? "start.more_news" : keys[i][1]), tw, 3)) {
            small().draw(c, tx, ty, l, news ? kAccent : kDim);
            ty += small().line_height() + 2;
        }
    }

    std::vector<std::pair<PadGlyph, std::string>> hints = {{PadGlyph::UpDown, S("common.select")}, {PadGlyph::Cross, S("common.open")}};
    if (has_result_) {
        hints.emplace_back(PadGlyph::Square, S("start.recheck"));
        hints.emplace_back(PadGlyph::Triangle, S("start.reset"));
    }
    hints.emplace_back(PadGlyph::Circle, S("common.quit"));
    draw_hints(c, hints);
}

// Befunde, die Medic selbst reparieren kann (oder zu denen es eine Anleitung gibt): Indizes in result_.findings
std::vector<int> App::repair_indices() const {
    std::vector<int> v;
    if (viewing_old_) return v;
    for (std::size_t i = 0; i < result_.findings.size(); ++i)
        if (!result_.findings[i].fix.empty()) v.push_back(static_cast<int>(i));
    return v;
}

void App::open_repairs() {
    if (!has_result_) {  // erst pruefen: ohne Check-up gibt es nichts zu reparieren
        after_check_repairs_ = true;
        start_check();
        return;
    }
    rep_sel_ = rep_top_ = 0;
    screen_ = Screen::Repairs;
}

void App::open_maintenance() {
    maint_origin_ = false;
    maint_sel_ = 0;
    screen_ = Screen::Maintenance;
}

void App::draw_repairs(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    title_icon(c, Icon::Wrench, kTintGreen, S("repairs.title"));
    const std::vector<int> idx = repair_indices();
    const int n = static_cast<int>(idx.size());
    const int cw = W - 2 * M, ch = 112, gap = 12, top_y = 214;
    if (n == 0) {
        glass_panel(c, M, 260, cw, 300, 24);
        draw_icon_badge(c, Icon::Ok, M + 48, 300, 120, kTintSlate);
        title().draw(c, M + 204, 310, S("repairs.none"), kText);
        int ty = 396;
        for (const auto& l : wrap_text(body(), S("repairs.none_sub"), cw - 204 - 48, 4)) {
            body().draw(c, M + 204, ty, l, kDim);
            ty += body().line_height() + 6;
        }
    } else {
        text_right(c, small(), W - M, 148, S.fmt("repairs.count", {{"n", std::to_string(n)}}), kDim);
        const int last = std::min(n, rep_top_ + kRepVisible);
        int y = top_y;
        for (int k = rep_top_; k < last; ++k, y += ch + gap) {
            const auto& f = result_.findings[static_cast<std::size_t>(idx[static_cast<std::size_t>(k)])];
            const bool hint = is_hint_fix(f.fix), sel = k == rep_sel_;
            card(c, M, y, cw - 28, ch, sel);
            c.fill_round_rect(M, y + 14, 9, ch - 28, 4, sev_color(f.severity));
            draw_icon_badge(c, hint ? Icon::Lightbulb : Icon::Wrench, M + 28, y + (ch - 64) / 2, 64, hint ? kTintSlate : kTintGreen);
            const int tx = M + 112, tw = cw - 28 - 112 - 24;
            body().draw(c, tx, y + 16, elide(body(), finding_title(f), tw), kText);
            small().draw(c, tx, y + 16 + body().line_height() + 10, elide(small(), S(hint ? "findings.hintable" : "findings.fixable") + "  ·  " + fix_name(f.fix), tw), hint ? kDim : kOk);
        }
        if (n > kRepVisible) {
            const int track_h = kRepVisible * (ch + gap) - gap, thumb_h = std::max(40, track_h * kRepVisible / n);
            c.fill_round_rect(W - M - 10, top_y, 8, track_h, 4, kPanel);
            c.fill_round_rect(W - M - 10, top_y + (track_h - thumb_h) * rep_top_ / std::max(n - kRepVisible, 1), 8, thumb_h, 4, kDim);
        }
    }
    small().draw(c, M, 902, elide(small(), S("repairs.safe"), cw), kDim);
    std::vector<std::pair<PadGlyph, std::string>> hints;
    if (n > 0) {
        hints.emplace_back(PadGlyph::UpDown, S("common.select"));
        if (n > kRepVisible) hints.emplace_back(PadGlyph::Shoulders, S("common.page"));
        hints.emplace_back(PadGlyph::Cross, S("repairs.preview"));
    }
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

void App::draw_maintenance(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    title_icon(c, Icon::Gear, kTintSlate, S("maint.title"));
    struct Item {
        const char* name;
        const char* sub;
        Icon icon;
        Color tint;
    };
    const Item items[kMaintItems] = {{"start.repairs", "start.repairs_sub", Icon::Wrench, kTintGreen},
                                     {"maint.selftest", "maint.selftest_sub", Icon::Checklist, kTintTeal},
                                     {"maint.rules", "maint.rules_sub", Icon::Download, kTintBlue},
                                     {"maint.undo", "maint.undo_sub", Icon::Undo, kTintViolet},
                                     {"maint.report", "maint.report_sub", Icon::Report, kTintOrange},
                                     {"start.errors", "start.errors_sub", Icon::Book, kTintOrange},
                                     {"start.settings", "start.settings_sub", Icon::Gear, kTintSlate}};
    const int cw = W - 2 * M, ch = 92, gap = 10;
    for (int i = 0; i < kMaintItems; ++i) {
        const int y = 206 + i * (ch + gap);
        const bool sel = i == maint_sel_;
        card(c, M, y, cw, ch, sel);
        draw_icon_badge(c, items[i].icon, M + 28, y + (ch - 60) / 2, 60, items[i].tint);
        body().draw(c, M + 120, y + 12, S(items[i].name), kText);
        small().draw(c, M + 120, y + 12 + body().line_height() + 4, elide(small(), S(items[i].sub), cw - 120 - 40), kDim);
    }
    draw_hints(c, {{PadGlyph::UpDown, S("common.select")}, {PadGlyph::Cross, S("common.open")}, {PadGlyph::Circle, S("common.back")}});
}

void App::draw_running(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    glass_panel(c, M, 300, W - 2 * M, 330, 24);
    c.fill_round_rect(M + 48, 336, 150, 150, 44, rgba(76, 154, 255, 40));
    draw_icon(c, Icon::Stethoscope, M + 123, 411, 108, kText, kAccent);
    std::string dots(static_cast<std::size_t>(tick_ % 4), '.');
    title().draw(c, M + 240, 350, S("running.title") + dots, kText);
    {  // zwei Zeilen: in grosser Schrift brach der Satz sonst mitten im Wort ab
        int ry = 430;
        for (const auto& l : wrap_text(body(), S("running.sub"), W - 2 * M - 300, 2)) {
            body().draw(c, M + 240, ry, l, kDim);
            ry += body().line_height() + 2;
        }
    }
    // Herzschlaglinie als Fortschrittsanzeige: der helle Teil waechst von links nach rechts mit dem Check-up, vorn sitzt ein heller Punkt
    const int bw = W - 2 * M - 120;
    const auto pts = ecg_points(static_cast<float>(M + 60), static_cast<float>(bw), 560.0f, 46.0f, 420.0f, 0.0f);
    c.stroke_polyline(pts, 5, rgb(52, 70, 98));
    const double pr = std::clamp(check_progress_, 0.0, 1.0);
    const std::size_t upto = std::min(pts.size(), std::max<std::size_t>(2, static_cast<std::size_t>(static_cast<double>(pts.size()) * pr) + 1));
    c.stroke_polyline(std::vector<std::pair<float, float>>(pts.begin(), pts.begin() + static_cast<long>(upto)), 6, kAccent);
    const auto tip = pts[upto - 1];
    c.fill_round_rect(static_cast<int>(tip.first) - 11, static_cast<int>(tip.second) - 11, 22, 22, 11, kText);
    char pct[16];
    std::snprintf(pct, sizeof pct, "%d %%", static_cast<int>(pr * 100.0 + 0.5));
    text_right(c, small(), W - M - 40, 580, pct, kDim);
}

void App::draw_findings(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    const auto& fs = result_.findings;
    const int n = static_cast<int>(fs.size());
    if (n == 0) {
        glass_panel(c, M, 300, W - 2 * M, 320, 24);
        std::string untested_names;
        for (const auto& r : result_.coverage)
            if (!r.tested) untested_names += (untested_names.empty() ? "" : ", ") + pick_text(lang_, r.text_de, r.text_en, "coverage", r.id, "text");
        if (result_.incomplete) {  // keine Regeln oder ein Pruefbereich ausgefallen: nie "Alles in Ordnung" in Gruen
            title().draw(c, M + 60, 372, S("findings.empty_partial"), kText);
            int ty = 460;
            for (const auto& l : wrap_text(body(), S("start.last_incomplete"), W - 2 * M - 120, 4)) {
                body().draw(c, M + 60, ty, l, kWarn);
                ty += body().line_height() + 6;
            }
        } else if (untested_names.empty()) {
            title().draw(c, M + 60, 372, S("findings.empty"), kOk);
            body().draw(c, M + 60, 460, S("findings.empty_sub"), kDim, W - 2 * M - 120);
        } else {
            title().draw(c, M + 60, 372, S("findings.empty_partial"), kText);
            int ty = 460;  // umbrechen: einzeilig wurde der Satz abgeschnitten, bevor die Bereichsnamen kamen
            for (const auto& l : wrap_text(body(), S.fmt("findings.empty_partial_sub", {{"list", untested_names}}), W - 2 * M - 120, 5)) {
                body().draw(c, M + 60, ty, l, kDim);
                ty += body().line_height() + 6;
            }
        }
        if (!viewing_old_ && !hidden_.empty()) body().draw(c, M + 8, 650, S.fmt("findings.hidden_none", {{"n", std::to_string(hidden_.size())}}), kText);  // unter dem Feld: dessen Text kann bis zum unteren Rand reichen
        if (viewing_old_) draw_hints(c, {{PadGlyph::Circle, S("common.back")}});
        else {
            std::vector<std::pair<PadGlyph, std::string>> eh = {{PadGlyph::Cross, S("common.retest")}, {PadGlyph::Square, S("common.report")}};
            // Links oeffnet den Vergleich, Rechts die ausgeblendeten: gibt es beides, nennt der Hinweis beides (wie in der gefuellten Liste)
            if (!hidden_.empty()) eh.emplace_back(PadGlyph::LeftRight, S(!result_.resolved.empty() ? "common.compare_hidden" : "common.hidden_list"));
            eh.emplace_back(PadGlyph::Circle, S("common.back"));
            draw_hints(c, eh);
        }
        return;
    }

    // Kopfzeile: Anzahl und Chips je Schweregrad
    body().draw(c, M, 140, S.fmt("findings.summary", {{"n", std::to_string(n)}}), kText);
    int cx = M + body().width(S.fmt("findings.summary", {{"n", std::to_string(n)}})) + 36;
    for (auto sev : {medic::Severity::Critical, medic::Severity::Warning, medic::Severity::Info}) {
        int count = 0;
        for (auto& f : fs) count += f.severity == sev;
        if (!count) continue;
        const std::string label = S(sev_key(sev)) + " " + std::to_string(count);
        const int w = small().width(label) + 62;
        c.fill_round_rect(cx, 142, w, 34, 17, kPanel);
        draw_icon(c, sev_icon(sev), cx + 24, 159, 22, sev_color(sev), sev_color(sev));
        small().draw(c, cx + 44, 146, label, kText);
        cx += w + 14;
    }
    if (!viewing_old_ && !hidden_.empty()) {  // Hinweis auf ausgeblendete Befunde (Rechts oeffnet die Liste)
        const std::string label = S.fmt("findings.hidden_chip", {{"n", std::to_string(hidden_.size())}});
        const int w = small().width(label) + 34;
        c.fill_round_rect(cx, 142, w, 34, 17, kPanel);
        small().draw(c, cx + 17, 146, label, kDim);
    }
    const int last = std::min(n, top_ + kListVisible);
    if (n > kListVisible)
        text_right(c, small(), W - M, 148, S.fmt("findings.range", {{"from", std::to_string(top_ + 1)}, {"to", std::to_string(last)}, {"n", std::to_string(n)}}), kDim);

    // Links die kompakte Liste, rechts die Flaeche des gewaehlten Befunds (so ist der Text lesbar, ohne erst zu oeffnen)
    const int lw = 880, ch = 112, gap = 12, top_y = 200;
    int y = top_y;
    for (int i = top_; i < last; ++i, y += ch + gap) {
        const auto& f = fs[static_cast<std::size_t>(i)];
        const Color sc = sev_color(f.severity);
        const bool sel = i == sel_;
        if (sel) c.glow(M + lw / 2, y + ch / 2, lw / 2, kAccent, 40);
        card(c, M, y, lw, ch, sel);
        c.fill_round_rect(M, y + 14, 9, ch - 28, 4, sc);
        draw_icon_badge(c, sev_icon(f.severity), M + 28, y + (ch - 64) / 2, 64, sc);
        const int tx = M + 112, tw = lw - 112 - 24;
        body().draw(c, tx, y + 16, elide(body(), finding_title(f), tw), kText);
        // zweite Zeile: Reparatur moeglich (gruen), sonst der betroffene Titel oder die Regel-ID
        const std::string affects = affected_text(static_cast<std::size_t>(i));
        int ly = y + 16 + body().line_height() + 10;
        if (!f.fix.empty() && !viewing_old_) {
            const std::string label = S(is_hint_fix(f.fix) ? "findings.hintable" : "findings.fixable");
            draw_icon(c, is_hint_fix(f.fix) ? Icon::Lightbulb : Icon::Wrench, tx + 13, ly + small().line_height() / 2, 26, kOk, kOk);
            small().draw(c, tx + 34, ly, label, kOk);
            if (!affects.empty()) small().draw(c, tx + 34 + small().width(label) + 28, ly, elide(small(), affects, tw - 34 - small().width(label) - 28), kDim);
        } else {
            small().draw(c, tx, ly, elide(small(), affects.empty() ? f.rule_id : affects, tw), kDim);
        }
    }
    if (n > kListVisible) {  // Scrollleiste zwischen Liste und Flaeche
        const int track_h = kListVisible * (ch + gap) - gap;
        const int thumb_h = std::max(40, track_h * kListVisible / n);
        const int thumb_y = top_y + (track_h - thumb_h) * top_ / std::max(n - kListVisible, 1);
        c.fill_round_rect(M + lw + 8, top_y, 8, track_h, 4, kPanel);
        c.fill_round_rect(M + lw + 8, thumb_y, 8, thumb_h, 4, kDim);
    }

    // Flaeche rechts: Schweregrad, Titel, Erklaerung, Verlaesslichkeit und Dringlichkeit, Reparaturhinweis
    if (const auto* cur = current_finding()) {
        const int px = M + lw + 32, pw = W - M - px, py = top_y, ph = kListVisible * (ch + gap) - gap;
        glass_panel(c, px, py, pw, ph, 24);
        const Color sc = sev_color(cur->severity);
        const int ix = px + 32;
        int ty = py + 26;
        draw_icon(c, sev_icon(cur->severity), ix + 17, ty + 17, 34, sc, sc);
        const int bw = draw_badge(c, ix + 46, ty, S(sev_key(cur->severity)), sc);
        small().draw(c, ix + 46 + bw + 18, ty + 4, elide(small(), cur->rule_id, pw - 64 - 46 - bw - 18), kDim);
        ty += 52;
        for (const auto& l : wrap_text(body(), finding_title(*cur), pw - 64, 2)) {
            body().draw(c, ix, ty, l, kText);
            ty += body().line_height() + 4;
        }
        ty += 8;
        c.fill_rect(ix, ty, pw - 64, 2, kLine);
        ty += 16;
        const medic::Confidence conf = medic::effective_confidence(*cur);
        const std::string lvl_key = "confidence." + conf.level, basis_key = "basis." + conf.basis;
        const std::string conf_line = S.fmt("confidence.line", {{"level", S.has(lvl_key) ? S(lvl_key) : conf.level}, {"basis", S.has(basis_key) ? S(basis_key) : conf.basis}});
        const std::string urg = medic::urgency_of(*cur);
        const std::string urg_line = S.fmt("detail.urgency", {{"u", S("urgency." + urg)}});
        int cxp = ix;
        for (const auto& [txt, col] : {std::pair<std::string, Color>{conf_line, conf.level == "high" ? kOk : (conf.level == "low" ? kWarn : kText)}, std::pair<std::string, Color>{urg_line, urg == "high" ? kWarn : kText}}) {
            const int w = small().width(txt) + 28;
            if (cxp + w > px + pw - 32) break;
            c.fill_round_rect(cxp, ty, w, 34, 17, rgba(255, 255, 255, 14));
            small().draw(c, cxp + 14, ty + 4, txt, col);
            cxp += w + 12;
        }
        ty += 34 + 16;
        // Fuss der Flaeche: Reparaturhinweis und "mehr"; dazwischen die Erklaerung (so viele Zeilen, wie passen)
        const int foot_h = small().line_height() * 2 + 24;
        const int lh = small().line_height() + 8, avail = py + ph - 28 - foot_h - ty;
        const int max_lines = std::max(3, avail / lh);
        for (const auto& l : wrap_text(small(), finding_text(*cur), pw - 64, max_lines)) {
            small().draw(c, ix, ty, l, rgb(214, 222, 234));
            ty += lh;
        }
        if (!cur->evidence.empty() && ty + small().line_height() * 2 + 40 < py + ph - 28 - foot_h) {  // erster Beleg als Code-Feld, wenn Platz bleibt
            const int ey = py + ph - 28 - foot_h - small().line_height() - 36;
            c.fill_round_rect(ix, ey, pw - 64, small().line_height() + 24, 12, rgba(0, 0, 0, 70));
            small().draw(c, ix + 16, ey + 12, elide(small(), medic::localize_dates(cur->evidence.front(), medic::report_lang_from_code(lang_code(lang_))), pw - 64 - 32), rgb(150, 200, 255));
        }
        int fy = py + ph - 28 - foot_h + 8;
        if (!cur->fix.empty() && !viewing_old_) {
            draw_icon(c, is_hint_fix(cur->fix) ? Icon::Lightbulb : Icon::Wrench, ix + 14, fy + small().line_height() / 2, 28, kOk, kOk);
            small().draw(c, ix + 38, fy, S(is_hint_fix(cur->fix) ? "findings.panel_hint" : "findings.panel_fix"), kOk);
        } else {
            small().draw(c, ix, fy, S("findings.panel_none"), kDim);
        }
        small().draw(c, ix, fy + small().line_height() + 8, S("findings.more_hint"), kDim);
    }

    std::vector<std::pair<PadGlyph, std::string>> hints = {{PadGlyph::UpDown, S("common.select")}};
    if (n > kListVisible) hints.emplace_back(PadGlyph::Shoulders, S("common.page"));
    hints.emplace_back(PadGlyph::Cross, S("common.open"));
    if (const auto* f = current_finding(); f && !f->fix.empty() && !viewing_old_) hints.emplace_back(PadGlyph::Triangle, S(is_hint_fix(f->fix) ? "common.guide" : "common.repair"));
    if (!viewing_old_) hints.emplace_back(PadGlyph::Square, S("common.report"));
    if (const auto* f = current_finding(); f && !viewing_old_ && (f->once || medic::can_hide(f->severity))) hints.emplace_back(PadGlyph::Options, S(f->once ? "common.done_event" : "common.hide"));
    const bool can_compare = !viewing_old_ && (!result_.resolved.empty() || std::any_of(result_.findings.begin(), result_.findings.end(), [](const medic::Finding& f) { return !f.status.empty(); }));  // es gibt einen frueheren Check-up
    if (can_compare || (!viewing_old_ && !hidden_.empty()))
        hints.emplace_back(PadGlyph::LeftRight, S(can_compare ? (hidden_.empty() ? "common.compare" : "common.compare_hidden") : "common.hidden_list"));
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

void App::draw_report(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    title_icon(c, Icon::Report, kTintBlue, S("report.title"), 132);

    // Links: Status und Hinweise
    const int px0 = M, py0 = 230, pw = 880, pad = 36, tw = pw - 2 * pad;
    glass_panel(c, px0, py0, pw, 700, 20);
    int y = py0 + 30;
    auto paragraph = [&](const Font& f, const std::string& text, Color col, int max_lines) {
        const auto lines = wrap_text(f, text, tw, max_lines);
        for (const auto& l : lines) {
            f.draw(c, px0 + pad, y, l, col);
            y += f.line_height() + 4;
        }
        y += 22;
    };
    if (report_.saved) paragraph(body(), S.fmt("report.saved", {{"path", report_.path}}), kOk, 3);
    else paragraph(body(), S(std::string("report.err.") + (report_.error.empty() ? "write_failed" : report_.error)), kWarn, 5);
    paragraph(body(), S(report_issue_qr_ ? "report.issue_scan" : "report.scan"), kText, 4);
    if (report_.truncated) paragraph(small(), S("report.truncated"), kWarn, 3);
    paragraph(small(), S("report.anon"), kDim, 5);
    if (!reported_error_.empty()) paragraph(small(), S.fmt("report.error_code", {{"code", reported_error_}}), kOk, 2);
    if (support_done_) {
        if (support_.saved) paragraph(small(), S.fmt("report.support_saved", {{"path", support_.path}, {"key", support_.key_path}}), kOk, 6);
        else paragraph(small(), S(std::string("report.support_err.") + (support_.error.empty() ? "write_failed" : support_.error)), kWarn, 3);
    }

    // Rechts: QR-Code (Bericht oder Adresse der Issue-Vorlage)
    const int ax = 1036, ay = 150, aw = 788, ah = 800;
    const bool ok = report_issue_qr_ ? issue_qr_ok_ : qr_ok_;
    if (!ok) {
        glass_panel(c, ax, ay + 80, aw, 240, 20);
        body().draw(c, ax + pad, ay + 140, S("report.qr_failed"), kWarn, aw - 2 * pad);
    } else {
        draw_qr_code(c, report_issue_qr_ ? issue_qr_ : qr_, ax, ay, aw, ah);
    }
    std::vector<std::pair<PadGlyph, std::string>> hints;
    hints.emplace_back(PadGlyph::Square, S(report_issue_qr_ ? "common.report_qr" : "common.issue_qr"));
    if (!support_done_) hints.emplace_back(PadGlyph::Triangle, S("common.support"));
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

}  // namespace medic::ui
