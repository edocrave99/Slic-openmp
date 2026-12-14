// ============================================================================
// viewer.hpp  -  INTERFACCIA del visualizzatore (finestra con le immagini)
//
// Permette di mostrare a schermo le immagini prodotte da SLIC, senza scrivere
// nessun file. Usa la libreria SDL2; se SDL2 non è installata il progetto si
// compila lo stesso e la visualizzazione risulta semplicemente non disponibile.
// ============================================================================

// Il file viene letto una sola volta per unità di compilazione.
#pragma once

// uint8_t: byte senza segno (un canale di colore da 0 a 255).
#include <cstdint>
// std::string per i titoli.
#include <string>
// std::vector per la lista di immagini.
#include <vector>

// Un'immagine da mostrare: un titolo e i suoi pixel.
struct ViewImage {
    // Testo mostrato nella barra del titolo della finestra.
    std::string title;
    // Puntatore ai pixel: formato RGB con i tre canali alternati (R,G,B,R,G,B,...),
    // quindi larghezza * altezza * 3 byte. Il visualizzatore NON prende possesso della memoria.
    const uint8_t* rgb;
};

// Apre una finestra e mostra le immagini (tutte della stessa dimensione width x height).
// Tasti: 1, 2, 3... scelgono l'immagine; frecce sinistra/destra e barra spaziatrice le scorrono;
// Esc o Q chiudono la finestra. La funzione resta in attesa finché la finestra non viene chiusa.
// startIndex = indice dell'immagine mostrata all'apertura.
// Restituisce false se non è stato possibile aprire la finestra (per esempio SDL2 assente).
bool showImages(const std::vector<ViewImage>& images, int width, int height, int startIndex = 0);
