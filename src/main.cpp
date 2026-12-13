// ============================================================================
// main.cpp  -  PROGRAMMA PRINCIPALE
//
// Legge gli argomenti da riga di comando, carica un'immagine, esegue SLIC,
// stampa tempi e statistiche e salva due immagini di controllo.
// ============================================================================

// stb_image.h è una libreria "single header" per leggere immagini (JPG, PNG, ...).
// Definire STB_IMAGE_IMPLEMENTATION PRIMA di includerla dice di inserire qui anche il
// codice delle funzioni (e non solo le dichiarazioni). Va fatto in un solo file .cpp.
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
// Stessa cosa per stb_image_write.h, la libreria che scrive i PNG.
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

// Orologio per misurare i tempi.
#include <chrono>
// printf e fprintf per stampare a video.
#include <cstdio>
// atoi e atof: convertono stringhe in numeri.
#include <cstdlib>
// std::string per costruire i nomi dei file di uscita.
#include <string>
// std::vector per i buffer delle immagini di uscita.
#include <vector>

// La nostra interfaccia SLIC.
#include "slic.hpp"

// Punto d'ingresso del programma. argc = numero di argomenti, argv = i testi degli argomenti
// (argv[0] è il nome del programma).
int main(int argc, char** argv) {
    // Serve almeno il percorso dell'immagine: altrimenti stampa come si usa il programma ed esce.
    if (argc < 2) {
        std::fprintf(stderr, "Uso: %s <immagine> [K=1000] [m=10] [iterazioni=10] [prefisso_output=out]\n", argv[0]);
        // Un valore di uscita diverso da 0 segnala un errore.
        return 1;
    }
    // Primo argomento: percorso dell'immagine.
    const char* path = argv[1];
    // Parametri con i valori predefiniti definiti in slic.hpp.
    SlicParams p;
    // Se presenti, gli argomenti successivi sovrascrivono K, m e il numero di iterazioni.
    if (argc > 2) p.K = std::atoi(argv[2]);
    if (argc > 3) p.m = static_cast<float>(std::atof(argv[3]));
    if (argc > 4) p.iterations = std::atoi(argv[4]);
    // Prefisso dei file di uscita: quinto argomento, oppure "out" se assente.
    const std::string prefix = argc > 5 ? argv[5] : "out";

    // Carica l'immagine come RGB a 8 bit con 3 canali, qualunque sia il formato del file.
    // w, h = larghezza e altezza; channels = canali originali del file (qui non ci serve).
    int w = 0, h = 0, channels = 0;
    // L'ultimo argomento (3) obbliga stb a restituire sempre 3 canali (R,G,B).
    uint8_t* data = stbi_load(path, &w, &h, &channels, 3);
    // Se il caricamento fallisce stb restituisce un puntatore nullo.
    if (!data) {
        std::fprintf(stderr, "Impossibile leggere %s: %s\n", path, stbi_failure_reason());
        return 1;
    }
    // Riepilogo dei parametri usati.
    std::printf("Immagine %dx%d (%d pixel), K=%d, m=%.1f, iterazioni=%d\n", w, h, w * h, p.K, p.m, p.iterations);

    // Alias dell'orologio monotono.
    using Clock = std::chrono::steady_clock;
    // Misura la conversione in spazio Lab.
    auto t0 = Clock::now();
    ImageLab lab = rgbToLab(data, w, h);
    const double tLab = std::chrono::duration<double>(Clock::now() - t0).count();

    // Misura tutto SLIC (senza la conversione e senza la scrittura dei file).
    t0 = Clock::now();
    SlicResult res = slicSequential(lab, p);
    const double tSlic = std::chrono::duration<double>(Clock::now() - t0).count();

    // Stampa il passo della griglia e il numero di superpixel ottenuti.
    std::printf("Passo griglia S=%d, superpixel: %d\n", res.S, res.numClusters);
    // Stampa il residuo E di ogni iterazione: deve diminuire.
    std::printf("Residuo E per iterazione:");
    for (double e : res.residual) std::printf(" %.1f", e);
    std::printf("\n");
    // Stampa i tempi di ogni fase.
    std::printf("Tempi [s]: conversione Lab %.4f | SLIC totale %.4f (init %.4f, assegnamento %.4f, update %.4f, connettivita' %.4f)\n",
                tLab, tSlic, res.t.init_s, res.t.assign_s, res.t.update_s, res.t.connectivity_s);
    // Statistiche di connettività: fuori dalla parte cronometrata.
    const ConnectivityStats cs = connectivityStats(res);
    // Se componenti connesse e etichette usate coincidono, ogni superpixel è in un solo pezzo.
    std::printf("Componenti connesse: %d, etichette usate: %d%s\n", cs.components, cs.labelsUsed,
                cs.components == cs.labelsUsed ? " (tutti i superpixel sono connessi)" : " (ci sono superpixel non connessi)");
    // Checksum delle etichette, in esadecimale a 16 cifre: serve per confrontare le versioni.
    std::printf("Checksum etichette: %016llx\n", static_cast<unsigned long long>(labelsChecksum(res)));

    // Output: non fa parte della regione cronometrata.
    // Copia l'immagine originale (3 byte per pixel) e vi disegna sopra i confini.
    std::vector<uint8_t> boundaries(data, data + static_cast<size_t>(3) * w * h);
    drawBoundaries(boundaries, res);
    // Salva il PNG con i contorni. L'ultimo argomento è la lunghezza di una riga in byte (w * 3).
    stbi_write_png((prefix + "_boundaries.png").c_str(), w, h, 3, boundaries.data(), w * 3);
    // Immagine "a mosaico": ogni superpixel con il suo colore medio.
    std::vector<uint8_t> mean = meanColorImage(data, res);
    stbi_write_png((prefix + "_mean.png").c_str(), w, h, 3, mean.data(), w * 3);

    // Libera la memoria allocata da stb per l'immagine.
    stbi_image_free(data);
    // 0 = esecuzione terminata correttamente.
    return 0;
}