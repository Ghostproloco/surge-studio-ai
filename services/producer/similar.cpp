#include "services/producer/similar.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <sstream>
#include <string_view>
#include <unordered_map>

#include "services/producer/producer.h"

namespace surge::lang {

namespace {

constexpr char kKnown[] =
#include "services/producer/known_phrases.inc"
    ;

using Words = std::vector<std::string>;

// De qué se habla. «Baja la guitarra» y «baja el piano» son la misma petición: se comparan sin la pista y después se pone la que se ha nombrado.
struct Noun {
    const char* word;
    const char* article;
    bool part;   // una parte de la canción, y no una pista
};
constexpr Noun kNouns[] = {
    {"voz", "la", false}, {"dobles", "los", false}, {"coros", "los", false}, {"adlibs", "los", false}, {"beat", "el", false}, {"bajo", "el", false}, {"guitarra", "la", false}, {"piano", "el", false},
    {"bombo", "el", false}, {"caja", "la", false}, {"charles", "el", false}, {"bateria", "la", false}, {"melodia", "la", false}, {"sinte", "el", false}, {"flauta", "la", false}, {"violin", "el", false},
    {"violines", "los", false}, {"cuerdas", "las", false}, {"acordes", "los", false}, {"percusion", "la", false}, {"base", "la", false}, {"musica", "la", false}, {"instrumental", "la", false}, {"voces", "las", false},
    {"palmas", "las", false}, {"hats", "los", false}, {"trompeta", "la", false}, {"organo", "el", false},
    {"intro", "la", true}, {"verso", "el", true}, {"estrofa", "la", true}, {"estribillo", "el", true}, {"coro", "el", true}, {"puente", "el", true}, {"final", "el", true}, {"outro", "el", true}};
const Noun* noun(const std::string& w) {
    for (const Noun& n : kNouns)
        if (w == n.word) return &n;
    return nullptr;
}

Words split(const std::string& text) {
    std::istringstream in(text);
    Words w;
    for (std::string x; in >> x;) w.push_back(x);
    return w;
}
// Sin signos, y con las pistas y las partes cambiadas por su hueco.
Words blanked(const Words& words) {
    Words out;
    for (const std::string& w : words) {
        const Noun* const n = noun(w);
        out.push_back(n ? n->part ? "@p" : "@t" : w);
    }
    return out;
}
std::string clean(const std::string& text) {
    std::string t = producerNormalize(text);
    for (char& c : t)
        if (!std::isalnum(static_cast<unsigned char>(c))) c = ' ';
    return t;
}

constexpr uint64_t kSeed = 1469598103934665603ull;
uint64_t hashed(std::string_view s, uint64_t h) {
    for (const char c : s) h = (h ^ uint8_t(c)) * 1099511628211ull;
    return h;
}
// Las palabras y sus parejas, y los trozos de tres a cinco letras de cada una: lo primero acierta con lo que se dice y lo segundo perdona cómo se escribe.
using Counts = std::array<std::vector<std::pair<uint64_t, float>>, 2>;
Counts features(const Words& words) {
    Counts c;
    for (size_t i = 0; i < words.size(); ++i) {
        c[0].push_back({hashed(words[i], kSeed), 1.0f});
        if (i + 1 < words.size()) c[0].push_back({hashed(words[i + 1], hashed(" ", hashed(words[i], kSeed))), 1.0f});
        if (words[i][0] == '@') continue;
        const std::string w = " " + words[i] + " ";
        for (size_t n = 3; n <= 5; ++n)
            for (size_t k = 0; k + n <= w.size(); ++k) c[1].push_back({hashed(std::string_view(w).substr(k, n), kSeed + n), 1.0f});
    }
    for (auto& v : c) {   // las repetidas, juntas
        std::sort(v.begin(), v.end());
        size_t n = 0;
        for (size_t i = 0; i < v.size(); ++i)
            if (n && v[n - 1].first == v[i].first) v[n - 1].second += 1;
            else v[n++] = v[i];
        v.resize(n);
    }
    return c;
}

struct Index {
    struct Hit {
        uint32_t phrase;
        float weight;
    };
    struct Feature {
        float rare = 0;          // cuánto dice que salga
        std::vector<Hit> hits;   // en qué frases sale
    };
    Words phrases;
    std::array<std::unordered_map<uint64_t, Feature>, 2> known;

    Index() {
        std::istringstream in(kKnown);
        for (std::string line; std::getline(in, line);)
            if (!line.empty()) phrases.push_back(line);
        std::vector<Counts> all;
        for (const std::string& p : phrases) all.push_back(features(blanked(split(p))));
        for (size_t kind = 0; kind < 2; ++kind) {
            for (const Counts& c : all)
                for (const auto& [f, n] : c[kind]) known[kind][f].rare += 1;
            for (auto& [f, x] : known[kind]) x.rare = std::log((1 + float(phrases.size())) / (1 + x.rare)) + 1;
            for (size_t i = 0; i < all.size(); ++i)
                for (const auto& [f, w] : weighed(all[i][kind], kind)) known[kind][f].hits.push_back({uint32_t(i), w});
        }
    }
    // Lo que se repite pesa algo más, lo raro mucho más, y al final todas las frases valen lo mismo sea cual sea su largo.
    std::vector<std::pair<uint64_t, float>> weighed(const std::vector<std::pair<uint64_t, float>>& counts, size_t kind) const {
        std::vector<std::pair<uint64_t, float>> v;
        float sum = 0;
        for (const auto& [f, n] : counts)
            if (const auto it = known[kind].find(f); it != known[kind].end()) {
                const float w = (1 + std::log(n)) * it->second.rare;
                v.push_back({f, w});
                sum += w * w;
            }
        for (auto& x : v) x.second /= std::max(1e-6f, std::sqrt(sum));
        return v;
    }
};

// Pone en una frase conocida las pistas y las partes de la petición, con su artículo. "" si no casan.
std::string filled(const std::string& phrase, const Words& request) {
    Words w = split(phrase);
    for (const bool part : {false, true}) {
        std::vector<const Noun*> asked, has;
        for (const std::string& x : request)
            if (const Noun* const n = noun(x); n && n->part == part && std::find(asked.begin(), asked.end(), n) == asked.end()) asked.push_back(n);
        for (const std::string& x : w)
            if (const Noun* const n = noun(x); n && n->part == part) has.push_back(n);
        if (asked.empty()) continue;   // no ha dicho cuál: la de la frase, si está
        if (has.size() != asked.size()) return {};   // «la voz me tapa la guitarra» no se rellena con una sola
        size_t at = 0;
        for (size_t i = 0; i < w.size(); ++i) {
            const Noun* const n = noun(w[i]);
            if (!n || n->part != part) continue;
            const Noun* const to = asked[at++];
            if (to == n) continue;
            const bool many = std::string_view(n->article).size() == 3, wants = std::string_view(to->article).size() == 3;
            if (many != wants) return {};   // «los coros tapa»: mejor no
            w[i] = to->word;
            if (i == 0) continue;
            std::string& before = w[i - 1];
            const std::string right = to->article;
            if (before == "el" || before == "la" || before == "los" || before == "las") before = right;
            else if (before == "al" && right != "el") before = "a " + right;
            else if (before == "del" && right != "el") before = "de " + right;
        }
    }
    std::string out;
    for (const std::string& x : w) out += (out.empty() ? "" : " ") + x;
    return out;
}

}  // namespace

std::vector<Similar> similar(const std::string& request, size_t most) {
    static const Index index;
    const Words words = split(clean(request));
    if (words.empty()) return {};
    const Counts counts = features(blanked(words));
    constexpr float kShare[2] = {0.64f, 0.36f};
    std::vector<float> score(index.phrases.size(), 0.0f);
    for (size_t kind = 0; kind < 2; ++kind)
        for (const auto& [f, w] : index.weighed(counts[kind], kind))
            for (const Index::Hit& h : index.known[kind].at(f).hits) score[h.phrase] += kShare[kind] * w * h.weight;
    std::vector<uint32_t> order(score.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = uint32_t(i);
    const size_t keep = std::min(order.size(), most * 3);
    std::partial_sort(order.begin(), order.begin() + long(keep), order.end(), [&](uint32_t a, uint32_t b) { return score[a] != score[b] ? score[a] > score[b] : a < b; });
    std::vector<Similar> out;
    for (size_t i = 0; i < keep && out.size() < most; ++i) {
        const std::string p = filled(index.phrases[order[i]], words);
        if (!p.empty() && std::none_of(out.begin(), out.end(), [&](const Similar& s) { return s.phrase == p; })) out.push_back({p, score[order[i]]});
    }
    return out;
}

}  // namespace surge::lang
