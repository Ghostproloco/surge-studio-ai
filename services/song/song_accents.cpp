// Letras escritas deprisa, sin tildes: «corazon» se canta «co-ra-ZÓN» y no «co-RA-zon».
//
// Solo se ponen las que no dejan duda. Las palabras que existen de las dos maneras («paso», «hacia», «seria», «olvidaras») se
// quedan como vienen, salvo unas pocas que se aclaran con la palabra de detrás («tu me miras», «esta lloviendo»).
#include <algorithm>
#include <map>
#include <set>
#include <sstream>

#include "services/song/song_internal.h"

namespace surge::song {

namespace {

const char* const kAccented =
    // -ía, -ío, -úo y demás hiatos
    "día días mío mía míos mías tío tía tíos tías frío fría fríos frías enfrió vacío vacía vacíos río ríos sombrío rocío lío líos trío navío guía vía vías alegría melodía melodías "
    "poesía poesías fantasía fantasías compañía energía mayoría policía sangría bahía todavía habría había habían quería querías querían tenía tenías tenían podía podías decía "
    "decías sentía sentías vivía salía venía moría daría haría estaría podría podrías tendría diría querría gustaría encantaría creía creías traía caía reía oía oír reír sonreír "
    "sonrío confío envío raíz raíces país países maíz baúl ataúd ahí caído caída caídas leído oído oídos traído paraíso egoísta increíble creído caí leí reí creí oí sonreí traído "
    // agudas
    "adiós después jamás quizás quizá detrás atrás además demás compás quizás aquí allí así allá acá café cafés sofá sofás inglés francés interés través revés estrés portugués algún ningún reggaetón reguetón "
    "común champán capitán huracán volcán titán galán refrán imán afán jardín violín delfín calcetín chiquitín están también jamón según bebé ganarás "
    "seré será serás serán estaré estará estarás estarán iré irás irán iría irías iríamos veré verán vería verías daré dará darás darán haré hará harás harán diré dirás dirán podré podrá podrás querré querrás tendré tendrás "
    "murió sintió pidió siguió durmió mintió sirvió cayó oyó leyó creyó huyó "
    "pensé soñé encontré empecé recordé conté aposté volé rogué probé busqué toqué pagué jugué jugó llegó soñó pensó encontró empezó recordó "
    // llanas acabadas en consonante
    "fácil difícil débil útil inútil ágil frágil móvil árbol ángel lápiz cárcel azúcar carácter líder cáncer mártir dólar túnel álbum césped "
    // esdrújulas
    "lágrima lágrimas música músicas único única únicos únicas último última últimos últimas número números teléfono teléfonos película películas sábado sábados océano pájaro "
    "pájaros página páginas código códigos tráfico mágico mágica clásico clásica rápido rápida cámara cámaras máquina máquinas máscara máscaras sábana sábanas época éxito éxitos "
    "ídolo ídolos línea líneas jóvenes ángeles árboles dólares kilómetro kilómetros mínimo máximo próximo próxima íntimo íntima tímido tímida pálido pálida cálido cálida sólido "
    "húmedo húmeda pétalo pétalos relámpago relámpagos sótano semáforo químico química físico física lógico lógica típico típica romántico romántica fantástico fantástica "
    "eléctrico eléctrica automático plástico tóxico tóxica trágico víbora águila águilas fórmula brújula círculo círculos capítulo capítulos espectáculo héroe héroes éramos "
    "estábamos íbamos teníamos queríamos podíamos fuéramos lámpara lámparas cálculo oxígeno pólvora México pánico cómplice cómplices ánimo hígado mérito título títulos vértigo "
    "pérdida pérdidas búsqueda público crédito créditos médico "
    // órdenes con el pronombre pegado (las que acaban en -ame y -eme salen de una regla)
    "dámelo dámela dámelos dámelas dímelo dímela díselo dáselo póntelo póntela háztelo quítatelo quítatela cuéntamelo cuéntaselo quédate acércate pégate muévete cállate lárgate súbete "
    "bájate agárrate imagínate acuérdate olvídate siéntate levántate suéltate relájate mójate vístete atrévete piérdete métete duérmete enamórate despiértate entrégate entérate "
    "fíjate cuídate siéntete cásate báñate déjate párate ábrete tírate vuélvete búscate llévate quítate sácate míralo mírala míranos bésala bésalo déjalo déjala díganme escúchalo súbelo bájalo "
    "suéltalo suéltala tómalo tómala llévalo muévelo muévela báilalo báilala cántalo olvídalo olvídala búscalo búscala";

// Verbos: con su raíz y estos finales no hay otra palabra igual sin tilde. De los que acaban en -ar no se tocan «-aras», «-ara»
// ni «-aran», que también son «si me dejaras».
const char* const kImperfect =
    "hab ten quer pod dec sent viv sal ven mor cre tra ca re sab deb conoc perd dorm ped segu llov dol corr beb com ment exist parec aparec desaparec sonre escrib le sub volv pon "
    "entend aprend prend encend mord vend romp cog recog escog serv part repart merec ofrec crec abr sufr";
const char* const kFuture = "habr podr tendr querr sabr vendr pondr saldr dir har volver perder vivir morir pedir caer subir seguir sentir romper creer correr morder vender encender aprender entender "
                            "prometer dormir escribir conocer";
const char* const kFutureAr = "dar estar amar dejar olvidar cambiar gustar encantar llevar esperar buscar llamar llorar matar besar bailar cantar pagar jurar quedar ganar llegar recordar encontrar gritar tomar "
                              "bajar robar rezar guardar regresar intentar brillar volar";
const char* const kPast = "perd sal viv volv part romp conoc aprend sub escrib crec corr mord vend encend prend promet com beb dol llov ofrec aparec desaparec parec nac cog recog escog abr descubr decid "
                          "sufr merec exist repart";

Text plainWord(const Text& w) {
    Text o;
    for (char32_t c : w) o += plainOf(c);
    return o;
}

const std::map<Text, Text>& accented() {
    static const std::map<Text, Text> k = [] {
        std::map<Text, Text> m;
        std::istringstream in(kAccented);
        for (std::string w; in >> w;) {
            const Text t = lowered(toText32(w));
            m.emplace(plainWord(t), t);
        }
        const auto forms = [&](const char* stems, std::initializer_list<const char*> ends) {
            std::istringstream roots(stems);
            for (std::string w; roots >> w;)
                for (const char* e : ends) {
                    const Text t = toText32(w + e);
                    m.emplace(plainWord(t), t);
                }
        };
        forms(kImperfect, {"ía", "ías", "ían", "íamos"});
        forms(kFuture, {"é", "ás", "á", "án", "ía", "ías", "ían", "íamos"});
        forms(kFutureAr, {"é", "ía", "ías", "ían", "íamos"});
        forms(kPast, {"ió"});
        return m;
    }();
    return k;
}

bool endsWith(const std::string& w, const char* tail) {
    const std::string t = tail;
    return w.size() > t.size() && w.compare(w.size() - t.size(), t.size(), t) == 0;
}

Text withAccent(Text w, size_t i) {
    w[i] = w[i] == U'a' ? U'á' : w[i] == U'e' ? U'é' : w[i] == U'i' ? U'í' : w[i] == U'o' ? U'ó' : U'ú';
    return w;
}
bool vowel(char32_t c) { return c == U'a' || c == U'e' || c == U'i' || c == U'o' || c == U'u'; }

// Vocal que lleva el acento en el grupo anterior a 'end' («suelt|ame»: la e). npos si no hay ninguna.
size_t vowelBefore(const Text& w, size_t end) {
    size_t i = end;
    // La u de «gue» y «que» no suena.
    if (i >= 2 && w[i - 1] == U'u' && (w[i - 2] == U'g' || w[i - 2] == U'q')) i -= 2;
    while (i > 0 && !vowel(w[i - 1])) --i;
    if (i == 0) return Text::npos;
    const bool pair = i >= 2 && vowel(w[i - 2]) && (w[i - 1] == U'i' || w[i - 1] == U'u') && w[i - 2] != U'i' && w[i - 2] != U'u';   // «báilame»
    return pair ? i - 2 : i - 1;
}

// Finales que siempre llevan tilde.
Text byEnding(const Text& low, const std::string& key) {
    const size_t n = low.size();
    // «perdi», «marroqui»: casi todo lo que acaba en consonante e i es agudo.
    static const std::set<std::string> plainI = {"casi", "taxi", "bici", "mini", "kiwi", "cursi", "safari", "yogui", "bikini", "biquini", "sexi", "hobbi", "grafiti", "confeti", "espagueti", "mami", "papi",
                                                 "dandi", "poni", "wifi", "hifi", "martini", "tsunami", "salami", "chuli", "guiri", "titi", "champi", "cuchi", "michi", "mishi", "sushi", "mochi", "bambi",
                                                 "gucci", "audi", "ferrari", "maserati", "bugatti", "lamborghini", "armani", "miami", "cali", "bali", "messi", "nairobi", "capri", "javi", "rafi", "toni", "dani",
                                                 "leti", "trini", "lili", "juli", "yuli", "mimi", "paqui", "santi", "beni", "yeni", "deli", "heavi", "spaguetti", "paparazzi", "jacuzzi", "origami", "maxi",
                                                 "multi", "anti", "semi", "kili", "pili", "kawasaki", "suzuki", "ducati", "wasabi", "campari", "jordi", "mari", "loli", "conchi", "yoli", "nani", "tuti", "cani", "pani", "fulani", "bondi", "zombi", "rali", "penalti", "dubi"};
    if (n >= 4 && low[n - 1] == U'i' && !vowel(low[n - 2]) && !plainI.count(key) && std::any_of(low.begin(), low.end() - 1, vowel)) return withAccent(low, n - 1);
    // «mirandote», «queriendola»
    for (const char* tail : {"me", "te", "se", "lo", "la", "le", "nos", "los", "las", "les"})
        for (const char* mid : {"ando", "endo"})
            if (endsWith(key, (std::string(mid) + tail).c_str())) return withAccent(low, n - std::string(tail).size() - 4);
    static const std::set<std::string> plainAbamos = {"acabamos", "grabamos", "trabamos", "alabamos"};
    if (endsWith(key, "abamos") && !plainAbamos.count(key)) return withAccent(low, n - 6);
    if (endsWith(key, "ieramos")) return withAccent(low, n - 6);
    // «estais», «quereis»
    if (n >= 5 && (endsWith(key, "ais") || endsWith(key, "eis")) && !vowel(low[n - 4]) && std::any_of(low.begin(), low.end() - 4, vowel)) return withAccent(low, n - 3);
    // «vamonos», «besemonos»
    if (n >= 7 && endsWith(key, "monos") && vowel(low[n - 6])) return withAccent(low, n - 6);
    // «besame», «sueltame», «quiereme»
    static const std::set<std::string> plainMe = {"infame", "derrame", "madame", "salame", "reclame", "programe", "exclame", "aclame", "difame", "inflame", "extreme", "creme", "supreme", "blasfeme", "proclame", "desparrame"};
    if (n >= 5 && (endsWith(key, "ame") || endsWith(key, "eme")) && !plainMe.count(key))
        if (const size_t at = vowelBefore(low, n - 3); at != Text::npos) return withAccent(low, at);
    return {};
}

}  // namespace

bool restoreAccent(Text& word, const Text& next) {
    const Text low = lowered(word);
    if (low != plainWord(low)) return false;   // ya trae su tilde (o diéresis)
    const std::string key = toUtf8(low);
    std::string then = plainText(toUtf8(next));
    if (then == "te" && lowered(next).find(U'é') != Text::npos) then = "té";   // «el té» no es «él te...»
    Text want;
    static const std::set<std::string> afterTu = {"me", "te", "y", "no", "eres", "sabes", "quieres", "tienes", "estas", "ya", "lo", "le", "nos", "que", "siempre", "nunca", "tambien",
                                                  "vas", "haces", "dices", "puedes", "vienes", "sigues", "crees", "piensas", "bailas", "miras", "solo", "sola", "si"},
                                       afterEl = {"me", "te", "no", "se", "ya", "es", "era", "lo", "la"},
                                       afterEsta = {"", "bien", "mal", "aqui", "ahi", "alli", "alla", "conmigo", "contigo", "en", "muy", "tan", "mas", "con", "por", "para", "pa", "a", "al",
                                                    "claro", "loco", "loca", "solo", "sola", "listo", "lista", "que", "lejos", "cerca", "todo", "vivo", "viva", "dentro", "fuera"};
    if (key == "tu" && afterTu.count(then)) want = U"tú";
    else if (key == "el" && afterEl.count(then)) want = U"él";
    else if (key == "mi" && (then == "me" || then == "no")) want = U"mí";
    else if ((key == "esta" || key == "estas") && (afterEsta.count(then) || endsWith(then, "ando") || endsWith(then, "endo"))) want = key == "esta" ? U"está" : U"estás";
    else if (const auto it = accented().find(low); it != accented().end()) want = it->second;
    else if (low.size() >= 5 && (endsWith(key, "cion") || endsWith(key, "sion") || endsWith(key, "azon") || endsWith(key, "ajon") || endsWith(key, "ejon") || endsWith(key, "illon") ||
                                 endsWith(key, "alcon") || endsWith(key, "incon") || endsWith(key, "adron") || endsWith(key, "atron") || endsWith(key, "abron") || endsWith(key, "aton") ||
                                 endsWith(key, "amion") || endsWith(key, "avion") || endsWith(key, "elon") || endsWith(key, "alon") || endsWith(key, "olchon") || endsWith(key, "ucion"))) {
        want = low;
        want[want.size() - 2] = U'ó';
    } else want = byEnding(low, key);
    if (want.empty() || want.size() != low.size()) return false;
    for (size_t i = 0; i < word.size(); ++i) word[i] = isUpper(word[i]) ? upperOf(want[i]) : want[i];
    return true;
}

}  // namespace surge::song
