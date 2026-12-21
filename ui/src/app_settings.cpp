// SPDX-License-Identifier: GPL-3.0-or-later
// Oberflaeche: Einstellungen, Regel-Update und Fehlercodes.
#include "app_internal.hpp"

namespace medic::ui {

using namespace app_detail;

// Eine Einstellung der gewaehlten Zeile aendern (dir: -1 zurueck, +1 weiter; Schalter wechseln bei beidem).
void App::settings_change(int row, int dir) {
    auto save = [&](const char* key, const std::string& value) { set_saved_ = svc_.set_setting(key, value); };
    switch (row) {
        case kSetLang: {
            const int n = static_cast<int>(sizeof kAllLangs / sizeof kAllLangs[0]);
            int i = 0;
            while (i < n && kAllLangs[i] != lang_) ++i;
            lang_ = kAllLangs[(i + (dir < 0 ? n - 1 : 1)) % n];
            refresh_game_names();  // "Betrifft: ..." und Namen in der neuen Sprache
            (void)svc_.set_language(lang_code(lang_));  // scheitert das Speichern, gilt die Sprache nur fuer diese Sitzung
            break;
        }
        case kSetSize:
            cfg_.large_text = !cfg_.large_text;
            save("text_size", cfg_.large_text ? "large" : "normal");
            break;
        case kSetContrast:
            cfg_.high_contrast = !cfg_.high_contrast;
            save("contrast", cfg_.high_contrast ? "high" : "normal");
            break;
        case kSetZone: settings_step_offset(dir * 60); break;
        case kSetAutostart:
            cfg_.autostart_check = !cfg_.autostart_check;
            save("autostart_check", cfg_.autostart_check ? "on" : "off");
            break;
        case kSetRuleDl:
        case kSetRuleHint:
        case kSetNetTest: {  // Netzschalter gelten nur, wenn sie gespeichert sind: der Dienst liest sie aus config.ini
            bool& flag = row == kSetRuleDl ? cfg_.rule_download : row == kSetRuleHint ? cfg_.rule_hint : cfg_.net_test;
            flag = !flag;
            save(row == kSetRuleDl ? "rule_download" : row == kSetRuleHint ? "rule_hint" : "net_test", flag ? "on" : "off");
            if (!set_saved_) flag = !flag;
            break;
        }
        case kSetSource:
            if (cfg_.custom_url.empty()) break;  // ohne eigene Adresse in config.ini gibt es nichts umzuschalten
            cfg_.custom_source = !cfg_.custom_source;
            save("update_source", cfg_.custom_source ? "custom" : "default");
            if (!set_saved_) cfg_.custom_source = !cfg_.custom_source;
            cfg_.effective_url = cfg_.custom_source ? cfg_.custom_url : std::string(medic::kDefaultUpdateUrl);
            break;
        default: break;
    }
}

void App::settings_step_offset(int minutes) {
    cfg_.utc_offset_min = std::clamp(cfg_.utc_offset_min + minutes, medic::kUtcOffsetMin, medic::kUtcOffsetMax);
    set_saved_ = svc_.set_setting("utc_offset", std::to_string(cfg_.utc_offset_min));
}

void App::draw_settings(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    title_icon(c, Icon::Gear, kTintSlate, S("settings.title"));
    constexpr int y0 = 204, gap = 4;
    const int rh = std::max(56, body().line_height() + 16);  // 11 Zeilen: mit Hilfetext, Warnung und Tastenleiste noch auf einem Bild
    const int cw = W - 2 * M;
    const int pill_h = rh - 14;

    struct Opt {
        std::string text;
        bool on;
        bool enabled;
    };
    // Auswahl rechts in der Zeile (von rechts nach links gezeichnet); die gewaehlte Option ist blau, nicht waehlbare sind gedaempft
    auto pills = [&](int y, const std::vector<Opt>& opts) {
        int x = W - M - 28;
        for (auto it = opts.rbegin(); it != opts.rend(); ++it) {
            const int w = body().width(it->text) + 40;
            x -= w;
            c.fill_round_rect(x, y + (rh - pill_h) / 2, w, pill_h, pill_h / 2, it->on ? kAccent : kLine);
            body().draw(c, x + 20, y + (rh - body().line_height()) / 2, it->text, it->on ? rgb(255, 255, 255) : (it->enabled ? kDim : rgba(141, 153, 168, 110)));
            x -= 10;
        }
    };
    auto onoff = [&](bool on) { return std::vector<Opt>{{S("settings.v_off"), !on, true}, {S("settings.v_on"), on, true}}; };
    auto value_text = [&](int y, const std::string& v) { body().draw(c, W - M - 28 - body().width(v), y + (rh - body().line_height()) / 2, v, kDim); };

    std::string help;  // Hilfetext der gewaehlten Zeile
    for (int i = 0; i < kSetRows; ++i) {
        const int y = y0 + i * (rh + gap);
        const bool sel = i == set_sel_;
        card(c, M, y, cw, rh, sel);
        Icon icon = Icon::Drive;
        Color tint = kTintPink;
        const char* label = "settings.backups";
        switch (i) {
            case kSetLang: icon = Icon::Globe; tint = kTintViolet; label = "settings.language"; break;
            case kSetSize: icon = Icon::Report; tint = kTintBlue; label = "settings.textsize"; break;
            case kSetContrast: icon = Icon::Display; tint = kTintTeal; label = "settings.contrast"; break;
            case kSetZone: icon = Icon::History; tint = kTintOrange; label = "settings.timezone"; break;
            case kSetAutostart: icon = Icon::Stethoscope; tint = kTintGreen; label = "settings.autostart"; break;
            case kSetRuleDl: icon = Icon::Download; tint = kTintBlue; label = "settings.rule_dl"; break;
            case kSetRuleHint: icon = Icon::Info; tint = kTintBlue; label = "settings.rule_hint"; break;
            case kSetNetTest: icon = Icon::Wifi; tint = kTintTeal; label = "settings.net_test"; break;
            case kSetSource: icon = Icon::Database; tint = kTintViolet; label = "settings.source"; break;
            case kSetHidden: icon = Icon::Shield; tint = kTintSlate; label = "settings.hidden"; break;
            default: break;
        }
        draw_icon_badge(c, icon, M + 22, y + (rh - 44) / 2, 44, tint);
        body().draw(c, M + 84, y + (rh - body().line_height()) / 2, S(label), kText);
        switch (i) {
            case kSetLang: {
                std::vector<Opt> o;
                for (const Lang l : kAllLangs) o.push_back({S(std::string("settings.lang_") + lang_code(l)), l == lang_, true});
                pills(y, o);
                if (sel) help = S("settings.help.lang");
                break;
            }
            case kSetSize:
                pills(y, {{S("settings.v_normal"), !cfg_.large_text, true}, {S("settings.v_large"), cfg_.large_text, true}});
                if (sel) help = S("settings.help.textsize");
                break;
            case kSetContrast:
                pills(y, {{S("settings.v_normal"), !cfg_.high_contrast, true}, {S("settings.v_high"), cfg_.high_contrast, true}});
                if (sel) help = S("settings.help.contrast");
                break;
            case kSetZone:
                pills(y, {{utc_label(), true, true}});
                if (sel) help = S("settings.help.timezone");
                break;
            case kSetAutostart:
                pills(y, onoff(cfg_.autostart_check));
                if (sel) help = S("settings.help.autostart");
                break;
            case kSetRuleDl:
                pills(y, onoff(cfg_.rule_download));
                if (sel) help = S("settings.help.rule_dl");
                break;
            case kSetRuleHint:  // wirkt nur bei eingeschaltetem Regel-Download (steht im Hilfetext)
                pills(y, onoff(cfg_.rule_hint));
                if (sel) help = S("settings.help.rule_hint");
                break;
            case kSetNetTest:
                pills(y, onoff(cfg_.net_test));
                if (sel) help = S("settings.help.net_test");
                break;
            case kSetSource: {
                const bool custom = !cfg_.custom_url.empty();
                pills(y, {{S("settings.v_default_src"), !(custom && cfg_.custom_source), true}, {S("settings.v_custom_src"), custom && cfg_.custom_source, custom}});
                if (sel) help = S.fmt(custom ? "settings.help.source" : "settings.help.source_none", {{"url", cfg_.effective_url}});
                break;
            }
            case kSetHidden:
                value_text(y, has_result_ ? S.fmt("settings.hidden_count", {{"n", std::to_string(hidden_.size())}}) : S("settings.hidden_unknown"));
                if (sel) help = S(has_result_ ? "settings.help.hidden" : "settings.help.hidden_none");
                break;
            default: {
                std::string v;
                if (!backup_.known) v = S("settings.backup_unknown");
                else if (backup_.sets == 0) v = S("settings.backup_none");
                else {
                    char buf[32];
                    if (backup_.bytes >= 1048576ULL) std::snprintf(buf, sizeof buf, "%.1f MB", static_cast<double>(backup_.bytes) / 1048576.0);
                    else std::snprintf(buf, sizeof buf, "%llu KB", static_cast<unsigned long long>((backup_.bytes + 1023) / 1024));
                    v = S.fmt("settings.backup_value", {{"n", std::to_string(backup_.sets)}, {"size", buf}});
                }
                value_text(y, v);
                if (sel) help = S("settings.help.backups");
                break;
            }
        }
    }
    // Hilfe zur gewaehlten Zeile; ein fehlgeschlagenes Speichern steht darueber
    int ty = y0 + kSetRows * (rh + gap) + 6;
    if (!set_saved_) {
        small().draw(c, M + 8, ty, S("settings.not_saved"), kWarn, cw - 16);
        ty += small().line_height() + 2;
    }
    for (const auto& l : wrap_text(small(), help, cw - 16, 2)) {
        small().draw(c, M + 8, ty, l, kDim);
        ty += small().line_height();
    }
    if (has_result_ && !result_.rules_version.empty() && ty + small().line_height() <= H - 112) small().draw(c, M + 8, ty, S.fmt("settings.rules", {{"v", result_.rules_version}}), kDim);
    draw_hints(c, {{PadGlyph::UpDown, S("common.select")}, {PadGlyph::LeftRight, S("common.toggle")}, {PadGlyph::Circle, S("common.back")}});
}

void App::draw_rules_update(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    title_icon(c, Icon::Download, kTintTeal, S("update.title"));
    const int pad = 40, pw = W - 2 * M, tw = pw - 2 * pad;
    glass_panel(c, M, 230, pw, 590, 20);
    int y = 262;
    auto paragraph = [&](const Font& f, const std::string& text, Color col, int max_lines) {
        for (const auto& l : wrap_text(f, text, tw, max_lines)) {
            f.draw(c, M + pad, y, l, col);
            y += f.line_height() + 4;
        }
        y += 22;
    };
    // Fehlertext: bekannte Kennung (Fehler oder Ablehnung), sonst allgemein
    auto reason_text = [&](const std::string& code) {
        for (const char* prefix : {"update.error.", "update.rejected."})
            if (S.has(prefix + code)) return S(prefix + code);
        return S("update.failed");
    };

    paragraph(small(), S.fmt("update.current", {{"v", offer_.old_version.empty() ? "?" : offer_.old_version}, {"n", std::to_string(offer_.old_rule_count)}}), kDim, 1);
    if (codes_offer_.state != medic::RuleUpdateOffer::State::None || !codes_offer_.old_version.empty())
        paragraph(small(), S.fmt("update.current_codes", {{"v", codes_offer_.old_version.empty() ? "?" : codes_offer_.old_version}, {"n", std::to_string(codes_offer_.old_rule_count)}}), kDim, 1);

    std::vector<std::pair<PadGlyph, std::string>> hints;
    switch (update_stage_) {
        case UpdateStage::Offer:
            if (downloaded_) paragraph(small(), S.fmt("update.downloaded_from", {{"url", download_url_}}), kDim, 2);
            if (offer_.state == medic::RuleUpdateOffer::State::None) {
                if (codes_offer_.state == medic::RuleUpdateOffer::State::None) {  // gar nichts da: Anleitung
                    paragraph(body(), S("update.none"), kText, 2);
                    paragraph(small(), S("update.howto"), kDim, 5);
                }
            } else if (offer_.state == medic::RuleUpdateOffer::State::Ready) {
                paragraph(body(), S.fmt("update.ready", {{"v", offer_.new_version}, {"n", std::to_string(offer_.new_rule_count)}}), kOk, 2);
                if (offer_.auth == "signature") paragraph(small(), S.fmt("update.auth_sig", {{"key", offer_.signed_by}, {"sha", offer_.sha256.substr(0, 16)}}), kDim, 2);
                else paragraph(small(), S.fmt("update.sha", {{"sha", offer_.sha256.substr(0, 16)}}), kDim, 2);
                paragraph(small(), S("update.backup_note"), kDim, 3);
            } else {
                paragraph(body(), reason_text(offer_.reason), kWarn, 4);
                if (!offer_.detail.empty()) paragraph(small(), offer_.detail, kDim, 3);
            }
            if (codes_offer_.state == medic::RuleUpdateOffer::State::Ready) {  // dasselbe fuer die Fehlercode-Datei
                paragraph(body(), S.fmt("update.codes_ready", {{"v", codes_offer_.new_version}, {"n", std::to_string(codes_offer_.new_rule_count)}}), kOk, 2);
                if (codes_offer_.auth == "signature") paragraph(small(), S.fmt("update.auth_sig", {{"key", codes_offer_.signed_by}, {"sha", codes_offer_.sha256.substr(0, 16)}}), kDim, 2);
                else paragraph(small(), S.fmt("update.sha", {{"sha", codes_offer_.sha256.substr(0, 16)}}), kDim, 2);
            } else if (codes_offer_.state == medic::RuleUpdateOffer::State::Rejected) {
                paragraph(body(), S("update.codes_label") + " " + reason_text(codes_offer_.reason), kWarn, 3);
                if (!codes_offer_.detail.empty()) paragraph(small(), codes_offer_.detail, kDim, 2);
            }
            if (downloaded_ && !download_result_.codes_error.empty()) {
                const std::string reason = download_result_.codes_error == "http_status" ? S.fmt("update.error.http_file", {{"file", download_result_.codes_file}})
                                                                                       : reason_text(download_result_.codes_error);
                paragraph(small(), S.fmt("update.codes_download_failed", {{"reason", reason}}), kWarn, 2);
            }
            if (offer_.state == medic::RuleUpdateOffer::State::Ready || codes_offer_.state == medic::RuleUpdateOffer::State::Ready)
                hints.emplace_back(PadGlyph::Cross, S("update.install"));
            if (offer_.can_rollback) paragraph(small(), S.fmt("update.can_rollback", {{"v", offer_.installed_version}}), kDim, 3);
            if (codes_offer_.can_rollback) paragraph(small(), S.fmt("update.can_rollback_codes", {{"v", codes_offer_.installed_version}}), kDim, 3);
            if (offer_.can_rollback || codes_offer_.can_rollback) hints.emplace_back(PadGlyph::Triangle, S("update.rollback"));
            if (cfg_.rule_download) hints.emplace_back(PadGlyph::Square, S("update.download"));
            else paragraph(small(), S("update.download_off"), kDim, 3);
            hints.emplace_back(PadGlyph::Circle, S("common.back"));
            break;
        case UpdateStage::ConfirmDownload:
            if (download_url_.empty()) {
                paragraph(body(), S("update.no_url"), kText, 6);
                hints = {{PadGlyph::Circle, S("common.back")}};
            } else {
                paragraph(body(), S.fmt("update.confirm_download", {{"url", download_url_}}), kText, 6);
                hints = {{PadGlyph::Cross, S("update.download")}, {PadGlyph::Circle, S("common.cancel")}};
            }
            break;
        case UpdateStage::Downloading:
            download_rendered_ = true;
            paragraph(body(), S("update.downloading"), kText, 2);
            paragraph(small(), download_url_, kDim, 2);
            break;
        case UpdateStage::DownloadFail:
            paragraph(body(), S("update.download_failed"), kWarn, 2);
            if (download_result_.error == "http_status")
                paragraph(small(), S.fmt("update.error.http_status", {{"file", download_result_.file}, {"status", std::to_string(download_result_.http_status)}}), kDim, 3);
            else paragraph(small(), reason_text(download_result_.error), kDim, 4);
            if (!download_result_.detail.empty()) paragraph(small(), S.fmt("update.error.detail", {{"d", download_result_.detail}}), kDim, 2);
            hints = {{PadGlyph::Cross, S("common.back")}};
            break;
        case UpdateStage::ConfirmRollback:
            paragraph(body(), S("update.confirm_rollback"), kText, 4);
            hints = {{PadGlyph::Cross, S("update.rollback")}, {PadGlyph::Circle, S("common.cancel")}};
            break;
        case UpdateStage::DoneOk:
        case UpdateStage::DoneFail: {
            // Je Datei, die versucht wurde: Erfolg oder Fehler. Nur Regeln: wie bisher.
            if (rules_attempted_) {
                if (update_result_.ok) {
                    paragraph(body(), S.fmt(update_was_rollback_ ? "update.rolled_back" : "update.installed", {{"v", update_result_.new_version}}), kOk, 2);
                    paragraph(small(), S("update.next"), kDim, 2);
                    if (update_result_.error == "reload_failed") paragraph(small(), S("update.reload_failed"), kWarn, 3);
                    if (!update_result_.backup_path.empty()) paragraph(small(), S.fmt("update.backup_path", {{"path", update_result_.backup_path}}), kDim, 3);
                } else {
                    paragraph(body(), S("update.failed"), kWarn, 2);
                    paragraph(small(), reason_text(update_result_.error), kDim, 4);
                }
            }
            if (codes_attempted_) {
                if (codes_result_.ok) {
                    paragraph(body(), S.fmt(update_was_rollback_ ? "update.codes_rolled_back" : "update.codes_installed", {{"v", codes_result_.new_version}}), kOk, 2);
                    if (!codes_result_.backup_path.empty()) paragraph(small(), S.fmt("update.backup_path", {{"path", codes_result_.backup_path}}), kDim, 3);
                    if (codes_result_.error == "reload_failed") paragraph(small(), S("update.reload_failed"), kWarn, 3);
                } else {
                    paragraph(body(), S("update.codes_failed"), kWarn, 2);
                    paragraph(small(), reason_text(codes_result_.error), kDim, 4);
                }
            }
            hints = {{PadGlyph::Cross, S("common.back")}};
            break;
        }
    }
    draw_hints(c, hints);
}

int App::error_scroll_max() const {
    const medic::ErrorCode* e = current_error();
    return e ? max_first_row(error_rows(*e, lang_, err_ctx_)) : 0;
}

void App::draw_error_codes(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    title_icon(c, Icon::Book, kTintOrange, S("errors.title"));
    const int n = static_cast<int>(errors_.codes.size());
    if (n == 0) {
        glass_panel(c, M, 260, W - 2 * M, 300, 20);
        body().draw(c, M + 40, 300, S("errors.empty"), kWarn, W - 2 * M - 80);
        int y = 360;
        for (const auto& l : wrap_text(small(), S("errors.empty_sub"), W - 2 * M - 80, 6)) {
            small().draw(c, M + 40, y, l, kDim);
            y += small().line_height() + 4;
        }
        draw_hints(c, {{PadGlyph::Circle, S("common.back")}});
        return;
    }
    const int last = std::min(n, err_top_ + kErrVisible);
    text_right(c, small(), W - M, 148, S.fmt("findings.range", {{"from", std::to_string(err_top_ + 1)}, {"to", std::to_string(last)}, {"n", std::to_string(n)}}), kDim);

    const int cw = W - 2 * M, ch = 76, gap = 10, y0 = 200;
    int y = y0;
    for (int i = err_top_; i < last; ++i, y += ch + gap) {
        const auto& e = errors_.codes[static_cast<std::size_t>(i)];
        card(c, M, y, cw, ch, i == err_sel_);
        const int ty = y + (ch - body().line_height()) / 2;
        draw_icon(c, e.level == "doc" ? Icon::Ok : Icon::Info, M + 52, y + ch / 2, 40, level_color(e), level_color(e));
        body().draw(c, M + 94, ty, e.id, kText);
        const std::string level = S("errors.level." + e.level);
        const int lw = text_right(c, small(), M + cw - 32, y + (ch - small().line_height()) / 2, level, level_color(e));
        const int tx = M + 94 + 250;
        body().draw(c, tx, ty, elide(body(), pick_text(lang_, e.title_de, e.title_en, "error_codes", e.id, "title"), M + cw - 32 - lw - 28 - tx), kDim);
    }
    if (n > kErrVisible) {  // Scrollleiste
        const int track_h = kErrVisible * (ch + gap) - gap;
        const int thumb_h = std::max(40, track_h * kErrVisible / n);
        const int thumb_y = y0 + (track_h - thumb_h) * err_top_ / std::max(n - kErrVisible, 1);
        c.fill_round_rect(W - 64, y0, 8, track_h, 4, kPanel);
        c.fill_round_rect(W - 64, thumb_y, 8, thumb_h, 4, kDim);
    }
    if (err_input_) {
        draw_error_input(c);
        draw_hints(c, {{PadGlyph::UpDown, S("errors.search.digit")}, {PadGlyph::Cross, S("errors.search.take")}, {PadGlyph::LeftRight, S("errors.search.lr")},
                       {PadGlyph::Shoulders, S("errors.search.group")}, {PadGlyph::Triangle, S("errors.search.show")}, {PadGlyph::Circle, S("common.back")}});
        return;
    }
    small().draw(c, M + 8, H - 138, elide(small(), S("errors.readonly"), cw - 16), kDim);

    std::vector<std::pair<PadGlyph, std::string>> hints = {{PadGlyph::UpDown, S("common.select")}};
    if (n > kErrVisible) hints.emplace_back(PadGlyph::Shoulders, S("common.page"));
    hints.emplace_back(PadGlyph::Cross, S("common.open"));
    hints.emplace_back(PadGlyph::Square, S("errors.search"));
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

// Eingabefeld unter der Liste: Gruppe, dann die Ziffern (eingegebene gefuellt, die gerade gewaehlte mit Rahmen) und der Treffer.
void App::draw_error_input(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    const int cw = W - 2 * M, py = H - 194, ph = 76;
    glass_panel(c, M, py, cw, ph, 20);
    c.stroke_round_rect(M, py, cw, ph, 20, 2, kAccent);
    const int fy = py + 12, fh = 52;
    const std::string g = err_group_ == 0 ? S("errors.search.group.all") : std::string(kErrGroups[err_group_]);
    int x = M + 28;
    c.fill_round_rect(x, fy, 120, fh, 12, kPanelHi);
    body().draw(c, x + (120 - body().width(g)) / 2, fy + (fh - body().line_height()) / 2, g, kTintOrange);
    x += 136;
    if (err_group_ != kErrGroupCount - 1) {
        body().draw(c, x, fy + (fh - body().line_height()) / 2, "-", kDim);
        x += 28;
    }
    const int cells = error_input_max(), cell_w = 52;
    for (int i = 0; i < cells; ++i, x += cell_w + 8) {
        const bool typed = i < static_cast<int>(err_typed_.size()), cur = i == static_cast<int>(err_typed_.size());
        c.fill_round_rect(x, fy, cell_w, fh, 10, typed ? kPanelHi : kBg);
        if (cur) c.stroke_round_rect(x, fy, cell_w, fh, 10, 3, kAccent);
        std::string ch;
        if (typed) ch = std::string(1, err_typed_[static_cast<std::size_t>(i)]);
        else if (cur) ch = std::string(1, error_alphabet()[err_digit_]);
        if (!ch.empty()) body().draw(c, x + (cell_w - body().width(ch)) / 2, fy + (fh - body().line_height()) / 2, ch, typed ? kText : kAccent);
    }
    const int idx = error_match();
    const std::string res = idx >= 0 ? S.fmt("errors.search.match", {{"id", errors_.codes[static_cast<std::size_t>(idx)].id}}) : S("errors.search.nomatch");
    text_right(c, body(), M + cw - 28, fy + (fh - body().line_height()) / 2, res, idx >= 0 ? kOk : kWarn);
}

void App::draw_error_detail(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    const medic::ErrorCode* e = current_error();
    if (!e) return;
    const int cw = W - 2 * M, n = static_cast<int>(errors_.codes.size());

    // Kopf: Code, Herkunft der Angaben (Sony-Seite oder Community), Kurztitel, Position
    draw_icon_badge(c, Icon::Book, M, 124, 60, kTintOrange);
    title().draw(c, M + 80, 126, e->id, kText);
    const std::string level = S("errors.level." + e->level);
    const int bw = small().width(level) + 24;
    draw_badge(c, W - M - bw, 138, level, level_color(*e));
    std::string pos = err_from_finding_ ? std::string() : S.fmt("errors.position", {{"i", std::to_string(err_sel_ + 1)}, {"n", std::to_string(n)}});
    if (reported_error_ == e->id) pos += (pos.empty() ? "" : " · ") + S("errors.in_report");
    const int pos_w = text_right(c, small(), W - M, 204, pos, reported_error_ == e->id ? kOk : kDim);
    body().draw(c, M + 80, 196, elide(body(), pick_text(lang_, e->title_de, e->title_en, "error_codes", e->id, "title"), std::min(cw - 300, cw - 80 - pos_w - 32)), kDim);

    // Text: Zeilen ab err_scroll_, soweit sie in das Panel passen
    glass_panel(c, M, kErrPanelY, cw, kErrPanelH, 20);
    const auto rows = error_rows(*e, lang_, err_ctx_);
    const int max_first = max_first_row(rows);
    const int first = std::clamp(err_scroll_, 0, max_first);
    int y = kErrPanelY + kErrPadY;
    const int y_end = y + kErrAvail;
    for (std::size_t i = static_cast<std::size_t>(first); i < rows.size(); ++i) {
        const ErrRow& r = rows[i];
        const int h = row_height(r);
        if (y + h > y_end) break;
        if (r.label && i + 1 < rows.size() && y + h + row_height(rows[i + 1]) > y_end) break;  // Ueberschrift nicht allein am Rand
        const Font& f = r.small ? small() : body();
        if (!r.marker.empty()) f.draw(c, M + kErrPadX, y + r.gap, r.marker, kDim);
        f.draw(c, M + kErrPadX + r.indent, y + r.gap, r.text, r.col);
        y += h;
    }
    if (max_first > 0) {  // Scrollleiste im Panel
        const int track_h = kErrAvail, nrows = static_cast<int>(rows.size());
        const int thumb_h = std::max(40, track_h * (nrows - max_first) / std::max(nrows, 1));
        const int thumb_y = kErrPadY + kErrPanelY + (track_h - thumb_h) * first / max_first;
        c.fill_round_rect(M + cw - 24, kErrPanelY + kErrPadY, 8, track_h, 4, kPanelHi);
        c.fill_round_rect(M + cw - 24, thumb_y, 8, thumb_h, 4, kDim);
    }
    small().draw(c, M + 8, kErrPanelY + kErrPanelH + 4, elide(small(), S("errors.readonly"), cw - 16), kDim);

    std::vector<std::pair<PadGlyph, std::string>> hints;
    if (max_first > 0) hints.emplace_back(PadGlyph::UpDown, S("errors.scroll"));
    if (n > 1 && !err_from_finding_) hints.emplace_back(PadGlyph::Shoulders, S("common.browse"));
    hints.emplace_back(PadGlyph::Square, S("errors.hint_source"));
    hints.emplace_back(PadGlyph::Triangle, S(reported_error_ == e->id ? "errors.report_remove" : "errors.report_add"));
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

// QR-Code der Quelle: Die Konsole kann keine Adresse oeffnen, das Handy liest sie. PS5 Medic ruft sie nie selbst auf.
void App::draw_error_source(Canvas& c) const {
    const auto& S = Strings::get(lang_);
    const medic::ErrorCode* e = current_error();
    if (!e) return;
    const auto sources = error_sources(*e);
    const int idx = std::clamp(err_src_, 0, static_cast<int>(sources.size()) - 1);
    title_icon(c, Icon::Book, kTintOrange, S("errors.source_title"), 132);
    small().draw(c, M + 4, 192, e->id, kDim);

    const int px0 = M, py0 = 230, pw = 880, pad = 36, tw = pw - 2 * pad;
    glass_panel(c, px0, py0, pw, 700, 20);
    int y = py0 + 30;
    small().draw(c, px0 + pad, y, S.fmt("errors.source_of", {{"i", std::to_string(idx + 1)}, {"n", std::to_string(sources.size())}}), kDim);
    y += small().line_height() + 14;
    for (const auto& l : wrap_text(body(), sources[static_cast<std::size_t>(idx)], tw, 8)) {
        body().draw(c, px0 + pad, y, l, kText);
        y += body().line_height() + 4;
    }
    y += 26;
    for (const auto& l : wrap_text(small(), S("errors.source_scan"), tw, 5)) {
        small().draw(c, px0 + pad, y, l, kDim);
        y += small().line_height() + 4;
    }

    const int ax = 1036, ay = 150, aw = 788, ah = 800;
    if (!src_qr_ok_) {
        glass_panel(c, ax, ay + 80, aw, 240, 20);
        body().draw(c, ax + pad, ay + 140, S("errors.source_qr_failed"), kWarn, aw - 2 * pad);
    } else {
        draw_qr_code(c, src_qr_, ax, ay, aw, ah);
    }
    std::vector<std::pair<PadGlyph, std::string>> hints;
    if (sources.size() > 1) hints.emplace_back(PadGlyph::Shoulders, S("common.browse"));
    hints.emplace_back(PadGlyph::Circle, S("common.back"));
    draw_hints(c, hints);
}

}  // namespace medic::ui
