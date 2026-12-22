// SPDX-License-Identifier: GPL-3.0-or-later
// Zeilen fuer das Absturzprotokoll des Dienstes (ps5/service_main.cpp): Text und Zahlen in einen festen Puffer, ohne malloc und ohne stdio, damit der
// Signalhandler sie gefahrlos benutzen kann (ein Absturz mitten in malloc oder fprintf wuerde sonst im Handler haengen). Reine Funktionen, am PC getestet.
#pragma once

#include <cstddef>
#include <cstdint>

namespace medic {

class CrashLine {
public:
    CrashLine(char* buf, std::size_t cap) : buf_(buf), cap_(cap) {}

    CrashLine& text(const char* s) {
        while (s && *s) put(*s++);
        return *this;
    }
    // Hexzahl mit fester Stellenzahl (fuehrende Nullen), Kleinbuchstaben
    CrashLine& hex(std::uint64_t v, int digits = 16) {
        for (int i = digits - 1; i >= 0; --i) put("0123456789abcdef"[(v >> (4 * i)) & 15]);
        return *this;
    }
    // Dezimalzahl mit Vorzeichen
    CrashLine& dec(std::int64_t v) {
        std::uint64_t u = static_cast<std::uint64_t>(v);
        if (v < 0) {
            put('-');
            u = 0 - u;
        }
        char tmp[20];
        int n = 0;
        do {
            tmp[n++] = static_cast<char>('0' + u % 10);
            u /= 10;
        } while (u != 0);
        while (n > 0) put(tmp[--n]);
        return *this;
    }
    // Haengt den Zeilenumbruch an (immer, auch wenn der Puffer voll war: das letzte Zeichen wird dann ersetzt) und gibt die Laenge zurueck
    std::size_t finish() {
        if (cap_ == 0) return 0;
        if (n_ >= cap_) n_ = cap_ - 1;
        buf_[n_++] = '\n';
        return n_;
    }

private:
    void put(char c) {
        if (n_ + 1 < cap_) buf_[n_++] = c;  // ein Platz bleibt fuer den Zeilenumbruch
    }
    char* buf_;
    std::size_t cap_;
    std::size_t n_ = 0;
};

}  // namespace medic
