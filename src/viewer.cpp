// ============================================================================
// viewer.cpp  -  IMPLEMENTAZIONE del visualizzatore
//
// Se CMake ha trovato SDL2 definisce SLIC_HAS_VIEWER e si compila la versione
// con la finestra; altrimenti si compila una versione che stampa un messaggio.
// ============================================================================

// La nostra interfaccia.
#include "viewer.hpp"

// printf/fprintf per i messaggi.
#include <cstdio>

// --- Versione con SDL2 -------------------------------------------------------
#ifdef SLIC_HAS_VIEWER

// SDL normalmente ridefinisce main(); questa riga lo impedisce, perché la nostra
// main() sta in un altro file e non serve nessun adattamento.
#define SDL_MAIN_HANDLED
// Header principale di SDL2 (finestre, grafica, eventi).
#include <SDL.h>

// std::min per calcolare il fattore di scala.
#include <algorithm>

bool showImages(const std::vector<ViewImage>& images, int width, int height, int startIndex) {
    // Senza immagini non c'è niente da mostrare.
    if (images.empty()) return false;

    // Inizializza il sottosistema video di SDL. Restituisce 0 se va a buon fine.
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::fprintf(stderr, "Impossibile inizializzare SDL: %s\n", SDL_GetError());
        return false;
    }

    // Area utilizzabile dello schermo principale (esclusi barra dei menu e Dock).
    // Valori di riserva nel caso la richiesta fallisse.
    SDL_Rect usable = {0, 0, 1280, 800};
    SDL_GetDisplayUsableBounds(0, &usable);
    // Fattore di scala per far stare l'immagine nel 90% dello schermo, mantenendo le proporzioni.
    // Non ingrandisce oltre la dimensione originale (massimo 1).
    double scale = std::min(0.9 * usable.w / width, 0.9 * usable.h / height);
    scale = std::min(scale, 1.0);
    // Dimensioni della finestra in punti (come minimo 200 per non averla minuscola).
    const int winW = std::max(200, static_cast<int>(width * scale));
    const int winH = std::max(200, static_cast<int>(height * scale));

    // Crea la finestra: centrata, ridimensionabile, con supporto agli schermi Retina.
    SDL_Window* win = SDL_CreateWindow("SLIC", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, winW, winH,
                                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!win) {
        std::fprintf(stderr, "Impossibile creare la finestra: %s\n", SDL_GetError());
        SDL_Quit();
        return false;
    }

    // Filtro lineare quando l'immagine viene rimpicciolita: i contorni restano più leggibili.
    // Va impostato PRIMA di creare le texture.
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    // Il "renderer" disegna sulla finestra: proviamo prima quello accelerato dalla GPU, con sincronizzazione verticale...
    SDL_Renderer* ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    // ...e, se non è disponibile, quello software.
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) {
        std::fprintf(stderr, "Impossibile creare il renderer: %s\n", SDL_GetError());
        SDL_DestroyWindow(win);
        SDL_Quit();
        return false;
    }
    // Dimensione logica = dimensione dell'immagine: SDL la scala da sola alla finestra,
    // con bande ai lati se le proporzioni non coincidono. Così la finestra si può ridimensionare.
    SDL_RenderSetLogicalSize(ren, width, height);

    // Una texture (immagine nella memoria grafica) per ciascuna immagine da mostrare.
    std::vector<SDL_Texture*> tex;
    for (const ViewImage& im : images) {
        // RGB24 = tre byte per pixel nell'ordine R,G,B, come i nostri buffer. STATIC = non cambierà più.
        SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STATIC, width, height);
        // Se la creazione riesce, copia i pixel nella texture; il terzo argomento è la lunghezza di una riga in byte.
        if (t) SDL_UpdateTexture(t, nullptr, im.rgb, width * 3);
        // Se è fallita, nel vettore resta un puntatore nullo (verrà saltata).
        tex.push_back(t);
    }

    // Immagine corrente: parte da startIndex, riportato nell'intervallo valido.
    int cur = std::min(std::max(startIndex, 0), static_cast<int>(images.size()) - 1);
    // Funzione che aggiorna il titolo della finestra con il nome dell'immagine e i tasti.
    auto updateTitle = [&]() {
        std::string t = "SLIC - " + images[cur].title + "  [" + std::to_string(cur + 1) + "/" +
                        std::to_string(images.size()) + "]  (1-" + std::to_string(images.size()) +
                        ", frecce: cambia immagine; Esc: chiudi)";
        SDL_SetWindowTitle(win, t.c_str());
    };
    updateTitle();

    // Ciclo degli eventi: continua finché l'utente non chiude la finestra.
    bool running = true;
    while (running) {
        // Legge tutti gli eventi in coda (tastiera, mouse, finestra).
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            // Clic sul pulsante di chiusura della finestra.
            if (e.type == SDL_QUIT) {
                running = false;
            } else if (e.type == SDL_KEYDOWN) {
                // Codice del tasto premuto.
                const SDL_Keycode k = e.key.keysym.sym;
                const int n = static_cast<int>(images.size());
                if (k == SDLK_ESCAPE || k == SDLK_q) {
                    // Esc o Q: chiude.
                    running = false;
                } else if (k == SDLK_RIGHT || k == SDLK_SPACE) {
                    // Freccia destra o spazio: immagine successiva (torna alla prima dopo l'ultima).
                    cur = (cur + 1) % n;
                    updateTitle();
                } else if (k == SDLK_LEFT) {
                    // Freccia sinistra: immagine precedente.
                    cur = (cur + n - 1) % n;
                    updateTitle();
                } else if (k >= SDLK_1 && k <= SDLK_9 && (k - SDLK_1) < n) {
                    // Tasti 1..9: sceglie direttamente l'immagine corrispondente.
                    cur = static_cast<int>(k - SDLK_1);
                    updateTitle();
                }
            }
        }
        // Disegno: sfondo grigio scuro...
        SDL_SetRenderDrawColor(ren, 30, 30, 30, 255);
        SDL_RenderClear(ren);
        // ...immagine corrente (se la sua texture è stata creata)...
        if (tex[cur]) SDL_RenderCopy(ren, tex[cur], nullptr, nullptr);
        // ...e mostra il tutto a schermo.
        SDL_RenderPresent(ren);
        // Piccola pausa per non occupare inutilmente la CPU.
        SDL_Delay(15);
    }

    // Pulizia: libera le texture, il renderer e la finestra, poi chiude SDL.
    for (SDL_Texture* t : tex) if (t) SDL_DestroyTexture(t);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return true;
}

// --- Versione senza SDL2 -----------------------------------------------------
#else

bool showImages(const std::vector<ViewImage>&, int, int, int) {
    // Spiega come abilitare la visualizzazione.
    std::fprintf(stderr,
                 "Visualizzazione non disponibile: SDL2 non è stata trovata durante la configurazione.\n"
                 "Installala con 'brew install sdl2' e ricarica il progetto CMake.\n");
    return false;
}

#endif
