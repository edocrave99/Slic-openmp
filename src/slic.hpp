// ============================================================================
// slic.hpp  -  INTERFACCIA della libreria SLIC
//
// Un header contiene solo DICHIARAZIONI: i tipi di dati e i nomi/parametri delle
// funzioni. Il codice vero delle funzioni sta in slic.cpp. Chi include questo
// file (main.cpp) sa cosa può chiamare, ma non vede come è implementato.
// ============================================================================

// Dice al compilatore di leggere questo file una sola volta per ogni unità di
// compilazione, anche se viene incluso più volte (evita definizioni doppie).
#pragma once

// Tipi interi a dimensione fissa: uint8_t (8 bit senza segno) e uint64_t (64 bit).
#include <cstdint>
// std::vector: array dinamico, con gli elementi contigui in memoria.
#include <vector>

// ---------------------------------------------------------------------------
// Immagine in spazio colore CIELab, memorizzata come "Structure of Arrays" (SoA):
// invece di un array di pixel (L,a,b) ci sono tre array separati, uno per canale.
// Il pixel in riga y e colonna x sta all'indice i = y * width + x in tutti e tre.
// ---------------------------------------------------------------------------
struct ImageLab {
    // Larghezza e altezza in pixel. Il valore 0 indica "immagine non inizializzata".
    int width = 0, height = 0;
    // Un vettore per ciascun canale: L (luminosità), a (verde-rosso), b (blu-giallo).
    std::vector<float> L, a, b;
};

// ---------------------------------------------------------------------------
// Parametri dell'algoritmo, con i valori predefiniti usati nel paper.
// ---------------------------------------------------------------------------
struct SlicParams {
    // Numero desiderato di superpixel (K). Quello reale può essere leggermente diverso.
    int   K          = 1000;
    // Compattezza m: peso della distanza spaziale. Il paper la prende in [1, 20] e usa 10.
    float m          = 10.0f;
    // Numero (massimo) di iterazioni. Il paper dice che ne bastano 4-10 e ne usa 10.
    int   iterations = 10;
    // Il paper ripete "finché E <= soglia". Qui 0 significa "disattivato": si fanno
    // sempre tutte le iterazioni, così il lavoro è fisso e gli esperimenti riproducibili.
    float residualThreshold = 0.0f;
    // Se true, esegue l'ultimo passo del paper (Algoritmo 1, passo 9): la connettività.
    bool  enforceConnectivity = true;
};

// ---------------------------------------------------------------------------
// Tempi misurati, in secondi, per ogni fase dell'algoritmo.
// ---------------------------------------------------------------------------
struct SlicTimings {
    double init_s         = 0.0;   // posizionamento dei semi iniziali
    double assign_s       = 0.0;   // passo di assegnamento, sommato su tutte le iterazioni
    double update_s       = 0.0;   // aggiornamento dei centri e residuo, sommato su tutte le iterazioni
    double connectivity_s = 0.0;   // passo finale di connettività
};

// ---------------------------------------------------------------------------
// Risultato di SLIC.
// ---------------------------------------------------------------------------
struct SlicResult {
    int width = 0, height = 0;      // dimensioni dell'immagine elaborata
    int numClusters = 0;            // numero di superpixel effettivamente creati
    int S = 0;                      // passo della griglia dei semi, in pixel
    int iterationsRun = 0;          // iterazioni eseguite davvero
    std::vector<double> residual;   // residuo E di ogni iterazione (distanza L1 tra centri vecchi e nuovi)
    std::vector<int> labels;        // etichetta (indice del superpixel) di ogni pixel, riga per riga
    SlicTimings t;                  // tempi di ogni fase
};

// ---------------------------------------------------------------------------
// Statistiche di connettività, usate per verificare il risultato.
// ---------------------------------------------------------------------------
struct ConnectivityStats {
    int components = 0;             // numero di componenti connesse (4 vicini) di pixel con la stessa etichetta
    int labelsUsed = 0;             // numero di etichette distinte presenti nell'immagine
};                                  // se components == labelsUsed, ogni superpixel è in un solo pezzo

// ---------------------------------------------------------------------------
// Funzioni pubbliche (implementate in slic.cpp).
// ---------------------------------------------------------------------------

// Converte un'immagine sRGB a 8 bit (canali R,G,B alternati) in tre piani CIELab (bianco D65).
ImageLab rgbToLab(const uint8_t* rgb, int width, int height);

// SLIC sequenziale di riferimento (senza OpenMP e senza SIMD scritto a mano).
SlicResult slicSequential(const ImageLab& img, const SlicParams& p);

// ---------------------------------------------------------------------------
// Versione parallela (OpenMP).
// ---------------------------------------------------------------------------

// Parametri specifici della versione OpenMP. Il numero di thread e lo scheduling si impostano
// fuori dalla libreria (omp_set_num_threads e omp_set_schedule, vedi main.cpp).
struct OmpParams {
    // Lato (in pixel) dei "tile", i blocchi quadrati in cui si divide l'immagine nel passo di
    // assegnamento: ogni blocco è di un solo thread. 0 = usa il passo S della griglia.
    int tile = 0;
};

// Come rgbToLab, ma con i pixel convertiti in parallelo. Il risultato è identico.
ImageLab rgbToLabOmp(const uint8_t* rgb, int width, int height);

// SLIC parallelo con OpenMP. Produce esattamente le stesse etichette della versione sequenziale,
// per qualunque numero di thread, scheduling e dimensione dei tile.
SlicResult slicOmp(const ImageLab& img, const SlicParams& p, const OmpParams& op);

// Calcola le statistiche di connettività di un risultato.
ConnectivityStats connectivityStats(const SlicResult& r);

// Funzioni di supporto per l'output.
// Disegna in rosso i pixel che stanno sul confine tra due superpixel.
void drawBoundaries(std::vector<uint8_t>& rgb, const SlicResult& r);
// Crea un'immagine in cui ogni superpixel è colorato con il suo colore medio.
std::vector<uint8_t> meanColorImage(const uint8_t* rgb, const SlicResult& r);

// Hash FNV-1a della mappa delle etichette: serve per verificare velocemente che due
// versioni (sequenziale e parallela) producano lo stesso risultato.
uint64_t labelsChecksum(const SlicResult& r);
