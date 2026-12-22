// Tablas de los generos: tempo, compas, armonia, paletas de sonido y niveles. Lo que cada genero HACE (patrones de
// bateria, bajo, melodia) esta en los demas archivos.
#include <algorithm>

#include "services/beat/beat_internal.h"

namespace surge::beat {

namespace {

using enum Mood;
using CS = ChordStyle;
using MS = MelodyStyle;

const std::vector<SoundRange> kRanges = {
    {"campana_cristal", 60, 98, 71, 91, false}, {"campana_oscura", 55, 91, 67, 86, false}, {"campana_hielo", 64, 98, 72, 93, false},
    {"caja_musica", 67, 100, 74, 95, false},    {"celesta", 60, 98, 72, 93, false},        {"kalimba", 57, 89, 67, 86, false},
    {"marimba", 48, 86, 62, 82, false},         {"vibrafono", 53, 88, 65, 84, false},      {"piano_electrico", 40, 91, 62, 81, false},
    {"piano_electrico_lofi", 40, 88, 60, 79, false}, {"piano_electrico_digital", 40, 93, 64, 84, false}, {"organo_suave", 40, 88, 60, 79, true},
    {"pulsado_digital", 48, 91, 62, 82, false}, {"steel_drum", 60, 91, 67, 86, false},     {"piano_cola", 28, 100, 62, 84, false},
    {"piano_pop", 28, 100, 64, 86, false},      {"piano_oscuro", 28, 96, 60, 82, false},   {"piano_vertical", 28, 96, 60, 81, false},
    {"piano_fieltro", 33, 93, 60, 81, false},   {"piano_lofi", 33, 93, 59, 79, false},     {"guitarra_nailon", 40, 83, 59, 79, false},
    {"guitarra_romantica", 40, 83, 60, 80, false}, {"requinto", 48, 91, 68, 88, false},    {"guitarra_acero", 40, 84, 59, 79, false},
    {"docerola", 40, 79, 55, 74, false},        {"bajo_sexto", 35, 67, 47, 64, false},     {"electrica_limpia", 40, 86, 60, 81, false},
    {"electrica_oscura", 40, 84, 57, 77, false}, {"electrica_apagada", 40, 81, 55, 76, false}, {"arpa", 36, 96, 62, 86, false},
    {"pizzicato", 43, 91, 62, 84, false},       {"cuerdas", 43, 96, 64, 86, true},         {"cuerdas_cortas", 43, 93, 62, 84, false},
    {"cuerdas_oscuras", 36, 81, 55, 74, true},  {"pad_calido", 36, 84, 57, 74, true},      {"pad_ancho", 40, 88, 60, 77, true},
    {"pad_oscuro", 36, 79, 53, 70, true},       {"pad_cristal", 45, 91, 62, 81, true},     {"coro", 48, 82, 60, 77, true},
    {"coro_oscuro", 40, 70, 50, 66, true},      {"voces_suaves", 52, 82, 62, 79, true},    {"flauta", 60, 94, 69, 89, true},
    {"flauta_pan", 58, 89, 67, 86, true},       {"flauta_oscura", 60, 89, 67, 84, true},   {"silbido", 69, 96, 74, 91, true},
    {"tuba", 28, 57, 34, 53, true},             {"charcheta", 43, 74, 53, 70, true},       {"trombon", 40, 72, 50, 67, true},
    {"trompeta", 55, 84, 62, 79, true},         {"acordeon", 53, 91, 62, 82, true},        {"lead_perreo", 48, 88, 60, 79, true},
    {"lead_trap", 48, 88, 62, 81, true},        {"lead_flauta", 60, 93, 67, 86, true},     {"lead_seno", 60, 93, 67, 88, true},
    {"pluck_tropical", 48, 91, 62, 84, false},  {"pluck_oscuro", 43, 86, 58, 77, false},   {"pluck_pulso", 48, 91, 62, 84, false},
    {"stab_house", 48, 84, 58, 77, false},      {"supersierra", 48, 88, 62, 81, true},     {"808_limpio", 24, 48, 28, 40, true},
    {"808_saturado", 24, 48, 28, 40, true},     {"808_roto", 24, 48, 28, 40, true},        {"808_drill", 24, 52, 28, 40, true},
    {"808_corto", 24, 48, 28, 40, true},        {"sub_perreo", 24, 50, 29, 41, true},      {"sub_redondo", 24, 50, 29, 41, true},
    {"log_drum", 26, 57, 31, 45, true},         {"reese_oscuro", 24, 52, 28, 41, true},    {"bajo_sinte", 24, 55, 29, 43, true},
    {"bajo_pulsado", 24, 55, 31, 45, true},     {"bajo_electrico", 28, 60, 31, 47, true},  {"tololoche", 28, 57, 31, 48, true},
    {"contrabajo", 28, 57, 31, 48, true},
};

const std::vector<SoundDef> kSounds = {
    {Sound::Bell, "Campanas", {"campana_cristal", "campana_oscura", "campana_hielo"}, {Part::Lead, Part::Arp, Part::Counter}},
    {Sound::MusicBox, "Caja de música", {"caja_musica", nullptr, nullptr}, {Part::Lead, Part::Arp, Part::Counter}},
    {Sound::Celesta, "Celesta", {"celesta", nullptr, nullptr}, {Part::Lead, Part::Arp, Part::Counter}},
    {Sound::Piano, "Piano", {"piano_cola", "piano_oscuro", "piano_pop"}, {Part::Chords, Part::Arp, Part::Lead}},
    {Sound::ElectricPiano, "Piano eléctrico", {"piano_electrico", "piano_electrico_lofi", "piano_electrico_digital"}, {Part::Chords, Part::Arp, Part::Lead}},
    {Sound::Organ, "Órgano", {"organo_suave", nullptr, nullptr}, {Part::Pad, Part::Chords, Part::Chords}},
    {Sound::Marimba, "Marimba", {"marimba", nullptr, nullptr}, {Part::Arp, Part::Lead, Part::Counter}},
    {Sound::Kalimba, "Kalimba", {"kalimba", nullptr, nullptr}, {Part::Arp, Part::Lead, Part::Counter}},
    {Sound::Vibes, "Vibráfono", {"vibrafono", nullptr, nullptr}, {Part::Lead, Part::Chords, Part::Counter}},
    {Sound::SteelDrum, "Steel drum", {"steel_drum", nullptr, nullptr}, {Part::Lead, Part::Arp, Part::Counter}},
    {Sound::NylonGuitar, "Guitarra", {"guitarra_nailon", "guitarra_nailon", "guitarra_romantica"}, {Part::Arp, Part::Chords, Part::Lead}},
    {Sound::SteelGuitar, "Guitarra acústica", {"guitarra_acero", nullptr, nullptr}, {Part::Chords, Part::Arp, Part::Lead}},
    {Sound::ElectricGuitar, "Guitarra eléctrica", {"electrica_limpia", "electrica_oscura", nullptr}, {Part::Arp, Part::Lead, Part::Chords}},
    {Sound::Requinto, "Requinto", {"requinto", nullptr, nullptr}, {Part::Lead, Part::Arp, Part::Counter}},
    {Sound::TwelveString, "Docerola", {"docerola", nullptr, nullptr}, {Part::Chords, Part::Arp, Part::Lead}},
    {Sound::BajoSexto, "Bajo sexto", {"bajo_sexto", nullptr, nullptr}, {Part::Chords, Part::Arp, Part::Lead}},
    {Sound::Harp, "Arpa", {"arpa", nullptr, nullptr}, {Part::Arp, Part::Lead, Part::Counter}},
    {Sound::Strings, "Cuerdas", {"cuerdas", "cuerdas_oscuras", "cuerdas"}, {Part::Pad, Part::Counter, Part::Lead}},
    {Sound::Pizzicato, "Pizzicato", {"pizzicato", nullptr, nullptr}, {Part::Arp, Part::Lead, Part::Counter}},
    {Sound::Choir, "Coro", {"coro", "coro_oscuro", "coro"}, {Part::Pad, Part::Counter, Part::Counter}},
    {Sound::Voices, "Voces suaves", {"voces_suaves", nullptr, nullptr}, {Part::Counter, Part::Pad, Part::Lead}},
    {Sound::Pad, "Pad", {"pad_calido", "pad_oscuro", "pad_ancho"}, {Part::Pad, Part::Pad, Part::Pad}},
    {Sound::Flute, "Flauta", {"flauta", "flauta_oscura", "flauta"}, {Part::Lead, Part::Counter, Part::Counter}},
    {Sound::PanFlute, "Flauta de pan", {"flauta_pan", nullptr, nullptr}, {Part::Lead, Part::Counter, Part::Counter}},
    {Sound::Whistle, "Silbido", {"silbido", nullptr, nullptr}, {Part::Lead, Part::Counter, Part::Counter}},
    {Sound::Trumpet, "Trompeta", {"trompeta", nullptr, nullptr}, {Part::Lead, Part::Counter, Part::Counter}},
    {Sound::Trombone, "Trombón", {"trombon", nullptr, nullptr}, {Part::Counter, Part::Lead, Part::Chords}},
    {Sound::Charcheta, "Charcheta", {"charcheta", nullptr, nullptr}, {Part::Chords, Part::Counter, Part::Counter}},
    {Sound::Tuba, "Tuba", {"tuba", nullptr, nullptr}, {Part::Bass, Part::Bass, Part::Bass}},
    {Sound::Accordion, "Acordeón", {"acordeon", nullptr, nullptr}, {Part::Lead, Part::Counter, Part::Chords}},
    {Sound::SynthLead, "Sintetizador", {"lead_trap", "lead_perreo", "lead_trap"}, {Part::Lead, Part::Counter, Part::Arp}},
    {Sound::Pluck, "Pulsado", {"pluck_tropical", "pluck_oscuro", "pluck_pulso"}, {Part::Arp, Part::Lead, Part::Chords}},
    {Sound::SuperSaw, "Supersierra", {"supersierra", nullptr, nullptr}, {Part::Chords, Part::Lead, Part::Pad}},
    {Sound::Bass808, "808", {"808_saturado", "808_saturado", "808_limpio"}, {Part::Bass, Part::Bass, Part::Bass}},
    {Sound::SubBass, "Sub", {"sub_redondo", "sub_perreo", "sub_redondo"}, {Part::Bass, Part::Bass, Part::Bass}},
    {Sound::SynthBass, "Bajo sintético", {"bajo_sinte", "bajo_sinte", "bajo_pulsado"}, {Part::Bass, Part::Bass, Part::Bass}},
    {Sound::ElectricBass, "Bajo eléctrico", {"bajo_electrico", nullptr, nullptr}, {Part::Bass, Part::Bass, Part::Bass}},
    {Sound::DoubleBass, "Contrabajo", {"contrabajo", nullptr, nullptr}, {Part::Bass, Part::Bass, Part::Bass}},
    {Sound::Tololoche, "Tololoche", {"tololoche", nullptr, nullptr}, {Part::Bass, Part::Bass, Part::Bass}},
    {Sound::LogDrum, "Log drum", {"log_drum", nullptr, nullptr}, {Part::Bass, Part::Bass, Part::Bass}},
    {Sound::Reese, "Reese", {"reese_oscuro", nullptr, nullptr}, {Part::Bass, Part::Bass, Part::Bass}},
    {Sound::Congas, "Congas", {}, {Part::Perc, Part::Perc, Part::Perc}},
    {Sound::Bongos, "Bongós", {}, {Part::Perc, Part::Perc, Part::Perc}},
    {Sound::Timbales, "Timbales", {}, {Part::Perc, Part::Perc, Part::Perc}},
    {Sound::Guira, "Güira", {}, {Part::Perc, Part::Perc, Part::Perc}},
    {Sound::Shaker, "Shaker", {}, {Part::Perc, Part::Perc, Part::Perc}},
    {Sound::Tambourine, "Pandereta", {}, {Part::Perc, Part::Perc, Part::Perc}},
    {Sound::Cowbell, "Cencerro", {}, {Part::Perc, Part::Perc, Part::Perc}},
    {Sound::Claps, "Palmas", {}, {Part::Snare, Part::Snare, Part::Snare}},
    {Sound::Snaps, "Chasquidos", {}, {Part::Snare, Part::Snare, Part::Snare}},
    {Sound::Rim, "Aro", {}, {Part::Snare, Part::Snare, Part::Snare}},
    {Sound::Toms, "Toms", {}, {Part::Perc, Part::Perc, Part::Perc}},
    {Sound::OpenHats, "Charles abierto", {}, {Part::Hats, Part::Hats, Part::Hats}},
    {Sound::AirHorn, "Bocina", {}, {Part::Fx, Part::Fx, Part::Fx}},
    {Sound::Siren, "Sirena", {}, {Part::Fx, Part::Fx, Part::Fx}},
    {Sound::Vinyl, "Vinilo", {}, {Part::Ambience, Part::Ambience, Part::Ambience}},
    {Sound::Rain, "Lluvia", {}, {Part::Ambience, Part::Ambience, Part::Ambience}},
    {Sound::Risers, "Subidas", {}, {Part::Fx, Part::Fx, Part::Fx}},
};

// Niveles por parte: bombo, bajo, caja, charles, percusion, acordes, colchon, arpegio, melodia, contra, transiciones, ambiente.
const std::vector<GenreDef>& table() {
    static const std::vector<GenreDef> t = {
        {Genre::Trap, "trap", "Trap", "Medio tiempo, 808 que resbala, charles con redobles y una melodía corta y oscura",
         120, 140, 168, 4, 4, 0.0f, 2.0f, "kit_trap", false, 150,
         {"i VI III VII", "i iv VI V", "i VI iv v", "i i VI VII", "i VI", "i iv", "i III VII VI", "i VII VI V"},
         {"vi IV I V", "I iii vi IV", "IV vi V I"},
         {{"Campanas oscuras", {Dark, Aggressive, None}, "campana_oscura", "flauta_oscura", nullptr, "coro_oscuro", "pluck_oscuro", "808_saturado", CS::None, CS::Broken8, MS::Bells},
          {"Piano de madrugada", {Dark, Sad, Epic}, "piano_oscuro", "voces_suaves", nullptr, "cuerdas_oscuras", "campana_cristal", "808_saturado", CS::None, CS::Broken8, MS::Bells},
          {"Guitarra y humo", {Sad, Romantic, Chill, Dreamy}, "flauta", "voces_suaves", nullptr, "pad_calido", "electrica_oscura", "808_limpio", CS::None, CS::Fingerpick, MS::Vocal},
          {"Flauta callejera", {Dark, Aggressive, Party}, "flauta_oscura", "campana_cristal", nullptr, "pad_oscuro", "pizzicato", "808_roto", CS::None, CS::Broken8, MS::Riff},
          {"Neones", {Happy, Epic, Dreamy, Party}, "lead_trap", "campana_hielo", nullptr, "pad_ancho", "pluck_pulso", "808_saturado", CS::None, CS::Broken16, MS::Vocal},
          {"Caja de música", {Sad, Dreamy, Dark}, "caja_musica", "cuerdas", nullptr, "pad_cristal", "arpa", "808_limpio", CS::None, CS::Broken8, MS::Bells}},
         {{-17, -13.5f, -17, -25, -27, -22, -28, -24, -20, -23, -26, -45}, 5.0f, 0, 62, 45, -7, 5, 2.0f, 0.5f}},

        {Genre::Reggaeton, "reggaeton", "Reggaetón clásico", "El ritmo de dembow de los 2000: bombo a negras, caja a contratiempo, timbal y pulsados",
         86, 92, 100, 4, 4, 0.10f, 4.0f, "kit_reggaeton", false, 165,
         {"i VI III VII", "i VII VI V", "i iv VII III", "i VI iv V", "i iv V i", "i III VII VI"},
         {"I V vi IV", "vi IV I V", "I vi IV V"},
         {{"Guitarra y luna", {Romantic, Sad, Chill, None}, "flauta", "voces_suaves", nullptr, "cuerdas", "guitarra_romantica", "sub_redondo", CS::None, CS::Fingerpick, MS::Vocal},
          {"Cuerdas pulsadas", {Dark, Epic, Aggressive, Party}, "pizzicato", "flauta", nullptr, "cuerdas_oscuras", "pluck_tropical", "bajo_sinte", CS::None, CS::Dembow, MS::Riff},
          {"Discoteca 2005", {Party, Aggressive, Happy, None}, "lead_perreo", "campana_cristal", nullptr, "pad_ancho", "pluck_tropical", "bajo_sinte", CS::None, CS::Dembow, MS::Riff},
          {"Playa de noche", {Happy, Party, Chill, Romantic}, "steel_drum", "flauta", nullptr, "pad_calido", "marimba", "sub_redondo", CS::None, CS::Dembow, MS::Vocal},
          {"Piano de despedida", {Sad, Romantic, Dreamy}, "piano_cola", "flauta", nullptr, "cuerdas", "guitarra_nailon", "sub_redondo", CS::None, CS::Fingerpick, MS::Vocal}},
         {{-16, -15.5f, -17, -28, -25, -22, -26, -22, -20, -23, -27, -45}, 3.5f, 1.0f, 58, 45, -8, 5, 2.0f, 0.5f}},

        {Genre::Perreo, "perreo", "Reggaetón actual (perreo)", "Dembow pesado y desnudo: sub hondo, poco sonido y mucho hueco",
         88, 95, 106, 4, 4, 0.12f, 3.0f, "kit_perreo", false, 160,
         {"i VI", "i VI III VII", "i i iv iv", "i VII VI VII", "i iv VI v", "i bII"},
         {"vi IV I V", "IV V vi I"},
         {{"Sótano", {Dark, Aggressive, Party, None}, "pluck_oscuro", "lead_seno", nullptr, "pad_oscuro", nullptr, "sub_perreo", CS::None, CS::None, MS::Riff},
          {"Luces rojas", {Party, Aggressive, Dark}, "lead_perreo", "campana_oscura", nullptr, "coro_oscuro", "pluck_oscuro", "sub_perreo", CS::None, CS::Dembow, MS::Riff},
          {"Nube", {Dreamy, Chill, Romantic, Sad}, "campana_hielo", "voces_suaves", nullptr, "pad_cristal", "pulsado_digital", "sub_redondo", CS::None, CS::Dembow, MS::Vocal},
          {"Eléctrico", {Sad, Romantic, Chill}, "electrica_limpia", "voces_suaves", nullptr, "pad_calido", "piano_electrico_digital", "sub_perreo", CS::None, CS::Dembow, MS::Vocal},
          {"Marimba nocturna", {Happy, Party, None}, "marimba", "flauta_oscura", nullptr, "pad_calido", "pulsado_digital", "sub_perreo", CS::None, CS::Dembow, MS::Riff}},
         {{-15.5f, -14, -18, -28, -26, -24, -28, -23.5f, -20.5f, -24, -27, -45}, 4.5f, 1.2f, 50, 50, -9, 5, 2.0f, 0.3f}},

        {Genre::Dembow, "dembow", "Dembow dominicano", "Rápido, crudo y en bucle: percusión delante, uno o dos acordes y cortes en seco",
         110, 118, 130, 4, 4, 0.05f, 3.0f, "kit_dembow", false, 140,
         {"i VII", "i i", "i VI", "i iv", "i bII"},
         {"I IV", "I V"},
         {{"Barrio", {Party, Aggressive, None}, "pluck_pulso", "lead_perreo", nullptr, nullptr, nullptr, "808_corto", CS::None, CS::None, MS::Riff},
          {"Teteo", {Party, Happy}, "lead_perreo", "steel_drum", nullptr, nullptr, "pluck_tropical", "808_corto", CS::None, CS::Dembow, MS::Riff},
          {"Marimba loca", {Happy, Party, Chill}, "marimba", "silbido", nullptr, nullptr, "pulsado_digital", "bajo_pulsado", CS::None, CS::Dembow, MS::Riff},
          {"Callejón", {Dark, Aggressive}, "pluck_oscuro", "lead_seno", nullptr, "coro_oscuro", nullptr, "808_corto", CS::None, CS::None, MS::Riff}},
         {{-14.5f, -15, -15.5f, -26, -21, -24, -29, -23.5f, -20.5f, -23, -25, -45}, 3.0f, 0, 35, 60, -12, 3, 3.0f, 0.8f}},

        {Genre::Drill, "drill", "Drill", "Oscuro y tenso: caja desplazada, charles de tres en tres y 808 que resbala entre notas",
         136, 142, 150, 4, 4, 0.0f, 2.0f, "kit_drill", false, 150,
         {"i VI iv V", "i iv i V", "i VI VII v", "i bII", "i VI", "i iv VI V", "i III iv V"},
         {"vi IV I V"},
         {{"Piano helado", {Dark, Aggressive, Sad, None}, "piano_oscuro", "cuerdas_oscuras", nullptr, "coro_oscuro", nullptr, "808_drill", CS::None, CS::None, MS::Riff},
          {"Cuerdas de tensión", {Epic, Dark, Aggressive}, "cuerdas_cortas", "campana_oscura", nullptr, "coro_oscuro", "piano_oscuro", "808_drill", CS::None, CS::Broken8, MS::Riff},
          {"Campana y coro", {Dark, Epic, Sad}, "campana_oscura", "flauta_oscura", nullptr, "coro_oscuro", "arpa", "808_drill", CS::None, CS::Broken8, MS::Bells},
          {"Flauta fría", {Sad, Dreamy, Dark}, "flauta_oscura", "campana_cristal", nullptr, "pad_oscuro", "electrica_oscura", "808_drill", CS::None, CS::Fingerpick, MS::Vocal}},
         {{-17, -13.5f, -16.5f, -25, -26, -22, -27, -24, -20.5f, -23, -27, -45}, 5.0f, 0, 60, 45, -8, 5, 2.0f, 0.3f}},

        {Genre::BoomBap, "boombap", "Boom bap", "Hip hop de los 90: bombo y caja con cuerpo, bajo redondo, acordes de jazz y polvo de vinilo",
         82, 90, 98, 4, 4, 0.34f, 9.0f, "kit_boombap", false, 165,
         {"i7 iv7", "i7 VImaj7 iv7 v7", "i7 iv7 VImaj7 V7", "iv7 i7", "i7 v7 VImaj7 VII", "VImaj7 v7 i7 i7"},
         {"ii7 V7 Imaj7 vi7", "Imaj7 iii7 vi7 IVmaj7"},
         {{"Teclas y polvo", {Chill, None, Dark, Sad}, "vibrafono", "flauta", "piano_electrico", nullptr, nullptr, "contrabajo", CS::Lazy, CS::None, MS::Sparse},
          {"Piano de sótano", {Dark, Sad, Aggressive}, "piano_vertical", "flauta", "piano_vertical", "cuerdas_oscuras", nullptr, "bajo_electrico", CS::Lazy, CS::None, MS::Riff},
          {"Cuerdas de cine", {Epic, Dark, Dreamy}, "cuerdas_cortas", "flauta", "piano_electrico", "organo_suave", nullptr, "contrabajo", CS::Lazy, CS::None, MS::Riff},
          {"Metal y humo", {Party, Happy, Aggressive}, "trompeta", "trombon", "piano_electrico", "organo_suave", nullptr, "bajo_electrico", CS::Stabs, CS::None, MS::Sparse}},
         {{-16.5f, -16.5f, -16.5f, -25.5f, -29, -21, -27, -24, -21, -24, -30, -39}, 2.5f, 0, 42, 55, -11, 4, 3.0f, -0.6f}},

        {Genre::RnB, "rnb", "R&B", "Lento y sedoso: acordes abiertos, chasquidos, sub suave y mucho aire para la voz",
         60, 72, 96, 4, 4, 0.16f, 7.0f, "kit_rnb", false, 175,
         {"VImaj7 v7 i7 iv7", "i7 iv7 VImaj7 VII", "iv7 v7 i7 i7", "VImaj7 VII i7 i7", "i7 VImaj7 IIImaj7 VII"},
         {"IVmaj7 iii7 vi7 V", "Imaj7 vi7 ii7 V7", "IVmaj7 V iii7 vi7", "Imaj7 iii7 IVmaj7 iv7"},
         {{"Terciopelo", {Romantic, Chill, None, Sad}, "electrica_limpia", "voces_suaves", "piano_electrico", "pad_calido", nullptr, "sub_redondo", CS::Lazy, CS::None, MS::Sparse},
          {"Neblina", {Dreamy, Sad, Chill}, "campana_cristal", "voces_suaves", "piano_electrico_digital", "pad_cristal", nullptr, "sub_redondo", CS::Lazy, CS::None, MS::Vocal},
          {"Media noche", {Dark, Sad, Romantic}, "lead_seno", "voces_suaves", "piano_oscuro", "pad_oscuro", nullptr, "808_limpio", CS::Lazy, CS::None, MS::Vocal},
          {"Cuerda y piel", {Romantic, Happy}, "guitarra_romantica", "voces_suaves", "piano_electrico", "cuerdas", nullptr, "bajo_electrico", CS::Lazy, CS::None, MS::Vocal}},
         {{-17.5f, -15.5f, -18.5f, -28, -29, -19.5f, -25, -24, -21, -24, -29, -46}, 3.0f, 0, 60, 45, -7, 7, 1.5f, 0.2f}},

        {Genre::Afrobeat, "afrobeat", "Afrobeat", "Sincopado y luminoso: shaker constante, aro contra el bombo, log drum y guitarra o marimba",
         96, 104, 116, 4, 4, 0.08f, 6.0f, "kit_afro", false, 170,
         {"i VI III VII", "VI VII i i", "iv v i i", "i iv VI VII", "VI v i VII"},
         {"I vi IV V", "IV V iii vi", "I IV vi V", "vi IV I V"},
         {{"Lagos al sol", {Happy, Party, None, Romantic}, "electrica_limpia", "voces_suaves", "piano_electrico_digital", "pad_calido", "marimba", "log_drum", CS::Chop, CS::Broken16, MS::Vocal},
          {"Kalimba", {Chill, Dreamy, Romantic}, "kalimba", "flauta", "piano_electrico", "pad_cristal", nullptr, "log_drum", CS::Chop, CS::None, MS::Vocal},
          {"Noche afro", {Dark, Sad, Party}, "flauta", "voces_suaves", "piano_electrico", "pad_oscuro", "electrica_apagada", "log_drum", CS::Chop, CS::Broken16, MS::Riff},
          {"Metales", {Party, Epic, Happy}, "trompeta", "trombon", "organo_suave", nullptr, "electrica_apagada", "bajo_electrico", CS::Chop, CS::Broken16, MS::Riff}},
         {{-17, -16, -20, -29, -23, -22, -27, -23, -21, -24, -28, -46}, 3.0f, 0.8f, 52, 45, -9, 4, 1.5f, 0.6f}},

        {Genre::Corrido, "corrido", "Corrido tumbado", "Sierreño moderno a tres: tololoche en el uno, charcheta de fondo, docerola y requinto que contesta",
         110, 140, 175, 3, 4, 0.0f, 6.0f, "kit_latino", false, 160,
         {"i VII VI V", "i iv V i", "i VI III VII", "i iv i V", "i III VII iv"},
         {"I V vi IV", "I IV V I", "vi IV I V", "I vi IV V"},
         {{"Sierreño bélico", {Aggressive, Dark, Party, None}, "requinto", "trombon", "charcheta", nullptr, "docerola", "tololoche", CS::Charcheta, CS::Strum, MS::Requinto},
          {"Romance de rancho", {Romantic, Sad, Chill}, "requinto", "guitarra_nailon", "bajo_sexto", nullptr, "docerola", "tololoche", CS::Charcheta, CS::Fingerpick, MS::Requinto},
          {"Banda y requinto", {Party, Happy, Epic}, "requinto", "trompeta", "charcheta", nullptr, "docerola", "tuba", CS::Charcheta, CS::Strum, MS::Requinto},
          {"Acordeón norteño", {Happy, Party, Romantic}, "acordeon", "requinto", "bajo_sexto", nullptr, "docerola", "tololoche", CS::Charcheta, CS::Strum, MS::Requinto}},
         {{-19, -16.5f, -22, -30, -28, -20, -28, -19, -18, -21, -34, -50}, 0, 0, 34, 55, -13, 4, 1.0f, 2.5f}},

        {Genre::House, "house", "House", "Bombo a negras, palmas en el dos y el cuatro, charles a contratiempo y acordes que respiran",
         118, 124, 130, 4, 4, 0.10f, 2.0f, "kit_house", false, 180,
         {"i VI III VII", "i7 iv7 VImaj7 v7", "VI VII i i", "i v VI iv", "i VII VI VII"},
         {"vi IV I V", "I V vi IV", "IV I V vi"},
         {{"Piano de verano", {Happy, Party, None, Epic}, "pluck_pulso", "voces_suaves", "piano_pop", "pad_ancho", nullptr, "bajo_pulsado", CS::Offbeat, CS::None, MS::Riff},
          {"Profundo", {Dark, Chill, Dreamy}, "campana_cristal", "voces_suaves", "piano_electrico_digital", "pad_calido", "pluck_oscuro", "bajo_sinte", CS::Offbeat, CS::Broken16, MS::Sparse},
          {"Pista central", {Epic, Party, Aggressive}, "supersierra", "campana_hielo", "stab_house", "pad_ancho", "pluck_tropical", "bajo_pulsado", CS::Offbeat, CS::Broken16, MS::Riff},
          {"Órgano y sudor", {Party, Chill, Happy}, "stab_house", "flauta", "organo_suave", nullptr, "marimba", "bajo_sinte", CS::Offbeat, CS::Broken16, MS::Riff}},
         {{-15, -17, -20, -25, -27, -20.5f, -26, -24, -20.5f, -24, -27, -48}, 3.0f, 4.0f, 58, 40, -8, 5, 2.0f, 0.8f}},

        {Genre::Pop, "pop", "Pop", "Forma clara, estribillo grande y melodía que se queda",
         92, 108, 126, 4, 4, 0.0f, 4.0f, "kit_pop", true, 175,
         {"i VI III VII", "VI VII i v", "i III VII iv", "i iv VI V"},
         {"I V vi IV", "vi IV I V", "I vi IV V", "IV I V vi", "I IV vi V"},
         {{"Estadio", {Epic, Happy, Party, None}, "supersierra", "campana_hielo", "piano_pop", "pad_ancho", "pluck_tropical", "bajo_sinte", CS::Pulse8, CS::Broken16, MS::Vocal},
          {"Guitarra y sol", {Happy, Romantic, Chill}, "electrica_limpia", "cuerdas", "guitarra_acero", "pad_calido", "celesta", "bajo_electrico", CS::Strum, CS::Broken8, MS::Vocal},
          {"Sinte 80", {Dreamy, Sad, Party}, "lead_trap", "campana_cristal", "pad_ancho", "voces_suaves", "pluck_pulso", "bajo_pulsado", CS::Sustain, CS::Broken16, MS::Vocal},
          {"Piano y corazón", {Sad, Romantic, Dreamy}, "campana_cristal", "voces_suaves", "piano_cola", "cuerdas", nullptr, "sub_redondo", CS::Pulse8, CS::None, MS::Vocal}},
         {{-16.5f, -17, -17.5f, -27, -27, -20, -26, -23.5f, -20, -23.5f, -27, -48}, 2.5f, 2.0f, 60, 40, -8, 5, 2.0f, 0.8f}},

        {Genre::LoFi, "lofi", "Lo-fi", "Tranquilo y polvoriento: acordes de séptima, batería perezosa, vinilo y todo un poco apagado",
         68, 78, 90, 4, 4, 0.40f, 12.0f, "kit_lofi", true, 150,
         {"i7 iv7 VImaj7 v7", "VImaj7 v7 iv7 i7", "iv7 VII IIImaj7 VImaj7"},
         {"ii7 V7 Imaj7 vi7", "IVmaj7 iii7 ii7 Imaj7", "Imaj7 vi7 ii7 V7", "IVmaj7 V7 iii7 vi7"},
         {{"Tarde gris", {Sad, Chill, Dreamy, None}, "kalimba", "voces_suaves", "piano_electrico_lofi", "pad_calido", nullptr, "bajo_electrico", CS::Lazy, CS::None, MS::Sparse},
          {"Piano viejo", {Sad, Romantic, Chill}, "vibrafono", "cuerdas_oscuras", "piano_lofi", nullptr, nullptr, "contrabajo", CS::Lazy, CS::None, MS::Sparse},
          {"Guitarra en el balcón", {Chill, Romantic, Happy}, "flauta", "vibrafono", "guitarra_nailon", "pad_calido", nullptr, "bajo_electrico", CS::Fingerpick, CS::None, MS::Sparse}},
         {{-18, -17.5f, -19, -29, -31, -18.5f, -25.5f, -24, -22, -25, -32, -36}, 2.0f, 0, 48, 65, -9, 5, 1.5f, -2.0f}},

        {Genre::Ballad, "balada", "Balada", "Piano, cuerdas y espacio: crece poco a poco y lo da todo al final",
         58, 70, 84, 4, 4, 0.0f, 8.0f, "kit_acustico", true, 190,
         {"i VI III VII", "i iv VII III", "i v VI iv", "VI VII i i"},
         {"I V vi IV", "I vi IV V", "I iii IV V", "vi IV I V", "I V ii IV"},
         {{"Piano y cuerdas", {Sad, Romantic, Epic, None}, "guitarra_romantica", "flauta", "piano_cola", "cuerdas", nullptr, "bajo_electrico", CS::Ballad, CS::None, MS::Flowing},
          {"Guitarra íntima", {Romantic, Chill, Sad}, "guitarra_romantica", "flauta", "guitarra_nailon", "cuerdas", nullptr, "contrabajo", CS::Fingerpick, CS::None, MS::Flowing},
          {"Piano de fieltro", {Dreamy, Sad, Chill}, "celesta", "voces_suaves", "piano_fieltro", "pad_cristal", nullptr, "sub_redondo", CS::Ballad, CS::None, MS::Flowing},
          {"Despedida", {Epic, Sad, Romantic}, "flauta", "voces_suaves", "piano_pop", "cuerdas", "arpa", "bajo_electrico", CS::Ballad, CS::Broken8, MS::Flowing}},
         {{-19, -18.5f, -19.5f, -30, -31, -17.5f, -23, -24, -20, -23, -30, -48}, 1.5f, 0, 72, 40, -5, 6, 1.0f, 1.5f}},
    };
    return t;
}

}  // namespace

const GenreDef& genreDef(Genre g) { return table()[size_t(std::clamp(int(g), 0, int(Genre::Count) - 1))]; }
const char* genreKey(Genre g) { return genreDef(g).key; }
const char* genreName(Genre g) { return genreDef(g).name; }
const char* genreAbout(Genre g) { return genreDef(g).about; }
bool genreFromKey(const std::string& key, Genre& out) {
    for (const GenreDef& d : table())
        if (key == d.key) {
            out = d.genre;
            return true;
        }
    return false;
}
void genreTempo(Genre g, int& lo, int& mid, int& hi) {
    const GenreDef& d = genreDef(g);
    lo = d.bpmLo;
    mid = d.bpmMid;
    hi = d.bpmHi;
}

const char* moodKey(Mood m) {
    static const char* const k[] = {"", "oscuro", "triste", "romantico", "alegre", "agresivo", "tranquilo", "epico", "fiesta", "sonador"};
    return k[std::clamp(int(m), 0, int(Mood::Count) - 1)];
}
const char* moodName(Mood m) {
    static const char* const k[] = {"", "oscuro", "triste", "romántico", "alegre", "agresivo", "tranquilo", "épico", "de fiesta", "soñador"};
    return k[std::clamp(int(m), 0, int(Mood::Count) - 1)];
}
const char* sectionName(SectionKind k) {
    static const char* const n[] = {"Intro", "Verso", "Preestribillo", "Estribillo", "Puente", "Final"};
    return n[std::clamp(int(k), 0, int(SectionKind::Count) - 1)];
}
const char* partKey(Part p) {
    static const char* const k[] = {"bombo", "bajo", "caja", "charles", "percusion", "acordes", "colchon", "arpegio",
                                    "melodia", "contramelodia", "transiciones", "ambiente"};
    return k[std::clamp(int(p), 0, int(Part::Count) - 1)];
}

const SoundRange& rangeOf(const std::string& preset) {
    static const SoundRange other{"", 40, 88, 60, 79, false};
    for (const SoundRange& r : kRanges)
        if (preset == r.preset) return r;
    return other;
}
const SoundDef& soundDef(Sound s) { return kSounds[size_t(std::clamp(int(s), 0, int(Sound::Count) - 1))]; }
const char* soundName(Sound s) { return soundDef(s).name; }

const char* soundPreset(Sound s, const BeatRequest& r) {
    const SoundDef& d = soundDef(s);
    auto is = [&](Mood m) { return r.mood == m || r.mood2 == m; };
    const bool darkMood = is(Mood::Dark) || is(Mood::Aggressive) || r.bright < 0;
    const bool brightMood = is(Mood::Happy) || is(Mood::Party) || is(Mood::Romantic) || r.bright > 0;
    // Los sonidos polvorientos son cosa del lo-fi, no de "oscuro".
    if (r.genre == Genre::LoFi && s == Sound::Piano) return "piano_lofi";
    if (r.genre == Genre::LoFi && s == Sound::ElectricPiano) return "piano_electrico_lofi";
    if (r.genre == Genre::Drill && s == Sound::Bass808) return "808_drill";
    if (r.genre == Genre::Dembow && s == Sound::Bass808) return "808_corto";
    if (s == Sound::ElectricPiano) return brightMood && !darkMood ? "piano_electrico_digital" : "piano_electrico";
    if (darkMood && d.presets[1]) return d.presets[1];
    if (brightMood && d.presets[2]) return d.presets[2];
    return d.presets[0];
}

}  // namespace surge::beat
