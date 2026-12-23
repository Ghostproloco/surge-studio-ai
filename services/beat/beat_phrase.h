#pragma once
// SURGE · Instrumentales a peticion: los botones y la frase.
//
// En la ventana manda la frase que se escribe. Los botones (genero, ambiente, instrumentos, tempo...) no guardan nada por
// su cuenta: cambian esas palabras en la frase y dejan el resto como estaba, asi que siempre se ve lo que se va a pedir y
// las dos formas de pedirlo se pueden mezclar. Todo son funciones puras: texto que entra, texto que sale.
#include <string>
#include <vector>

#include "services/beat/beat.h"

namespace surge::beat {

// De que habla cada trozo de la frase.
enum class Facet : int { Genre, Mood, Sound, Melody, Drums, Bass, Glide, Percussion, Tempo, Key, Length, Loop, Chords, Era, HowMany, Artist, Other };
struct PhrasePart {
    Facet facet = Facet::Other;
    int value = 0;          // Genre, Mood o Sound (los demas, 0)
    bool on = true;         // false: "sin piano", "menos triste"
    size_t at = 0, length = 0;  // su sitio en el texto, en bytes
};
// Los trozos entendidos, en orden.
std::vector<PhrasePart> phraseParts(const std::string& text);

std::string withGenre(const std::string& text, Genre g);
std::string withMood(const std::string& text, Mood m);              // Mood::None: sin ambiente
std::string withSound(const std::string& text, Sound s, bool on);   // false: se deja de nombrar (no es "sin piano")
std::string withoutPart(const std::string& text, Facet part, bool off);  // Melody, Drums o Bass: "sin melodía"
std::string withOnly(const std::string& text, bool on);             // "solo con piano": los que se nombran y nadie mas
std::string withGlide(const std::string& text, bool on);
std::string withTempo(const std::string& text, int bpm);            // 0: el del genero
std::string withKey(const std::string& text, int key, int mode);    // key -1: la que mejor vaya; mode 1 mayor, 2 menor
std::string withLength(const std::string& text, int seconds);       // 0: la habitual
std::string withLoop(const std::string& text, int bars);            // 0: la cancion entera

}  // namespace surge::beat
