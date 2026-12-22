// De lo que dice la persona («el segundo verso», «la línea 3», «donde dice te vi bailando») a las líneas de la canción, y la letra con eso cambiado.
#include <cstdlib>
#include <set>

#include "services/song/song_internal.h"

namespace surge::song {

namespace {

struct Place {
    std::string part, words;   // "Verso 2"; lo que va entre « »
    int nth = 0;               // la línea, desde 1; 0: todas
    bool whole = false;
};
Place readPlace(const std::string& where) {
    static const std::string open = "«", close = "»", line = "línea ";
    Place p;
    if (where == "Toda") return p.whole = true, p;
    if (where.rfind(open, 0) == 0) {
        const size_t end = where.rfind(close);
        return p.words = plainText(where.substr(open.size(), end == std::string::npos ? end : end - open.size())), p;
    }
    const std::string low = toUtf8(lowered(toText32(where)));
    if (const size_t at = low.find(line); at != std::string::npos) p.nth = std::atoi(low.c_str() + at + line.size());
    p.part = plainText(where.substr(0, std::min(where.find(','), low.rfind(line, 0) == 0 ? 0 : where.size())));
    return p;
}

// Dónde están esas palabras en una línea, en bytes. No importan mayúsculas, tildes ni signos.
bool spanOf(const std::string& row, const std::string& words, size_t& from, size_t& to) {
    std::string plain;
    std::vector<std::pair<size_t, size_t>> at;   // cada palabra de la línea
    std::vector<size_t> starts;                  // y dónde empieza en 'plain'
    for (size_t i = 0; i < row.size();) {
        const size_t j = std::min(row.find(' ', i), row.size());
        if (const std::string w = plainText(row.substr(i, j - i)); !w.empty()) starts.push_back(plain.size()), at.push_back({i, j}), plain += w + " ";
        i = j + 1;
    }
    for (size_t k = 0; k < at.size(); ++k) {
        if (plain.compare(starts[k], words.size() + 1, words + " ") != 0) continue;
        from = at[k].first;
        size_t last = k;
        while (last + 1 < at.size() && starts[last + 1] < starts[k] + words.size()) ++last;
        to = at[last].second;
        while (to > from && std::string(",.;:!?)").find(row[to - 1]) != std::string::npos) --to;
        return true;
    }
    return false;
}

std::vector<const SungLine*> linesOf(const Song& s) {
    std::vector<const SungLine*> v;
    std::set<std::string> seen;
    for (const VoicePart& p : s.parts)
        for (const SungLine& l : p.lines)
            if (!l.empty() && l.section >= 0 && size_t(l.section) < s.sections.size() && seen.insert(l.id).second) v.push_back(&l);
    std::stable_sort(v.begin(), v.end(), [](const SungLine* a, const SungLine* b) { return a->start() < b->start(); });
    return v;
}

}  // namespace

std::vector<std::string> findLines(const Song& s, const std::string& where) {
    const Place p = readPlace(where);
    std::vector<std::string> out;
    std::set<int> seen;
    int section = -1, n = 0;
    for (const SungLine* l : linesOf(s)) {
        size_t a = 0, b = 0;
        if (!p.words.empty()) {
            if (spanOf(l->line.text, p.words, a, b)) out.push_back(l->id);
            continue;
        }
        if (!p.part.empty()) {
            if (plainText(s.sections[size_t(l->section)].name) != p.part) continue;
            if (l->section != section) section = l->section, n = 0;   // en cada vuelta del estribillo se empieza a contar
        } else if (p.nth && !seen.insert(l->line.source).second) {
            continue;   // la línea 7 de la letra es una, aunque se cante tres veces
        }
        if (++n; !p.nth || n == p.nth) out.push_back(l->id);
    }
    return out;
}

std::string lyricsWith(const Song& s, const std::string& where, const std::string& text) {
    const Place p = readPlace(where);
    if (p.whole) return text;
    std::vector<std::string> rows = rowsOf(s.request.lyrics);
    std::set<std::pair<int, int>> blocks;   // de qué línea a qué línea de la letra
    bool changed = false;
    if (p.part.empty() || p.nth) {
        for (const std::string& id : findLines(s, where))
            for (const SungLine* l : linesOf(s))
                if (l->id == id) blocks.insert({l->line.source, l->line.source});
    } else {
        for (const LyricSection& x : readLyrics(s.request.lyrics, s.request.accent).sections)
            if (x.sameAs < 0 && !x.lines.empty() && plainText(x.title) == p.part) blocks.insert({x.lines.front().source, x.lines.back().source});
    }
    for (auto it = blocks.rbegin(); it != blocks.rend(); ++it) {
        const auto [first, last] = *it;
        if (first < 1 || size_t(last) > rows.size()) continue;
        std::string& row = rows[size_t(first) - 1];
        size_t a = 0, b = row.size();
        if (!p.words.empty() && !spanOf(row, p.words, a, b)) continue;
        row.replace(a, b - a, text);
        rows.erase(rows.begin() + first, rows.begin() + last);
        changed = true;
    }
    if (!changed) return {};
    std::string out;
    for (size_t i = 0; i < rows.size(); ++i) out += (i ? "\n" : "") + rows[i];
    return out;
}

}  // namespace surge::song
