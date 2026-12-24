// Importar: leer ZIP, recorrer carpetas y decidir orden, nombre y tipo de cada pista.
#include <cstdint>
#include <fstream>

#include "services/import/import_plan.h"
#include "services/util/inflate.h"
#include "test_framework.h"

using namespace surge;
namespace im = surge::import;

namespace {

// Hecho con Python: "Stems/02 Bajo 90bpm.wav" (DEFLATE), "Stems/01 Voz 90bpm.wav" (sin comprimir), la carpeta de un Mac y un PDF.
const uint8_t kZip[] = {
    80, 75, 3, 4, 20, 0, 0, 0, 8, 0, 131, 24, 34, 92, 100, 9, 192, 218, 78, 0, 0, 0, 48, 3, 0, 0, 23, 0,
    0, 0, 83, 116, 101, 109, 115, 47, 48, 50, 32, 66, 97, 106, 111, 32, 57, 48, 98, 112, 109, 46, 119, 97, 118, 11, 242, 116,
    115, 99, 96, 100, 98, 102, 97, 101, 99, 231, 224, 228, 226, 230, 225, 229, 227, 23, 16, 20, 18, 22, 17, 21, 19, 151, 144, 148,
    146, 150, 145, 149, 147, 87, 80, 84, 82, 86, 81, 85, 83, 215, 208, 212, 210, 214, 209, 213, 211, 55, 48, 52, 50, 54, 49, 53,
    51, 183, 176, 180, 178, 182, 177, 181, 179, 15, 26, 53, 99, 212, 140, 17, 98, 6, 0, 80, 75, 3, 4, 20, 0, 0, 0, 0,
    0, 131, 24, 34, 92, 228, 45, 116, 106, 7, 0, 0, 0, 7, 0, 0, 0, 22, 0, 0, 0, 83, 116, 101, 109, 115, 47, 48,
    49, 32, 86, 111, 122, 32, 57, 48, 98, 112, 109, 46, 119, 97, 118, 82, 73, 70, 70, 118, 111, 122, 80, 75, 3, 4, 20, 0,
    0, 0, 0, 0, 131, 24, 34, 92, 131, 22, 220, 140, 1, 0, 0, 0, 1, 0, 0, 0, 33, 0, 0, 0, 95, 95, 77, 65,
    67, 79, 83, 88, 47, 83, 116, 101, 109, 115, 47, 46, 95, 48, 49, 32, 86, 111, 122, 32, 57, 48, 98, 112, 109, 46, 119, 97,
    118, 120, 80, 75, 3, 4, 20, 0, 0, 0, 0, 0, 131, 24, 34, 92, 140, 219, 240, 14, 3, 0, 0, 0, 3, 0, 0, 0,
    15, 0, 0, 0, 83, 116, 101, 109, 115, 47, 108, 101, 101, 109, 101, 46, 112, 100, 102, 112, 100, 102, 80, 75, 1, 2, 20, 0,
    20, 0, 0, 0, 8, 0, 131, 24, 34, 92, 100, 9, 192, 218, 78, 0, 0, 0, 48, 3, 0, 0, 23, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 128, 1, 0, 0, 0, 0, 83, 116, 101, 109, 115, 47, 48, 50, 32, 66, 97, 106, 111, 32, 57, 48,
    98, 112, 109, 46, 119, 97, 118, 80, 75, 1, 2, 20, 0, 20, 0, 0, 0, 0, 0, 131, 24, 34, 92, 228, 45, 116, 106, 7,
    0, 0, 0, 7, 0, 0, 0, 22, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 128, 1, 131, 0, 0, 0, 83, 116, 101,
    109, 115, 47, 48, 49, 32, 86, 111, 122, 32, 57, 48, 98, 112, 109, 46, 119, 97, 118, 80, 75, 1, 2, 20, 0, 20, 0, 0,
    0, 0, 0, 131, 24, 34, 92, 131, 22, 220, 140, 1, 0, 0, 0, 1, 0, 0, 0, 33, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 128, 1, 190, 0, 0, 0, 95, 95, 77, 65, 67, 79, 83, 88, 47, 83, 116, 101, 109, 115, 47, 46, 95, 48, 49,
    32, 86, 111, 122, 32, 57, 48, 98, 112, 109, 46, 119, 97, 118, 80, 75, 1, 2, 20, 0, 20, 0, 0, 0, 0, 0, 131, 24,
    34, 92, 140, 219, 240, 14, 3, 0, 0, 0, 3, 0, 0, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 128, 1,
    254, 0, 0, 0, 83, 116, 101, 109, 115, 47, 108, 101, 101, 109, 101, 46, 112, 100, 102, 80, 75, 5, 6, 0, 0, 0, 0, 4,
    0, 4, 0, 21, 1, 0, 0, 46, 1, 0, 0, 0, 0,};

struct Folder {
    fs::path dir = fs::temp_directory_path() / ("surge_importar_" + newId());
    Folder() { fs::create_directories(dir); }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string put(const std::string& name, const void* data = "x", size_t n = 1) const {
        const fs::path p = dir / pathFromUtf8(name);
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary).write(static_cast<const char*>(data), std::streamsize(n));
        return pathToUtf8(p);
    }
};

std::string all(const im::Scan& s) {
    std::string out;
    for (const auto& f : s.files) out += f.name + ";";
    return out;
}

}  // namespace

TEST(zip_se_lee_y_se_saca_entero) {
    Folder f;
    const fs::path zip = pathFromUtf8(f.put("a.zip", kZip, sizeof kZip));
    std::vector<ZipEntry> e;
    std::string error;
    CHECK(zipList(zip, e, error));
    CHECK(e.size() == 4);
    if (e.size() != 4) return;
    CHECK(e[0].name == "Stems/02 Bajo 90bpm.wav");
    std::string text;
    CHECK(zipExtract(zip, e[0], f.dir / "bajo.wav", error));
    CHECK(readFileToString(f.dir / "bajo.wav", text, error));
    CHECK(text.size() == 68 * 12);
    CHECK(text.substr(68, 6) == std::string("RIFF\0\1", 6));
    CHECK(zipExtract(zip, e[1], f.dir / "voz.wav", error));
    CHECK(readFileToString(f.dir / "voz.wav", text, error));
    CHECK(text == "RIFFvoz");
}

TEST(zip_danado_o_con_contrasena_avisa_y_no_deja_restos) {
    Folder f;
    std::vector<uint8_t> bad(kZip, kZip + sizeof kZip);
    bad[60] ^= 0x55;  // dentro de los datos comprimidos
    const fs::path zip = pathFromUtf8(f.put("malo.zip", bad.data(), bad.size()));
    std::vector<ZipEntry> e;
    std::string error;
    CHECK(zipList(zip, e, error));
    if (e.empty()) return;
    CHECK(!zipExtract(zip, e[0], f.dir / "x.wav", error));
    CHECK(error.find("dañado") != std::string::npos);
    CHECK(!fs::exists(f.dir / "x.wav"));
    e[1].encrypted = true;
    CHECK(!zipExtract(zip, e[1], f.dir / "y.wav", error));
    CHECK(error.find("contraseña") != std::string::npos);
    const fs::path cut = pathFromUtf8(f.put("cortado.zip", kZip, sizeof kZip / 2));
    CHECK(!zipList(cut, e, error));
    CHECK(e.empty());
    std::atomic<bool> cancel{true};
    const fs::path good = pathFromUtf8(f.put("bueno.zip", kZip, sizeof kZip));
    CHECK(zipList(good, e, error));
    CHECK(!zipExtract(good, e[0], f.dir / "z.wav", error, &cancel));
    CHECK(error == "Cancelado");
    CHECK(!fs::exists(f.dir / "z.wav"));
}

TEST(importar_recorre_carpetas_y_zip_en_orden) {
    Folder f;
    f.put("Pistas/10 Coro.wav");
    f.put("Pistas/2 Bajo.wav");
    f.put("Pistas/1 Voz.mp3");
    f.put("Pistas/.oculto.wav");
    f.put("Pistas/portada.png");
    f.put("Pistas/mas/Guitarra.m4a");
    f.put("Pistas/mas/melodia.mid");
    const std::string zip = f.put("stems.zip", kZip, sizeof kZip);
    const std::string folder = pathToUtf8(f.dir / "Pistas");
    const auto s = im::scan({folder, zip, folder});
    CHECK(all(s) == "1 Voz.mp3;2 Bajo.wav;10 Coro.wav;Guitarra.m4a;melodia.mid;01 Voz 90bpm.wav;02 Bajo 90bpm.wav;");
    CHECK(s.problems.empty());
    CHECK(s.skipped >= 2);  // el PNG y el PDF
    if (s.files.size() != 7) return;
    CHECK(s.files[0].from == "Pistas");
    CHECK(s.files[3].kind == im::Kind::Convert);
    CHECK(s.files[4].kind == im::Kind::Midi);
    CHECK(s.files[5].zipped && s.files[5].from == "stems.zip");
}

TEST(importar_dice_lo_que_no_ha_podido_leer) {
    Folder f;
    const std::string rar = f.put("pack.rar"), pdf = f.put("letra.pdf"), zip = f.put("roto.zip", "no soy un zip", 13);
    fs::create_directories(f.dir / "vacia");
    const auto s = im::scan({rar, pdf, zip, pathToUtf8(f.dir / "vacia"), pathToUtf8(f.dir / "no existe.wav")});
    CHECK(s.files.empty());
    CHECK(s.problems.size() == 5);
    if (s.problems.size() != 5) return;
    CHECK(s.problems[0].find("descomprímelo") != std::string::npos);
    CHECK(s.problems[2].find("dañado") != std::string::npos);
    CHECK(s.problems[3].find("no tiene audio") != std::string::npos);
    CHECK(s.problems[4].find("No se encuentra") != std::string::npos);
}

TEST(importar_la_carpeta_de_un_proyecto_lo_abre) {
    Folder f;
    f.put("Mi tema/Audio/Originals/voz.wav");
    const std::string p = f.put("Mi tema/Mi tema.surge");
    CHECK(im::scan({pathToUtf8(f.dir / "Mi tema")}).project == p);
    CHECK(im::scan({p}).project == p);
    // El .surge y sus audios, elegidos a la vez: se abre y los audios van con él.
    const std::string voz = f.put("suelto/Voz.wav"), bajo = f.put("suelto/Bajo.mp3"), song = f.put("suelto/Tema.surge");
    const auto s = im::scan({voz, song, bajo});
    CHECK(s.project == song && all(s) == "Voz.wav;Bajo.mp3;");
}

TEST(importar_reconoce_un_audio_sin_extension) {
    Folder f;
    const char wav[] = "RIFF\x24\x00\x00\x00WAVEfmt ", mid[] = "MThd\0\0\0\6\0\1\0\2", nada[] = "hola, esto no es un audio";
    const auto s = im::scan({f.put("Toma buena", wav, sizeof wav), f.put("melodia", mid, sizeof mid), f.put("notas sueltas", nada, sizeof nada)});
    CHECK(s.files.size() == 2 && s.problems.size() == 1);
    if (s.files.size() == 2) CHECK(s.files[0].kind == im::Kind::Audio && s.files[1].kind == im::Kind::Midi);
}

TEST(importar_los_nombres_de_un_mac_son_los_mismos) {
    const std::string mac = "Cancio\xCC\x81" "n n\xCC\x83" "andu\xCC\x81.wav", pc = "Canción ñandú.wav";
    CHECK(im::composed(mac) == pc && im::composed(pc) == pc);
    CHECK(im::composed("U\xCC\x88" "ber fran\xC3\xA7" "ais") == "Über français");
    CHECK(im::sameName(mac, "C:\\Música\\canción ñandú.WAV") && im::sameName("/a/b/Voz.wav", "Voz.wav"));
    CHECK(!im::sameName("Voz.wav", "Voz 2.wav"));
}

TEST(importar_una_licencia_no_es_una_letra) {
    CHECK(im::looksLikeLyrics("Letra final.txt", "Te vi llegar\ncon la luna detrás\n\ny no supe qué hablar"));
    CHECK(im::looksLikeLyrics("tema.LRC", "[00:12.00]http://"));
    CHECK(!im::looksLikeLyrics("LEEME.txt", "Hola\nGracias por comprar"));
    CHECK(!im::looksLikeLyrics("Read Me First.txt", "Hola"));
    CHECK(!im::looksLikeLyrics("pack.txt", "LICENCIA DE USO\nEste pack es libre de regalías"));
    CHECK(!im::looksLikeLyrics("pack.txt", "Más en https://ejemplo.com"));
    CHECK(!im::looksLikeLyrics("carta.txt", std::string(600, 'a')));
    CHECK(!im::looksLikeLyrics("vacia.txt", "\n\n"));
}

TEST(importar_nombres_de_pista_limpios) {
    using V = std::vector<std::string>;
    CHECK(im::trackNames({"01_MiCancion_Voz_100bpm.wav", "02_MiCancion_Bajo_100bpm.wav", "03_MiCancion_808_100bpm.wav"}) == V({"Voz", "Bajo", "808"}));
    CHECK(im::trackNames({"Noche (Lead Vocals).wav", "Noche (Drums).wav"}) == V({"Lead Vocals", "Drums"}));
    CHECK(im::trackNames({"voz.wav", "voz.mp3"}) == V({"Voz", "Voz 2"}));
    CHECK(im::trackNames({"Mi tema final.wav"}) == V({"Mi tema final"}));
    CHECK(im::trackNames({"100 BPM.wav"}) == V({"100 BPM"}));  // no se queda sin nombre
    CHECK(im::trackNames({"Tema_01_Kick.wav", "Tema_02_Snare.wav"}) == V({"Kick", "Snare"}));
    CHECK(im::trackNames({"Tema largo 1.wav", "Tema largo 2.wav"}) == V({"Tema largo 1", "Tema largo 2"}));
}

// Lo que dice que ya es la voz sola: como se escribe, como lo dejan los programas que separan y como se titulan los vídeos.
TEST(importar_reconoce_la_voz_sola_por_el_nombre) {
    for (const char* t : {"Mi tema (Acapella)", "MI TEMA ACAPELLA OFICIAL", "Mi tema a capela", "Mi tema (a cappella)", "Mi tema (Acappella)", "Tema_accapella_140bpm", "MiTemaAcapella", "acapellas sueltas", "Tema (Vocals Only)", "Only vocals - Tema", "Tema solo voz", "Tema (sólo voz)", "Tema - Solo la voz",
                          "Tema (voz sola)", "Tema - vocales aisladas", "Tema | Isolated Vocals", "Tema (Studio Acapella)", "Stem de voz", "Tema stem voz", "Tema - Vocal Stem", "tema sin instrumental", "Tema (sin música)", "Tema (acapella, sin instrumental)", "Tema without music",
                          "1_Mi tema_(Vocals)", "Mi tema_(Vocals)_UVR-MDX-NET", "vocals", "Mi tema - Voz", "Mi tema \xE2\x80\x93 Voz", "Mi tema [vocals]", "Mi tema_vocals", "Tema-vocals-Cmin-140bpm", "[Vocals] Mi tema", "01 Voz", "Voz 2", "02 - Vocal", "Lead Vox", "Voz principal", "vocals (1)", "Mi tema_vocals (2)"}) {
        if (!im::voiceAlone(t)) std::printf("  «%s» no se reconoce\n", t);
        CHECK(im::voiceAlone(t));
    }
    for (const char* t : {"Mi tema", "Mi tema (Instrumental)", "Mi tema (Acapella + Instrumental)", "Mi tema (No Vocals)", "no_vocals", "Mi tema sin voz", "instrumental sin voz", "Mi tema (Karaoke)", "Mi tema (Vocal Mix)", "La voz de mi madre", "Voces del barrio", "Beat con voz", "Best female vocals 2020", "Mi tema (Vocal)",
                          "Trance (female vocals)", "Concierto en directo", "Tema de la Capella", "", "123", "()", "Podcast 12", "Nota de voz 0012", "Mi tema (1)", "Mi voz (Remix)"}) {
        if (im::voiceAlone(t)) std::printf("  «%s» se marca sin ser la voz sola\n", t);
        CHECK(!im::voiceAlone(t));
    }
}

TEST(importar_reconoce_el_tipo_de_pista) {
    const std::pair<const char*, TrackRole> kCases[] = {
        {"Vox_Dbl_L.wav", TrackRole::Doubles},      {"LEAD VOCAL.wav", TrackRole::LeadVocal},   {"Voz2.wav", TrackRole::LeadVocal},      {"Coros estribillo.wav", TrackRole::Harmonies},
        {"backing vocals.mp3", TrackRole::Harmonies}, {"Ad-libs.wav", TrackRole::Adlibs},         {"Batería.wav", TrackRole::Drums},       {"Kick01.wav", TrackRole::Drums},
        {"HH_loop.wav", TrackRole::Drums},          {"808 Am.wav", TrackRole::Bass},            {"Bajo.flac", TrackRole::Bass},          {"Tema (No Vocals).wav", TrackRole::Instrumental},
        {"beat trap 140bpm.mp3", TrackRole::Instrumental}, {"Riser fx.wav", TrackRole::Ambience}, {"Guitarra.wav", TrackRole::Other},      {"Chatarra.wav", TrackRole::Other},
        {"Segunda voz.wav", TrackRole::SecondVocal}, {"instrumental sin voz.mp3", TrackRole::Instrumental}};
    for (const auto& [name, role] : kCases) {
        if (im::roleFor(name) != role) std::printf("  %s -> %s\n", name, trackRoleName(im::roleFor(name)));
        CHECK(im::roleFor(name) == role);
    }
}

TEST(importar_lee_tempo_y_tono_del_nombre) {
    CHECK(im::tempoInName("Loop 95 BPM.wav") == 95);
    CHECK(im::tempoInName("beat_140bpm_Am.mp3") == 140);
    CHECK(im::tempoInName("bpm128 synth.wav") == 128);
    CHECK(im::tempoInName("808 Bass.wav") == 0);
    CHECK(im::tempoInName("Toma 95.wav") == 0);
    // Un numero suelto vale si coincide con lo que se oye (o con el doble o la mitad).
    CHECK(im::tempoInName("Beat 140 en La menor.wav", 140.3) == 140);
    CHECK(im::tempoInName("Beat 140 en La menor.wav", 70.1) == 140);
    CHECK(im::tempoInName("Beat 140 en La menor.wav", 95) == 0);
    CHECK(im::tempoInName("808 Bass 12.wav", 101) == 0);
    int key = -1;
    bool minor = false;
    CHECK(im::keyInName("Guitar_F#m_90bpm.wav", key, minor) && key == 6 && minor);
    CHECK(im::keyInName("pad Bb maj.wav", key, minor) && key == 10 && !minor);
    CHECK(im::keyInName("melodia (La) A minor.wav", key, minor) && key == 9 && minor);
    CHECK(im::keyInName("beat_140bpm_Am.mp3", key, minor) && key == 9 && minor);
    CHECK(im::keyInName("Beat 140 en La menor.wav", key, minor) && key == 9 && minor);
    CHECK(im::keyInName("Fa# menor 90bpm.wav", key, minor) && key == 6 && minor);
    CHECK(im::keyInName("Pista Sol#m.wav", key, minor) && key == 8 && minor);
    CHECK(im::keyInName("Mi bemol mayor.wav", key, minor) && key == 3 && !minor);
    CHECK(im::keyInName("guitarra_Do_mayor_v2.wav", key, minor) && key == 0 && !minor);
    CHECK(!im::keyInName("La mayor estafa.wav", key, minor));
    CHECK(!im::keyInName("Mi menor problema.wav", key, minor));
    CHECK(!im::keyInName("Solo de guitarra.wav", key, minor));
    CHECK(!im::keyInName("Si te vas.wav", key, minor));
    CHECK(!im::keyInName("A la calle.wav", key, minor));
    CHECK(!im::keyInName("Entrevista AM.wav", key, minor));
    CHECK(!im::keyInName("Bajo.wav", key, minor));
}

TEST(importar_sabe_si_son_pistas_de_la_misma_cancion) {
    CHECK(im::sameLength({180.0, 180.0, 179.98, 180.0}));
    CHECK(im::sameLength({180.0, 180.0, 120.0}));  // una se corta antes
    CHECK(!im::sameLength({180.0, 95.0, 120.0}));
    CHECK(!im::sameLength({4.0, 4.0, 4.0}));  // bucles
    CHECK(!im::sameLength({180.0}));
}

TEST(importar_ordena_como_una_persona) {
    CHECK(im::naturalLess("Pista 2.wav", "Pista 10.wav"));
    CHECK(!im::naturalLess("Pista 10.wav", "Pista 2.wav"));
    CHECK(im::naturalLess("árbol.wav", "Barco.wav"));
    CHECK(im::naturalLess("a/1.wav", "b/0.wav"));
    CHECK(!im::naturalLess("a", "a"));
    CHECK(im::naturalLess("007.wav", "8.wav"));
}

TEST(importar_compara_palabras_enteras) {
    const std::pair<const char*, TrackRole> kCases[] = {
        // Lo que se cuela al buscar trozos: «voz b» en «voz balada», «808» en una fecha, «doble» en «redoble», «armon» en «armónica».
        {"Mi voz balada.wav", TrackRole::LeadVocal}, {"voz buena.wav", TrackRole::LeadVocal}, {"Mi voz.wav", TrackRole::LeadVocal}, {"voz b.wav", TrackRole::SecondVocal}, {"Voz_B_90bpm.wav", TrackRole::SecondVocal},
        {"AUD-20230808-WA0012.mp3", TrackRole::Other}, {"redoble final.wav", TrackRole::Drums}, {"Armónica.wav", TrackRole::Other}, {"repercusion.wav", TrackRole::Other},
        // Nombres de verdad.
        {"bajo la luna.wav", TrackRole::Other}, {"Bajo cero.mp3", TrackRole::Other}, {"Bajo La menor 90bpm.wav", TrackRole::Bass}, {"bajo.wav", TrackRole::Bass}, {"Bajo verso.wav", TrackRole::Bass}, {"808Bass.wav", TrackRole::Bass}, {"Double bass.wav", TrackRole::Bass},
        {"coro final.wav", TrackRole::Harmonies}, {"Coros.wav", TrackRole::Harmonies}, {"Guitarra coro.wav", TrackRole::Other}, {"Drums chorus.wav", TrackRole::Drums}, {"armonías agudas.wav", TrackRole::Harmonies}, {"Tercera voz.wav", TrackRole::Harmonies}, {"Tercera toma voz.wav", TrackRole::LeadVocal},
        {"adlibs 2.wav", TrackRole::Adlibs}, {"Ad libs estribillo.wav", TrackRole::Adlibs},
        {"voz principal doblada.wav", TrackRole::Doubles}, {"Doblaje voz.wav", TrackRole::LeadVocal}, {"doble bombo.wav", TrackRole::Drums}, {"Vox_Dub_L.wav", TrackRole::Doubles}, {"dub techno.wav", TrackRole::Other},
        {"guitarrazo.wav", TrackRole::Other}, {"verso 1.wav", TrackRole::LeadVocal}, {"Piano verso.wav", TrackRole::Other},
        {"LeadVocal.wav", TrackRole::LeadVocal}, {"KickDrum01.wav", TrackRole::Drums}, {"Grabación de voz 3.m4a", TrackRole::LeadVocal}, {"Voice 003.m4a", TrackRole::LeadVocal},
        {"beat de rap.mp3", TrackRole::Instrumental}, {"Rap tema 2.wav", TrackRole::LeadVocal}, {"Backing track.mp3", TrackRole::Instrumental}, {"base reggaeton.mp3", TrackRole::Instrumental}, {"a base de besos.mp3", TrackRole::Other},
        {"subo subo.wav", TrackRole::Other}, {"Dembow 95.wav", TrackRole::Drums}, {"Percusión.wav", TrackRole::Drums}, {"hi-hat.wav", TrackRole::Drums}};
    for (const auto& [name, role] : kCases) {
        if (im::roleFor(name) != role) std::printf("  %s -> %s\n", name, trackRoleName(im::roleFor(name)));
        CHECK(im::roleFor(name) == role);
    }
}
