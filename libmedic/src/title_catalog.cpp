// SPDX-License-Identifier: GPL-3.0-or-later
#include "medic/title_catalog.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string_view>

extern "C" {
#include "libdeflate/libdeflate.h"
}

namespace medic {

namespace {

constexpr std::size_t kMaxText = 16u << 20;  // die echte Liste hat etwa 2,3 MB
constexpr std::size_t kMaxFile = 8u << 20;

std::string_view id_of(const std::string& text, std::uint32_t start) {
    const std::size_t tab = text.find('\t', start);
    return std::string_view(text).substr(start, tab == std::string::npos ? 0 : tab - start);
}

std::mutex g_mutex;
std::shared_ptr<const TitleCatalog> g_catalog;

}  // namespace

bool TitleCatalog::load_packed(const std::string& bytes) {
    if (bytes.size() < 9 || bytes.compare(0, 4, "MTL1") != 0) return false;
    const auto* u = reinterpret_cast<const unsigned char*>(bytes.data());
    const std::size_t len = std::size_t(u[4]) | (std::size_t(u[5]) << 8) | (std::size_t(u[6]) << 16) | (std::size_t(u[7]) << 24);
    if (len == 0 || len > kMaxText) return false;
    std::string text(len, '\0');
    libdeflate_decompressor* d = libdeflate_alloc_decompressor();
    if (!d) return false;
    std::size_t got = 0;
    const auto rc = libdeflate_zlib_decompress(d, bytes.data() + 8, bytes.size() - 8, text.data(), len, &got);
    libdeflate_free_decompressor(d);
    if (rc != LIBDEFLATE_SUCCESS || got != len) return false;
    return load_text(std::move(text));
}

bool TitleCatalog::load_text(std::string text) {
    if (text.size() > kMaxText) return false;
    text_ = std::move(text);
    rows_.clear();
    for (std::size_t pos = 0; pos < text_.size();) {
        std::size_t end = text_.find('\n', pos);
        if (end == std::string::npos) end = text_.size();
        const std::size_t tab = text_.find('\t', pos);
        if (text_[pos] != '#' && tab != std::string::npos && tab > pos && tab < end) rows_.push_back(static_cast<std::uint32_t>(pos));
        pos = end + 1;
    }
    // Die Liste kommt sortiert; sicherheitshalber selbst sortieren (Binaersuche)
    std::stable_sort(rows_.begin(), rows_.end(), [&](std::uint32_t a, std::uint32_t b) { return id_of(text_, a) < id_of(text_, b); });
    return !rows_.empty();
}

std::string TitleCatalog::find(const std::string& id) const {
    if (id.empty()) return {};
    const auto it = std::lower_bound(rows_.begin(), rows_.end(), id, [&](std::uint32_t row, const std::string& key) { return id_of(text_, row) < key; });
    if (it == rows_.end() || id_of(text_, *it) != id) return {};
    const std::size_t start = text_.find('\t', *it) + 1;
    std::size_t end = text_.find('\n', start);
    if (end == std::string::npos) end = text_.size();
    std::string name = text_.substr(start, end - start);
    while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
    return name;
}

void set_title_catalog(std::shared_ptr<const TitleCatalog> catalog) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_catalog = std::move(catalog);
}

std::shared_ptr<const TitleCatalog> title_catalog() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_catalog;
}

bool load_title_catalog_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string bytes;
    char buf[65536];
    while (in.read(buf, sizeof buf) || in.gcount() > 0) {
        bytes.append(buf, static_cast<std::size_t>(in.gcount()));
        if (bytes.size() > kMaxFile) return false;
    }
    auto c = std::make_shared<TitleCatalog>();
    if (!c->load_packed(bytes)) return false;
    set_title_catalog(std::move(c));
    return true;
}

}  // namespace medic
