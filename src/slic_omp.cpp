// ============================================================================
// slic_omp.cpp  -  versione PARALLELA di SLIC con OpenMP
//
// Idee principali:
//  1) Conversione Lab: ogni pixel è indipendente -> "parallel for".
//  2) Assegnamento: l'immagine è divisa in TILE (blocchi quadrati). Ogni tile è
//     elaborato da UN solo thread, che scrive solo sui pixel del proprio tile:
//     nessuna race su dist[] e labels[]. Dentro il tile i centri sono visitati in
//     ordine crescente, come nella versione sequenziale, quindi il risultato è identico.
//  3) Aggiornamento: ogni cluster calcola le proprie somme da solo ("parallel for"
//     sui cluster), nello stesso ordine della versione sequenziale. Niente riduzioni
//     in virgola mobile, quindi niente differenze di arrotondamento tra le versioni.
//  4) Connettività: resta sequenziale (è il passo seriale dell'algoritmo).
// ============================================================================

// Strumenti condivisi con la versione sequenziale (e, tramite esso, l'interfaccia pubblica).
#include "slic_internal.hpp"

// std::min, std::max, std::fill, std::copy.
#include <algorithm>
// std::numeric_limits: valore massimo di un float, usato come "distanza infinita".
#include <limits>
// std::unique_ptr: puntatore che libera da solo la memoria.
#include <memory>

// Possiamo usare i nomi di slic_detail (Centers, Clock, initCenters, ...) senza prefisso.
using namespace slic_detail;

// ---------------------------------------------------------------------------
// Conversione sRGB -> Lab in parallelo.
// ---------------------------------------------------------------------------
ImageLab rgbToLabOmp(const uint8_t* rgb, int width, int height) {
    // Tabella gamma, calcolata una volta sola da un thread (è piccola: 256 valori).
    const std::array<float, 256> lin = makeGammaLut();

    // Immagine Lab da riempire.
    ImageLab img;
    img.width = width;
    img.height = height;
    // Numero di pixel (long: tipo con segno, richiesto per la variabile del ciclo parallelo).
    const long n = static_cast<long>(width) * height;
    // Alloca i tre piani.
    img.L.resize(n);
    img.a.resize(n);
    img.b.resize(n);
    // Puntatori grezzi ai piani: più semplici da usare dentro la regione parallela.
    float* Lp = img.L.data();
    float* ap = img.a.data();
    float* bp = img.b.data();

    // Ogni pixel è indipendente dagli altri: le iterazioni si dividono tra i thread.
    // schedule(static): blocchi di uguale dimensione assegnati in anticipo (il lavoro per pixel è uguale).
    #pragma omp parallel for schedule(static)
    for (long i = 0; i < n; ++i) {
        // Stessa funzione della versione sequenziale: stessi calcoli, stessi risultati.
        rgbPixelToLab(lin, rgb + 3 * i, Lp[i], ap[i], bp[i]);
    }
    // Restituisce l'immagine in Lab.
    return img;
}

// ---------------------------------------------------------------------------
// SLIC parallelo.
// ---------------------------------------------------------------------------
SlicResult slicOmp(const ImageLab& img, const SlicParams& p, const OmpParams& op) {
    // Larghezza, altezza e numero totale di pixel.
    const int W = img.width, H = img.height;
    const size_t N = static_cast<size_t>(W) * H;

    // Risultato che restituiremo.
    SlicResult res;
    res.width = W;
    res.height = H;
    // Tutte le etichette a -1 = "non assegnato".
    res.labels.assign(N, -1);

    // ---------------- inizializzazione (passi 1-2): sequenziale, è molto leggera ----------------
    auto t0 = Clock::now();
    // Passo della griglia (stessa funzione della versione sequenziale).
    const int S = gridStep(N, p.K);
    // Semi sulla griglia, spostati sul gradiente minimo.
    Centers c = initCenters(img, S);
    // Numero di centri (int: serve come variabile di ciclo parallelo).
    const int nk = static_cast<int>(c.size());
    res.S = S;
    res.numClusters = nk;
    res.t.init_s = seconds(t0, Clock::now());

    // Peso della distanza spaziale, Eq. (1) del paper: Ds = d_lab + (m/S) * d_xy.
    const float wSpatial = p.m / static_cast<float>(S);

    // ---------------- geometria dei tile ----------------
    // Lato del tile: quello richiesto, oppure il passo S della griglia.
    const int T = op.tile > 0 ? op.tile : S;
    // Numero di tile in orizzontale e in verticale (divisione per eccesso: l'ultimo può essere più piccolo).
    const int tilesX = (W + T - 1) / T;
    const int tilesY = (H + T - 1) / T;
    // Numero totale di tile.
    const int ntiles = tilesX * tilesY;

    // Distanza di ogni pixel dal centro più vicino. Allocata SENZA inizializzarla (new float[N] non scrive
    // nulla): la prima scrittura avviene dentro la regione parallela, ciascun thread sul proprio tile
    // ("first touch": su macchine NUMA la memoria finisce vicino al thread che la usa).
    std::unique_ptr<float[]> distOwner(new float[N]);
    // Puntatori grezzi agli array usati nei cicli paralleli.
    float* dist = distOwner.get();
    int* labels = res.labels.data();
    const float* Lp = img.L.data();
    const float* ap = img.a.data();
    const float* bp = img.b.data();

    // Finestra di ricerca di ogni centro (già tagliata ai bordi dell'immagine), calcolata a ogni iterazione.
    std::vector<int> wx0(nk), wx1(nk), wy0(nk), wy1(nk);
    // Per ogni tile, l'elenco dei centri la cui finestra lo tocca, in formato compatto ("CSR"):
    // i centri del tile t stanno in tileCenters[tileStart[t]] ... tileCenters[tileStart[t+1] - 1].
    std::vector<int> tileStart(ntiles + 1);
    std::vector<int> tileCenters;
    // Posizione di scrittura corrente per ogni tile, usata mentre si riempiono gli elenchi.
    std::vector<int> cursor(ntiles);
    // Variazione (norma L1) di ogni centro nell'aggiornamento: poi sommata in ordine per ottenere E.
    std::vector<float> dE(nk);

    // Ciclo principale delle iterazioni.
    for (int it = 0; it < p.iterations; ++it) {
        // ---------------- assegnamento ----------------
        t0 = Clock::now();

        // (a) Finestra di ogni centro: identica a quella della versione sequenziale.
        for (int k = 0; k < nk; ++k) {
            // Posizione del centro arrotondata al pixel intero più vicino.
            const int cx = static_cast<int>(std::lround(c.x[k]));
            const int cy = static_cast<int>(std::lround(c.y[k]));
            // Da S pixel prima a S pixel dopo, limitata ai bordi dell'immagine.
            wx0[k] = std::max(0, cx - S);
            wx1[k] = std::min(W - 1, cx + S);
            wy0[k] = std::max(0, cy - S);
            wy1[k] = std::min(H - 1, cy + S);
        }

        // (b) Elenco dei centri per ogni tile. Prima si CONTA quanti centri toccano ciascun tile...
        std::fill(tileStart.begin(), tileStart.end(), 0);
        for (int k = 0; k < nk; ++k) {
            // Intervallo di tile toccati dalla finestra del centro k.
            for (int ty = wy0[k] / T; ty <= wy1[k] / T; ++ty)
                for (int tx = wx0[k] / T; tx <= wx1[k] / T; ++tx)
                    // Il conteggio del tile t si mette in posizione t+1 (serve per la somma prefissa).
                    ++tileStart[ty * tilesX + tx + 1];
        }
        // ...poi somma prefissa: tileStart[t] diventa l'indice da cui iniziano i centri del tile t.
        for (int t = 0; t < ntiles; ++t) tileStart[t + 1] += tileStart[t];
        // L'ultimo elemento è il numero totale di collegamenti (tile, centro).
        tileCenters.resize(tileStart[ntiles]);
        // Copia le posizioni di partenza: ogni tile riempirà il proprio tratto a partire da lì.
        std::copy(tileStart.begin(), tileStart.end() - 1, cursor.begin());
        // ...infine si RIEMPIONO gli elenchi. I centri sono visitati in ordine crescente di k,
        // quindi in ogni tile l'elenco è già ordinato: è ciò che garantisce lo stesso risultato
        // della versione sequenziale a parità di distanza (vince il centro con indice più basso).
        for (int k = 0; k < nk; ++k) {
            for (int ty = wy0[k] / T; ty <= wy1[k] / T; ++ty)
                for (int tx = wx0[k] / T; tx <= wx1[k] / T; ++tx)
                    tileCenters[cursor[ty * tilesX + tx]++] = k;
        }

        // (c) Ciclo parallelo sui tile. collapse(2) unisce i due cicli in uno solo da tilesX*tilesY iterazioni;
        // schedule(runtime): lo scheduling si sceglie da fuori (omp_set_schedule o variabile OMP_SCHEDULE).
        #pragma omp parallel for collapse(2) schedule(runtime)
        for (int ty = 0; ty < tilesY; ++ty) {
            for (int tx = 0; tx < tilesX; ++tx) {
                // Indice del tile e suoi limiti in pixel (inclusi); l'ultimo tile si ferma al bordo dell'immagine.
                const int t = ty * tilesX + tx;
                const int px0 = tx * T, px1 = std::min(W, px0 + T) - 1;
                const int py0 = ty * T, py1 = std::min(H, py0 + T) - 1;

                // Azzera distanze ed etichette dei soli pixel di questo tile.
                for (int y = py0; y <= py1; ++y) {
                    const size_t row = static_cast<size_t>(y) * W;
                    for (int x = px0; x <= px1; ++x) {
                        dist[row + x] = std::numeric_limits<float>::max();
                        labels[row + x] = -1;
                    }
                }

                // Per ogni centro che tocca il tile, in ordine crescente di k...
                for (int q = tileStart[t]; q < tileStart[t + 1]; ++q) {
                    const int k = tileCenters[q];
                    // ...la parte della sua finestra che cade dentro il tile.
                    const int x0 = std::max(px0, wx0[k]), x1 = std::min(px1, wx1[k]);
                    const int y0 = std::max(py0, wy0[k]), y1 = std::min(py1, wy1[k]);
                    // Finestra e tile non si toccano: niente da fare (non dovrebbe accadere).
                    if (x0 > x1 || y0 > y1) continue;
                    // Valori del centro letti una sola volta.
                    const float cL = c.L[k], ca = c.a[k], cb = c.b[k], cxf = c.x[k], cyf = c.y[k];
                    // Per ogni riga della parte di finestra...
                    for (int y = y0; y <= y1; ++y) {
                        // Indice del primo pixel della riga.
                        const size_t row = static_cast<size_t>(y) * W;
                        // Differenza verticale tra la riga e il centro (uguale per tutta la riga).
                        const float dy = static_cast<float>(y) - cyf;
                        // ...e per ogni colonna: STESSO calcolo della versione sequenziale.
                        for (int x = x0; x <= x1; ++x) {
                            const size_t i = row + x;
                            // Differenze di colore.
                            const float dL = Lp[i] - cL;
                            const float da = ap[i] - ca;
                            const float db = bp[i] - cb;
                            // Differenza orizzontale di posizione.
                            const float dx = static_cast<float>(x) - cxf;
                            // d_lab e d_xy, poi distanza totale (Eq. 1 del paper).
                            const float dLab = std::sqrt(dL * dL + da * da + db * db);
                            const float dXY  = std::sqrt(dx * dx + dy * dy);
                            const float D = dLab + wSpatial * dXY;
                            // Se questo centro è più vicino di quello trovato finora, il pixel passa a lui.
                            // Nessuna race: questo pixel appartiene solo al tile di questo thread.
                            if (D < dist[i]) {
                                dist[i] = D;
                                labels[i] = k;
                            }
                        }
                    }
                }
            }
        }
        // Accumula il tempo del passo di assegnamento (elenchi per tile compresi).
        res.t.assign_s += seconds(t0, Clock::now());

        // ---------------- aggiornamento dei centri ----------------
        t0 = Clock::now();
        // Ogni cluster è indipendente: le iterazioni sui cluster si dividono tra i thread.
        // Un thread legge e scrive SOLO i dati del proprio cluster k, quindi non ci sono race.
        #pragma omp parallel for schedule(runtime)
        for (int k = 0; k < nk; ++k) {
            // Accumulatori privati del cluster (variabili locali: ogni thread ha i propri).
            double sL = 0.0, sa = 0.0, sb = 0.0, sx = 0.0, sy = 0.0;
            int cnt = 0;
            // I pixel del cluster k stanno tutti dentro la sua finestra (calcolata con il centro PRIMA
            // dell'aggiornamento). Si scorre la finestra in ordine di riga e si tengono i pixel con
            // etichetta k: è la stessa sequenza di pixel, nello stesso ordine, della versione sequenziale,
            // quindi le somme in virgola mobile sono identiche bit per bit.
            for (int y = wy0[k]; y <= wy1[k]; ++y) {
                const size_t row = static_cast<size_t>(y) * W;
                for (int x = wx0[k]; x <= wx1[k]; ++x) {
                    const size_t i = row + x;
                    // Pixel di un altro cluster: lo salta.
                    if (labels[i] != k) continue;
                    // Somma colore e posizione (double, come nella versione sequenziale).
                    sL += Lp[i];
                    sa += ap[i];
                    sb += bp[i];
                    sx += x;
                    sy += y;
                    ++cnt;
                }
            }
            // Cluster vuoto: il centro resta dov'è e non contribuisce al residuo.
            if (cnt == 0) { dE[k] = 0.0f; continue; }
            // Nuovo centro = media dei valori dei suoi pixel (stesse operazioni della versione sequenziale).
            const double inv = 1.0 / cnt;
            const float nL = static_cast<float>(sL * inv);
            const float na = static_cast<float>(sa * inv);
            const float nb = static_cast<float>(sb * inv);
            const float nx = static_cast<float>(sx * inv);
            const float ny = static_cast<float>(sy * inv);
            // Variazione del centro (norma L1, somma in float come nella versione sequenziale).
            dE[k] = std::fabs(nL - c.L[k]) + std::fabs(na - c.a[k]) + std::fabs(nb - c.b[k]) +
                    std::fabs(nx - c.x[k]) + std::fabs(ny - c.y[k]);
            // Sostituisce il vecchio centro con il nuovo (solo il proprio k: nessun altro thread lo legge).
            c.L[k] = nL; c.a[k] = na; c.b[k] = nb; c.x[k] = nx; c.y[k] = ny;
        }
        // Residuo E: somma SEQUENZIALE in ordine di k (sono solo nk addizioni): stesso valore della versione sequenziale.
        double E = 0.0;
        for (int k = 0; k < nk; ++k) E += dE[k];
        // Registra il residuo e il conteggio delle iterazioni.
        res.residual.push_back(E);
        ++res.iterationsRun;
        res.t.update_s += seconds(t0, Clock::now());

        // Criterio di arresto del paper ("finché E <= soglia"); attivo solo se la soglia è > 0.
        if (p.residualThreshold > 0.0f && E <= p.residualThreshold) break;
    }

    // ---------------- connettività: passo sequenziale ----------------
    if (p.enforceConnectivity) {
        t0 = Clock::now();
        enforceConnectivity(res.labels, W, H, nk);
        res.t.connectivity_s = seconds(t0, Clock::now());
    }
    // Restituisce etichette, residui e tempi.
    return res;
}
