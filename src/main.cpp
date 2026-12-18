// ============================================================================
// main.cpp  -  PROGRAMMA PRINCIPALE
//
// Legge gli argomenti da riga di comando, carica un'immagine, esegue SLIC nella
// versione scelta (sequenziale o OpenMP), stampa tempi e statistiche e, a
// richiesta, verifica il risultato contro la versione sequenziale (--verify),
// mostra le immagini in una finestra (--show) oppure le salva su file (--save).
// ============================================================================

// stb_image.h è una libreria "single header" per leggere immagini (JPG, PNG, ...).
// Definire STB_IMAGE_IMPLEMENTATION PRIMA di includerla dice di inserire qui anche il
// codice delle funzioni (e non solo le dichiarazioni). Va fatto in un solo file .cpp.
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
// Stessa cosa per stb_image_write.h, la libreria che scrive i PNG.
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

// Funzioni di OpenMP: omp_set_num_threads, omp_set_schedule, omp_get_max_threads, ...
#include <omp.h>

// Orologio per misurare i tempi.
#include <chrono>
// printf e fprintf per stampare a video.
#include <cstdio>
// atoi, atof (stringhe -> numeri) ed exit.
#include <cstdlib>
// std::ifstream: serve solo per controllare se un file esiste.
#include <fstream>
// std::string per percorsi e opzioni.
#include <string>
// std::vector per i buffer delle immagini e per la lista degli argomenti.
#include <vector>

// La nostra interfaccia SLIC.
#include "slic.hpp"
// Il visualizzatore a finestra.
#include "viewer.hpp"

// Funzioni di supporto private a questo file.
namespace {

// Vero se il file esiste e si può aprire in lettura.
bool fileExists(const std::string& path) {
    std::ifstream f(path);
    return f.good();
}

// Trova il file dell'immagine: prima come è stato scritto; se non esiste, lo cerca
// nella cartella "images" del progetto (il suo percorso è inserito da CMake in SLIC_IMAGE_DIR).
// Così basta scrivere "foto.jpg" invece del percorso completo.
std::string resolveImagePath(const std::string& arg) {
    // 1) il percorso così com'è (assoluto, oppure relativo alla cartella di lavoro).
    if (fileExists(arg)) return arg;
#ifdef SLIC_IMAGE_DIR
    // 2) lo stesso nome dentro la cartella images del progetto.
    const std::string inProject = std::string(SLIC_IMAGE_DIR) + "/" + arg;
    if (fileExists(inProject)) return inProject;
#endif
    // Non trovato: restituisce l'argomento originale, e sarà il caricamento a segnalare l'errore.
    return arg;
}

// Stampa come si usa il programma.
void printUsage(const char* prog) {
    std::fprintf(stderr,
                 "Uso: %s <immagine> [K=1000] [m=10] [iterazioni=10] [opzioni]\n"
                 "  <immagine>          percorso del file, oppure solo il nome di un file nella cartella images/ del progetto\n"
                 "Opzioni generali:\n"
                 "  --version seq|omp   versione dell'algoritmo: sequenziale (predefinita) o OpenMP\n"
                 "  --show              mostra i risultati in una finestra (tasti 1-3 o frecce, Esc per chiudere)\n"
                 "  --save <prefisso>   salva i risultati in <prefisso>_boundaries.png e <prefisso>_mean.png\n"
                 "Opzioni della versione OpenMP:\n"
                 "  --threads N         numero di thread (predefinito: quelli della macchina)\n"
                 "  --schedule S        static (predefinito), dynamic, guided oppure auto\n"
                 "  --chunk N           dimensione del chunk dello scheduling (0 = predefinita)\n"
                 "  --tile N            lato dei tile in pixel per l'assegnamento (0 = passo S della griglia)\n"
                 "  --verify            esegue anche la versione sequenziale e confronta i risultati\n",
                 prog);
}

} // fine del blocco con funzioni private

// Punto d'ingresso del programma. argc = numero di argomenti, argv = i testi degli argomenti
// (argv[0] è il nome del programma).
int main(int argc, char** argv) {
    // Argomenti "posizionali" (senza --): immagine, K, m, iterazioni, nell'ordine.
    std::vector<std::string> pos;
    // Opzioni generali: finestra, prefisso per salvare i file (vuoto = non salvare), versione.
    bool show = false;
    std::string savePrefix;
    std::string version = "seq";
    // Opzioni della versione OpenMP (0 = valore predefinito).
    int threads = 0, chunk = 0, tile = 0;
    // Nome dello scheduling richiesto (vuoto = static) e richiesta di verifica.
    std::string schedName;
    bool verify = false;

    // Scorre gli argomenti, saltando argv[0] (il nome del programma).
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        // Funzione locale che legge il valore dell'opzione corrente (il testo successivo).
        // Se manca, stampa un errore ed esce.
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "L'opzione %s richiede un valore.\n", a.c_str());
                printUsage(argv[0]);
                std::exit(1);
            }
            return argv[++i];
        };
        if (a == "--show") {
            // Opzione senza valore.
            show = true;
        } else if (a == "--verify") {
            verify = true;
        } else if (a == "--save") {
            savePrefix = value();
        } else if (a == "--version") {
            version = value();
        } else if (a == "--threads") {
            threads = std::atoi(value().c_str());
        } else if (a == "--schedule") {
            schedName = value();
        } else if (a == "--chunk") {
            chunk = std::atoi(value().c_str());
        } else if (a == "--tile") {
            tile = std::atoi(value().c_str());
        } else if (a.rfind("--", 0) == 0) {
            // Qualsiasi altro argomento che inizia con "--" è un'opzione sconosciuta.
            std::fprintf(stderr, "Opzione sconosciuta: %s\n", a.c_str());
            printUsage(argv[0]);
            return 1;
        } else {
            // Argomento posizionale.
            pos.push_back(a);
        }
    }
    // Serve almeno il percorso dell'immagine; più di quattro argomenti posizionali sono troppi.
    if (pos.empty() || pos.size() > 4) {
        printUsage(argv[0]);
        // Un valore di uscita diverso da 0 segnala un errore.
        return 1;
    }
    // Controlli sui valori delle opzioni.
    if (version != "seq" && version != "omp") {
        std::fprintf(stderr, "Versione non valida: %s (usa seq oppure omp)\n", version.c_str());
        return 1;
    }
    if (!schedName.empty() && schedName != "static" && schedName != "dynamic" && schedName != "guided" &&
        schedName != "auto") {
        std::fprintf(stderr, "Scheduling non valido: %s (usa static, dynamic, guided o auto)\n", schedName.c_str());
        return 1;
    }
    if (threads < 0 || chunk < 0 || tile < 0) {
        std::fprintf(stderr, "threads, chunk e tile non possono essere negativi.\n");
        return 1;
    }
    // Le opzioni OpenMP non hanno effetto sulla versione sequenziale: lo segnaliamo.
    if (version == "seq" && (threads > 0 || !schedName.empty() || chunk > 0 || tile > 0 || verify)) {
        std::fprintf(stderr, "Nota: --threads, --schedule, --chunk, --tile e --verify valgono solo con --version omp.\n");
    }

    // Parametri con i valori predefiniti definiti in slic.hpp.
    SlicParams p;
    // Se presenti, gli argomenti posizionali successivi sovrascrivono K, m e il numero di iterazioni.
    if (pos.size() > 1) p.K = std::atoi(pos[1].c_str());
    if (pos.size() > 2) p.m = static_cast<float>(std::atof(pos[2].c_str()));
    if (pos.size() > 3) p.iterations = std::atoi(pos[3].c_str());

    // Configurazione di OpenMP (solo per la versione parallela).
    OmpParams op;
    op.tile = tile;
    if (version == "omp") {
        // Numero di thread: se non specificato resta quello predefinito della macchina.
        if (threads > 0) omp_set_num_threads(threads);
        // Scheduling: lo si imposta sempre in modo esplicito (static se non richiesto), così il
        // comportamento è lo stesso con ogni compilatore (il predefinito di GCC e Clang è diverso).
        omp_sched_t kind = omp_sched_static;
        if (schedName == "dynamic") kind = omp_sched_dynamic;
        else if (schedName == "guided") kind = omp_sched_guided;
        else if (schedName == "auto") kind = omp_sched_auto;
        // Chunk 0 = lascia scegliere la dimensione predefinita al runtime.
        omp_set_schedule(kind, chunk);
    }

    // Trova il file (come scritto, oppure nella cartella images del progetto).
    const std::string path = resolveImagePath(pos[0]);

    // Carica l'immagine come RGB a 8 bit con 3 canali, qualunque sia il formato del file.
    // w, h = larghezza e altezza; channels = canali originali del file (qui non ci serve).
    int w = 0, h = 0, channels = 0;
    // L'ultimo argomento (3) obbliga stb a restituire sempre 3 canali (R,G,B).
    uint8_t* data = stbi_load(path.c_str(), &w, &h, &channels, 3);
    // Se il caricamento fallisce stb restituisce un puntatore nullo.
    if (!data) {
        std::fprintf(stderr, "Impossibile leggere %s: %s\n", path.c_str(), stbi_failure_reason());
        return 1;
    }
    // Riepilogo dei parametri usati.
    std::printf("Immagine %s (%dx%d, %d pixel), K=%d, m=%.1f, iterazioni=%d\n", path.c_str(), w, h, w * h, p.K, p.m,
                p.iterations);

    // Alias dell'orologio monotono.
    using Clock = std::chrono::steady_clock;
    // Misura la conversione in spazio Lab, con la versione scelta.
    auto t0 = Clock::now();
    ImageLab lab = (version == "omp") ? rgbToLabOmp(data, w, h) : rgbToLab(data, w, h);
    const double tLab = std::chrono::duration<double>(Clock::now() - t0).count();

    // Misura tutto SLIC (senza la conversione e senza la visualizzazione o il salvataggio).
    t0 = Clock::now();
    SlicResult res = (version == "omp") ? slicOmp(lab, p, op) : slicSequential(lab, p);
    const double tSlic = std::chrono::duration<double>(Clock::now() - t0).count();

    // Stampa la versione eseguita e, per OpenMP, i parametri effettivi.
    if (version == "omp") {
        // Legge dal runtime lo scheduling in uso e lo traduce in testo.
        omp_sched_t kind;
        int ch = 0;
        omp_get_schedule(&kind, &ch);
        const char* kindName = kind == omp_sched_static ? "static"
                               : kind == omp_sched_dynamic ? "dynamic"
                               : kind == omp_sched_guided ? "guided" : "auto";
        std::printf("Versione: omp | thread: %d | schedule: %s (chunk %d) | tile: %d\n", omp_get_max_threads(),
                    kindName, ch, op.tile > 0 ? op.tile : res.S);
    } else {
        std::printf("Versione: seq\n");
    }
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

    // Codice di uscita del programma: 0 = tutto bene. La verifica lo porta a 2 se il risultato è diverso,
    // così uno strumento esterno (ctest, uno script) si accorge del fallimento.
    int exitCode = 0;

    // Verifica contro la versione sequenziale (solo per la versione OpenMP).
    if (verify && version == "omp") {
        // Converte di nuovo in Lab con la versione sequenziale e confronta i tre piani, valore per valore.
        ImageLab labRef = rgbToLab(data, w, h);
        const bool labEqual = labRef.L == lab.L && labRef.a == lab.a && labRef.b == lab.b;
        // Esegue SLIC sequenziale sullo stesso input e ne misura il tempo.
        t0 = Clock::now();
        SlicResult ref = slicSequential(labRef, p);
        const double tRef = std::chrono::duration<double>(Clock::now() - t0).count();
        // Conta i pixel con etichetta diversa e confronta numero di superpixel e residui.
        size_t diff = 0;
        for (size_t i = 0; i < ref.labels.size(); ++i)
            if (ref.labels[i] != res.labels[i]) ++diff;
        const bool sameResidual = ref.residual == res.residual;
        const bool ok = labEqual && diff == 0 && ref.numClusters == res.numClusters && sameResidual;
        std::printf("Verifica: conversione Lab %s | etichette diverse: %zu su %zu | residui %s -> %s\n",
                    labEqual ? "identica" : "DIVERSA", diff, ref.labels.size(), sameResidual ? "identici" : "DIVERSI",
                    ok ? "OK, risultato identico alla versione sequenziale" : "ATTENZIONE: risultato diverso");
        std::printf("Tempo SLIC: sequenziale %.4f s, OpenMP %.4f s, speedup %.2f (una sola misura: indicativo)\n", tRef,
                    tSlic, tRef / tSlic);
        // Risultato diverso dalla sequenziale: l'esecuzione termina con un errore.
        if (!ok) exitCode = 2;
    }

    // Output: costruito solo se serve (finestra o salvataggio) e fuori dalla regione cronometrata.
    if (show || !savePrefix.empty()) {
        // Copia l'immagine originale (3 byte per pixel) e vi disegna sopra i confini.
        std::vector<uint8_t> boundaries(data, data + static_cast<size_t>(3) * w * h);
        drawBoundaries(boundaries, res);
        // Immagine "a mosaico": ogni superpixel con il suo colore medio.
        std::vector<uint8_t> mean = meanColorImage(data, res);

        // Salvataggio su file, solo se è stato chiesto con --save.
        if (!savePrefix.empty()) {
            // L'ultimo argomento di stbi_write_png è la lunghezza di una riga in byte (w * 3).
            stbi_write_png((savePrefix + "_boundaries.png").c_str(), w, h, 3, boundaries.data(), w * 3);
            stbi_write_png((savePrefix + "_mean.png").c_str(), w, h, 3, mean.data(), w * 3);
            std::printf("Salvati: %s_boundaries.png e %s_mean.png\n", savePrefix.c_str(), savePrefix.c_str());
        }
        // Finestra, solo se è stata chiesta con --show.
        if (show) {
            // Le tre immagini tra cui si può scegliere nella finestra.
            std::vector<ViewImage> views = {
                {"Immagine originale", data},
                {"Contorni dei superpixel", boundaries.data()},
                {"Colori medi dei superpixel", mean.data()},
            };
            // Parte mostrando i contorni (indice 1). Il programma resta qui finché la finestra non viene chiusa.
            showImages(views, w, h, 1);
        }
    }

    // Libera la memoria allocata da stb per l'immagine.
    stbi_image_free(data);
    // 0 = esecuzione terminata correttamente; 2 = la verifica ha trovato differenze.
    return exitCode;
}
