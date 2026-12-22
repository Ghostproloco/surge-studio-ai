#include "services/lyrics/lyrics.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace surge::lyrics {

namespace {

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// "mm:ss", "mm:ss.x", "mm:ss.xx", "mm:ss.xxx" o "mm:ss:xx" -> segundos. false si no es un tiempo.
bool parseStamp(const std::string& t, double& secs) {
    size_t colon = t.find(':');
    if (colon == std::string::npos || colon == 0 || colon > 4) return false;  // mas de 9999 minutos: es otra cosa
    for (size_t i = 0; i < colon; ++i)
        if (!std::isdigit(static_cast<unsigned char>(t[i]))) return false;
    std::string rest = t.substr(colon + 1);
    size_t sep = rest.find_first_of(".:");
    std::string ss = rest.substr(0, sep), frac = sep == std::string::npos ? "" : rest.substr(sep + 1);
    if (ss.empty() || ss.size() > 2) return false;
    for (char c : ss)
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    for (char c : frac)
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    if (sep != std::string::npos && (frac.empty() || frac.size() > 3)) return false;
    const double sec = std::stod(ss);
    if (sec >= 60.0) return false;
    secs = std::stod(t.substr(0, colon)) * 60.0 + sec;
    if (!frac.empty()) secs += std::stod(frac) / std::pow(10.0, double(frac.size()));
    return true;
}

}  // namespace

std::vector<LyricLine> parse(const std::string& textIn, int sampleRate, std::string* title) {
    std::string text = textIn;
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF)
        text.erase(0, 3);
    std::vector<LyricLine> out;
    double offsetSec = 0.0;  // [offset:+ms]: positivo = la letra sale antes
    bool anyTimed = false, allTimed = true;
    std::istringstream in(text);
    std::string raw;
    while (std::getline(in, raw)) {
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        std::string line = trim(raw);
        std::vector<double> stamps;
        bool meta = false;
        // Marcas al principio de la linea.
        while (!line.empty() && line[0] == '[') {
            const size_t close = line.find(']');
            if (close == std::string::npos) break;
            const std::string tag = trim(line.substr(1, close - 1));
            double secs = 0;
            if (parseStamp(tag, secs)) {
                stamps.push_back(secs);
            } else {
                const size_t colon = tag.find(':');
                if (colon == std::string::npos || colon == 0) break;  // corchetes del propio texto
                std::string key = tag.substr(0, colon);
                for (char& c : key) c = char(std::tolower(static_cast<unsigned char>(c)));
                bool alpha = true;
                for (char c : key) alpha = alpha && std::isalpha(static_cast<unsigned char>(c));
                if (!alpha) break;
                const std::string val = trim(tag.substr(colon + 1));
                if (key == "offset") {
                    try {
                        offsetSec = std::stod(val) / 1000.0;
                    } catch (...) {
                    }
                } else if (key == "ti" && title) {
                    *title = val;
                }
                meta = true;
            }
            line = trim(line.substr(close + 1));
        }
        if (stamps.empty()) {
            if (meta && line.empty()) continue;  // solo datos ([ar:], [ti:], ...)
            out.push_back({-1, line});
            if (!line.empty()) allTimed = false;
            continue;
        }
        anyTimed = true;
        for (double s : stamps) {
            LyricLine l;
            l.time = std::max<int64_t>(0, int64_t(std::llround(s * sampleRate)));
            l.text = line;
            out.push_back(std::move(l));
        }
    }
    // Sin lineas vacias al principio ni al final.
    while (!out.empty() && out.back().time < 0 && out.back().text.empty()) out.pop_back();
    size_t first = 0;
    while (first < out.size() && out[first].time < 0 && out[first].text.empty()) ++first;
    out.erase(out.begin(), out.begin() + long(first));
    if (anyTimed && offsetSec != 0.0) {
        const int64_t off = int64_t(std::llround(offsetSec * sampleRate));
        for (auto& l : out)
            if (l.time >= 0) l.time = std::max<int64_t>(0, l.time - off);
    }
    if (anyTimed && allTimed) {
        // Lineas vacias sin tiempo entre lineas con tiempo: fuera (separadores de estrofa).
        out.erase(std::remove_if(out.begin(), out.end(), [](const LyricLine& l) { return l.time < 0; }), out.end());
        std::stable_sort(out.begin(), out.end(), [](const LyricLine& a, const LyricLine& b) { return a.time < b.time; });
    }
    return out;
}

std::string formatTime(int64_t samples, int sampleRate) {
    if (sampleRate <= 0) sampleRate = 48000;
    const int64_t cs = std::max<int64_t>(0, (samples * 100 + sampleRate / 2) / sampleRate);
    char buf[32];
    std::snprintf(buf, sizeof buf, "[%02lld:%02lld.%02lld]", static_cast<long long>(cs / 6000),
                  static_cast<long long>((cs / 100) % 60), static_cast<long long>(cs % 100));
    return buf;
}

std::string toLrc(const std::vector<LyricLine>& lines, int sampleRate, const std::string& title) {
    std::string out;
    if (!title.empty()) out += "[ti:" + title + "]\n";
    for (auto& l : lines) {
        if (l.time >= 0) out += formatTime(l.time, sampleRate);
        out += l.text;
        out += '\n';
    }
    return out;
}

std::string toText(const std::vector<LyricLine>& lines) {
    std::string out;
    for (auto& l : lines) {
        out += l.text;
        out += '\n';
    }
    return out;
}

int lineAt(const std::vector<LyricLine>& lines, int64_t pos) {
    int best = -1;
    for (int i = 0; i < int(lines.size()); ++i)
        if (lines[size_t(i)].time >= 0 && lines[size_t(i)].time <= pos) best = i;
    return best;
}

int nextWithText(const std::vector<LyricLine>& lines, int from) {
    for (int i = std::max(0, from); i < int(lines.size()); ++i)
        if (!lines[size_t(i)].text.empty()) return i;
    return -1;
}

}  // namespace surge::lyrics
