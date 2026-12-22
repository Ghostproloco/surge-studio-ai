#pragma once
// Piezas de los kits de percusion: cada golpe es una suma de capas descrita con numeros (sin muestras de nadie).
// Cambiar un kit es cambiar esta tabla (kit_pieces.cpp), no el motor (inst_kit.cpp).
#include <cstdint>

namespace surge::inst {

// Cuerpo con caida de tono: bombos, toms y el "pum" de la caja.
struct ToneLayer {
    float lvl = 0, hz = 60;
    float up = 0, upMs = 20;    // al empezar suena (1 + up) veces mas agudo y cae con esa constante de tiempo
    float up2 = 0, up2Ms = 3;   // segunda caida, muy corta: el clic
    float hold = 0, ms = 200;   // meseta y caida a -60 dB
    float tri = 0;              // 0 seno, 1 triangulo (mas armonicos)
};
// Ruido con su banda, su resonancia y su envolvente: bordonera, aire, palmas, semillas, platos.
struct NoiseLayer {
    float lvl = 0;
    float hp = 200, lp = 16000;
    float pk = 0, pkQ = 1, pkLvl = 0;
    float atk = 0, hold = 0, ms = 100;
    float tail = 0, tailMs = 0;   // parte del nivel que cae mas despacio (la sala)
    float wide = 0;               // 0 mono, 1 cada lado con su ruido
    float dark = 1;               // el paso bajo baja hasta dark*lp cuando el golpe se apaga
    int hits = 1;                 // golpes seguidos (palmas)
    float gap = 10;               // ms entre ellos
    float grains = 0;             // granos por segundo (semillas, rayado); 0 = ruido seguido
};
// Modos: senos que se apagan. Parches, madera, campanas de metal.
struct ModeLayer {
    float lvl = 0, hz = 400, ms = 100;
    int set = 0;                  // que proporciones (ver kModeSets)
    float bend = 0, bendMs = 12;  // el parche se tensa con el golpe
};
// Seis ondas cuadradas inarmonicas filtradas: charles y platos.
struct MetalLayer {
    float lvl = 0, mult = 1.5f, hp = 7000, lp = 15000, ms = 60;
    int set = 0;
    float ring = 0;               // 0 sumadas (caja de ritmos) .. 1 multiplicadas entre si (plato de verdad)
};
enum class PieceGroup : uint8_t { Kick, Snare, Hat, Perc };
struct Piece {
    ToneLayer a, b;
    ModeLayer modes;
    MetalLayer metal;
    NoiseLayer n1, n2;
    float drive = 0;              // 0..1
    float lp = 0;                 // paso bajo final; 0 = sin filtro
    float pan = 0, gain = 1;
    int choke = 0;                // las del mismo grupo se ahogan entre si
    bool mono = false;            // repetirla apaga la anterior
    PieceGroup group = PieceGroup::Perc;
};

constexpr int kMaxModes = 8;
struct ModeSet {
    int n;
    float ratio[kMaxModes], amp[kMaxModes], dec[kMaxModes];
};
extern const ModeSet kModeSets[];
enum ModeSetId { MsMembrane, MsWood, MsCowbell, MsTimbal, MsRim, MsTriangle, MsJingle, MsSnap, MsPing };
extern const float kMetalSets[2][6];

enum KitId : int {
    KitTrap, KitReggaeton, KitPerreo, KitDembow, KitDrill, KitBoomBap, KitRnB, KitAfro, KitLatin, KitHouse, KitPop,
    KitLoFi, KitAcoustic, KitCount
};
extern const char* const kKitNames[KitCount];

// Pieza de esa nota en ese kit. Devuelve false si la nota no suena.
bool kitPiece(int kit, int pitch, Piece& out);

}  // namespace surge::inst
