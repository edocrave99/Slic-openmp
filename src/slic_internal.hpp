// ============================================================================
// slic_internal.hpp  -  FUNZIONI CONDIVISE tra le versioni (sequenziale e OpenMP)
//
// Questo header NON fa parte dell'interfaccia pubblica (slic.hpp): contiene gli
// strumenti che le diverse implementazioni usano in comune, così che facciano
// esattamente gli stessi calcoli e producano risultati confrontabili.
// ============================================================================

// Il file viene letto una sola volta per unità di compilazione.
#pragma once

// std::max.
#include <algorithm>
// std::array: tabella di dimensione fissa per la correzione gamma.
#include <array>
// Orologio per misurare i tempi.
#include <chrono>
// sqrt, cbrt, pow, lround.
#include <cmath>
// uint8_t.
#include <cstdint>
// std::vector.
#include <vector>

// Le strutture pubbliche (ImageLab, SlicParams, ...).
#include "slic.hpp"

// Spazio dei nomi per gli strumenti interni condivisi.
namespace slic_detail {

// Orologio monotono: non torna mai indietro, quindi è adatto a misurare durate.
using Clock = std::chrono::steady_clock;

// Tempo trascorso tra due istanti, in secondi (double).
inline double seconds(Clock::time_point t0, Clock::time_point t1) {
    return std::chrono::duration<double>(t1 - t0).count();
}

// Centri dei cluster C_k = [l a b x y], layout SoA: cinque array paralleli.
// Il centro k-esimo ha i suoi valori a L[k], a[k], b[k], x[k], y[k].
struct Centers {
    // Colore (l, a, b) e posizione (x, y) di ogni centro.
    std::vector<float> L, a, b, x, y;
    // Numero di centri = lunghezza di uno qualunque dei vettori.
    size_t size() const { return L.size(); }
};

// Funzione f(t) usata nella conversione XYZ -> Lab.
inline float labF(float t) {
    // Soglia (6/29)^3 = 216/24389: sotto di essa la radice cubica ha pendenza troppo ripida.
    const float eps = 216.0f / 24389.0f;
    // Coefficiente del tratto lineare usato per i valori piccoli: 24389/27.
    const float kappa = 24389.0f / 27.0f;
    // Sopra la soglia: radice cubica. Sotto: tratto lineare (kappa*t + 16) / 116.
    return t > eps ? std::cbrt(t) : (kappa * t + 16.0f) / 116.0f;
}

// Tabella di 256 valori: per ogni valore sRGB a 8 bit, il suo valore RGB lineare (senza gamma).
// Si calcola una volta sola invece di fare la pow() per ogni pixel.
inline std::array<float, 256> makeGammaLut() {
    // Tabella da riempire (inizializzata a zero).
    std::array<float, 256> lin{};
    for (int v = 0; v < 256; ++v) {
        // Porta il valore 0..255 nell'intervallo 0..1.
        const float c = static_cast<float>(v) / 255.0f;
        // Formula sRGB inversa: tratto lineare per i valori piccoli, potenza 2,4 per gli altri.
        lin[v] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    // Restituisce la tabella.
    return lin;
}

// Converte UN pixel sRGB (px punta ai suoi tre byte R,G,B) in CIELab (bianco D65).
// Usata sia dalla versione sequenziale sia da quella parallela: stessi calcoli, stessi risultati.
inline void rgbPixelToLab(const std::array<float, 256>& lin, const uint8_t* px, float& outL, float& outA, float& outB) {
    // Valori RGB lineari dei tre canali (tramite la tabella).
    const float r = lin[px[0]];
    const float g = lin[px[1]];
    const float bl = lin[px[2]];
    // Coordinate XYZ del bianco di riferimento D65 (per normalizzare prima di applicare f).
    const float Xn = 0.95047f, Yn = 1.0f, Zn = 1.08883f;
    // RGB lineare -> XYZ: moltiplicazione per la matrice sRGB (D65).
    const float X = 0.4124564f * r + 0.3575761f * g + 0.1804375f * bl;
    const float Y = 0.2126729f * r + 0.7151522f * g + 0.0721750f * bl;
    const float Z = 0.0193339f * r + 0.1191920f * g + 0.9503041f * bl;
    // Normalizza rispetto al bianco e applica la funzione non lineare f.
    const float fx = labF(X / Xn), fy = labF(Y / Yn), fz = labF(Z / Zn);
    // Formule finali di CIELab.
    outL = 116.0f * fy - 16.0f;
    outA = 500.0f * (fx - fy);
    outB = 200.0f * (fy - fz);
}

// Passo S della griglia dei semi: S = sqrt(N/K), arrotondato all'intero più vicino e almeno 1.
// N = numero di pixel, K = numero desiderato di superpixel.
inline int gridStep(size_t N, int K) {
    return std::max(1, static_cast<int>(std::lround(std::sqrt(static_cast<double>(N) / K))));
}

// Algoritmo 1, passi 1-2: griglia di semi di passo S spostati sul gradiente minimo (in slic.cpp).
Centers initCenters(const ImageLab& img, int S);

// Algoritmo 1, passo 9: rietichetta i frammenti disgiunti (in slic.cpp). nk = numero di centri.
void enforceConnectivity(std::vector<int>& labels, int W, int H, int nk);

} // fine di slic_detail
