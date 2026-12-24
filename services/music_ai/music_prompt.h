#pragma once
// Lo que se le pide a la IA de musica: la instrumental que ha compuesto SURGE, contada en ingles, que es como aprendio la red.
//
// Funciones puras: con el mismo plan sale siempre el mismo texto.
#include <string>

#include "services/beat/beat.h"

namespace surge::musicai {

// Que se vuelve a tocar: la cancion entera o solo una familia de instrumentos.
enum class Stem : int { All, Drums, Bass, Music, Count };
const char* stemKey(Stem s);   // "todo", "bateria", "bajo", "musica" (estable: va en los nombres de archivo)
const char* stemName(Stem s);  // "Todo", "Batería", "Bajo", "Melodía y acordes"
bool inStem(beat::Part p, Stem s);
// Si en ese plan hay algo que tocar de esa familia.
bool hasStem(const beat::BeatPlan& p, Stem s);

// "Dark modern trap instrumental, glass bell melody, ..."
std::string caption(const beat::BeatPlan& p, Stem s = Stem::All);
// Las partes de la cancion, cada una con su etiqueta: "[Intro]\n[Instrumental]\n\n[Verse 1]\n..."
std::string tags(const beat::BeatPlan& p);
// Lo mismo para que la invente ella desde cero: un parrafo que cuenta la cancion, y las partes con lo que suena en cada una ("[Intro - Glass Bell]").
std::string story(const beat::BeatPlan& p);
std::string shots(const beat::BeatPlan& p);
std::string keyName(const beat::BeatPlan& p);  // "G# minor"
std::string meter(const beat::BeatPlan& p);    // "4", "3" o "6"

}  // namespace surge::musicai
