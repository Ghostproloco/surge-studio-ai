// Pruebas de la lectura de letras: sílabas, acentos, sinalefas, sonidos, rimas y partes. Los resultados esperados están
// contados a mano; no salen del programa.
#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "services/song/song.h"
#include "services/song/song_internal.h"
#include "song_letras.h"
#include "test_framework.h"

using namespace surge;
using namespace surge::song;

namespace {

// Compara lo leído con lo esperado y enseña lo que no casa.
void same(const std::string& what, const std::string& got, const std::string& want) {
    if (got == want) return;
    std::printf("  «%s»: sale «%s» y tenía que ser «%s»\n", what.c_str(), got.c_str(), want.c_str());
    CHECK(got == want);
}
std::string phonesOf(const Line& l) {
    std::string out;
    for (const Syllable& s : l.syllables) {
        if (!out.empty()) out += " · ";
        for (size_t i = 0; i < s.phones.size(); ++i) out += (i ? " " : "") + s.phones[i];
    }
    return out;
}
bool says(const std::vector<Notice>& v, NoticeKind k, const std::string& word) {
    return std::any_of(v.begin(), v.end(), [&](const Notice& n) { return n.kind == k && (n.word == word || n.text.find(word) != std::string::npos); });
}
std::string shape(const Lyrics& l) {
    std::string out;
    for (const LyricSection& s : l.sections) out += (out.empty() ? "" : ", ") + s.title + " " + std::to_string(s.lines.size());
    return out;
}

}  // namespace

TEST(letra_palabras_dificiles) {
    static const std::vector<std::pair<const char*, const char*>> k = {
        {"construcción", "cons-truc-CIÓN"}, {"instrumento", "ins-tru-MEN-to"}, {"transporte", "trans-POR-te"}, {"obstáculo", "obs-TÁ-cu-lo"}, {"abstracto", "abs-TRAC-to"},
        {"perspicaz", "pers-pi-CAZ"}, {"adscribir", "ads-cri-BIR"}, {"atleta", "a-TLE-ta"}, {"poeta", "po-E-ta"}, {"caos", "CA-os"}, {"héroe", "HÉ-ro-e"}, {"línea", "LÍ-ne-a"},
        {"aéreo", "a-É-re-o"}, {"país", "pa-ÍS"}, {"maíz", "ma-ÍZ"}, {"baúl", "ba-ÚL"}, {"búho", "BÚ-ho"}, {"ahora", "a-HO-ra"}, {"ahí", "a-HÍ"}, {"prohibido", "prohi-BI-do"},
        {"cohete", "co-HE-te"}, {"alcohol", "al-co-HOL"}, {"ciudad", "ciu-DAD"}, {"viuda", "VIU-da"}, {"cuídate", "CUÍ-da-te"}, {"construido", "cons-TRUI-do"}, {"jesuita", "je-SUI-ta"},
        {"guion", "GUION"}, {"rió", "RIÓ"}, {"río", "RÍ-o"}, {"reía", "re-Í-a"}, {"leído", "le-Í-do"}, {"oír", "o-ÍR"}, {"sonreír", "son-re-ÍR"}, {"confíes", "con-FÍ-es"},
        {"averiguáis", "a-ve-ri-GUÁIS"}, {"buey", "BUEY"}, {"reyes", "RE-yes"}, {"hoy", "HOY"}, {"pingüino", "pin-GÜI-no"}, {"vergüenza", "ver-GÜEN-za"}, {"guitarra", "gui-TA-rra"},
        {"química", "QUÍ-mi-ca"}, {"murciélago", "mur-CIÉ-la-go"}, {"periódico", "pe-RIÓ-di-co"}, {"rápidamente", "RÁ-pi-da-MEN-te"}, {"fácilmente", "FÁ-cil-MEN-te"}, {"cállate", "CÁ-lla-te"},
        {"devuélvemelo", "de-VUÉL-ve-me-lo"}, {"carácter", "ca-RÁC-ter"}, {"examen", "e-XA-men"}, {"excelente", "ex-ce-LEN-te"}, {"éxito", "É-xi-to"}, {"taxi", "TA-xi"},
        {"psicólogo", "psi-CÓ-lo-go"}, {"acción", "ac-CIÓN"}, {"innato", "in-NA-to"}, {"perenne", "pe-REN-ne"}, {"enrollar", "en-ro-LLAR"}, {"alrededor", "al-re-de-DOR"},
        {"subrayar", "sub-ra-YAR"}, {"sublime", "su-BLI-me"}, {"ocre", "O-cre"}, {"ruido", "RUI-do"}, {"aún", "a-ÚN"}, {"sauce", "SAU-ce"}, {"estadounidense", "es-ta-dou-ni-DEN-se"},
        {"desahogo", "de-sa-HO-go"}, {"deshielo", "des-HIE-lo"}, {"huella", "HUE-lla"}, {"nerviosa", "ner-VIO-sa"}, {"violento", "vio-LEN-to"}, {"bendiciones", "ben-di-CIO-nes"},
        {"callejón", "ca-lle-JÓN"}, {"enciendo", "en-CIEN-do"}, {"suave", "SUA-ve"}, {"juez", "JUEZ"}, {"reunión", "reu-NIÓN"}, {"increíble", "in-cre-Í-ble"}, {"transeúnte", "tran-se-ÚN-te"},
        {"veintidós", "vein-ti-DÓS"}, {"ciempiés", "ciem-PIÉS"}, {"despiértate", "des-PIÉR-ta-te"}, {"corazón", "co-ra-ZÓN"}, {"reloj", "re-LOJ"}, {"árbol", "ÁR-bol"}, {"útil", "Ú-til"},
        {"volumen", "vo-LU-men"}, {"crisis", "CRI-sis"}, {"lunes", "LU-nes"}, {"feliz", "fe-LIZ"}, {"playa", "PLA-ya"}, {"lluvia", "LLU-via"}, {"tráfico", "TRÁ-fi-co"},
    };
    CHECK(k.size() >= 90);
    for (const auto& [word, want] : k) same(word, spelled(readLine(word)), want);
}

TEST(letra_versos_silabas_y_acentos) {
    // Texto, sílabas con sus acentos y sus sinalefas, y sílabas métricas (aguda +1, esdrújula -1).
    struct V {
        const char *text, *want;
        int metric;
    };
    static const std::vector<V> k = {
        {"Otra madrugada mirando el techo", "O-tra ma-dru-GA-da mi-RAN-do_el TE-cho", 11},
        {"Guardo tus promesas debajo del pecho", "GUAR-do tus pro-ME-sas de-BA-jo del PE-cho", 12},
        {"Dejaste en visto lo que te había escrito", "de-JAS-te_en VIS-to lo que te_ha-BÍ-a_es-CRI-to", 12},
        {"Y este cuarto sin luz se volvió infinito", "Y_ES-te CUAR-to sin LUZ se vol-VIÓ_IN-fi-NI-to", 12},
        {"Me sobra la plata, me falta el abrigo", "me SO-bra la PLA-ta me FAL-ta_el a-BRI-go", 12},
        {"Si tu lado de la cama está vacío", "si tu LA-do de la CA-ma_es-TÁ va-CÍ-o", 12},
        {"Me hundo un poco más", "ME_HUN-do_un PO-co MÁS", 6},
        {"Hablando contigo como si fuera cierto", "ha-BLAN-do con-TI-go co-mo si FUE-ra CIER-to", 13},
        {"Y aun así te busco cuando llega la aurora", "y_aun a-SÍ te BUS-co cuan-do LLE-ga la_au-RO-ra", 13},
        {"Entraste a la pista y se paró el reloj", "en-TRAS-te_a la PIS-ta_y se pa-RÓ_EL re-LOJ", 12},
        {"Con ese vestido encendiste el salón", "con E-se ves-TI-do_en-cen-DIS-te_el sa-LÓN", 12},
        {"Báilame pegado hasta que salga el sol", "BÁI-la-me pe-GA-do_has-ta que SAL-ga_el SOL", 12},
        {"Tu boca es la calle de mi perdición", "tu BO-ca_es la CA-lle de mi per-di-CIÓN", 12},
        {"Me hablas al oído", "ME_HA-blas al o-Í-do", 6},
        {"La doña en la esquina moviendo la cintura", "la DO-ña_en la_es-QUI-na mo-VIEN-do la cin-TU-ra", 13},
        {"Retumba la calle, retumba la acera", "re-TUM-ba la CA-lle re-TUM-ba la_a-CE-ra", 12},
        {"Traigo la candela metida en el alma", "TRAI-go la can-DE-la me-TI-da_en el AL-ma", 12},
        {"Que aquí no se duerme ni la abuela", "que_a-QUÍ no se DUER-me ni la_a-BUE-la", 10},
        {"Hablaron de más y se quedaron cortos", "ha-BLA-ron de MÁS y se que-DA-ron COR-tos", 12},
        {"Aprendí de amigos el día que te quedas", "a-pren-DÍ de_a-MI-gos el DÍ-a que te QUE-das", 13},
        {"Y no te contesta ni quien lleva tu sangre", "y NO te con-TES-ta ni quien LLE-va tu SAN-gre", 13},
        {"Saqué del cajón mi cuaderno de rimas", "sa-QUÉ del ca-JÓN mi cua-DER-no de RI-mas", 12},
        {"Que el agua que pasa no vuelve a su sitio", "que_el A-gua que PA-sa no VUEL-ve_a su SI-tio", 12},
        {"Prefiero diez manos que cien mil abrazos falsos", "pre-FIE-ro DIEZ MA-nos que CIEN MIL a-BRA-zos FAL-sos", 14},
        {"Se queda tu perfume en mi camisa", "se QUE-da tu per-FU-me_en mi ca-MI-sa", 11},
        {"Las horas se nos caen de la mano", "las HO-ras se nos CA-en de la MA-no", 11},
        {"Dibujo tu nombre en la ventana", "di-BU-jo tu NOM-bre_en la ven-TA-na", 10},
        {"Donde el camino se acaba", "don-de_el ca-MI-no se_a-CA-ba", 8},
        {"Cruzó montañas y ríos", "cru-ZÓ mon-TA-ñas y RÍ-os", 8},
        {"Y el corazón de su gente", "y_el co-ra-ZÓN de su GEN-te", 8},
        {"De abrir la ventana y echarme a volar", "de_a-BRIR la ven-TA-na y_e-CHAR-me_a vo-LAR", 12},
        {"Hoy todo me suena a la misma canción", "HOY to-do me SUE-na_a la MIS-ma can-CIÓN", 12},
        {"Pintamos el cielo del color que es", "pin-TA-mos el CIE-lo del co-LOR QUE_ES", 11},
        {"Guardé las cartas que no te mandé", "guar-DÉ las CAR-tas que NO te man-DÉ", 11},
        {"Hablan de todo lo que no te conté", "HA-blan de TO-do lo que NO te con-TÉ", 12},
        {"Cada vez que se apaga la luz", "CA-da VEZ que se_a-PA-ga la LUZ", 10},
        {"Vuelve, aunque sea a decirme adiós", "VUEL-ve aun-que SE-a_a de-CIR-me_a-DIÓS", 11},
        {"Venías cantando descalza hacia el sol", "ve-NÍ-as can-TAN-do des-CAL-za_ha-cia_el SOL", 12},
        {"Levántame, levántame", "le-VÁN-ta-me le-VÁN-ta-me", 7},
        {"Hasta ver el amanecer", "has-ta VER el a-ma-ne-CER", 9},
        {"Se enfría el té y se apaga la voz", "se_en-FRÍ-a_el TÉ_Y se_a-PA-ga la VOZ", 10},
        {"Déjame aquí, que me cura el alma", "DÉ-ja-me_a-QUÍ que me CU-ra_el AL-ma", 10},
        {"Se ríe de todos, no debe ni a su cama", "se RÍ-e de TO-dos no DE-be ni_a su CA-ma", 13},
        {"Y no puedo más", "y no PUE-do MÁS", 6},
        {"Te llamo y no estás", "te LLA-mo_y no_es-TÁS", 6},
    };
    CHECK(k.size() >= 44);
    for (const V& v : k) {
        const Line l = readLine(v.text);
        same(v.text, spelled(l), v.want);
        if (l.metric != v.metric) std::printf("  «%s»: %d sílabas métricas, tenían que ser %d\n", v.text, l.metric, v.metric);
        CHECK(l.metric == v.metric);
        // Todas las sílabas tienen vocal, y es la que se sostiene.
        for (const Syllable& s : l.syllables) {
            CHECK(!s.phones.empty() && size_t(s.core) < s.phones.size());
            if (!s.phones.empty() && size_t(s.core) < s.phones.size()) CHECK(std::string("aeiou").find(s.phones[size_t(s.core)]) != std::string::npos);
        }
    }
}

TEST(letra_sin_tildes) {
    // Letras escritas deprisa en el móvil: se cantan como si llevaran sus tildes.
    static const std::vector<std::pair<const char*, const char*>> k = {
        {"corazon", "co-ra-ZON"}, {"encendi una vela", "en-cen-DI_U-na VE-la"}, {"te perdi", "te per-DI"}, {"lo que senti", "lo que sen-TI"}, {"cafes", "ca-FES"}, {"todavia", "to-da-VI-a"},
        {"besame", "BE-sa-me"}, {"abrazame", "a-BRA-za-me"}, {"sueltame", "SUEL-ta-me"}, {"escuchame", "es-CU-cha-me"}, {"quiereme", "QUIE-re-me"}, {"sigueme", "SI-gue-me"}, {"bailame", "BAI-la-me"},
        {"perdoname", "per-DO-na-me"}, {"dimelo", "DI-me-lo"}, {"quedate", "QUE-da-te"}, {"muevete", "MUE-ve-te"}, {"mirandote", "mi-RAN-do-te"}, {"queriendola", "que-RIEN-do-la"},
        {"vamonos", "VA-mo-nos"}, {"estabamos", "es-TA-ba-mos"}, {"quisieramos", "qui-SIE-ra-mos"}, {"te querias", "te que-RI-as"}, {"volveria", "vol-ve-RI-a"}, {"moriria", "mo-ri-RI-a"},
        {"volvio", "vol-VIO"}, {"llovio", "llo-VIO"}, {"amare", "a-ma-RE"}, {"seguire", "se-gui-RE"}, {"cancion", "can-CION"}, {"musica", "MU-si-ca"}, {"frio", "FRI-o"}, {"enfrio", "en-FRIO"},
        {"compañia", "com-pa-ÑI-a"}, {"estais", "es-TAIS"}, {"jabali", "ja-ba-LI"}, {"telefono", "te-LE-fo-no"}, {"CORAZON", "CO-RA-ZON"},
    };
    const auto noMarks = [](std::string t) {
        for (const auto& [from, to] : {std::pair{"á", "a"}, {"é", "e"}, {"í", "i"}, {"ó", "o"}, {"ú", "u"}, {"Á", "A"}, {"É", "E"}, {"Í", "I"}, {"Ó", "O"}, {"Ú", "U"}})
            for (size_t at; (at = t.find(from)) != std::string::npos;) t.replace(at, std::string(from).size(), to);
        return t;
    };
    for (const auto& [text, want] : k)
        if (std::string(text) != "CORAZON") same(text, noMarks(spelled(readLine(text))), want);
    CHECK(readLine("CORAZON").syllables.back().stress);
    // Las que ya están bien o tienen dos lecturas no se tocan.
    static const std::vector<std::pair<const char*, const char*>> same2 = {
        {"casi", "CA-si"}, {"taxi", "TA-xi"}, {"mami", "MA-mi"}, {"cali", "CA-li"}, {"cambio", "CAM-bio"}, {"seria", "SE-ria"}, {"olvidaras", "ol-vi-DA-ras"}, {"chocolate", "cho-co-LA-te"},
        {"derrame", "de-RRA-me"}, {"infame", "in-FA-me"}, {"llame", "LLA-me"}, {"queme", "QUE-me"}, {"acabamos", "a-ca-BA-mos"}, {"demonios", "de-MO-nios"}, {"monos", "MO-nos"}, {"seis", "SEIS"},
        {"cielo", "CIE-lo"}, {"juguete", "ju-GUE-te"}, {"cuando", "CUAN-do"}, {"solitaria", "so-li-TA-ria"},
    };
    for (const auto& [text, want] : same2) same(text, spelled(readLine(text)), want);
    // Las palabras que abren una pregunta (pegada a otra acentuada, cede: «qué HA-ces»).
    static const std::vector<std::pair<const char*, const char*>> asked = {
        {"¿que haces ahora?", "qué HA-ces a-HO-ra"}, {"donde estas mi amor?", "DÓN-de_es-TÁS mi_a-MOR"}, {"dime, con quien bailas?", "DI-me con quién BAI-las"},
        {"¿y como te va?", "y CÓ-mo te VA"}, {"te fuiste. ¿Cuando vuelves?", "te FUIS-te CUÁN-do VUEL-ves"}, {"si me dejas, que hago?", "si me DE-jas qué HA-go"},
        {"¿que no me quieres?", "que NO me QUIE-res"}, {"dice que vuelve", "DI-ce que VUEL-ve"},
    };
    for (const auto& [text, want] : asked) same(text, spelled(readLine(text)), want);
    CHECK(readLine("¿que haces?").text == "¿que haces?");   // lo escrito se enseña como estaba
    const Lyrics l = readLyrics("[Verso]\nBesame despacio que me perdi\nen la musica que habia en ti\n[Coro]\nVamonos de aqui");
    CHECK(says(l.notices, NoticeKind::Accents, "bésame") || says(l.notices, NoticeKind::Accents, "Bésame"));
    CHECK(std::count_if(l.notices.begin(), l.notices.end(), [](const Notice& n) { return n.kind == NoticeKind::Accents; }) == 1);   // un solo aviso, no uno por palabra
}

TEST(letra_sonidos) {
    // En el alfabeto del contrato con el trabajador. La vibrante fuerte es «rr» también al empezar palabra y tras n, l, s.
    static const std::vector<std::pair<const char*, const char*>> latin = {
        {"cielo", "s j e · l o"}, {"zapato", "s a · p a · t o"}, {"queso", "k e · s o"}, {"guerra", "g e · rr a"}, {"pingüino", "p i n · g w i · n o"}, {"jirafa", "x i · r a · f a"},
        {"gente", "x e n · t e"}, {"rosa", "rr o · s a"}, {"perro", "p e · rr o"}, {"pero", "p e · r o"}, {"honrado", "o n · rr a · d o"}, {"niño", "n i · ny o"}, {"calle", "k a · y e"},
        {"mayo", "m a · y o"}, {"muy", "m u j"}, {"noche", "n o · ch e"}, {"vino", "b i · n o"}, {"hola", "o · l a"}, {"hueso", "w e · s o"}, {"México", "m e · x i · k o"},
        {"xilófono", "s i · l o · f o · n o"}, {"kilo", "k i · l o"},
    };
    for (const auto& [word, want] : latin) same(word, phonesOf(readLine(word)), want);
    same("cielo (España)", phonesOf(readLine("cielo", Accent::Spain)), "z j e · l o");
    same("corazón (España)", phonesOf(readLine("corazón", Accent::Spain)), "k o · r a · z o n");
    same("casa (España)", phonesOf(readLine("casa", Accent::Spain)), "k a · s a");
    // Solo se usan los símbolos del contrato.
    static const std::vector<std::string> alphabet = {"a", "e", "i", "o", "u", "j", "w", "p", "b", "t", "d", "k", "g", "f", "s", "z", "x", "ch", "y", "m", "n", "ny", "l", "r", "rr", "sh", "h"};
    for (const songtest::Letra& x : songtest::letras())
        for (Accent a : {Accent::Latin, Accent::Spain})
            for (const LyricSection& s : readLyrics(x.text, a).sections)
                for (const Line& l : s.lines)
                    for (const Syllable& y : l.syllables)
                        for (const std::string& p : y.phones) {
                            CHECK(std::find(alphabet.begin(), alphabet.end(), p) != alphabet.end());
                            CHECK(a == Accent::Spain || p != "z");
                        }
}

TEST(letra_numeros_siglas_e_ingles) {
    same("24", spelled(readLine("24")), "vein-ti-CUA-tro");
    same("2026", spelled(readLine("2026")), "dos MIL vein-ti-SÉIS");
    same("100 pesos", spelled(readLine("100 pesos")), "CIEN PE-sos");
    CHECK(spelled(readLine("1 día")).rfind("un ", 0) == 0);
    CHECK(readLine("21 noches").words.front() == "veintiuna");
    CHECK(readLine("a las 3:30").words.size() >= 4);
    // Siglas letra a letra, y las que se leen como palabra.
    CHECK(readLine("DJ").syllables.size() == 2);
    CHECK(readLine("BMW").syllables.size() >= 3);
    // Inglesas frecuentes: con su pronunciación, no letra por letra.
    same("baby", phonesOf(readLine("baby")), "b e j · b i");
    same("party", phonesOf(readLine("party")), "p a r · t i");
    same("flow", phonesOf(readLine("flow")), "f l o w");
    same("yeah", phonesOf(readLine("yeah")), "y e a");
    CHECK(readLine("shorty").syllables[0].phones[0] == "sh");
    CHECK(dictionaryProblem().empty());
    // Lo que no sabe leer lo dice.
    std::vector<Notice> n;
    readLine("xkrwt", Accent::Latin, &n);
    CHECK(says(n, NoticeKind::Guess, "xkrwt") || says(n, NoticeKind::Unreadable, "xkrwt"));
    n.clear();
    readLine("Me voy con mi amor", Accent::Latin, &n);
    CHECK(n.empty());
}

TEST(letra_rimas) {
    const Lyrics l = readLyrics("[Verso]\nLa noche se va\nY nadie la espera\nTu voz llegará\nCon la primavera\n");
    CHECK(l.ok() && l.sections.size() == 1 && l.sections[0].lines.size() == 4);
    if (!l.ok() || l.sections[0].lines.size() != 4) return;
    const auto& v = l.sections[0].lines;
    CHECK(v[0].scheme == v[2].scheme && v[1].scheme == v[3].scheme && v[0].scheme != v[1].scheme);
    CHECK(v[1].rhyme == v[3].rhyme);
    CHECK(v[0].ending == 0 && v[1].ending == 1);
}

TEST(letra_partes_marcadas) {
    const Lyrics l = readLyrics(songtest::letras()[0].text);
    CHECK(l.ok() && l.marked);
    CHECK(l.title == "Cuarto sin luz");
    same("partes", shape(l), "Verso 1 8, Preestribillo 2, Estribillo 6, Verso 2 4, Preestribillo 2, Estribillo 6");
    // «[Coro]» sin letra debajo repite el anterior.
    if (l.sections.size() == 6) {
        CHECK(l.sections[5].sameAs == 2 && l.sections[5].lines[0].text == l.sections[2].lines[0].text);
        CHECK(l.sections[4].sameAs == 1);
    }
    // Otras maneras de marcarlas, y las repeticiones.
    const Lyrics m = readLyrics("CORO:\nVen que te espero\nVen que me muero\n\nVerso 1:\nLa calle está sola\n\n(Coro x2)\n\nPuente\nNo digas nada\n");
    CHECK(m.ok());
    CHECK(std::count_if(m.sections.begin(), m.sections.end(), [](const LyricSection& s) { return s.kind == beat::SectionKind::Chorus; }) >= 2);
    CHECK(std::any_of(m.sections.begin(), m.sections.end(), [](const LyricSection& s) { return s.kind == beat::SectionKind::Bridge; }));
    // Se puede volver a leer lo que se enseña.
    const Lyrics again = readLyrics(l.toText());
    CHECK(again.ok() && shape(again) == shape(l) && again.syllables() == l.syllables());
}

TEST(letra_partes_propuestas) {
    // Sin marcas: lo que se repite es el estribillo.
    const Lyrics l = readLyrics(songtest::letras()[11].text);
    CHECK(l.ok() && !l.marked);
    int chorus = 0, verse = 0;
    for (const LyricSection& s : l.sections) {
        CHECK(s.proposed);
        chorus += s.kind == beat::SectionKind::Chorus;
        verse += s.kind == beat::SectionKind::Verse;
        if (s.kind == beat::SectionKind::Chorus && !s.lines.empty()) CHECK(s.lines[0].text.rfind("Déjame aquí", 0) == 0);
    }
    CHECK(chorus == 2 && verse == 2);
    // Vacía, o sin nada que cantar: lo explica.
    for (const char* bad : {"", "   \n\n", "[Coro]\n[Verso]\n", "🎵🎵\n"}) {
        const Lyrics e = readLyrics(bad);
        CHECK(!e.ok() && !e.error.empty());
    }
}

TEST(letra_archivos_y_parentesis) {
    CHECK(decodeLyricsFile("\xEF\xBB\xBFhola") == "hola");
    CHECK(decodeLyricsFile("Coraz\xF3n") == "Corazón");
    CHECK(decodeLyricsFile("uno\r\ndos\rtres\n\r\n") == "uno\ndos\ntres\n\n");
    CHECK(decodeLyricsFile(std::string("\xFF\xFEh\0o\0", 6)) == "ho");
    const Line l = readLine("Me quedo contigo (ey) hasta mañana (no te vayas)");
    CHECK(l.text == "Me quedo contigo hasta mañana");
    CHECK(l.asides.size() == 2);
    if (l.asides.size() == 2) {
        CHECK(l.asides[0].text == "ey" && l.asides[0].after == 5);
        CHECK(l.asides[1].after == int(l.syllables.size()) - 1 && l.asides[1].syllables.size() == 4);
    }
    // Una vocal alargada pide nota larga.
    const Line n = readLine("Te quiero amooor");
    CHECK(n.syllables.back().stretch);
}

TEST(letra_cambiar_una_linea) {
    const std::string t = "[Verso]\r\nTe vi bailando\n\nsola en el balcón\rcon la luna";
    CHECK(lyricLine(t, 1) == "[Verso]" && lyricLine(t, 2) == "Te vi bailando" && lyricLine(t, 3).empty() && lyricLine(t, 4) == "sola en el balcón" && lyricLine(t, 5) == "con la luna");
    CHECK(lyricLine(t, 0).empty() && lyricLine(t, 6).empty());
    CHECK(withLyricLine(t, 4, "sola en la terraza") == "[Verso]\nTe vi bailando\n\nsola en la terraza\ncon la luna");
    CHECK(withLyricLine(t, 9, "x") == t);
    // El número es el que dan las líneas leídas: cambiar la que se está viendo cambia esa y ninguna otra.
    const Lyrics read = readLyrics(t);
    CHECK(read.ok());
    for (const LyricSection& p : read.sections)
        for (const Line& l : p.lines) CHECK(lyricLine(t, l.source).find(l.text) != std::string::npos);
}
