// SPDX-License-Identifier: GPL-3.0-or-later
// Oberflaeche: Befund-Detail, Reparatur-Vorschau und -Ergebnis, Verlauf, Check-ups, Spiele, Ausgeblendet, Vergleich, Rueckgaengig.
#include "app_internal.hpp"

namespace medic::ui {

using namespace app_detail;

void App::draw_detail(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    const auto* f = current_finding();
    if (!f) return;
    const int cw = W - 2 * M;
    int y = 140;
    draw_icon(c, sev_icon(f->severity), M + 24, y + 17, 46, sev_color(f->severity), sev_color(f->severity));
    const int bw = draw_badge(c, M + 62, y, S(sev_key(f->severity)), sev_color(f->severity));
    const medic::Confidence conf = medic::effective_confidence(*f);
    // Verlaesslichkeit (hoch/mittel/niedrig) mit der Grundlage; Farbe: Gruen = hoch, Orange = niedrig (nie "in Ordnung" suggerieren)
    const std::string lvl_key = "confidence." + conf.level, basis_key = "basis." + conf.basis;
    const std::string conf_line = S.fmt("confidence.line", {{"level", S.has(lvl_key) ? S(lvl_key) : conf.level}, {"basis", S.has(basis_key) ? S(basis_key) : conf.basis}});
    // Der Titel behaelt so viel Platz, wie die rechtsbuendige Zeile wirklich braucht (bis ~570 px; ein fester Wert von 440 px liess lange Titel in sie hineinlaufen)
    body().draw(c, M + 62 + bw + 20, y, elide(body(), finding_title(*f), W - 2 * M - 62 - bw - 20 - std::max(440, small().width(conf_line) + 32)), kText);
    text_right(c, small(), W - M, y + 4, conf_line, conf.level == "high" ? kOk : (conf.level == "low" ? kWarn : kText));
    {
        // Dringlichkeit und Verlauf (neu / seit wann), eine kleine Zeile unter der Kopfzeile
        const std::string urg = medic::urgency_of(*f);
        std::string line = f->rule_id + "  ·  " + S.fmt("detail.urgency", {{"u", S("urgency." + urg)}});
        if (f->status == "new") line += "  ·  " + S("detail.history_new");
        else if (f->status == "recurring") {
            const std::string day = pretty_day(f->first_seen, lang_);
            line += "  ·  " + S.fmt("detail.history_recurring", {{"since", day}, {"n", std::to_string(f->seen_runs)}});
        }
        if (f->once) line += "  ·  " + S("detail.once");
        if (medic::is_pending(*f)) line += "  ·  " + S.fmt("detail.pending", {{"k", std::to_string(f->seen_runs < 1 ? 1 : f->seen_runs)}, {"n", std::to_string(f->confirm_runs)}});
        small().draw(c, M + 4, y + 44, elide(small(), line, W - 2 * M - 8), urg == "high" ? kWarn : kDim);
        y += 82;
    }

    const std::string conf_reason = pick_text(lang_, conf.reason_de, conf.reason_en, "rules", f->rule_id, "confidence_reason");
    const int link = linked_error_index();

    // Erklaerung. Lange Regeltexte (bis 13 Zeilen) wurden frueher nach 6 Zeilen mit "..." abgeschnitten: der Hinweis am Ende (z. B. "alte Spielstaende nicht
    // loeschen, per FTP sichern") blieb unlesbar. Jetzt bekommt der Text den Platz, der unter Evidenz, Quelle, Reparatur und Fehlercode bis zur Hinweisleiste
    // bleibt; reicht der auch in der normalen Schrift nicht, wird die kleine Schrift genommen.
    std::size_t kMaxEvidence = conf_reason.empty() ? 5 : 3;  // Zeilen der Evidenz; bei sehr langem Erklaerungstext nur 2 (der Schlusssatz ist wichtiger als die 3. bis 5. Zeile)
    {
        const std::string text = finding_text(*f);
        const int chrome = 22 + small().line_height() + 10 + 22;
        auto avail_for = [&](std::size_t kev) {
            const int ev_rows = f->evidence.empty() ? 1 : static_cast<int>(std::min(f->evidence.size(), kev)) + (f->evidence.size() > kev ? 1 : 0);
            const int below = (22 + small().line_height() + 10 + ev_rows * (small().line_height() + 6) + 18 + 16)  // Evidenz-Feld samt Abstand
                              + (conf_reason.empty() ? 0 : small().line_height() + 4 + 10)                            // mindestens eine Zeile Verlaesslichkeitsgrund
                              + (f->source.empty() ? 0 : small().line_height() + 14) + body().line_height() + (link >= 0 ? body().line_height() + 12 : 0);
            return std::max(0, (H - 92 - 20) - y - below - chrome - 16);
        };
        {
            const auto in_body = wrap_text(body(), text, cw - 72), in_small = wrap_text(small(), text, cw - 72);
            const int a = avail_for(kMaxEvidence);
            // "Bis sechs Zeilen passt immer" gilt nur in der normalen Schrift: in grosser lief sonst "Reparatur verfuegbar" in die Hinweisleiste
            const bool fits = (!Font::large() && in_body.size() <= 6) || static_cast<int>(in_body.size()) * (body().line_height() + 4) <= a ||
                              static_cast<int>(in_small.size()) * (small().line_height() + 6) <= a;
            if (!fits) kMaxEvidence = 2;
            if (!fits && avail_for(kMaxEvidence) < a + small().line_height() + 6) kMaxEvidence = 1;  // 2 Eintraege plus "... und n weitere" sparen bei 3 Eintraegen nichts
        }
        const int avail = avail_for(kMaxEvidence);
        const Font* font = &body();
        int lh = body().line_height() + 4;
        auto lines = wrap_text(*font, text, cw - 72);
        if (lines.size() > 6 && static_cast<int>(lines.size()) * lh > avail) {
            font = &small();
            lh = small().line_height() + 6;
            lines = wrap_text(*font, text, cw - 72);
        }
        const std::size_t max_l = std::max<std::size_t>(font == &body() ? 6 : 8, static_cast<std::size_t>(avail / lh));
        if (lines.size() > max_l) lines = wrap_text(*font, text, cw - 72, static_cast<int>(max_l));
        const int ph = 22 + small().line_height() + 10 + static_cast<int>(lines.size()) * lh + 22;
        glass_panel(c, M, y, cw, ph, 18);
        small().draw(c, M + 36, y + 20, S("detail.explanation"), kDim);
        if (const std::string affects = affected_text(static_cast<std::size_t>(sel_)); !affects.empty()) {
            const int lw = small().width(S("detail.explanation")) + 36 + 40;
            text_right(c, small(), M + cw - 36, y + 20, elide(small(), affects, cw - lw - 36), kText);
        }
        int ty = y + 20 + small().line_height() + 10;
        for (const auto& l : lines) {
            font->draw(c, M + 36, ty, l, kText);
            ty += lh;
        }
        y += ph + 16;
    }

    // Evidenz (mit Begruendung der Verlaesslichkeit bleibt weniger Platz: dann nur drei Zeilen)
    {
        const int lh = small().line_height() + 6;
        const int rows = f->evidence.empty() ? 1 : static_cast<int>(std::min(f->evidence.size(), kMaxEvidence)) + (f->evidence.size() > kMaxEvidence ? 1 : 0);
        const int ph = 22 + small().line_height() + 10 + rows * lh + 18;
        glass_panel(c, M, y, cw, ph, 18);
        small().draw(c, M + 36, y + 20, S("detail.evidence"), kDim);
        int ty = y + 20 + small().line_height() + 10;
        if (f->evidence.empty()) {
            small().draw(c, M + 36, ty, S("detail.evidence_none"), kDim);
        } else {
            for (std::size_t i = 0; i < std::min(f->evidence.size(), kMaxEvidence); ++i, ty += lh)
                small().draw(c, M + 36, ty, elide(small(), medic::localize_dates(annotate_titles(f->evidence[i]), medic::report_lang_from_code(lang_code(lang_))), cw - 72), kText);
            if (f->evidence.size() > kMaxEvidence)
                small().draw(c, M + 36, ty, S.fmt("detail.evidence_more", {{"n", std::to_string(f->evidence.size() - kMaxEvidence)}}), kDim);
        }
        y += ph + 16;
    }

    // Grund der Verlaesslichkeit (nur wenn die Regel einen nennt)
    if (!conf_reason.empty()) {
        // So viele Zeilen (hoechstens drei), wie bis zur Hinweisleiste uebrig bleiben, wenn Quelle, Reparatur und Fehlercode noch folgen.
        const int rest = (f->source.empty() ? 0 : small().line_height() + 14) + body().line_height() + (link >= 0 ? body().line_height() + 12 : 0);
        const int line_h = small().line_height() + 4;
        const int lines_fit = std::clamp((H - 92 - 20 - rest - y - 10) / line_h, 0, 3);
        if (lines_fit > 0) {
            for (const auto& l : wrap_text(small(), conf_reason, cw - 16, lines_fit)) {
                small().draw(c, M + 8, y, l, kDim);
                y += line_h;
            }
            y += 10;
        }
    }

    // Quelle und Reparatur
    if (!f->source.empty()) {
        small().draw(c, M + 8, y, elide(small(), S("detail.source") + ": " + f->source, cw - 16), kDim);
        y += small().line_height() + 14;
    }
    if (!f->fix.empty() && viewing_old_) body().draw(c, M + 8, y, S("detail.fix_old"), kDim, cw - 16);
    else if (!f->fix.empty()) body().draw(c, M + 8, y, S.fmt(is_hint_fix(f->fix) ? "detail.hint_available" : "detail.fix_available", {{"name", fix_name(f->fix)}}), kOk, cw - 16);
    else body().draw(c, M + 8, y, S("detail.fix_none"), kDim, cw - 16);
    if (link >= 0) {
        y += body().line_height() + 12;
        body().draw(c, M + 8, y, S.fmt("detail.error_code", {{"code", errors_.codes[static_cast<std::size_t>(link)].id}}), kAccent, cw - 16);
    }

    std::vector<std::pair<PadGlyph, std::string>> hints;
    if (result_.findings.size() > 1) hints.emplace_back(PadGlyph::Shoulders, S("common.browse"));
    if (!f->fix.empty() && !viewing_old_) hints.emplace_back(PadGlyph::Triangle, S(is_hint_fix(f->fix) ? "common.guide" : "common.repair"));
    if (link >= 0) hints.emplace_back(PadGlyph::Square, S("common.lookup"));
    if (!viewing_old_ && !detail_from_game_ && (f->once || medic::can_hide(f->severity))) hints.emplace_back(PadGlyph::Options, S(f->once ? "common.done_event" : "common.hide"));
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

void App::draw_fix_preview(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    const int cw = W - 2 * M;
    title_icon(c, Icon::Wrench, kTintOrange, S("fixprev.title"));
    small().draw(c, M + 4, 192, plan_.fix_id.empty() ? std::string() : fix_name(plan_.fix_id), kDim);

    int y = 232;
    // Unter den Aenderungen folgen bis zu zwei Warnungen und der Hinweis (je bis zu zwei Zeilen), darunter fest die Sicherungszeile bei H-150: Platz dafuer freihalten
    const std::string hint_text = lang_ == Lang::De ? plan_.hint_de : core_text(plan_.hint_en);
    const int note_lh = small().line_height() + 6;
    const int note_rows = static_cast<int>(std::min<std::size_t>(plan_.warnings.size(), 2)) + (hint_text.empty() ? 0 : static_cast<int>(wrap_text(small(), hint_text, cw - 16, 2).size()));
    const int y_limit = std::min(H - 210, H - 162 - note_rows * note_lh - 2 * (small().line_height() + 4));
    int shown = 0;
    if (plan_.empty()) {
        glass_panel(c, M, y, cw, 110, 18);
        body().draw(c, M + 36, y + 34, S("fixprev.nothing"), kText);
        y += 126;
    }
    std::size_t last_shown = static_cast<std::size_t>(prev_top_);
    for (std::size_t i = static_cast<std::size_t>(std::clamp(prev_top_, 0, std::max(static_cast<int>(plan_.changes.size()) - 1, 0))); i < plan_.changes.size(); ++i) {
        const auto& ch = plan_.changes[i];
        const auto& pv = previews_[i];
        const std::string note = lang_ == Lang::De ? ch.note_de : core_text(ch.note_en);
        const bool rename = ch.kind == medic::Change::Kind::Rename;
        const auto path_lines = wrap_text(small(), ch.path, cw - 72, 2);
        const auto to_lines = rename ? wrap_text(small(), ch.to, cw - 72, 2) : std::vector<std::string>();
        const auto note_lines = wrap_text(small(), note, cw - 72, 2);
        const int diff_rows = rename ? 0 : static_cast<int>(std::min<std::size_t>(pv.changed.size(), 6)) + (pv.changed.size() > 6 ? 1 : 0);
        const int lh = small().line_height() + 4;
        const int ph = 20 + 34 + 10 + static_cast<int>(path_lines.size() + to_lines.size() + note_lines.size() + diff_rows + 1) * lh + (rename ? lh : 0) + 18;
        if (y + ph > y_limit) {
            small().draw(c, M + 8, y, S.fmt("fixprev.changes_more", {{"n", std::to_string(plan_.changes.size() - i)}}), kDim);
            y += lh;
            break;
        }
        ++shown;
        last_shown = i + 1;
        glass_panel(c, M, y, cw, ph, 18);
        draw_badge(c, M + 30, y + 18, S(rename ? "fixprev.rename" : (ch.kind == medic::Change::Kind::Chmod ? "fixprev.chmod" : "fixprev.write")), kAccent);
        int ty = y + 18 + 34 + 10;
        for (auto& l : path_lines) {
            small().draw(c, M + 36, ty, l, kText);
            ty += lh;
        }
        if (rename) {
            small().draw(c, M + 36, ty, S("fixprev.to"), kDim);
            ty += lh;
            for (auto& l : to_lines) {
                small().draw(c, M + 36, ty, l, kOk);
                ty += lh;
            }
        }
        for (auto& l : note_lines) {
            small().draw(c, M + 36, ty, l, kDim);
            ty += lh;
        }
        for (std::size_t k = 0; k < std::min<std::size_t>(pv.changed.size(), 6); ++k, ty += lh) {
            const auto& d = pv.changed[k];
            small().draw(c, M + 36, ty, elide(small(), std::string(1, d.tag) + " " + d.text, cw - 72), d.tag == '+' ? kOk : kCrit);
        }
        if (pv.changed.size() > 6) {
            small().draw(c, M + 36, ty, S.fmt("fixprev.diff_more", {{"n", std::to_string(pv.changed.size() - 6)}}), kDim);
            ty += lh;
        }
        small().draw(c, M + 36, ty, elide(small(), backup_line(S, pv.backup), cw - 72), pv.backup.kind == medic::BackupInfo::Kind::Copy ? kAccent : kDim);
        y += ph + 14;
    }
    prev_page_ = std::max(shown, 1);  // so viele Aenderungen zeigte diese Seite: L1/R1 springen genau so weit
    if (plan_.changes.size() > 1 && (prev_top_ > 0 || last_shown < plan_.changes.size()))
        text_right(c, small(), W - M, 192,
                   S.fmt("fixprev.range", {{"from", std::to_string(prev_top_ + 1)}, {"to", std::to_string(last_shown)}, {"n", std::to_string(plan_.changes.size())}}), kText);

    for (std::size_t i = 0; i < std::min<std::size_t>(plan_.warnings.size(), 2); ++i) {
        small().draw(c, M + 8, y, elide(small(), S("fixprev.warnings") + ": " + core_message(plan_.warnings[i]), cw - 16), kWarn);
        y += small().line_height() + 6;
    }
    const std::string& hint = hint_text;
    if (!hint.empty())
        for (auto& l : wrap_text(small(), hint, cw - 16, 2)) {
            small().draw(c, M + 8, y, l, kText);
            y += small().line_height() + 6;
        }

    if (!plan_.empty()) {
        std::vector<medic::BackupInfo> infos;
        for (const auto& pv : previews_) infos.push_back(pv.backup);
        const medic::BackupSummary bs = medic::backup_summary(infos);
        const std::string where = bs.copies > 0 ? S.fmt("fixprev.bk_where", {{"dir", std::string(medic::kBackupRoot) + "/<" + std::string(lang_ == Lang::De ? "Zeit" : lang_ == Lang::En ? "time" : lang_ == Lang::Fr ? "heure" : lang_ == Lang::It ? "ora" : "hora") + ">/"}, {"n", std::to_string(bs.copies)}, {"size", format_bytes(bs.bytes)}})
                                                : S("fixprev.bk_none");
        small().draw(c, M + 8, H - 150 - (small().line_height() + 4), elide(small(), where, cw - 16), kText);
        small().draw(c, M + 8, H - 150, elide(small(), S("fixprev.backup"), cw - 16), kDim);
    }
    std::vector<std::pair<PadGlyph, std::string>> hints;
    if (!plan_.empty()) hints.emplace_back(PadGlyph::Cross, S("common.confirm"));
    hints.emplace_back(PadGlyph::Circle, S("common.cancel"));
    draw_hints(c, hints);
}

void App::draw_fix_done(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    const bool fix = done_kind_ == DoneKind::Fix;
    const char* head = done_ok_ ? (fix ? "fixdone.ok" : "undo.ok") : (fix ? "fixdone.fail" : "undo.fail");
    std::string sub;
    if (done_ok_) sub = fix ? S.fmt("fixdone.ok_sub", {{"txn", done_text_}}) : S.fmt("undo.ok_sub", {{"txn", done_text_}});
    else sub = S.fmt("fixdone.fail_sub", {{"error", done_text_}});

    // Zeilen vorab umbrechen, damit die Karte so hoch wird, wie der Text braucht (Pruefergebnis und Neustart-Hinweis kommen darunter)
    const int tw = W - 2 * M - 120;
    const auto sub_lines = wrap_text(body(), sub, tw, 5);
    std::vector<std::string> ver_lines;
    const bool pending = verify_ == Verify::Pending, fixed = verify_ == Verify::Fixed;
    if (fix && done_ok_ && verify_ != Verify::None) {  // Ergebnis der erneuten Pruefung
        const std::string text = pending ? S("fixdone.verifying") : S.fmt(fixed ? "fixdone.verified_fixed" : "fixdone.verified_persists", {{"rule", verify_rule_}});
        ver_lines = wrap_text(body(), text, tw, 4);
    }
    std::vector<std::string> hint_lines;
    if (done_ok_) hint_lines = wrap_text(small(), S("fixdone.restart_hint"), tw, 3);  // eine Aenderung an Einstellungen oder Ordnern gilt meist erst nach dem naechsten Laden (SM+ und Payload Manager lesen sie nur beim Start)
    const int bl = body().line_height() + 6, sl = small().line_height() + 4;
    int y_end = 410 + static_cast<int>(sub_lines.size()) * bl;
    if (!ver_lines.empty()) y_end += 14 + static_cast<int>(ver_lines.size()) * bl;
    const int hint_y = std::max(y_end + 12, 570);
    const int ph = hint_lines.empty() ? 400 : std::max(400, hint_y + static_cast<int>(hint_lines.size()) * sl + 30 - 260);

    glass_panel(c, M, 260, W - 2 * M, ph, 24);
    {  // Ergebnis als Sechseck-Karte: Schein und Rand in der Farbe des Ergebnisses (gruen: geklappt, rot: Fehler)
        const Color rc = done_ok_ ? kOk : kCrit;
        c.stroke_round_rect(M, 260, W - 2 * M, ph, 24, 2, rgba((rc >> 16) & 255, (rc >> 8) & 255, rc & 255, 110));
        c.glow(M + 112, 342, 150, rc, 60);
        fill_hex(c, M + 112, 342, 68, rc);
        fill_hex(c, M + 112, 342, 60, rgb(14, 20, 30));
        draw_icon(c, done_ok_ ? Icon::Ok : Icon::Critical, M + 112, 342, 64, rc, rc);
    }
    title().draw(c, M + 196, 320, S(head), done_ok_ ? kOk : kCrit);
    int y = 410;
    for (auto& l : sub_lines) {
        body().draw(c, M + 60, y, l, kText);
        y += bl;
    }
    if (!ver_lines.empty()) {
        y += 14;
        for (auto& l : ver_lines) {
            body().draw(c, M + 60, y, l, pending ? kDim : (fixed ? kOk : kWarn));
            y += bl;
        }
    }
    int hy = hint_y;
    for (auto& l : hint_lines) {
        small().draw(c, M + 60, hy, l, kDim);
        hy += sl;
    }
    std::vector<std::pair<PadGlyph, std::string>> hints;
    if (fix) {
        hints.emplace_back(PadGlyph::Cross, S(verify_ == Verify::Fixed || verify_ == Verify::Persists ? "common.to_list" : "common.retest"));
        hints.emplace_back(PadGlyph::Circle, S(maint_origin_ ? "common.back" : "common.home"));  // aus "Mehr > Reparaturen" fuehrt Kreis dorthin zurueck
    } else {
        hints.emplace_back(PadGlyph::Cross, S("common.back"));
    }
    draw_hints(c, hints);
}

void App::draw_history(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    title_icon(c, Icon::History, kTintViolet, S("history.title"));
    const int n = static_cast<int>(hist_.size());
    if (n == 0) {
        glass_panel(c, M, 260, W - 2 * M, 160, 20);
        body().draw(c, M + 40, 320, S("history.empty"), kDim);
        draw_hints(c, {{PadGlyph::Circle, S("common.back")}});
        return;
    }
    const int cw = W - 2 * M, ch = 96, gap = 12;
    const int last = std::min(n, hist_top_ + kHistVisible);
    int y = 220;
    for (int i = hist_top_; i < last; ++i, y += ch + gap) {
        const auto& t = hist_[static_cast<std::size_t>(i)];
        card(c, M, y, cw, ch, i == hist_sel_);
        const Color sc = t.state == "applied" ? kOk : (t.state == "undone" ? kDim : kWarn);
        draw_icon_badge(c, t.state == "applied" ? Icon::Ok : (t.state == "undone" ? Icon::Undo : Icon::Warning), M + 24, y + 18, 60, sc);
        // Was wurde gemacht (gross), wegen welches Problems und wann (klein); rechts der Zustand als Marke und die Zahl der Schritte
        const int rightw = 300;
        body().draw(c, M + 108, y + 12, elide(body(), fix_name(t.fix), cw - 108 - rightw - 32), kText);
        small().draw(c, M + 108, y + 56, elide(small(), rule_title(t.rule, "") + "  ·  " + pretty_ts(t.ts.empty() ? t.txn : t.ts, lang_), cw - 108 - rightw - 32), kDim);
        const std::string skey = "history.state." + t.state;
        const std::string st = S.has(skey) ? S(skey) : t.state;
        const int bw = small().width(st) + 24;
        draw_badge(c, M + cw - 32 - bw, y + 14, st, sc);
        text_right(c, small(), M + cw - 32, y + 56, t.ops == 1 ? S("history.ops_one") : S.fmt("history.ops", {{"n", std::to_string(t.ops)}}), kDim);
    }
    const bool can_undo = hist_sel_ >= 0 && hist_sel_ < n && undoable(hist_[static_cast<std::size_t>(hist_sel_)].state);
    std::vector<std::pair<PadGlyph, std::string>> hints = {{PadGlyph::UpDown, S("common.select")}};
    if (n > kHistVisible) hints.emplace_back(PadGlyph::Shoulders, S("common.page"));
    if (can_undo) hints.emplace_back(PadGlyph::Cross, S("common.undo"));
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

void App::draw_checklist(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    title_icon(c, Icon::History, kTintViolet, S("checks.title"));
    const int n = static_cast<int>(chk_.size());
    if (n == 0) {
        glass_panel(c, M, 260, W - 2 * M, 180, 20);
        int ey = 320;
        for (const auto& l : wrap_text(body(), S("checks.empty"), W - 2 * M - 80, 2)) {
            body().draw(c, M + 40, ey, l, kDim);
            ey += body().line_height() + 2;
        }
        draw_hints(c, {{PadGlyph::Square, S("checks.repairs")}, {PadGlyph::Circle, S("common.back")}});
        return;
    }
    small().draw(c, M + 4, 196, elide(small(), S("checks.sub"), W - 2 * M - 8), kDim);
    const int rows = chk_row_count(n, chk_expanded_);
    const int cw = W - 2 * M, gap = 8, y0 = 236, ybottom = 944;
    // Marke mit Symbol und Zahl (z. B. Warnsymbol 2), rechtsbuendig bei `right`; liefert die Breite
    auto chip = [&](int right, int cy, Icon ic, Color col, const std::string& text) {
        const int w = 14 + 24 + 8 + small().width(text) + 16;
        c.fill_round_rect(right - w, cy, w, 34, 17, rgba((col >> 16) & 0xFF, (col >> 8) & 0xFF, col & 0xFF, 40 + 4));
        draw_icon(c, ic, right - w + 14 + 12, cy + 17, 24, col, col);
        small().draw(c, right - w + 14 + 24 + 8, cy + 3, text, col);
        return w;
    };
    // Ein Check-up: Zustandssymbol, Zeitpunkt, Firmware und Regeln, Marken je Schweregrad und der Vergleich mit dem Check-up davor.
    // big = der aktuellste, gross und abgesetzt.
    auto entry = [&](int i, int y, bool big, bool selected) {
        const auto& e = chk_[static_cast<std::size_t>(i)];
        const bool lg = Font::large();  // grosse Schrift: Zeilen etwas hoeher
        const int ch = big ? kChkBigH : (lg ? kChkRowH + 14 : kChkRowH);
        card(c, M, y, cw, ch, selected);
        const bool partial = e.untested > 0;
        Icon ic = Icon::Ok;
        Color col = kOk;
        if (e.critical > 0) { ic = Icon::Critical; col = kCrit; }
        else if (e.warning > 0) { ic = Icon::Warning; col = kWarn; }
        else if (e.info > 0) { ic = Icon::Info; col = kInfo; }
        else if (partial) { ic = Icon::Info; col = kInfo; }  // nicht alles gelesen: nie "in Ordnung" in Gruen
        const int tile = big ? 84 : 56, tx = M + (big ? 120 : 94);
        draw_icon_badge(c, ic, M + 18, y + (ch - tile) / 2, tile, col);
        const int ty = big ? y + 18 : y + 6;
        (big ? title() : body()).draw(c, tx, ty, pretty_ts(e.ts, lang_), kText);
        if (big) draw_badge(c, tx + title().width(pretty_ts(e.ts, lang_)) + 24, ty + 8, S("checks.latest"), kAccent);
        small().draw(c, tx, big ? y + 78 : y + (lg ? 46 : 42), S.fmt("checks.line", {{"fw", e.fw.empty() ? "?" : e.fw}, {"rules", e.rules_version.empty() ? "?" : e.rules_version}}), kDim, cw - 900);
        // rechts oben: Marken je Schweregrad (Symbol und Zahl), sonst "keine Befunde"; darunter der Vergleich mit dem Check-up davor
        int x = M + cw - 28;
        const int cy = big ? y + 20 : y + 8;
        if (e.total == 0) {
            chip(x, cy, partial ? Icon::Info : Icon::Ok, partial ? kInfo : kOk, S(partial ? "checks.untested" : "checks.none"));
        } else {
            const std::pair<int, Severity> parts[3] = {{e.info, Severity::Info}, {e.warning, Severity::Warning}, {e.critical, Severity::Critical}};
            for (const auto& pr : parts) {
                if (!pr.first) continue;
                x -= chip(x, cy, sev_icon(pr.second), sev_color(pr.second), std::to_string(pr.first)) + 8;
            }
        }
        std::string delta;
        Color dcol = kDim;
        if (i + 1 < n) {
            // ohne Ereignis-Hinweise: die erscheinen nur einmal, ihr Wegfall ist kein "weniger" (der Vergleich nennt sie auch nicht als behoben)
            const auto& prev = chk_[static_cast<std::size_t>(i + 1)];
            const int d = (e.total - e.events) - (prev.total - prev.events);
            if (d > 0) { delta = S.fmt("checks.delta_more", {{"n", std::to_string(d)}}); dcol = kWarn; }
            else if (d < 0) { delta = S.fmt("checks.delta_less", {{"n", std::to_string(-d)}}); dcol = kOk; }
            else delta = S("checks.delta_same");
        } else if (static_cast<std::size_t>(n) < medic::kChecksListMax) {
            delta = S("checks.delta_first");
        }
        if (!delta.empty()) text_right(c, small(), M + cw - 28, big ? y + 78 : y + (lg ? 52 : 46), delta, dcol);
    };
    int y = y0;
    int shown = 0;
    for (int r = chk_top_; r < rows; ++r) {
        const int ent = chk_entry_of_row(r, n);
        const int h = r == 0 ? kChkBigH : (ent < 0 ? kChkToggleH : (Font::large() ? kChkRowH + 14 : kChkRowH));
        if (r > chk_top_ && y + h > ybottom) break;
        if (ent >= 0) {
            entry(ent, y, r == 0, r == chk_sel_);
        } else {  // Zeile "Fruehere Check-ups": klappt die Liste auf und zu
            card(c, M, y, cw, h, r == chk_sel_);
            const float cx = static_cast<float>(M + 52), cyf = static_cast<float>(y + h / 2);
            const float d = chk_expanded_ ? -7.f : 7.f;
            c.stroke_polyline({{cx - 11.f, cyf - d / 2}, {cx, cyf + d / 2}, {cx + 11.f, cyf - d / 2}}, 4.f, kAccent);
            body().draw(c, M + 92, y + (h - body().line_height()) / 2, S.fmt("checks.earlier", {{"n", std::to_string(n - 1)}}), kText);
            text_right(c, small(), M + cw - 28, y + (h - small().line_height()) / 2, S(chk_expanded_ ? "checks.collapse" : "checks.expand"), kDim);
        }
        y += h + gap;
        ++shown;
    }
    if (chk_expanded_ && rows > shown) {  // Scrollleiste
        const int track_h = ybottom - y0;
        const int thumb_h = std::max(40, track_h * shown / rows);
        const int thumb_y = y0 + (track_h - thumb_h) * chk_top_ / std::max(rows - shown, 1);
        c.fill_round_rect(W - 64, y0, 8, track_h, 4, kPanel);
        c.fill_round_rect(W - 64, thumb_y, 8, thumb_h, 4, kDim);
    }
    if (chk_unreadable_) small().draw(c, M + 8, H - 138, S("checks.unreadable"), kWarn);
    else if (!chk_msg_.empty()) small().draw(c, M + 8, H - 138, chk_msg_, chk_msg_ok_ ? kOk : kWarn);
    const int sel_entry = chk_entry_of_row(chk_sel_, n);
    if (chk_confirm_) {  // Rueckfrage vor dem endgueltigen Loeschen
        const int pw = W - 2 * M - 240, ph = 300, px = (W - pw) / 2, py = 330;
        c.fill_round_rect(0, 0, W, H, 0, rgba(0, 0, 0, 150));
        glass_panel(c, px, py, pw, ph, 24);
        draw_icon_badge(c, Icon::Warning, px + 40, py + 40, 72, kWarn);
        title().draw(c, px + 140, py + 48, S(chk_confirm_ == 1 ? "checks.confirm_one_title" : chk_confirm_ == 3 ? "checks.confirm_all_title" : "checks.confirm_older_title"), kText);
        std::string msg;
        if (chk_confirm_ == 1 && chk_del_index_ >= 0 && chk_del_index_ < n)
            msg = S.fmt("checks.confirm_one", {{"ts", pretty_ts(chk_[static_cast<std::size_t>(chk_del_index_)].ts, lang_)}});
        else if (chk_confirm_ == 3)
            msg = S.fmt("checks.confirm_all", {{"n", std::to_string(n)}});
        else
            msg = S.fmt("checks.confirm_older", {{"n", std::to_string(medic::kChecksKeepManual)}, {"k", std::to_string(n - static_cast<int>(medic::kChecksKeepManual))}});
        int ty = py + 140;
        for (const auto& l : wrap_text(body(), msg, pw - 80, 4)) {
            body().draw(c, px + 40, ty, l, kText);
            ty += body().line_height() + 4;
        }
        std::vector<std::pair<PadGlyph, std::string>> ask = {{PadGlyph::Cross, S(chk_confirm_ == 3 ? "checks.delete_all" : "checks.delete")}};
        if (chk_confirm_ == 1 && n > 1) ask.emplace_back(PadGlyph::Square, S("checks.delete_all"));
        ask.emplace_back(PadGlyph::Circle, S("common.cancel"));
        draw_hints(c, ask);
        return;
    }
    std::vector<std::pair<PadGlyph, std::string>> hints = {{PadGlyph::UpDown, S("common.select")}};
    if (chk_expanded_ && rows > kChkRows) hints.emplace_back(PadGlyph::Shoulders, S("common.page"));
    if (sel_entry < 0) hints.emplace_back(PadGlyph::Cross, S(chk_expanded_ ? "checks.collapse" : "checks.expand"));
    else hints.emplace_back(PadGlyph::Cross, S("checks.view"));
    if (sel_entry >= 0 && sel_entry + 1 < n) hints.emplace_back(PadGlyph::Triangle, S("checks.compare"));
    if (sel_entry >= 0) hints.emplace_back(PadGlyph::Options, S("checks.delete"));
    else if (n > static_cast<int>(medic::kChecksKeepManual)) hints.emplace_back(PadGlyph::Options, S("checks.delete_older"));
    hints.emplace_back(PadGlyph::Square, S("checks.repairs"));
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

void App::draw_gamelist(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    title_icon(c, Icon::Gamepad, kTintPink, S("games.title"));
    const int n = static_cast<int>(games_.size());
    if (n == 0) {
        glass_panel(c, M, 260, W - 2 * M, 200, 20);
        int ty = 300;
        for (const auto& l : wrap_text(body(), S("games.empty"), W - 2 * M - 80, 3)) {
            body().draw(c, M + 40, ty, l, kDim);
            ty += body().line_height() + 4;
        }
        draw_hints(c, {{PadGlyph::Circle, S("common.back")}});
        return;
    }
    small().draw(c, M + 4, 196, elide(small(), S("games.sub"), W - 2 * M - 300), kDim);
    const int last = std::min(n, game_top_ + kGameVisible);
    if (n > kGameVisible) text_right(c, small(), W - M, 148, S.fmt("findings.range", {{"from", std::to_string(game_top_ + 1)}, {"to", std::to_string(last)}, {"n", std::to_string(n)}}), kDim);
    const int cw = W - 2 * M, ch = 76, gap = 8, y0 = 232;
    int y = y0;
    for (int i = game_top_; i < last; ++i, y += ch + gap) {
        const auto& g = games_[static_cast<std::size_t>(i)];
        card(c, M, y, cw, ch, i == game_sel_);
        const bool has = !g.findings.empty();
        const Icon ic = has ? sev_icon(g.worst) : Icon::Gamepad;
        const Color col = has ? sev_color(g.worst) : kTintSlate;
        draw_icon_badge(c, ic, M + 18, y + 10, 56, col);
        body().draw(c, M + 94, y + 6, elide(body(), game_label(S, g), cw - 640), kText);
        std::string kind = S("games.kind_none");
        if (!g.sources.empty()) {
            const auto it = std::find_if(g.sources.begin(), g.sources.end(), [](const medic::GameSource& s2) { return s2.active; });
            kind = S((it != g.sources.end() ? it->kind : g.sources.front().kind) == "image" ? "games.kind_image" : "games.kind_folder");
        }
        small().draw(c, M + 94, y + 42, elide(small(), g.titleid + "  ·  " + kind, cw - 640), kDim);
        int x = M + cw - 32;
        if (!has) {
            text_right(c, small(), x, y + 24, S("games.no_trace"), kDim);
        } else {
            int cnt[3] = {0, 0, 0};  // Info, Warnung, Kritisch
            for (const auto fi : g.findings)
                if (fi < result_.findings.size()) {
                    const auto sv = result_.findings[fi].severity;
                    ++cnt[sv == medic::Severity::Critical ? 2 : (sv == medic::Severity::Warning ? 1 : 0)];
                }
            const medic::Severity order[3] = {medic::Severity::Info, medic::Severity::Warning, medic::Severity::Critical};
            for (int k = 0; k < 3; ++k) {
                if (!cnt[k]) continue;
                const std::string num = std::to_string(cnt[k]);
                const int w = body().width(num);
                body().draw(c, x - w, y + 20, num, kText);
                draw_icon(c, sev_icon(order[k]), x - w - 26, y + 38, 34, sev_color(order[k]), sev_color(order[k]));
                x -= w + 26 + 34;
            }
        }
    }
    if (n > kGameVisible) {  // Scrollleiste
        const int track_h = kGameVisible * (ch + gap) - gap;
        const int thumb_h = std::max(40, track_h * kGameVisible / n);
        const int thumb_y = y0 + (track_h - thumb_h) * game_top_ / std::max(n - kGameVisible, 1);
        c.fill_round_rect(W - 64, y0, 8, track_h, 4, kPanel);
        c.fill_round_rect(W - 64, thumb_y, 8, thumb_h, 4, kDim);
    }
    std::vector<std::pair<PadGlyph, std::string>> hints = {{PadGlyph::UpDown, S("common.select")}};
    if (n > kGameVisible) hints.emplace_back(PadGlyph::Shoulders, S("common.page"));
    hints.emplace_back(PadGlyph::Cross, S("common.open"));
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

void App::draw_gamedetail(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    if (game_sel_ < 0 || game_sel_ >= static_cast<int>(games_.size())) return;
    const auto& g = games_[static_cast<std::size_t>(game_sel_)];
    const int total = static_cast<int>(games_.size());
    {
        // Name des Spiels gross, die Titel-Kennung als Marke daneben; ohne bekannten Namen steht die Kennung gross und darunter ein Hinweis
        const bool named = !g.name.empty() && g.name != g.titleid;
        const std::string head = elide(title(), game_label(S, g), W - 2 * M - 420 - small().width(g.titleid) - 80);
        title_icon(c, Icon::Gamepad, kTintPink, head);
        {
            const int cx = M + 88 + title().width(head) + 24, cw2 = small().width(g.titleid) + 36;
            c.fill_round_rect(cx, 146, cw2, 40, 20, kPanelHi);
            small().draw(c, cx + 18, 151, g.titleid, kText);
        }
        text_right(c, small(), W - M, 148, S.fmt("games.pos", {{"i", std::to_string(game_sel_ + 1)}, {"n", std::to_string(total)}}), kDim);
        small().draw(c, M + 4, 196, (!named && g.installed != 1 && g.sources.empty() && g.titleid.compare(0, 4, "NPXS") != 0 ? S("games.d.name_gone") + "  ·  " : std::string()) + S.fmt("games.console_fw", {{"fw", result_.fw.empty() ? "?" : result_.fw}}), kDim);
    }

    // Links: der Zustand des Spiels als Liste mit Statussymbol. Gruen = in Ordnung, Orange/Rot = Problem, Grau = nicht bekannt.
    const int px = M, py = 232, pw = 780, ph = 716, pad = 28;
    glass_panel(c, px, py, pw, ph, 20);
    int y = py + 10;
    enum class St { Ok, Warn, Crit, Info, Unknown };
    int reserve = 0;  // Platz fuer die noch folgenden Zeilen (Fehler, Spielstaende), damit eine lange Zeile sie nicht verdraengt
    auto row = [&](St st, const std::string& label, const std::string& value, const std::vector<std::string>& extra_all = {}) {
        const int base_h = 14 + small().line_height() + 2 + body().line_height() + 12;
        const int room_rows = std::max(0, (py + ph - 8 - reserve - y - base_h) / (small().line_height() + 4));
        const std::vector<std::string> extra(extra_all.begin(), extra_all.begin() + std::min<std::size_t>(extra_all.size(), static_cast<std::size_t>(room_rows)));
        if (y + base_h > py + ph - 8) return;  // passt nicht mehr ins Panel
        const Color col = st == St::Ok ? kOk : st == St::Warn ? kWarn : st == St::Crit ? kCrit : st == St::Info ? kInfo : kDim;
        const Icon ic = st == St::Ok ? Icon::Ok : st == St::Warn ? Icon::Warning : st == St::Crit ? Icon::Critical : st == St::Info ? Icon::Info : Icon::Skip;
        const int lh = small().line_height();
        const int rh = 14 + lh + 2 + body().line_height() + 12 + static_cast<int>(extra.size()) * (lh + 4);
        draw_icon_badge(c, ic, px + pad, y + 10, 52, col);
        const int tx = px + pad + 74, tw = pw - 2 * pad - 74;
        small().draw(c, tx, y + 8, label, kDim);
        body().draw(c, tx, y + 8 + lh + 2, elide(body(), value, tw), (st == St::Ok) ? kText : col);
        int ey = y + 8 + lh + 2 + body().line_height() + 4;
        for (const auto& e : extra) {
            small().draw(c, tx, ey, elide(small(), e, tw), kDim);
            ey += lh + 4;
        }
        y += rh;
        c.fill_rect(px + pad, y - 2, pw - 2 * pad, 1, kLine);
    };
    const std::string fw = result_.fw.empty() ? "?" : result_.fw;

    const int row_h = 14 + small().line_height() + 2 + body().line_height() + 12;
    reserve = row_h * (1 + (g.foreign_saves > 0 ? 1 : 0));
    // Fundort
    if (g.sources.empty()) {
        row(St::Unknown, S("games.d.where_short"), S("games.d.where_none"));
    } else {
        const std::size_t n_src = g.sources.size();
        const int dups = std::max<int>(g.sources.front().dup_count, static_cast<int>(n_src));
        std::vector<std::string> paths;
        for (std::size_t i = 0; i < n_src && i < 2; ++i) paths.push_back(S(g.sources[i].kind == "image" ? "games.kind_image" : "games.kind_folder") + "   " + g.sources[i].path);
        if (n_src > 2) paths.push_back(S.fmt("games.d.more", {{"n", std::to_string(n_src - 2)}}));
        if (dups > 1) row(St::Warn, S("games.d.where_short"), S.fmt("games.d.src_many", {{"n", std::to_string(dups)}}), paths);
        else row(St::Ok, S("games.d.where_short"), S("games.d.src_one"), paths);
    }
    // Systemdatenbank
    if (g.orphan) row(St::Warn, S("games.d.reg"), S("games.d.reg_orphan"));
    else if (g.registered == 1) row(St::Ok, S("games.d.reg"), S("games.d.reg_yes"));
    else if (g.registered == 0) row(St::Warn, S("games.d.reg"), S("games.d.reg_no"));
    else row(St::Unknown, S("games.d.reg"), S("games.d.reg_unknown"));
    // Firmware
    if (g.required_fw.empty()) row(St::Unknown, S("games.d.fw"), S("games.d.fw_none"));
    else if (g.needs_backport) row(St::Warn, S("games.d.fw"), S.fmt("games.d.fw_short_need", {{"req", g.required_fw}, {"fw", fw}}));
    else if (g.backport == 1) row(St::Ok, S("games.d.fw"), S.fmt("games.d.fw_short_backport", {{"req", g.required_fw}}));
    else row(St::Ok, S("games.d.fw"), S.fmt("games.d.fw_ok", {{"req", g.required_fw}}));
    // Kompatibilitaetsliste (ZSTD/LZ4): nur Titel, die in der Liste stehen
    if (!g.compat.empty()) {
        const std::string fmt = g.compat_format.empty() ? std::string() : " (" + g.compat_format + ")";
        if (g.compat == "ok") row(St::Ok, S("games.d.compat"), S("games.d.compat_ok") + fmt);
        else row(St::Warn, S("games.d.compat"), S(g.compat == "fail" ? "games.d.compat_fail" : "games.d.compat_mixed") + fmt);
    }
    // Dateien: schlimmster Punkt als Wert, weitere darunter
    {
        std::vector<std::pair<St, std::string>> probs;
        if (g.eboot_bad) probs.emplace_back(St::Crit, S("games.d.eboot"));
        if (g.case_mismatch) probs.emplace_back(St::Warn, S("games.d.case"));
        if (g.noexec) probs.emplace_back(St::Warn, S("games.d.noexec"));
        if (g.pack_bad) probs.emplace_back(St::Warn, S("games.d.pack"));
        if (g.runtime_bad) probs.emplace_back(St::Warn, S("games.d.runtime"));
        if (g.oversized) probs.emplace_back(St::Info, S("games.d.oversized"));
        if (probs.empty()) {
            row(St::Ok, S("games.d.files"), S("games.d.files_none"));
        } else {
            std::vector<std::string> rest;
            for (std::size_t i = 1; i < probs.size(); ++i) rest.push_back(probs[i].second);
            row(probs[0].first, S("games.d.files"), probs[0].second, rest);
        }
    }
    // Fehler der Konsole
    reserve = g.foreign_saves > 0 ? row_h : 0;
    if (g.errors.empty()) {
        row(St::Ok, S("games.d.errors"), S("games.d.errors_none"));
    } else {
        const auto& e = g.errors.front();
        std::vector<std::string> rest;
        if (!e.last.empty()) rest.push_back(S.fmt("games.d.err_last_short", {{"day", pretty_day(e.last, lang_)}}));
        if (g.errors.size() > 1) rest.push_back(S.fmt("games.d.errors_more", {{"n", std::to_string(g.errors.size())}}));
        row(St::Warn, S("games.d.errors"), S.fmt("games.d.err_short", {{"code", e.code}, {"n", std::to_string(e.count)}}), rest);
    }
    reserve = 0;
    if (g.foreign_saves > 0) row(St::Warn, S("games.d.saves"), S.fmt("games.d.saves_foreign", {{"n", std::to_string(g.foreign_saves)}}));
    // Letzte Meldungen aus dem Log: dunkler Einschub, so viele Zeilen, wie noch Platz haben
    if (!g.log_lines.empty()) {
        const int lh = small().line_height() + 4;
        const int room = py + ph - 16 - (y + 10) - (small().line_height() + 22);
        const int fit = std::min<int>(static_cast<int>(g.log_lines.size()), std::min(3, room / lh));
        if (fit >= 1) {
            const int bh = 14 + small().line_height() + 8 + fit * lh + 6;
            c.fill_round_rect(px + pad, y + 10, pw - 2 * pad, bh, 14, kBg);
            small().draw(c, px + pad + 20, y + 10 + 12, S("games.d.log_title"), kDim);
            int ly = y + 10 + 12 + small().line_height() + 8;
            for (std::size_t i = g.log_lines.size() - static_cast<std::size_t>(fit); i < g.log_lines.size(); ++i, ly += lh)
                small().draw(c, px + pad + 20, ly, elide(small(), g.log_lines[i], pw - 2 * pad - 40), kText);
        }
    }

    // Rechts: moegliche Gruende = die Befunde dieses Titels. Kurztitel gross, die Erklaerung klein darunter; Details im Befund selbst.
    const int rx = M + pw + 24, rw = W - M - rx;
    const int n = static_cast<int>(g.findings.size());
    small().draw(c, rx + 4, py - 2, S("games.d.reasons") + (n > 0 ? "  (" + std::to_string(n) + ")" : std::string()), kDim);
    if (n == 0) {
        glass_panel(c, rx, py + 36, rw, 250, 20);
        int ty = py + 64;
        for (const auto& l : wrap_text(body(), S("games.d.reasons_none"), rw - 64, 6)) {
            body().draw(c, rx + 32, ty, l, kDim);
            ty += body().line_height() + 4;
        }
    } else {
        // Kartenhoehe: Titel + zwei Zeilen Erklaerung; in grosser Schrift waechst die Karte mit
        const int ch = std::max(124, 12 + body().line_height() + 6 + 2 * (small().line_height() + 2) + 12), gap = 8;
        int cy = py + 36;
        const int last = std::min(n, gd_top_ + gd_visible());
        for (int i = gd_top_; i < last; ++i, cy += ch + gap) {
            const std::size_t fi = g.findings[static_cast<std::size_t>(i)];
            if (fi >= result_.findings.size()) continue;
            const auto& f = result_.findings[fi];
            const Color sc = sev_color(f.severity);
            card(c, rx, cy, rw, ch, i == gd_sel_);
            c.fill_round_rect(rx, cy + 14, 8, ch - 28, 4, sc);
            draw_icon_badge(c, sev_icon(f.severity), rx + 28, cy + (ch - 60) / 2, 60, sc);
            const int tx = rx + 108, tw = rw - 108 - 28;
            body().draw(c, tx, cy + 12, elide(body(), finding_title(f), tw), kText);
            const auto lines = wrap_text(small(), finding_desc(f), tw, 2);
            for (std::size_t k = 0; k < lines.size(); ++k) small().draw(c, tx, cy + 12 + body().line_height() + 6 + static_cast<int>(k) * (small().line_height() + 2), lines[k], kDim);
        }
        if (n > gd_visible()) {
            const int track_h = gd_visible() * (ch + gap) - gap;
            const int thumb_h = std::max(40, track_h * gd_visible() / n);
            const int thumb_y = py + 36 + (track_h - thumb_h) * gd_top_ / std::max(n - gd_visible(), 1);
            c.fill_round_rect(W - 64, py + 36, 8, track_h, 4, kPanel);
            c.fill_round_rect(W - 64, thumb_y, 8, thumb_h, 4, kDim);
        }
    }
    std::vector<std::pair<PadGlyph, std::string>> hints;
    if (n > 1) hints.emplace_back(PadGlyph::UpDown, S("common.select"));
    if (total > 1) hints.emplace_back(PadGlyph::Shoulders, S("games.browse"));
    if (n > 0) hints.emplace_back(PadGlyph::Cross, S("games.open_finding"));
    if (n > 0 && gd_sel_ >= 0 && gd_sel_ < n) {
        const std::size_t fi = g.findings[static_cast<std::size_t>(gd_sel_)];
        if (fi < result_.findings.size() && find_error_index(errors_, finding_text(result_.findings[fi])) >= 0) hints.emplace_back(PadGlyph::Square, S("common.lookup"));
    }
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

void App::draw_hidden(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    title_icon(c, Icon::Info, kTintBlue, S("hidden.title"));
    small().draw(c, M + 4, 192, elide(small(), S("hidden.sub"), W - 2 * M - 8), kDim);
    const int n = static_cast<int>(hidden_.size());
    const int cw = W - 2 * M, ch = 120, gap = 12;
    int y = 232;
    const int last = std::min(n, hid_top_ + kHidVisible);
    for (int i = hid_top_; i < last; ++i, y += ch + gap) {
        const auto& f = hidden_[static_cast<std::size_t>(i)];
        const Color sc = sev_color(f.severity);
        card(c, M, y, cw, ch, i == hid_sel_);
        c.fill_round_rect(M, y + 14, 10, ch - 28, 5, sc);
        draw_icon_badge(c, sev_icon(f.severity), M + 34, y + (ch - 64) / 2, 64, sc);
        const int tx = M + 120;
        const int bw = draw_badge(c, tx, y + 12, S(sev_key(f.severity)), sc);
        body().draw(c, tx + bw + 16, y + 10, elide(body(), finding_title(f), cw - 120 - bw - 16 - 32), kText);
        const auto lines = wrap_text(small(), finding_desc(f), cw - 120 - 36, 2);
        for (std::size_t k = 0; k < lines.size(); ++k) small().draw(c, tx, y + 58 + static_cast<int>(k) * (small().line_height() + 4), lines[k], kDim);
    }
    if (n > kHidVisible) text_right(c, small(), W - M, 148, S.fmt("findings.range", {{"from", std::to_string(hid_top_ + 1)}, {"to", std::to_string(last)}, {"n", std::to_string(n)}}), kDim);
    std::vector<std::pair<PadGlyph, std::string>> hints = {{PadGlyph::UpDown, S("common.select")}};
    if (n > kHidVisible) hints.emplace_back(PadGlyph::Shoulders, S("common.page"));
    hints.emplace_back(PadGlyph::Cross, S("common.show_again"));
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

void App::draw_compare(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    title_icon(c, Icon::Report, kTintBlue, S("compare.title"));
    small().draw(c, M + 4, 196, S.fmt("compare.sub", {{"newer", pretty_ts(cmp_new_.ts, lang_)}, {"older", pretty_ts(cmp_old_.ts, lang_)}}), kDim);
    // Zeilen: Abschnittskopf und je Befund eine Zeile
    struct Row {
        bool head;
        std::string text;
        Color col;
        const medic::Finding* f;  // nullptr bei Kopfzeilen und Einrichtungszeilen
    };
    std::vector<Row> rows;
    auto section = [&](const char* key, const std::vector<medic::Finding>& v, Color col, bool with_repairs = false) {
        rows.push_back({true, S.fmt(key, {{"n", std::to_string(v.size())}}), col, nullptr});
        for (const auto& f : v) {
            std::string text = finding_title(f);
            if (with_repairs)
                for (const auto& l : cmp_repairs_)
                    if (l.rule_id == f.rule_id) text += " – " + S.fmt("compare.by_repair", {{"fix", fix_name(l.fix)}});
            rows.push_back({false, text, col, &f});
        }
    };
    section("compare.added", cmp_diff_.added, kWarn);
    section("compare.resolved", cmp_diff_.resolved, kOk, true);
    if (!cmp_diff_.severity_changed.empty()) {
        rows.push_back({true, S.fmt("compare.severity", {{"n", std::to_string(cmp_diff_.severity_changed.size())}}), kWarn, nullptr});
        for (const auto& sc : cmp_diff_.severity_changed)
            rows.push_back({false, finding_title(sc.now) + " (" + S(sev_key(sc.before)) + " > " + S(sev_key(sc.now.severity)) + ")", kText, &sc.now});
    }
    section("compare.unchanged", cmp_diff_.unchanged, kDim);
    if (!cmp_diff_.setup_changed.empty()) {
        rows.push_back({true, S.fmt("compare.setup", {{"n", std::to_string(cmp_diff_.setup_changed.size())}}), kAccent, nullptr});
        for (const auto& sc : cmp_diff_.setup_changed) {
            const std::string key = "compare.setup." + sc.key;
            const std::string label = S.has(key) ? S(key) : sc.key;
            rows.push_back({false, label + ": " + (sc.from.empty() ? "-" : sc.from) + " > " + (sc.to.empty() ? "-" : sc.to), kText, nullptr});
        }
    }
    const int total = static_cast<int>(rows.size());
    glass_panel(c, M, 232, W - 2 * M, 700, 20);
    int y = 244;
    for (int i = cmp_top_; i < std::min(total, cmp_top_ + kCmpVisible); ++i) {
        const Row& r = rows[static_cast<std::size_t>(i)];
        if (r.head) {
            body().draw(c, M + 36, y, r.text, r.col);
        } else if (r.f) {
            draw_icon(c, sev_icon(r.f->severity), M + 56, y + 20, 30, sev_color(r.f->severity), sev_color(r.f->severity));
            body().draw(c, M + 92, y + 4, elide(body(), r.text, W - 2 * M - 92 - 100), kText);
        } else {
            body().draw(c, M + 56, y + 4, elide(body(), r.text, W - 2 * M - 56 - 100), kText);
        }
        y += 50;
    }
    if (cmp_diff_.added.empty() && cmp_diff_.resolved.empty() && cmp_diff_.severity_changed.empty() && cmp_diff_.setup_changed.empty() && total < kCmpVisible) small().draw(c, M + 36, y + 10, S("compare.same"), kDim);
    small().draw(c, M + 8, H - 138, S("compare.note"), kDim);
    if (total > kCmpVisible) {
        const int track_h = 676, thumb_h = std::max(40, track_h * kCmpVisible / total);
        const int thumb_y = 244 + (track_h - thumb_h) * cmp_top_ / std::max(total - kCmpVisible, 1);
        c.fill_round_rect(W - 64, 244, 8, track_h, 4, kPanelHi);
        c.fill_round_rect(W - 64, thumb_y, 8, thumb_h, 4, kDim);
    }
    std::vector<std::pair<PadGlyph, std::string>> hints = {{PadGlyph::UpDown, S("errors.scroll")}};
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

void App::draw_undo_confirm(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    glass_panel(c, M, 260, W - 2 * M, 380, 24);
    c.fill_round_rect(M + 60, 286, 104, 104, 32, rgba(255, 179, 71, 40));
    draw_icon(c, Icon::Undo, M + 112, 338, 72, kWarn, kWarn);
    title().draw(c, M + 196, 312, S("undo.title"), kWarn);
    int y = 410;
    for (auto& l : wrap_text(body(), S.fmt("undo.body", {{"fix", fix_name(undo_target_.fix)}, {"ts", pretty_ts(undo_target_.ts.empty() ? undo_target_.txn : undo_target_.ts, lang_)}}), W - 2 * M - 120, 5)) {
        body().draw(c, M + 60, y, l, kText);
        y += body().line_height() + 6;
    }
    draw_hints(c, {{PadGlyph::Cross, S("common.confirm")}, {PadGlyph::Circle, S("common.cancel")}});
}

}  // namespace medic::ui
