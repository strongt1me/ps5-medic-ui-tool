// SPDX-License-Identifier: GPL-3.0-or-later
// Gemeinsame Helfer der Bildschirme von App (ui/src/app*.cpp): Masse, Farben, Schriften, Zeichenhilfen, Texte der Fehlercodes.
// Nur fuer ui/src; kein Teil der oeffentlichen Schnittstelle. Veraenderlich sind nur kLine, kText, kDim (Kontrast) und g_utc_offset_min
// (Zeitzone); sie sind in app.cpp definiert.
#pragma once

#include "medic_ui/app.hpp"
#include "medic_ui/font.hpp"
#include "medic_ui/icons.hpp"
#include "medic/core_l10n.hpp"
#include "medic/core_messages.hpp"
#include "medic/history.hpp"
#include <algorithm>
#include <cstdio>
#include <iterator>
#include <cmath>

namespace medic::ui::app_detail {


// Dateigroesse kurz und lesbar (1,2 KB / 3,4 MB); nur fuer die Sicherungs-Anzeige.
inline std::string format_bytes(std::uint64_t b) {
    char buf[32];
    if (b < 1024) std::snprintf(buf, sizeof buf, "%u B", static_cast<unsigned>(b));
    else if (b < 1024ull * 1024) std::snprintf(buf, sizeof buf, "%.1f KB", static_cast<double>(b) / 1024.0);
    else std::snprintf(buf, sizeof buf, "%.1f MB", static_cast<double>(b) / (1024.0 * 1024.0));
    return buf;
}

inline std::string backup_line(const Strings& S, const medic::BackupInfo& b) {
    using K = medic::BackupInfo::Kind;
    switch (b.kind) {
        case K::Copy: return S.fmt("fixprev.bk_copy", {{"size", format_bytes(b.bytes)}});
        case K::Created: return S("fixprev.bk_created");
        case K::Chmod: return S("fixprev.bk_chmod");
        case K::Moved: break;
    }
    return S("fixprev.bk_move");
}


constexpr int W = App::kWidth, H = App::kHeight, M = 96;
// Zeilen der Einstellungen (Reihenfolge von oben nach unten)
enum SettingsRow { kSetLang, kSetSize, kSetContrast, kSetZone, kSetAutostart, kSetRuleDl, kSetRuleHint, kSetNetTest, kSetSource, kSetHidden, kSetBackups, kSetRows };

constexpr int kRepVisible = 5, kListVisible = 6, kHidVisible = 5, kHistVisible = 6, kErrVisible = 8, kChkRows = 7, kChkBigH = 124, kChkToggleH = 64, kChkRowH = 76, kCmpVisible = 13, kGameVisible = 8;
// Spiel-Detail: Gruende je Seite; in grosser Schrift sind die Karten hoeher, dann passen nur vier ueber die Hinweisleiste
inline int gd_visible() { return Font::large() ? 4 : 5; }

const Color kBg = rgb(14, 18, 24), kPanel = rgb(23, 29, 38), kPanelHi = rgb(33, 42, 56);
extern Color kLine;  // Linien, unbenutzte Schaltflaechen (Einstellung Kontrast: heller)
extern Color kText, kDim;  // Text, Nebentext (Einstellung Kontrast: heller)
const Color kAccent = rgb(76, 154, 255);

// Einstellung "Kontrast: Hoch": hellere Nebentexte und Linien (Normal: die Grundfarben oben). Wird vor jedem Zeichnen gesetzt.
inline void apply_contrast(bool high) {
    kDim = high ? rgb(208, 216, 227) : rgb(141, 153, 168);
    kText = high ? rgb(255, 255, 255) : rgb(232, 237, 242);
    kLine = high ? rgb(98, 112, 134) : rgb(42, 52, 66);
}

// Einstellung "Zeitzone": Versatz zu UTC in Minuten, nur fuer die Anzeige in der App.
extern int g_utc_offset_min;
inline std::string utc_label() {
    if (g_utc_offset_min == 0) return "UTC";
    const int a = g_utc_offset_min < 0 ? -g_utc_offset_min : g_utc_offset_min;
    char buf[24];
    std::snprintf(buf, sizeof buf, "UTC%c%02d:%02d", g_utc_offset_min < 0 ? '-' : '+', a / 60, a % 60);
    return buf;
}
const Color kCrit = rgb(255, 92, 92), kWarn = rgb(255, 179, 71), kInfo = rgb(92, 184, 255), kOk = rgb(76, 208, 138);

inline const Font& body() { return Font::get(Font::Id::Body); }
inline const Font& small() { return Font::get(Font::Id::Small); }
inline const Font& title() { return Font::get(Font::Id::Title); }

inline Color sev_color(medic::Severity s) {
    switch (s) {
        case medic::Severity::Critical: return kCrit;
        case medic::Severity::Warning: return kWarn;
        case medic::Severity::Info: break;
    }
    return kInfo;
}

inline const char* sev_key(medic::Severity s) {
    switch (s) {
        case medic::Severity::Critical: return "sev.critical";
        case medic::Severity::Warning: return "sev.warning";
        case medic::Severity::Info: break;
    }
    return "sev.info";
}

// Fixes mit der Endung "_hint" aendern nichts, sie zeigen nur eine Anleitung (z. B. fix_image_nesting_hint).
inline bool is_hint_fix(const std::string& id) { return id.size() > 5 && id.compare(id.size() - 5, 5, "_hint") == 0; }

// Rueckgaengig geht bei abgeschlossenen Fixes und bei abgebrochenen ("incomplete": die Engine rollt sie zurueck).
inline bool undoable(const std::string& state) { return state == "applied" || state == "incomplete"; }

// "20261108T120000Z" -> "2026-11-08 12:00 UTC"
// Anzeigename eines Titels: der Name aus den Metadaten, sonst eine Beschreibung statt der nackten Kennung (Spiel bzw. Systemanwendung).
template <class Str>
inline std::string game_label(const Str& S, const medic::GameInfo& g) {
    if (!g.name.empty() && g.name != g.titleid) return g.name;
    const std::string pre = g.titleid.substr(0, 4);
    return S(pre == "PPSA" || pre == "CUSA" || pre == "FAKE" ? "title.unknown_game" : "title.system_app");
}

// Tag "20261108" oder "2026-11-08" -> "08.11.2026" (Deutsch), "08/11/2026" (fr/it/es), "2026-11-08" (Englisch).
inline std::string pretty_day(const std::string& ts, Lang lang) {
    const bool dashed = ts.size() >= 10 && ts[4] == '-' && ts[7] == '-';
    if (!dashed && ts.size() < 8) return ts;
    const std::string y = ts.substr(0, 4), m = dashed ? ts.substr(5, 2) : ts.substr(4, 2), d = dashed ? ts.substr(8, 2) : ts.substr(6, 2);
    if (lang == Lang::De) return d + "." + m + "." + y;
    if (lang == Lang::En) return y + "-" + m + "-" + d;
    return d + "/" + m + "/" + y;
}

inline std::string pretty_ts(const std::string& ts0, Lang lang) {
    if (ts0.size() >= 15 && ts0[8] == 'T') {
        const std::string ts = medic::shift_timestamp(ts0, g_utc_offset_min);
        return pretty_day(ts, lang) + " " + ts.substr(9, 2) + ":" + ts.substr(11, 2) + " " + utc_label();
    }
    return ts0;
}

inline int draw_badge(Canvas& c, int x, int y, const std::string& label, Color col) {
    const int w = small().width(label) + 24;
    const int h = std::max(34, small().line_height() + 7);  // grosse Schrift: Marke etwas hoeher
    c.fill_round_rect(x, y, w, h, 8, col);
    small().draw(c, x + 12, y + (h - small().line_height()) / 2 + 1, label, kBg);
    return w;
}

inline int text_right(Canvas& c, const Font& f, int right, int y, const std::string& s, Color col) {
    const int w = f.width(s);
    f.draw(c, right - w, y, s, col);
    return w;
}

// Code-Eingabe der Fehlercodes: Gruppe (Vorsilbe) und die Ziffern in der Mitte (CE-107863-5 -> 107863; 0x80268001 -> 80268001).
const char* const kErrGroups[] = {"", "CE", "NP", "NW", "WS", "WV", "0x"};
constexpr int kErrGroupCount = 7;
inline bool is_hex_id(const std::string& id) { return id.size() > 2 && id[0] == '0' && id[1] == 'x'; }
inline std::string error_key(const std::string& id) { return is_hex_id(id) ? id.substr(2) : (id.size() >= 9 ? id.substr(3, 6) : std::string()); }

inline Color rgba(unsigned r, unsigned g, unsigned b, unsigned a);

// Glasfeld ohne Auswahl: fuer Statusfelder und Flaechen
inline void glass_panel(Canvas& c, int x, int y, int w, int h, int r) {
    c.fill_glass(x, y, w, h, r, rgba(60, 90, 140, 90), rgba(10, 18, 34, 195));
    c.fill_rect(x + r, y + 1, std::max(w - 2 * r, 0), 1, rgba(255, 255, 255, 50));
    c.stroke_round_rect(x, y, w, h, r, 2, rgba(130, 180, 255, 70));
}

inline void card(Canvas& c, int x, int y, int w, int h, bool selected) {
    if (selected) c.glow(x + w / 2, y + h / 2, std::max(w, h) * 2 / 3, kAccent, 36);  // weicher Schein um die gewaehlte Karte
    // Glas: durchscheinender Verlauf (oben heller), feine Lichtkante oben, helle Umrandung; die gewaehlte Karte ist blauer und leuchtet
    c.fill_glass(x, y, w, h, 16, selected ? rgba(70, 120, 210, 150) : rgba(60, 90, 140, 105), selected ? rgba(18, 36, 84, 205) : rgba(10, 18, 34, 195));
    c.fill_rect(x + 18, y + 1, std::max(w - 36, 0), 1, rgba(255, 255, 255, selected ? 90 : 55));
    c.stroke_round_rect(x, y, w, h, 16, selected ? 3 : 2, selected ? rgba(150, 205, 255, 235) : rgba(130, 180, 255, 70));
}

inline Color rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return (a << 24) | (r << 16) | (g << 8) | b; }

const Color kTintBlue = rgb(76, 154, 255), kTintViolet = rgb(167, 139, 250), kTintTeal = rgb(45, 212, 191), kTintOrange = rgb(251, 146, 60),
            kTintSlate = rgb(125, 146, 178), kTintGreen = rgb(76, 208, 138), kTintPink = rgb(244, 114, 182);

inline Icon sev_icon(medic::Severity s) {
    switch (s) {
        case medic::Severity::Critical: return Icon::Critical;
        case medic::Severity::Warning: return Icon::Warning;
        case medic::Severity::Info: break;
    }
    return Icon::Info;
}

// Symbol und Farbe je Selbsttest (nach der ID; unbekannte bekommen ein Haeckchen-Brett)
inline std::pair<Icon, Color> test_look(const std::string& id) {
    if (id == "sw.storage.mounts") return {Icon::Drive, kTintTeal};
    if (id == "hw.sensors.plausible") return {Icon::Thermometer, kTintOrange};
    if (id == "sw.db.headers") return {Icon::Database, kTintViolet};
    if (id == "sw.files.sanity") return {Icon::File, kTintBlue};
    if (id == "hw.storage.read_throughput") return {Icon::Gauge, kTintTeal};
    if (id == "sw.net.local") return {Icon::Wifi, kTintBlue};
    if (id == "hw.thermal.short_soak") return {Icon::Flame, kTintOrange};
    if (id == "hw.mem.userland_pattern") return {Icon::Chip, kTintViolet};
    if (id == "hw.storage.write_verify") return {Icon::Pencil, kTintPink};
    if (id == "hw.pad.buttons") return {Icon::Pad, kTintGreen};
    if (id == "hw.display.pattern") return {Icon::Display, kTintGreen};
    return {Icon::Checklist, kTintSlate};
}

inline Icon status_icon(medic::TestStatus st) {
    switch (st) {
        case medic::TestStatus::Passed: return Icon::Ok;
        case medic::TestStatus::Warn: return Icon::Warning;
        case medic::TestStatus::Failed:
        case medic::TestStatus::Error: return Icon::Critical;
        case medic::TestStatus::Skipped:
        case medic::TestStatus::Cancelled: return Icon::Skip;
        default: break;
    }
    return Icon::Circle;
}

// Titel mit Symbolfeld davor (Bildschirmtitel bei y = 130); liefert die x-Position des Textes
inline int title_icon(Canvas& c, Icon icon, Color tint, const std::string& text, int y = 130) {
    draw_icon_badge(c, icon, M, y - 4, 64, tint);
    title().draw(c, M + 88, y, text, kText);
    return M + 88;
}

// Herzschlaglinie: Verlauf einer Welle ueber [x0, x0 + width], phase verschiebt sie (fuer die Bewegung)
inline std::vector<std::pair<float, float>> ecg_points(float x0, float width, float base, float amp, float period, float phase) {
    static const float tpl[][2] = {{0.00f, 0}, {0.28f, 0}, {0.33f, -0.14f}, {0.38f, 0}, {0.45f, 0}, {0.48f, 0.2f}, {0.53f, -1.0f}, {0.58f, 0.6f}, {0.62f, 0}, {0.74f, 0}, {0.80f, -0.26f}, {0.86f, 0}, {1.00f, 0}};
    auto wave = [&](float t) {
        t -= std::floor(t);
        for (int i = 0; i + 1 < 13; ++i)
            if (t <= tpl[i + 1][0]) return tpl[i][1] + (tpl[i + 1][1] - tpl[i][1]) * (t - tpl[i][0]) / (tpl[i + 1][0] - tpl[i][0]);
        return 0.0f;
    };
    std::vector<std::pair<float, float>> pts;
    for (float x = 0; x <= width; x += 3.0f) pts.emplace_back(x0 + x, base + amp * wave((x + phase) / period));
    return pts;
}

// Hintergrund: senkrechter Verlauf mit zwei weichen Lichtflecken, mit Raster-Dithering, damit es keine sichtbaren Stufen gibt (8 Bit je Farbe)
inline void build_background(Canvas& bg, const Canvas* image) {
    static const int bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    struct Glow {
        float cx, cy, r, cr, cg, cb, a;
    };
    const int w = bg.width(), h = bg.height();
    const Glow glows[2] = {{static_cast<float>(w - 160), 40.0f, 620.0f, 40, 96, 190, 0.20f}, {120.0f, static_cast<float>(h - 60), 520.0f, 60, 50, 140, 0.12f}};
    const float top[3] = {18, 25, 38}, bottom[3] = {9, 12, 18};
    for (int y = 0; y < h; ++y) {
        const float ty = static_cast<float>(y) / static_cast<float>(h - 1);
        for (int x = 0; x < w; ++x) {
            float col[3];
            for (int k = 0; k < 3; ++k) col[k] = top[k] + (bottom[k] - top[k]) * ty;
            for (const auto& g : glows) {
                const float dx = static_cast<float>(x) - g.cx, dy = static_cast<float>(y) - g.cy;
                if (dx > g.r || dx < -g.r || dy > g.r || dy < -g.r) continue;  // ausserhalb des Quadrats um den Lichtfleck: kein Einfluss
                const float t = std::sqrt(dx * dx + dy * dy) / g.r;  // statt std::hypot (auf der Konsole sehr langsam, der Aufbau kostete 1,8 s)
                if (t >= 1.0f) continue;
                const float f = (1.0f - t) * (1.0f - t) * g.a;
                col[0] += (g.cr - col[0]) * f;
                col[1] += (g.cg - col[1]) * f;
                col[2] += (g.cb - col[2]) * f;
            }
            if (image) {
                // Bild unter den einfachen Verlauf mischen: insgesamt abgedunkelt, am oberen Rand (Titelzeile) und links noch etwas mehr, damit
                // Titel, Beschriftungen und Karten lesbar bleiben; die hellen Kanten der Konsole links werden so zu einem Schimmer.
                const Color px = image->at(x, y);
                const float ix = static_cast<float>((px >> 16) & 0xFF), iy = static_cast<float>((px >> 8) & 0xFF), iz = static_cast<float>(px & 0xFF);
                const float fx = static_cast<float>(x) / static_cast<float>(w - 1);
                float mix = 0.62f;
                mix *= 1.0f - 0.45f * std::clamp(1.0f - fx * 2.2f, 0.0f, 1.0f);        // links (Konsole) zurueckhaltender
                mix *= 1.0f - 0.60f * std::clamp(1.0f - static_cast<float>(y) / 300.0f, 0.0f, 1.0f);  // oben (Titelzeile, Kopf der Listen)
                mix *= 1.0f - 0.35f * std::clamp((static_cast<float>(y) - static_cast<float>(h - 140)) / 140.0f, 0.0f, 1.0f);  // unten (Hinweisleiste)
                {  // das Wappen des Bildes (Sechseck, Herzschlaglinie, Werkzeuge, Ring; oben in der Mitte) wird ganz ausgeblendet: Das Startbild zeichnet sein
                   // eigenes Emblem, und beide lagen versetzt uebereinander (doppelte Linien); auf den Listen laege es hinter Titelzeilen und Koepfen.
                    const float ex = (static_cast<float>(x) - 962.0f) / 470.0f, ey = (static_cast<float>(y) - 250.0f) / 290.0f;
                    const float e = std::sqrt(ex * ex + ey * ey);
                    if (e < 1.0f) mix *= std::clamp((e - 0.75f) / 0.25f, 0.0f, 1.0f);  // innen kein Bild, am Rand weich zurueck; ausserhalb der Ellipse ist e >= 1
                }
                {  // der Ladering unten links (gehoert zum Startbild-Entwurf) liegt sonst als stoerender Kreis hinter Kacheln und Hinweisleiste
                    const float rx = (static_cast<float>(x) - 160.0f) / 135.0f, ry = (static_cast<float>(y) - 942.0f) / 105.0f;
                    const float r = std::sqrt(rx * rx + ry * ry);
                    if (r < 1.0f) mix *= std::clamp((r - 0.70f) / 0.30f, 0.0f, 1.0f);
                }
                const float dim = 0.60f;
                col[0] += (ix * dim - col[0]) * mix;
                col[1] += (iy * dim - col[1]) * mix;
                col[2] += (iz * dim - col[2]) * mix;
            }
            const float d = static_cast<float>(bayer[y & 3][x & 3]) / 16.0f;  // 0 .. 0.94
            auto q = [&](float v) { return static_cast<unsigned>(std::clamp(v + d, 0.0f, 255.0f)); };
            bg.put(x, y, rgb(q(col[0]), q(col[1]), q(col[2])));
        }
    }
}

// ---- Fehlercodes: Textzeilen der Detailansicht ---------------------------------
// Der Text eines Codes wird in Zeilen zerlegt, die per Hoch/Runter gescrollt werden. Nichts wird gekuerzt: Schritte und
// Hinweise wie "vorher Daten sichern" duerfen nie abgeschnitten werden.
constexpr int kErrPanelY = 250, kErrPanelH = 690, kErrPadY = 22, kErrPadX = 36, kErrBar = 28;
constexpr int kErrTextW = W - 2 * M - 2 * kErrPadX - kErrBar;
constexpr int kErrAvail = kErrPanelH - 2 * kErrPadY;  // Hoehe des Textbereichs im Panel
constexpr int kStepIndent = 64;                       // Platz fuer die Nummer vor einem Schritt

struct ErrRow {
    std::string text, marker;  // marker: Nummer bzw. "-" vor der ersten Zeile eines Schritts/Hinweises
    bool small = false;
    Color col = 0;
    int indent = 0, gap = 0;   // gap: Abstand ueber der Zeile (zwischen Abschnitten)
    bool label = false;        // Abschnittsueberschrift: steht nie allein am unteren Rand
};

inline int row_height(const ErrRow& r) { return (r.small ? small() : body()).line_height() + 4 + r.gap; }

// Text einer Kontextzeile: ctx.<kind> mit den Werten der Zeile.
inline std::string format_ctx(const Strings& S, const ContextLine& l) {
    std::string s = S("ctx." + l.kind);
    for (const auto& [name, value] : l.args) {
        const std::string token = "{" + name + "}";
        for (std::size_t pos = s.find(token); pos != std::string::npos; pos = s.find(token, pos + value.size())) s.replace(pos, token.size(), value);
    }
    return s;
}

// Text in der Sprache der Oberflaeche: de/en stehen in den Daten selbst, fr/it/es in der Ueberlagerung (ui/src/i18n.cpp, Knowledge),
// Englisch dort, wo ein Eintrag fehlt.
inline std::string pick_text(Lang lang, const std::string& de, const std::string& en, const char* section, const std::string& id, const char* field) {
    if (lang == Lang::De) return de;
    if (lang == Lang::En) return en;
    const std::string* t = Knowledge::get(lang).text(section, id, field);
    return t ? *t : en;
}

inline const std::vector<std::string>& pick_list(Lang lang, const std::vector<std::string>& de, const std::vector<std::string>& en, const char* section, const std::string& id,
                                          const char* field) {
    if (lang == Lang::De) return de;
    if (lang == Lang::En) return en;
    const std::vector<std::string>* t = Knowledge::get(lang).list(section, id, field);
    return t && t->size() == en.size() ? *t : en;
}

inline std::vector<ErrRow> error_rows(const medic::ErrorCode& e, Lang lang, const CodeContext& ctx) {
    const auto& S = Strings::get(lang);
    std::vector<ErrRow> rows;
    auto label = [&](const std::string& text, int gap) {
        ErrRow r{text, "", true, kDim, 0, gap};
        r.label = true;
        rows.push_back(r);
    };
    auto paragraph = [&](const std::string& text, bool small_font, Color col, const std::string& marker, int indent) {
        const auto lines = wrap_text(small_font ? small() : body(), text, kErrTextW - indent);
        for (std::size_t i = 0; i < lines.size(); ++i) rows.push_back({lines[i], i == 0 ? marker : std::string(), small_font, col, indent, 0});
    };

    label(S("detail.explanation"), 0);
    paragraph(pick_text(lang, e.text_de, e.text_en, "error_codes", e.id, "text"), false, kText, "", 0);

    label(S("errors.steps"), 18);
    const auto& steps = pick_list(lang, e.steps_de, e.steps_en, "error_codes", e.id, "steps");
    if (steps.empty()) paragraph(S("errors.steps_none"), false, kDim, "", 0);
    for (std::size_t i = 0; i < steps.size(); ++i) paragraph(steps[i], false, kText, std::to_string(i + 1) + ".", kStepIndent);

    const auto& notes = pick_list(lang, e.notes_de, e.notes_en, "error_codes", e.id, "notes");
    if (!notes.empty()) {
        label(S("errors.notes"), 18);
        for (const auto& n : notes) paragraph(n, false, kText, "-", kStepIndent);
    }

    if (!e.context.empty()) {  // Angaben der Konsole aus dem letzten Check-up (nur lesen)
        label(S("errors.live"), 18);
        if (!ctx.available) paragraph(S("errors.live_none"), false, kDim, "", 0);
        else
            for (const auto& l : ctx.lines) paragraph(format_ctx(S, l), false, kText, "-", kStepIndent);
    }

    if (e.level == "community") {
        label(S("errors.community"), 18);
        paragraph(S("errors.community_note"), false, kWarn, "", 0);
    }

    label(S("detail.source"), 18);
    paragraph(e.source, true, kText, "", 0);
    for (const auto& s : e.more_sources) {
        label(S("errors.source_more"), 8);
        paragraph(s, true, kText, "", 0);
    }
    label(S("errors.checked"), 8);
    paragraph(e.checked, true, kText, "", 0);
    return rows;
}

// Kleinster Zeilenindex, ab dem der Rest noch in den Textbereich passt: weiter zu scrollen ist sinnlos.
inline int max_first_row(const std::vector<ErrRow>& rows) {
    int h = 0, first = static_cast<int>(rows.size());
    while (first > 0 && h + row_height(rows[static_cast<std::size_t>(first - 1)]) <= kErrAvail) h += row_height(rows[static_cast<std::size_t>(--first)]);
    return first;
}

// QR-Code schwarz auf weiss mit Ruhezone von 4 Modulen (wie fuer Scanner noetig), mittig im Feld (ax, ay, aw, ah).
inline void draw_qr_code(Canvas& c, const medic::QrCode& qr, int ax, int ay, int aw, int ah) {
    const int quiet = 4, modules = qr.size + 2 * quiet;
    const int px = std::clamp(std::min(aw, ah) / modules, 3, 9);
    const int side = modules * px, ox = ax + (aw - side) / 2, oy = ay + (ah - side) / 2;
    const Color white = rgb(255, 255, 255), black = rgb(0, 0, 0);
    c.fill_rect(ox, oy, side, side, white);
    for (int row = 0; row < qr.size; ++row)
        for (int col = 0; col < qr.size;) {
            if (!qr.dark(col, row)) {
                ++col;
                continue;
            }
            int run = 1;
            while (qr.dark(col + run, row)) ++run;
            c.fill_rect(ox + (quiet + col) * px, oy + (quiet + row) * px, run * px, px, black);
            col += run;
        }
}

// Quelle des Eintrags und weitere Quellen, in dieser Reihenfolge.
inline std::vector<std::string> error_sources(const medic::ErrorCode& e) {
    std::vector<std::string> v = {e.source};
    v.insert(v.end(), e.more_sources.begin(), e.more_sources.end());
    return v;
}

// Index des ersten Fehlercodes im Text (Muster XX-123456-1, z. B. CE-108262-9), den das Nachschlagewerk kennt; sonst -1.
inline int find_error_index(const medic::ErrorCodeSet& set, const std::string& text) {
    auto upper = [](char c) { return c >= 'A' && c <= 'Z'; };
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    constexpr std::size_t kLen = 11;
    for (std::size_t i = 0; i + kLen <= text.size(); ++i) {
        const char* s = text.c_str() + i;
        bool ok = upper(s[0]) && upper(s[1]) && s[2] == '-' && s[9] == '-' && digit(s[10]);
        for (int k = 3; ok && k < 9; ++k) ok = digit(s[k]);
        if (ok && i > 0 && (upper(text[i - 1]) || digit(text[i - 1]))) ok = false;  // mitten in einem laengeren Wort
        if (ok && i + kLen < text.size() && (digit(text[i + kLen]) || text[i + kLen] == '-')) ok = false;
        if (!ok) continue;
        const std::string id = text.substr(i, kLen);
        for (std::size_t j = 0; j < set.codes.size(); ++j)
            if (set.codes[j].id == id) return static_cast<int>(j);
    }
    return -1;
}

inline Color level_color(const medic::ErrorCode& e) { return e.level == "doc" ? kOk : kWarn; }


// Check-up-Verlauf: Zeilen der Liste (erste Zeile = neuester Check-up, dann die Klapp-Zeile, dann die frueheren)
inline int chk_row_count(int n, bool expanded) { return n <= 1 ? n : (expanded ? n + 1 : 2); }
inline int chk_entry_of_row(int row, int n) { return row == 0 ? 0 : (row == 1 && n > 1 ? -1 : row - 1); }

// Sechseck (Spitze oben) mit Mittelpunkt (cx, cy) und Umkreisradius r: Zeilenfuellung, die Kante wird mit einer Linie nachgezeichnet
inline void fill_hex(Canvas& c, int cx, int cy, int r, Color col) {
    const float k = 1.7320508f;  // sqrt(3)
    for (int dy = -r; dy <= r; ++dy) {
        const int ady = dy < 0 ? -dy : dy;
        const float half = ady * 2 <= r ? k * static_cast<float>(r) / 2.0f : (static_cast<float>(r) - static_cast<float>(ady)) * k;
        const int hw = static_cast<int>(half);
        if (hw > 0) c.fill_rect(cx - hw, cy + dy, 2 * hw, 1, col);
    }
}

inline void stroke_hex(Canvas& c, int cx, int cy, int r, float width, Color col) {
    std::vector<std::pair<float, float>> pts;
    for (int i = 0; i <= 6; ++i) {
        const float a = (-90.0f + 60.0f * static_cast<float>(i)) * 3.14159265f / 180.0f;
        pts.emplace_back(static_cast<float>(cx) + static_cast<float>(r) * std::cos(a), static_cast<float>(cy) + static_cast<float>(r) * std::sin(a));
    }
    c.stroke_polyline(pts, width, col);
}

// Emblem wie im Startbild: Leuchtfleck, Herzschlaglinie links und rechts, Sechseck mit Kreuz
inline void draw_emblem(Canvas& c, int cx, int cy, int r) {
    c.glow(cx, cy, r * 3, rgb(40, 120, 255), 110);
    const Color line = rgba(90, 190, 255, 150);
    // rechts die Welle, links ihr Spiegelbild (vorher war die linke Welle verschoben: Spitzen in 457 und 312 Pixel Abstand)
    auto right = ecg_points(static_cast<float>(cx + 90), 470.0f, static_cast<float>(cy), 46.0f, 420.0f, 0.0f);
    auto left = right;
    for (auto& p : left) p.first = 2.0f * static_cast<float>(cx) - p.first;
    c.stroke_polyline(left, 4, line);
    c.stroke_polyline(right, 4, line);
    stroke_hex(c, cx, cy, r + 16, 2, rgba(90, 190, 255, 70));
    fill_hex(c, cx, cy, r, rgb(44, 160, 255));
    fill_hex(c, cx, cy, r - 9, rgb(9, 22, 50));
    stroke_hex(c, cx, cy, r - 9, 3, rgba(120, 210, 255, 160));
    const int a = r * 2 / 5, t = r / 3;  // Kreuz: Armlaenge und -dicke
    c.glow(cx, cy, r, rgb(70, 190, 255), 70);
    c.fill_round_rect(cx - t / 2, cy - a, t, 2 * a, t / 3, rgb(86, 196, 255));
    c.fill_round_rect(cx - a, cy - t / 2, 2 * a, t, t / 3, rgb(86, 196, 255));
}

}  // namespace medic::ui::app_detail
