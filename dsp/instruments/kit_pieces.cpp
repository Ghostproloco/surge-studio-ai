#include "dsp/instruments/kit_pieces.h"

#include "dsp/instruments/instrument.h"

namespace surge::inst {

const char* const kKitNames[KitCount] = {"Trap",      "Reggaetón", "Perreo", "Dembow", "Drill", "Boom bap", "R&B",
                                         "Afrobeat",  "Latino",    "House",  "Pop",    "Lo-fi", "Acústico"};

// Proporciones de los modos de cada familia, su nivel y cuanto duran respecto al primero.
const ModeSet kModeSets[] = {
    {6, {1, 1.50f, 1.98f, 2.44f, 2.92f, 3.47f}, {1, 0.42f, 0.30f, 0.17f, 0.11f, 0.07f}, {1, 0.52f, 0.40f, 0.30f, 0.24f, 0.2f}},
    {4, {1, 1.62f, 2.41f, 3.36f}, {1, 0.45f, 0.30f, 0.16f}, {1, 0.7f, 0.45f, 0.3f}},
    {6, {1, 1.482f, 2.13f, 2.67f, 3.52f, 4.61f}, {0.85f, 1, 0.38f, 0.30f, 0.20f, 0.12f}, {1, 0.9f, 0.5f, 0.45f, 0.35f, 0.25f}},
    {7, {1, 1.59f, 2.14f, 2.65f, 3.16f, 4.05f, 5.13f}, {1, 0.62f, 0.52f, 0.42f, 0.34f, 0.24f, 0.18f}, {1, 0.8f, 0.72f, 0.6f, 0.52f, 0.42f, 0.35f}},
    {5, {1, 2.23f, 3.71f, 5.02f, 7.1f}, {0.55f, 0.6f, 1, 0.55f, 0.30f}, {1, 0.7f, 0.6f, 0.45f, 0.3f}},
    {6, {1, 1.688f, 2.417f, 3.012f, 3.871f, 4.55f}, {1, 0.7f, 0.65f, 0.5f, 0.35f, 0.2f}, {1, 0.9f, 0.75f, 0.6f, 0.5f, 0.4f}},
    {6, {1, 1.263f, 1.519f, 1.934f, 2.287f, 2.71f}, {1, 0.85f, 0.7f, 0.6f, 0.45f, 0.35f}, {1, 0.9f, 0.85f, 0.7f, 0.6f, 0.5f}},
    {4, {1, 1.41f, 1.93f, 2.62f}, {1, 0.7f, 0.45f, 0.3f}, {1, 0.8f, 0.6f, 0.45f}},
    {7, {1, 1.342f, 1.671f, 2.113f, 2.529f, 3.017f, 3.74f}, {0.6f, 0.8f, 1, 0.8f, 0.7f, 0.5f, 0.3f}, {1, 0.9f, 0.85f, 0.7f, 0.6f, 0.5f, 0.4f}},
};
const float kMetalSets[2][6] = {{205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f},
                                {317.0f, 465.0f, 551.0f, 749.0f, 872.0f, 1113.0f}};

namespace {

using G = PieceGroup;

Piece kick(ToneLayer a, ToneLayer b, NoiseLayer click, NoiseLayer air, float drive, float gain, float lp = 0) {
    Piece p;
    p.a = a;
    p.b = b;
    p.n1 = click;
    p.n2 = air;
    p.drive = drive;
    p.gain = gain;
    p.lp = lp;
    p.mono = true;
    p.group = G::Kick;
    return p;
}

Piece kickOf(int kit) {
    switch (kit) {
        case KitTrap:
            return kick({.lvl = 1, .hz = 48, .up = 2.3f, .upMs = 20, .up2 = 9, .up2Ms = 2.0f, .hold = 10, .ms = 270},
                        {.lvl = 0.26f, .hz = 172, .up = 1.1f, .upMs = 7, .ms = 70},
                        {.lvl = 0.42f, .hp = 1900, .lp = 9500, .ms = 9}, {.lvl = 0.07f, .hp = 140, .lp = 2600, .ms = 80}, 0.55f, 0.92f);
        case KitReggaeton:
            return kick({.lvl = 1, .hz = 52, .up = 1.6f, .upMs = 24, .up2 = 4, .up2Ms = 2.5f, .hold = 22, .ms = 400},
                        {.lvl = 0.20f, .hz = 118, .up = 0.6f, .upMs = 10, .ms = 110},
                        {.lvl = 0.26f, .hp = 900, .lp = 5200, .ms = 12}, {.lvl = 0.05f, .hp = 100, .lp = 1500, .ms = 90}, 0.35f, 0.95f);
        case KitPerreo:
            return kick({.lvl = 1, .hz = 46, .up = 2.0f, .upMs = 27, .up2 = 6, .up2Ms = 2.4f, .hold = 28, .ms = 430},
                        {.lvl = 0.22f, .hz = 142, .up = 0.9f, .upMs = 9, .ms = 85},
                        {.lvl = 0.30f, .hp = 1400, .lp = 7000, .ms = 10}, {}, 0.48f, 0.92f);
        case KitDembow:
            return kick({.lvl = 1, .hz = 56, .up = 2.1f, .upMs = 18, .up2 = 7, .up2Ms = 2.2f, .hold = 14, .ms = 280},
                        {.lvl = 0.30f, .hz = 160, .up = 0.8f, .upMs = 9, .ms = 85},
                        {.lvl = 0.42f, .hp = 1300, .lp = 7600, .ms = 13}, {.lvl = 0.08f, .hp = 120, .lp = 2200, .ms = 90}, 0.75f, 0.88f);
        case KitDrill:
            return kick({.lvl = 1, .hz = 50, .up = 2.1f, .upMs = 16, .up2 = 9, .up2Ms = 1.9f, .hold = 6, .ms = 220},
                        {.lvl = 0.30f, .hz = 185, .up = 1.0f, .upMs = 6, .ms = 62},
                        {.lvl = 0.46f, .hp = 2100, .lp = 10500, .ms = 8}, {}, 0.5f, 0.92f);
        case KitBoomBap:
            return kick({.lvl = 1, .hz = 62, .up = 0.95f, .upMs = 13, .up2 = 3, .up2Ms = 2.6f, .hold = 14, .ms = 215},
                        {.lvl = 0.42f, .hz = 113, .up = 0.4f, .upMs = 10, .ms = 130},
                        {.lvl = 0.50f, .hp = 700, .lp = 4200, .ms = 24}, {.lvl = 0.26f, .hp = 90, .lp = 1500, .ms = 150, .wide = 0.4f}, 0.62f, 0.9f, 7000);
        case KitRnB:
            return kick({.lvl = 1, .hz = 50, .up = 1.3f, .upMs = 22, .up2 = 3, .up2Ms = 2.5f, .hold = 18, .ms = 360},
                        {.lvl = 0.16f, .hz = 120, .ms = 100}, {.lvl = 0.22f, .hp = 1000, .lp = 5200, .ms = 10}, {}, 0.25f, 0.98f);
        case KitAfro:
            return kick({.lvl = 1, .hz = 56, .up = 1.5f, .upMs = 18, .up2 = 4, .up2Ms = 2.4f, .hold = 14, .ms = 290},
                        {.lvl = 0.22f, .hz = 130, .ms = 90}, {.lvl = 0.28f, .hp = 1100, .lp = 6000, .ms = 10}, {}, 0.35f, 0.95f);
        case KitLatin:
            return kick({.lvl = 1, .hz = 70, .up = 0.5f, .upMs = 16, .hold = 8, .ms = 300},
                        {.lvl = 0.40f, .hz = 118, .up = 0.2f, .upMs = 12, .ms = 190},
                        {.lvl = 0.30f, .hp = 500, .lp = 3200, .ms = 16}, {.lvl = 0.10f, .hp = 90, .lp = 900, .ms = 190, .wide = 0.5f}, 0.15f, 0.95f);
        case KitHouse:
            return kick({.lvl = 1, .hz = 49, .up = 2.7f, .upMs = 26, .up2 = 7, .up2Ms = 2.6f, .hold = 26, .ms = 380},
                        {.lvl = 0.16f, .hz = 150, .up = 0.8f, .upMs = 9, .ms = 80},
                        {.lvl = 0.34f, .hp = 2300, .lp = 12000, .ms = 8}, {}, 0.55f, 0.92f);
        case KitPop:
            return kick({.lvl = 1, .hz = 54, .up = 1.6f, .upMs = 17, .up2 = 5, .up2Ms = 2.2f, .hold = 14, .ms = 300},
                        {.lvl = 0.30f, .hz = 98, .up = 0.4f, .upMs = 10, .ms = 150},
                        {.lvl = 0.42f, .hp = 1900, .lp = 8800, .ms = 12}, {.lvl = 0.08f, .hp = 90, .lp = 1400, .ms = 130, .wide = 0.5f}, 0.38f, 0.93f);
        case KitLoFi:
            return kick({.lvl = 1, .hz = 58, .up = 0.9f, .upMs = 16, .hold = 14, .ms = 250}, {.lvl = 0.32f, .hz = 104, .ms = 130},
                        {.lvl = 0.40f, .hp = 500, .lp = 2600, .ms = 26}, {.lvl = 0.16f, .hp = 90, .lp = 1000, .ms = 160, .wide = 0.4f}, 0.5f, 0.92f, 2800);
        default:
            return kick({.lvl = 1, .hz = 58, .up = 0.75f, .upMs = 12, .up2 = 2, .up2Ms = 2.2f, .hold = 8, .ms = 300},
                        {.lvl = 0.34f, .hz = 97, .up = 0.2f, .upMs = 9, .ms = 170},
                        {.lvl = 0.34f, .hp = 1500, .lp = 6000, .ms = 15}, {.lvl = 0.14f, .hp = 80, .lp = 900, .ms = 230, .wide = 0.6f}, 0.18f, 0.95f);
    }
}

Piece snare(ToneLayer a, ToneLayer b, NoiseLayer body, NoiseLayer crack, float drive, float gain, float lp = 0) {
    Piece p;
    p.a = a;
    p.b = b;
    p.n1 = body;
    p.n2 = crack;
    p.drive = drive;
    p.gain = gain;
    p.lp = lp;
    p.group = G::Snare;
    return p;
}

Piece snareOf(int kit) {
    switch (kit) {
        case KitTrap:
            return snare({.lvl = 0.62f, .hz = 194, .up = 0.55f, .upMs = 8, .ms = 135}, {.lvl = 0.28f, .hz = 321, .up = 0.3f, .upMs = 6, .ms = 85},
                         {.lvl = 0.62f, .hp = 1000, .lp = 11500, .pk = 2300, .pkQ = 1.1f, .pkLvl = 0.6f, .ms = 185, .tail = 0.14f, .tailMs = 330, .wide = 0.32f},
                         {.lvl = 0.60f, .hp = 3400, .lp = 14500, .ms = 26, .wide = 0.1f}, 0.5f, 0.82f);
        case KitReggaeton:
            return snare({.lvl = 0.60f, .hz = 226, .up = 0.35f, .upMs = 8, .ms = 120}, {.lvl = 0.42f, .hz = 408, .up = 0.15f, .upMs = 6, .ms = 105},
                         {.lvl = 0.52f, .hp = 1300, .lp = 10000, .pk = 2900, .pkQ = 1.2f, .pkLvl = 0.6f, .ms = 145, .tail = 0.10f, .tailMs = 260, .wide = 0.25f},
                         {.lvl = 0.50f, .hp = 3000, .lp = 12500, .ms = 20}, 0.38f, 0.86f);
        case KitPerreo:
            return snare({.lvl = 0.55f, .hz = 262, .up = 0.4f, .upMs = 7, .ms = 82}, {.lvl = 0.40f, .hz = 523, .up = 0.1f, .upMs = 5, .ms = 62},
                         {.lvl = 0.50f, .hp = 1600, .lp = 9500, .pk = 3300, .pkQ = 1.3f, .pkLvl = 0.5f, .ms = 105, .tail = 0.08f, .tailMs = 220, .wide = 0.3f},
                         {.lvl = 0.55f, .hp = 3600, .lp = 13000, .ms = 16}, 0.48f, 0.86f);
        case KitDembow:
            return snare({.lvl = 0.66f, .hz = 238, .up = 0.45f, .upMs = 8, .ms = 105}, {.lvl = 0.40f, .hz = 431, .up = 0.2f, .upMs = 6, .ms = 82},
                         {.lvl = 0.62f, .hp = 1200, .lp = 9500, .pk = 2600, .pkQ = 1.1f, .pkLvl = 0.6f, .ms = 125, .wide = 0.15f},
                         {.lvl = 0.55f, .hp = 2800, .lp = 11500, .ms = 20}, 0.72f, 0.80f);
        case KitDrill:
            return snare({.lvl = 0.58f, .hz = 208, .up = 0.5f, .upMs = 7, .ms = 110}, {.lvl = 0.30f, .hz = 347, .up = 0.3f, .upMs = 5, .ms = 75},
                         {.lvl = 0.60f, .hp = 1100, .lp = 10500, .pk = 1900, .pkQ = 1.2f, .pkLvl = 0.6f, .ms = 150, .tail = 0.12f, .tailMs = 300, .wide = 0.35f},
                         {.lvl = 0.62f, .hp = 3200, .lp = 14000, .ms = 22}, 0.52f, 0.82f);
        case KitBoomBap:
            return snare({.lvl = 0.66f, .hz = 184, .up = 0.35f, .upMs = 9, .ms = 160}, {.lvl = 0.30f, .hz = 288, .up = 0.2f, .upMs = 7, .ms = 110},
                         {.lvl = 0.70f, .hp = 520, .lp = 7600, .pk = 1500, .pkQ = 0.9f, .pkLvl = 0.5f, .ms = 210, .tail = 0.24f, .tailMs = 380, .wide = 0.25f},
                         {.lvl = 0.58f, .hp = 2300, .lp = 9500, .ms = 28}, 0.66f, 0.78f, 9500);
        case KitRnB:
            return snare({.lvl = 0.42f, .hz = 192, .up = 0.4f, .upMs = 8, .ms = 120}, {.lvl = 0.18f, .hz = 304, .ms = 90},
                         {.lvl = 0.52f, .hp = 1500, .lp = 9800, .pk = 2600, .pkQ = 1.0f, .pkLvl = 0.4f, .ms = 170, .tail = 0.18f, .tailMs = 340, .wide = 0.45f},
                         {.lvl = 0.42f, .hp = 3400, .lp = 12500, .ms = 20}, 0.22f, 0.92f);
        case KitAfro:
            return snare({.lvl = 0.52f, .hz = 247, .up = 0.3f, .upMs = 7, .ms = 95}, {.lvl = 0.34f, .hz = 452, .ms = 70},
                         {.lvl = 0.48f, .hp = 1800, .lp = 9500, .pk = 3000, .pkQ = 1.2f, .pkLvl = 0.5f, .ms = 110, .wide = 0.3f},
                         {.lvl = 0.42f, .hp = 3400, .lp = 12000, .ms = 16}, 0.32f, 0.90f);
        case KitLatin:  // tarola
            return snare({.lvl = 0.48f, .hz = 238, .up = 0.2f, .upMs = 8, .ms = 140}, {.lvl = 0.34f, .hz = 379, .ms = 110},
                         {.lvl = 0.74f, .hp = 1600, .lp = 11500, .pk = 4200, .pkQ = 0.9f, .pkLvl = 0.5f, .ms = 170, .tail = 0.18f, .tailMs = 300, .wide = 0.35f},
                         {.lvl = 0.42f, .hp = 3000, .lp = 12500, .ms = 18}, 0.18f, 0.90f);
        case KitHouse:
            return snare({.lvl = 0.56f, .hz = 202, .up = 0.5f, .upMs = 8, .ms = 115}, {.lvl = 0.26f, .hz = 331, .ms = 80},
                         {.lvl = 0.66f, .hp = 1200, .lp = 11500, .pk = 2400, .pkQ = 1.0f, .pkLvl = 0.5f, .ms = 160, .wide = 0.35f},
                         {.lvl = 0.5f, .hp = 3400, .lp = 14000, .ms = 20}, 0.42f, 0.85f);
        case KitPop:
            return snare({.lvl = 0.60f, .hz = 188, .up = 0.35f, .upMs = 9, .ms = 160}, {.lvl = 0.28f, .hz = 297, .up = 0.2f, .upMs = 7, .ms = 115},
                         {.lvl = 0.66f, .hp = 900, .lp = 11000, .pk = 2100, .pkQ = 0.9f, .pkLvl = 0.5f, .ms = 225, .tail = 0.20f, .tailMs = 420, .wide = 0.4f},
                         {.lvl = 0.55f, .hp = 3000, .lp = 13500, .ms = 26}, 0.35f, 0.84f);
        case KitLoFi:
            return snare({.lvl = 0.62f, .hz = 178, .up = 0.3f, .upMs = 9, .ms = 150}, {.lvl = 0.24f, .hz = 271, .ms = 100},
                         {.lvl = 0.66f, .hp = 480, .lp = 4600, .pk = 1300, .pkQ = 0.9f, .pkLvl = 0.5f, .ms = 185, .tail = 0.20f, .tailMs = 330, .wide = 0.25f},
                         {.lvl = 0.45f, .hp = 1800, .lp = 5200, .ms = 24}, 0.5f, 0.88f, 5200);
        default:
            return snare({.lvl = 0.55f, .hz = 182, .up = 0.25f, .upMs = 9, .ms = 230}, {.lvl = 0.30f, .hz = 276, .up = 0.1f, .upMs = 7, .ms = 170},
                         {.lvl = 0.55f, .hp = 900, .lp = 9500, .pk = 1900, .pkQ = 0.8f, .pkLvl = 0.4f, .ms = 290, .tail = 0.26f, .tailMs = 520, .wide = 0.45f},
                         {.lvl = 0.42f, .hp = 2800, .lp = 11500, .ms = 24}, 0.12f, 0.95f);
    }
}

Piece clapOf(int kit) {
    Piece p;
    const bool dark = kit == KitLoFi || kit == KitBoomBap;
    const bool dry = kit == KitDembow || kit == KitPerreo;
    p.n1 = {.lvl = 0.95f, .hp = 620, .lp = dark ? 5200.0f : 9000.0f, .pk = kit == KitHouse ? 1050.0f : 1320.0f, .pkQ = 1.3f,
            .pkLvl = 1.1f, .ms = dry ? 120.0f : 170.0f, .tail = dry ? 0.12f : 0.30f, .tailMs = 340, .wide = 0.75f, .hits = 4, .gap = 9.2f};
    p.n2 = {.lvl = dark ? 0.12f : 0.34f, .hp = 4200, .lp = dark ? 7000.0f : 14500.0f, .ms = 90, .wide = 0.9f, .hits = 4, .gap = 9.2f};
    p.drive = 0.3f;
    p.gain = 0.9f;
    p.group = G::Snare;
    return p;
}

Piece snapPiece(int kit) {
    Piece p;
    p.modes = {.lvl = 0.45f, .hz = 1480, .ms = 45, .set = MsSnap};
    p.n1 = {.lvl = 0.70f, .hp = 1300, .lp = 8500, .pk = 2200, .pkQ = 2.2f, .pkLvl = 1.0f, .ms = 58, .tail = 0.12f, .tailMs = 240, .wide = 0.5f, .hits = 2, .gap = 6.5f};
    p.gain = kit == KitLoFi ? 0.8f : 0.95f;
    p.lp = kit == KitLoFi ? 6000.0f : 0.0f;
    p.group = G::Snare;
    return p;
}

Piece rimOf(int kit) {
    Piece p;
    p.modes = {.lvl = 0.80f, .hz = kit == KitAcoustic || kit == KitLatin ? 390.0f : 470.0f, .ms = 62, .set = MsRim};
    p.n1 = {.lvl = 0.42f, .hp = 1500, .lp = 9000, .ms = 7, .tail = 0.05f, .tailMs = 160, .wide = 0.3f};
    p.drive = 0.15f;
    p.gain = 0.9f;
    p.lp = kit == KitLoFi ? 5500.0f : 0.0f;
    p.group = G::Snare;
    return p;
}

// Charles: cerrado (0), pedal (1) y abierto (2).
Piece hatOf(int kit, int which) {
    float mult = 1.62f, hp = 7300, lp = 15000, metal = 0.62f, noise = 0.40f, ms = 62, open = 430, tick = 0.28f;
    int set = 0;
    switch (kit) {
        case KitTrap: break;
        case KitDrill: mult = 1.5f; hp = 6900; ms = 55; noise = 0.36f; break;
        case KitReggaeton: mult = 1.35f; hp = 6300; lp = 13500; ms = 58; open = 330; metal = 0.5f; break;
        case KitPerreo: mult = 1.45f; hp = 7000; lp = 13500; ms = 46; open = 300; metal = 0.5f; break;
        case KitDembow: mult = 1.3f; hp = 5900; lp = 12500; ms = 52; open = 280; noise = 0.5f; break;
        case KitBoomBap: set = 1; mult = 1.0f; hp = 5200; lp = 10500; ms = 85; open = 420; metal = 0.40f; noise = 0.62f; break;
        case KitRnB: mult = 1.55f; hp = 7400; lp = 13500; ms = 50; metal = 0.45f; noise = 0.42f; break;
        case KitAfro: mult = 1.4f; hp = 6800; lp = 13000; ms = 55; open = 320; break;
        case KitHouse: set = 1; mult = 1.25f; hp = 6400; lp = 14500; ms = 66; open = 340; metal = 0.55f; noise = 0.58f; break;
        case KitPop: set = 1; mult = 1.15f; hp = 6200; lp = 14000; ms = 75; open = 450; metal = 0.45f; noise = 0.55f; break;
        case KitLoFi: set = 1; mult = 0.95f; hp = 4200; lp = 6800; ms = 78; open = 340; metal = 0.40f; noise = 0.60f; tick = 0.15f; break;
        default: set = 1; mult = 1.05f; hp = 5400; lp = 12500; ms = 100; open = 620; metal = 0.40f; noise = 0.58f; break;
    }
    Piece p;
    const float d = which == 2 ? open : (which == 1 ? ms * 0.75f : ms);
    p.metal = {.lvl = metal, .mult = mult, .hp = hp, .lp = which == 1 ? lp * 0.75f : lp, .ms = d * 1.05f, .set = set};
    p.n1 = {.lvl = noise, .hp = hp * 1.06f, .lp = which == 1 ? lp * 0.75f : lp, .hold = which == 2 ? 14.0f : 0.0f, .ms = d * 0.9f, .wide = 0.35f, .dark = 0.75f};
    p.n2 = {.lvl = tick, .hp = hp * 0.62f, .lp = lp * 0.85f, .ms = 5};
    p.pan = 0.12f;
    p.gain = which == 2 ? 0.8f : 0.95f;
    p.choke = 1;
    p.group = G::Hat;
    return p;
}

Piece tomOf(int kit, float hz, float pan) {
    Piece p;
    const bool elec = kit == KitTrap || kit == KitReggaeton || kit == KitPerreo || kit == KitDembow || kit == KitHouse;
    p.a = {.lvl = 0.85f, .hz = hz, .up = elec ? 0.8f : 0.35f, .upMs = elec ? 45.0f : 28.0f, .hold = 8, .ms = 42000.0f / hz + 90.0f};
    p.modes = {.lvl = 0.35f, .hz = hz * 1.52f, .ms = 220, .set = MsMembrane, .bend = 0.2f, .bendMs = 20};
    p.n1 = {.lvl = 0.30f, .hp = 700, .lp = 5500, .ms = 18};
    p.n2 = {.lvl = 0.05f, .hp = 150, .lp = 1500, .ms = 180, .wide = 0.6f};
    p.drive = elec ? 0.35f : 0.15f;
    p.pan = pan;
    p.gain = 0.9f;
    p.lp = kit == KitLoFi ? 4000.0f : 0.0f;
    return p;
}

Piece crashPiece(float ms, float hp, float lp, float mult, float pan) {
    Piece p;
    p.n1 = {.lvl = 0.62f, .hp = hp, .lp = lp, .atk = 0.8f, .hold = 20, .ms = ms, .tail = 0.35f, .tailMs = ms * 1.5f, .wide = 0.95f, .dark = 0.35f};
    p.metal = {.lvl = 0.50f, .mult = mult, .hp = hp * 1.3f, .lp = lp * 0.85f, .ms = ms * 0.75f, .set = 1, .ring = 0.8f};
    p.modes = {.lvl = 0.10f, .hz = 1900 * mult * 0.5f, .ms = ms * 0.4f, .set = MsPing};
    p.pan = pan;
    p.gain = 0.75f;
    p.group = G::Hat;
    return p;
}

Piece ridePiece(bool bell, float pan) {
    Piece p;
    p.modes = {.lvl = bell ? 0.62f : 0.32f, .hz = bell ? 1180.0f : 3350.0f, .ms = bell ? 900.0f : 460.0f, .set = MsPing};
    p.metal = {.lvl = bell ? 0.22f : 0.36f, .mult = 1.18f, .hp = 4300, .lp = 11500, .ms = 1300, .set = 1, .ring = 0.8f};
    p.n1 = {.lvl = 0.16f, .hp = 5500, .lp = 12500, .ms = 900, .wide = 0.8f, .dark = 0.5f};
    p.n2 = {.lvl = 0.20f, .hp = 3500, .lp = 10000, .ms = 6};
    p.pan = pan;
    p.gain = 0.7f;
    p.group = G::Hat;
    return p;
}

Piece skin(float hz, float ms, float slap, float pan, float bend) {
    Piece p;
    p.modes = {.lvl = 0.85f, .hz = hz, .ms = ms, .set = MsMembrane, .bend = bend, .bendMs = 16};
    p.n1 = {.lvl = slap, .hp = 700, .lp = 5200, .pk = 1500, .pkQ = 1.1f, .pkLvl = 0.6f, .ms = 24};
    p.n2 = {.lvl = 0.04f, .hp = 200, .lp = 2500, .ms = 110, .wide = 0.7f};
    p.pan = pan;
    p.drive = 0.1f;
    return p;
}

Piece bar(int set, float hz, float ms, float lvl, float tick, float pan, float drive = 0) {
    Piece p;
    p.modes = {.lvl = lvl, .hz = hz, .ms = ms, .set = set};
    p.n1 = {.lvl = tick, .hp = 2000, .lp = 9500, .ms = 5};
    p.pan = pan;
    p.drive = drive;
    return p;
}

Piece grains(float rate, float hp, float lp, float pk, float atk, float hold, float ms, float pan, float lvl) {
    Piece p;
    p.n1 = {.lvl = lvl, .hp = hp, .lp = lp, .pk = pk, .pkQ = 1.4f, .pkLvl = pk > 0 ? 0.7f : 0.0f, .atk = atk, .hold = hold, .ms = ms, .wide = 0.35f, .grains = rate};
    p.pan = pan;
    return p;
}

}  // namespace

bool kitPiece(int kit, int pitch, Piece& p) {
    switch (pitch) {
        case gm::Kick: p = kickOf(kit); return true;
        case gm::Kick2:  // el mismo bombo, mas blando y grave: golpes fantasma y apoyos
            p = kickOf(kit);
            p.a.hz *= 0.93f;
            p.n1.lvl *= 0.45f;
            p.b.lvl *= 0.6f;
            p.gain *= 0.86f;
            return true;
        case gm::Snare: p = snareOf(kit); return true;
        case gm::Snare2:  // la misma caja, corta y sin sala: redobles y notas fantasma
            p = snareOf(kit);
            p.a.hz *= 1.06f;
            p.b.hz *= 1.06f;
            p.a.ms *= 0.65f;
            p.n1.ms *= 0.55f;
            p.n1.tail = 0;
            p.gain *= 0.85f;
            return true;
        case 26: p = snapPiece(kit); return true;
        case gm::Rim: p = rimOf(kit); return true;
        case gm::Clap: p = clapOf(kit); return true;
        case gm::HatClosed: p = hatOf(kit, 0); return true;
        case gm::HatPedal: p = hatOf(kit, 1); return true;
        case gm::HatOpen: p = hatOf(kit, 2); return true;
        case gm::TomLowFloor: p = tomOf(kit, 74, -0.38f); return true;
        case gm::TomHighFloor: p = tomOf(kit, 88, -0.26f); return true;
        case gm::TomLow: p = tomOf(kit, 106, -0.12f); return true;
        case gm::TomLowMid: p = tomOf(kit, 127, 0.06f); return true;
        case gm::TomHiMid: p = tomOf(kit, 152, 0.2f); return true;
        case gm::TomHigh: p = tomOf(kit, 184, 0.34f); return true;
        case gm::Crash: p = crashPiece(1900, 2900, kit == KitLoFi ? 7000.0f : 15500.0f, 1.9f, -0.18f); return true;
        case gm::Crash2: p = crashPiece(1600, 3300, kit == KitLoFi ? 7000.0f : 15500.0f, 2.15f, 0.25f); return true;
        case gm::Splash: p = crashPiece(620, 3900, 15500, 2.4f, 0.1f); return true;
        case gm::China: p = crashPiece(1100, 1700, 12000, 1.3f, 0.3f); return true;
        case gm::Ride: p = ridePiece(false, 0.28f); return true;
        case gm::Ride2: p = ridePiece(false, -0.28f); return true;
        case gm::RideBell: p = ridePiece(true, 0.28f); return true;
        case 54: {  // pandereta
            p = grains(1500, 5600, 15000, 8200, 1.0f, 8, 130, 0.22f, 0.55f);
            p.modes = {.lvl = 0.22f, .hz = 4300, .ms = 150, .set = MsJingle};
            return true;
        }
        case gm::Cowbell: p = bar(MsCowbell, 562, 260, 0.55f, 0.25f, 0.2f, 0.35f); return true;
        case 60: p = skin(418, 170, 0.34f, 0.30f, 0.05f); return true;
        case 61: p = skin(306, 230, 0.30f, 0.18f, 0.05f); return true;
        case 62: p = skin(292, 95, 0.62f, -0.22f, 0.09f); p.n1.ms = 34; return true;
        case 63: p = skin(258, 380, 0.26f, -0.22f, 0.05f); return true;
        case 64: p = skin(186, 460, 0.22f, -0.34f, 0.05f); return true;
        case 65:
        case 66: {
            const bool hi = pitch == 65;
            p.modes = {.lvl = 0.72f, .hz = hi ? 408.0f : 283.0f, .ms = hi ? 420.0f : 520.0f, .set = MsTimbal, .bend = 0.04f, .bendMs = 14};
            p.n1 = {.lvl = 0.42f, .hp = 1500, .lp = 9500, .pk = 3200, .pkQ = 1.0f, .pkLvl = 0.5f, .ms = 34};
            p.n2 = {.lvl = 0.05f, .hp = 400, .lp = 4000, .ms = 190, .wide = 0.7f};
            p.pan = hi ? 0.26f : 0.10f;
            p.drive = 0.25f;
            return true;
        }
        case 67: p = bar(MsCowbell, 1340, 330, 0.5f, 0.16f, -0.3f); return true;
        case 68: p = bar(MsCowbell, 905, 360, 0.5f, 0.16f, -0.3f); return true;
        case 69: p = grains(3600, 6300, 15000, 0, 6, 4, 62, 0.3f, 0.62f); return true;
        case 70: p = grains(1700, 4600, 14000, 7400, 2, 2, 48, -0.3f, 0.75f); return true;
        case 73: p = grains(620, 3500, 13000, 6100, 2, 16, 48, 0.32f, 0.9f); p.choke = 2; return true;
        case 74: p = grains(460, 3300, 13000, 5600, 6, 95, 75, 0.32f, 0.85f); p.choke = 2; return true;
        case 75: p = bar(MsWood, 2460, 62, 0.62f, 0.18f, -0.15f); return true;
        case 76: p = bar(MsWood, 1165, 64, 0.72f, 0.20f, 0.24f); return true;
        case 77: p = bar(MsWood, 838, 78, 0.75f, 0.20f, 0.14f); return true;
        case 80: p = bar(MsTriangle, 3080, 150, 0.32f, 0.10f, -0.36f); p.choke = 3; return true;
        case 81: p = bar(MsTriangle, 3080, 1500, 0.30f, 0.10f, -0.36f); p.choke = 3; return true;
        case 82: p = grains(2900, 5000, 14500, 0, 13, 6, 62, 0.24f, 0.75f); return true;
        default: return false;
    }
}

}  // namespace surge::inst
