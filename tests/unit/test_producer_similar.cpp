// SURGE PRODUCER: lo más parecido que ya sabe hacer, cuando una petición no se entiende.
#include <algorithm>
#include <cstdio>
#include <string>

#include "services/producer/similar.h"
#include "test_framework.h"

using surge::lang::Similar;
using surge::lang::similar;

namespace {

// En qué puesto sale una petición que contenga todas esas palabras (0: no sale entre las primeras).
size_t rank(const std::string& request, std::initializer_list<const char*> words) {
    const std::vector<Similar> s = similar(request, 12);
    for (size_t i = 0; i < s.size(); ++i)
        if (std::all_of(words.begin(), words.end(), [&](const char* w) { return s[i].phrase.find(w) != std::string::npos; })) return i + 1;
    return 0;
}

}  // namespace

TEST(producer_parecidas_lo_dicho_de_otra_manera) {
    // Dichas por gente que no lo había usado, tal como las escribió. Ninguna se entendía.
    struct Case {
        const char* said;
        std::initializer_list<const char*> want;
        size_t within;
    };
    const Case cases[] = {{"dale a grabar que me llego la inspiracion", {"grabar"}, 1},
                          {"se me oye mucho la respiradera cuando canto", {"respirar"}, 3},
                          {"dejame oir la voz solita un momentico", {"solo", "voz"}, 5},
                          {"esa guitarra me ta dando dolor de cabeza", {"guitarra", "me"}, 1},
                          {"la voz me quedo entrando tarde adelantala un tris", {"voz", "tarde"}, 3},
                          {"antes de que caiga el coro dejame un segundito de silencio", {"silencio", "antes", "coro"}, 2},
                          {"Poneme la voz más gruesa, como de man", {"voz", "mas gruesa"}, 1},
                          {"regalame la cancion en emepetres pa mandarla", {"emepetres"}, 1}};
    for (const Case& c : cases) {
        const size_t at = rank(c.said, c.want);
        CHECK(at > 0 && at <= c.within);
        if (at == 0 || at > c.within) std::printf("  «%s»: puesto %zu\n", c.said, at);
    }
}

TEST(producer_parecidas_con_la_pista_que_se_nombra) {
    // Lo que sabe de otra pista vale para esta, con su artículo.
    CHECK(rank("esa flauta me molesta un monton", {"la flauta", "molesta"}) > 0);
    for (const Similar& s : similar("el violin me ta matando", 12)) {
        CHECK(s.phrase.find("la violin") == std::string::npos);
        CHECK(s.phrase.find("guitarra") == std::string::npos);   // si nombra una, no se habla de otra
    }
    for (const Similar& s : similar("tumbame el puente que no me gusto", 12)) {
        CHECK(s.phrase.find("verso") == std::string::npos && s.phrase.find("intro") == std::string::npos);
        CHECK(s.phrase.find("la puente") == std::string::npos);
    }
}

TEST(producer_parecidas_sin_nada_que_decir) {
    CHECK(similar("").empty());
    CHECK(similar("¿?...").empty());
    const std::vector<Similar> s = similar("sube la voz", 5);
    CHECK(!s.empty() && s[0].phrase == "sube la voz" && s[0].score > 0.95f);
    CHECK(s.size() <= 5);
    for (size_t i = 1; i < s.size(); ++i) CHECK(s[i].score <= s[i - 1].score);
}
