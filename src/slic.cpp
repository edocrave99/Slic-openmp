// ============================================================================
// slic.cpp  -  IMPLEMENTAZIONE di SLIC (versione sequenziale)
//
// Contiene il codice delle funzioni dichiarate in slic.hpp, più alcune funzioni
// di supporto che restano private a questo file.
// ============================================================================

// Includiamo la nostra interfaccia: così il compilatore controlla che le definizioni
// qui sotto corrispondano alle dichiarazioni dell'header.
#include "slic.hpp"

// std::max, std::min, std::clamp, std::fill.
#include <algorithm>
// std::array: array di dimensione fissa (usato per la tabella della gamma).
#include <array>
// Orologi e durate (std::chrono::steady_clock) per misurare i tempi.
#include <chrono>
// Funzioni matematiche: sqrt, cbrt, pow, lround, fabs.
#include <cmath>
// std::numeric_limits: per ottenere il valore massimo di un float ("infinito" pratico).
#include <limits>

// Tutto ciò che sta in questo blocco "senza nome" è visibile SOLO in questo file:
// sono i dettagli interni, non fanno parte dell'interfaccia pubblica.
namespace {

// Nome più corto per l'orologio monotono: non torna mai indietro, quindi è adatto a misurare durate.
using Clock = std::chrono::steady_clock;

// Restituisce in secondi (double) il tempo trascorso tra due istanti.
double seconds(Clock::time_point t0, Clock::time_point t1) {
    // t1 - t0 è una durata; la convertiamo in secondi come numero in virgola mobile.
    return std::chrono::duration<double>(t1 - t0).count();
}

// Centri dei cluster C_k = [l a b x y]. Anche qui layout SoA: cinque array paralleli,
// il centro k-esimo ha i suoi valori a L[k], a[k], b[k], x[k], y[k].
struct Centers {
    // Colore (l, a, b) e posizione (x, y) di ogni centro.
    std::vector<float> L, a, b, x, y;
    // Numero di centri = lunghezza di uno qualunque dei vettori.
    size_t size() const { return L.size(); }
};

// Funzione f(t) usata nella conversione XYZ -> Lab.
float labF(float t) {
    // Soglia (6/29)^3 = 216/24389: sotto di essa la radice cubica ha pendenza troppo ripida.
    const float eps = 216.0f / 24389.0f;
    // Coefficiente del tratto lineare usato per i valori piccoli: 24389/27.
    const float kappa = 24389.0f / 27.0f;
    // Sopra la soglia: radice cubica. Sotto: tratto lineare (kappa*t + 16) / 116.
    return t > eps ? std::cbrt(t) : (kappa * t + 16.0f) / 116.0f;
}

// Gradiente nel punto (x, y): Eq. (2) del paper,
//   G(x,y) = |I(x+1,y) - I(x-1,y)|^2 + |I(x,y+1) - I(x,y-1)|^2,
// dove I è il vettore (l,a,b) del pixel e |.| la norma L2.
float gradient(const ImageLab& img, int x, int y) {
    // Scorciatoie per larghezza e altezza.
    const int W = img.width, H = img.height;
    // Funzione locale (lambda): legge il valore del piano p alle coordinate (xx, yy).
    // [&] = può usare le variabili esterne (W, H) per riferimento.
    auto at = [&](const std::vector<float>& p, int xx, int yy) {
        // Se le coordinate escono dall'immagine, le riporta sul bordo più vicino.
        xx = std::clamp(xx, 0, W - 1);
        yy = std::clamp(yy, 0, H - 1);
        // Indice lineare = riga * larghezza + colonna. Il cast a size_t è fatto PRIMA
        // della moltiplicazione, così non c'è overflow di int su immagini molto grandi.
        return p[static_cast<size_t>(yy) * W + xx];
    };
    // Accumulatore del gradiente, somma sui tre canali.
    float g = 0.0f;
    // Per ciascuno dei tre piani (L, a, b), prendiamo un puntatore al vettore.
    for (const std::vector<float>* p : {&img.L, &img.a, &img.b}) {
        // Differenza centrale in orizzontale: pixel a destra meno pixel a sinistra.
        const float dx = at(*p, x + 1, y) - at(*p, x - 1, y);
        // Differenza centrale in verticale: pixel sotto meno pixel sopra.
        const float dy = at(*p, x, y + 1) - at(*p, x, y - 1);
        // Somma i quadrati: sommando sui tre canali si ottiene il quadrato della norma L2.
        g += dx * dx + dy * dy;
    }
    // Valore finale del gradiente nel punto.
    return g;
}

// Algoritmo 1, passi 1-2: crea la griglia regolare di passo S e sposta ogni seme
// sul pixel di gradiente minimo nell'intorno 3x3.
Centers initCenters(const ImageLab& img, int S) {
    // Dimensioni dell'immagine.
    const int W = img.width, H = img.height;
    // Contenitore dei centri che costruiremo.
    Centers c;
    // Righe della griglia: si parte da S/2 (così la prima cella è centrata) e si va avanti di S.
    for (int cy = S / 2; cy < H; cy += S) {
        // Colonne della griglia, con lo stesso criterio.
        for (int cx = S / 2; cx < W; cx += S) {
            // (bx, by) è la migliore posizione trovata finora: all'inizio il punto di griglia.
            int bx = cx, by = cy;
            // Miglior gradiente trovato: parte dal massimo possibile, così il primo confronto vince.
            float bestG = std::numeric_limits<float>::max();
            // Scorre le 3 righe dell'intorno 3x3...
            for (int dy = -1; dy <= 1; ++dy) {
                // ...e le 3 colonne.
                for (int dx = -1; dx <= 1; ++dx) {
                    // Coordinate del vicino, riportate dentro l'immagine se escono.
                    const int x = std::clamp(cx + dx, 0, W - 1);
                    const int y = std::clamp(cy + dy, 0, H - 1);
                    // Gradiente in quel punto.
                    const float g = gradient(img, x, y);
                    // Se è il più basso visto finora, lo ricordiamo insieme alla posizione.
                    if (g < bestG) { bestG = g; bx = x; by = y; }
                }
            }
            // Indice lineare del pixel scelto come seme.
            const size_t i = static_cast<size_t>(by) * W + bx;
            // Il centro prende il colore di quel pixel...
            c.L.push_back(img.L[i]);
            c.a.push_back(img.a[i]);
            c.b.push_back(img.b[i]);
            // ...e la sua posizione (convertita in float perché i centri si muoveranno di frazioni di pixel).
            c.x.push_back(static_cast<float>(bx));
            c.y.push_back(static_cast<float>(by));
        }
    }
    // Restituisce tutti i centri creati.
    return c;
}

// Componenti connesse (a 4 vicini) di pixel che hanno la stessa etichetta.
struct Components {
    std::vector<int> id;     // per ogni pixel, l'indice della sua componente
    std::vector<int> label;  // per ogni componente, l'etichetta comune ai suoi pixel
    std::vector<int> size;   // per ogni componente, quanti pixel contiene
};

// Trova le componenti connesse con un riempimento per inondazione (flood fill).
Components findComponents(const std::vector<int>& labels, int W, int H) {
    // Numero totale di pixel.
    const size_t N = labels.size();
    // Risultato da riempire.
    Components c;
    // All'inizio nessun pixel appartiene a una componente: -1 vuol dire "non ancora visitato".
    c.id.assign(N, -1);
    // Pila esplicita dei pixel da visitare (al posto della ricorsione, che con immagini grandi
    // rischierebbe di riempire lo stack del programma).
    std::vector<size_t> stack;
    // Scorre tutti i pixel come possibile punto di partenza di una nuova componente.
    for (size_t s = 0; s < N; ++s) {
        // Se è già stato assegnato a una componente, lo saltiamo.
        if (c.id[s] >= 0) continue;
        // Nuovo identificatore: è il numero di componenti trovate finora.
        const int id = static_cast<int>(c.label.size());
        // Etichetta del pixel di partenza: tutti i pixel della componente avranno questa.
        const int lab = labels[s];
        // Registra la nuova componente con la sua etichetta e dimensione iniziale 0.
        c.label.push_back(lab);
        c.size.push_back(0);
        // Il pixel di partenza appartiene alla componente; lo mettiamo in pila da espandere.
        c.id[s] = id;
        stack.push_back(s);
        // Finché ci sono pixel da espandere...
        while (!stack.empty()) {
            // Prende l'ultimo inserito e lo toglie dalla pila.
            const size_t i = stack.back();
            stack.pop_back();
            // Conta il pixel nella dimensione della componente.
            ++c.size[id];
            // Coordinate (x, y) ricavate dall'indice lineare: resto e quoziente della divisione per W.
            const int x = static_cast<int>(i % W);
            const int y = static_cast<int>(i / W);
            // Lambda: visita il pixel j (un vicino). Se non è ancora assegnato ed ha la stessa
            // etichetta, entra nella componente e viene messo in pila.
            auto visit = [&](size_t j) {
                if (c.id[j] < 0 && labels[j] == lab) {
                    c.id[j] = id;
                    stack.push_back(j);
                }
            };
            // Vicino a sinistra (solo se non siamo sul bordo sinistro).
            if (x > 0)     visit(i - 1);
            // Vicino a destra.
            if (x + 1 < W) visit(i + 1);
            // Vicino sopra (i - W è lo stesso punto nella riga precedente).
            if (y > 0)     visit(i - W);
            // Vicino sotto.
            if (y + 1 < H) visit(i + W);
        }
    }
    // Restituisce la mappa pixel -> componente e le informazioni sulle componenti.
    return c;
}

// Algoritmo 1, passo 9. Per ogni etichetta la componente più grande resta; ogni
// altra componente ("frammento") prende l'etichetta del cluster vicino più grande.
void enforceConnectivity(std::vector<int>& labels, int W, int H, int nk) {
    // Trova le componenti connesse della mappa di etichette attuale.
    const Components c = findComponents(labels, W, H);
    // Numero di componenti trovate.
    const size_t nc = c.label.size();

    // Lista di adiacenza: per ogni componente, quali altre componenti la toccano.
    std::vector<std::vector<int>> adj(nc);
    // Lambda: registra che le componenti a e b sono vicine (in entrambe le direzioni).
    auto link = [&](int a, int b) {
        // Due pixel della stessa componente non creano un collegamento.
        if (a == b) return;
        // Evita di inserire di seguito lo stesso vicino due volte (riduce i duplicati).
        if (adj[a].empty() || adj[a].back() != b) adj[a].push_back(b);
        if (adj[b].empty() || adj[b].back() != a) adj[b].push_back(a);
    };
    // Scorre tutta l'immagine, riga per riga...
    for (int y = 0; y < H; ++y) {
        // ...e colonna per colonna.
        for (int x = 0; x < W; ++x) {
            // Indice lineare del pixel corrente.
            const size_t i = static_cast<size_t>(y) * W + x;
            // Confronta con il vicino a destra: se è di un'altra componente, sono adiacenti.
            if (x + 1 < W) link(c.id[i], c.id[i + 1]);
            // Confronta con il vicino sotto.
            if (y + 1 < H) link(c.id[i], c.id[i + W]);
        }
    }

    // Per ogni etichetta, qual è la sua componente principale (la più grande): -1 = nessuna.
    std::vector<int> mainComp(nk, -1);
    // Scorre tutte le componenti...
    for (size_t k = 0; k < nc; ++k) {
        // Etichetta della componente.
        const int lab = c.label[k];
        // Etichette negative (pixel mai assegnati) non hanno una componente principale.
        if (lab < 0) continue;
        // Se non c'è ancora una principale, o questa è più grande, diventa la principale.
        if (mainComp[lab] < 0 || c.size[k] > c.size[mainComp[lab]]) mainComp[lab] = static_cast<int>(k);
    }
    // Etichetta finale di ogni componente: -1 = da decidere.
    std::vector<int> finalLabel(nc, -1);
    // Le componenti principali tengono la loro etichetta.
    for (int lab = 0; lab < nk; ++lab)
        if (mainComp[lab] >= 0) finalLabel[mainComp[lab]] = lab;

    // Componenti ancora da sistemare (i frammenti).
    std::vector<int> pending;
    for (size_t k = 0; k < nc; ++k)
        if (finalLabel[k] < 0) pending.push_back(static_cast<int>(k));

    // Un frammento può unirsi solo a un vicino che ha già l'etichetta definitiva.
    // Si ripete a "turni" finché non ne restano.
    while (!pending.empty()) {
        // Frammenti che in questo turno non riescono ancora a unirsi.
        std::vector<int> next;
        // Prova a sistemare ogni frammento in sospeso.
        for (int k : pending) {
            // best = etichetta scelta; bestSize = dimensione del cluster corrispondente.
            int best = -1, bestSize = -1;
            // Esamina tutte le componenti vicine.
            for (int nb : adj[k]) {
                // Etichetta definitiva del vicino (-1 se non ancora decisa: lo ignoriamo).
                const int f = finalLabel[nb];
                if (f < 0) continue;
                // Dimensione del cluster di quell'etichetta = dimensione della sua componente principale.
                const int sz = c.size[mainComp[f]];
                // Sceglie il cluster più grande; a parità di dimensione, l'etichetta più bassa (risultato deterministico).
                if (sz > bestSize || (sz == bestSize && f < best)) { best = f; bestSize = sz; }
            }
            // Se ha trovato un vicino valido il frammento prende quell'etichetta, altrimenti riprova al turno dopo.
            if (best >= 0) finalLabel[k] = best; else next.push_back(k);
        }
        // Se in un turno intero nessun frammento è stato sistemato, ci si ferma (non può succedere
        // su un'immagine connessa, ma evita un ciclo infinito).
        if (next.size() == pending.size()) break;
        // I frammenti rimasti diventano la lista del prossimo turno.
        pending.swap(next);
    }

    // Applica il risultato: ogni pixel prende l'etichetta finale della sua componente.
    for (size_t i = 0; i < labels.size(); ++i) {
        const int f = finalLabel[c.id[i]];
        if (f >= 0) labels[i] = f;
    }
}

} // fine del blocco con funzioni private di questo file

// ============================================================================
// Funzioni pubbliche
// ============================================================================

// Conversione sRGB (8 bit) -> CIELab, passando per RGB lineare e XYZ.
ImageLab rgbToLab(const uint8_t* rgb, int width, int height) {
    // Tabella di 256 valori: per ogni valore sRGB a 8 bit, il suo valore RGB lineare (senza gamma).
    // Si calcola una volta sola invece di fare la pow() per ogni pixel.
    std::array<float, 256> lin{};
    for (int v = 0; v < 256; ++v) {
        // Porta il valore 0..255 nell'intervallo 0..1.
        const float c = static_cast<float>(v) / 255.0f;
        // Formula sRGB inversa: tratto lineare per i valori piccoli, potenza 2,4 per gli altri.
        lin[v] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    // Coordinate XYZ del bianco di riferimento D65 (usate per normalizzare prima di f).
    const float Xn = 0.95047f, Yn = 1.0f, Zn = 1.08883f;

    // Immagine Lab da riempire.
    ImageLab img;
    img.width = width;
    img.height = height;
    // Numero di pixel.
    const size_t n = static_cast<size_t>(width) * height;
    // Alloca i tre piani.
    img.L.resize(n);
    img.a.resize(n);
    img.b.resize(n);

    // Per ogni pixel (conversioni indipendenti tra loro: parallelizzabili in futuro).
    for (size_t i = 0; i < n; ++i) {
        // I canali R,G,B sono alternati in memoria: il pixel i occupa le posizioni 3i, 3i+1, 3i+2.
        const float r = lin[rgb[3 * i + 0]];
        const float g = lin[rgb[3 * i + 1]];
        const float b = lin[rgb[3 * i + 2]];
        // RGB lineare -> XYZ: moltiplicazione per la matrice sRGB (D65).
        const float X = 0.4124564f * r + 0.3575761f * g + 0.1804375f * b;
        const float Y = 0.2126729f * r + 0.7151522f * g + 0.0721750f * b;
        const float Z = 0.0193339f * r + 0.1191920f * g + 0.9503041f * b;
        // Normalizza rispetto al bianco e applica la funzione non lineare f.
        const float fx = labF(X / Xn), fy = labF(Y / Yn), fz = labF(Z / Zn);
        // Formule finali di CIELab.
        img.L[i] = 116.0f * fy - 16.0f;
        img.a[i] = 500.0f * (fx - fy);
        img.b[i] = 200.0f * (fy - fz);
    }
    // Restituisce l'immagine in Lab.
    return img;
}

// SLIC sequenziale: l'Algoritmo 1 del paper.
SlicResult slicSequential(const ImageLab& img, const SlicParams& p) {
    // Larghezza, altezza e numero totale di pixel.
    const int W = img.width, H = img.height;
    const size_t N = static_cast<size_t>(W) * H;

    // Risultato che restituiremo.
    SlicResult res;
    res.width = W;
    res.height = H;
    // Tutte le etichette a -1 = "pixel non ancora assegnato a nessun centro".
    res.labels.assign(N, -1);

    // ---------------- inizializzazione (passi 1-2) ----------------
    // Istante di partenza della misura del tempo.
    auto t0 = Clock::now();
    // Passo della griglia S = sqrt(N/K), arrotondato all'intero più vicino e almeno 1.
    const int S = std::max(1, static_cast<int>(std::lround(std::sqrt(static_cast<double>(N) / p.K))));
    // Crea i semi sulla griglia e li sposta sul gradiente minimo.
    Centers c = initCenters(img, S);
    // Numero di centri (cioè di superpixel).
    const size_t nk = c.size();
    // Salva nel risultato il passo e il numero di superpixel.
    res.S = S;
    res.numClusters = static_cast<int>(nk);
    // Tempo impiegato dall'inizializzazione.
    res.t.init_s = seconds(t0, Clock::now());

    // Eq. (1) del paper: Ds = d_lab + (m/S) * d_xy. Qui precalcoliamo il peso m/S
    // della distanza spaziale, che è costante in tutto l'algoritmo.
    const float wSpatial = p.m / static_cast<float>(S);

    // Per ogni pixel, la distanza dal centro più vicino trovato finora (la memoria "1xN" del paper).
    std::vector<float> dist(N);
    // Accumulatori per ricalcolare i centri: somme dei cinque valori di ogni cluster.
    // Sono double per limitare gli errori di arrotondamento nelle somme lunghe.
    std::vector<double> sL(nk), sa(nk), sb(nk), sx(nk), sy(nk);
    // Numero di pixel di ogni cluster.
    std::vector<int> cnt(nk);

    // Ciclo principale delle iterazioni.
    for (int it = 0; it < p.iterations; ++it) {
        // ---------------- passi 4-6: assegnamento ----------------
        t0 = Clock::now();
        // All'inizio di ogni iterazione le distanze tornano a "infinito" (valore massimo di un float),
        // perché i centri si sono spostati e le vecchie distanze non valgono più.
        std::fill(dist.begin(), dist.end(), std::numeric_limits<float>::max());
        // Per ogni centro k...
        for (size_t k = 0; k < nk; ++k) {
            // ...posizione del centro arrotondata al pixel intero più vicino.
            const int cx = static_cast<int>(std::lround(c.x[k]));
            const int cy = static_cast<int>(std::lround(c.y[k]));
            // Finestra di ricerca: da S pixel prima a S pixel dopo il centro, tagliata ai bordi dell'immagine.
            const int x0 = std::max(0, cx - S), x1 = std::min(W - 1, cx + S);
            const int y0 = std::max(0, cy - S), y1 = std::min(H - 1, cy + S);
            // Per ogni riga della finestra...
            for (int y = y0; y <= y1; ++y) {
                // Indice del primo pixel della riga (calcolato una volta per riga).
                const size_t row = static_cast<size_t>(y) * W;
                // Differenza verticale tra la riga e il centro (uguale per tutta la riga).
                const float dy = static_cast<float>(y) - c.y[k];
                // ...e per ogni colonna.
                for (int x = x0; x <= x1; ++x) {
                    // Indice lineare del pixel.
                    const size_t i = row + x;
                    // Differenze di colore tra il pixel e il centro, canale per canale.
                    const float dL = img.L[i] - c.L[k];
                    const float da = img.a[i] - c.a[k];
                    const float db = img.b[i] - c.b[k];
                    // Differenza orizzontale di posizione.
                    const float dx = static_cast<float>(x) - c.x[k];
                    // d_lab: distanza euclidea nello spazio colore (radice della somma dei quadrati).
                    const float dLab = std::sqrt(dL * dL + da * da + db * db);
                    // d_xy: distanza euclidea nel piano dell'immagine.
                    const float dXY  = std::sqrt(dx * dx + dy * dy);
                    // Distanza totale, Eq. (1) del paper.
                    const float D = dLab + wSpatial * dXY;
                    // Se questo centro è più vicino di quello che il pixel aveva finora...
                    if (D < dist[i]) {
                        // ...aggiorna la distanza migliore...
                        dist[i] = D;
                        // ...e assegna il pixel al centro k.
                        res.labels[i] = static_cast<int>(k);
                    }
                }
            }
        }
        // Accumula il tempo del passo di assegnamento.
        res.t.assign_s += seconds(t0, Clock::now());

        // ---------------- passo 7: nuovi centri ed errore residuo ----------------
        t0 = Clock::now();
        // Azzera gli accumulatori e i contatori.
        std::fill(sL.begin(), sL.end(), 0.0);
        std::fill(sa.begin(), sa.end(), 0.0);
        std::fill(sb.begin(), sb.end(), 0.0);
        std::fill(sx.begin(), sx.end(), 0.0);
        std::fill(sy.begin(), sy.end(), 0.0);
        std::fill(cnt.begin(), cnt.end(), 0);
        // Scorre tutti i pixel dell'immagine.
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                // Indice lineare del pixel.
                const size_t i = static_cast<size_t>(y) * W + x;
                // Cluster a cui appartiene.
                const int k = res.labels[i];
                // Pixel non assegnato: lo ignora.
                if (k < 0) continue;
                // Somma colore e posizione nel cluster k.
                sL[k] += img.L[i];
                sa[k] += img.a[i];
                sb[k] += img.b[i];
                sx[k] += x;
                sy[k] += y;
                // Un pixel in più nel cluster.
                ++cnt[k];
            }
        }
        // Errore residuo E: somma delle variazioni (in valore assoluto, norma L1) dei centri.
        double E = 0.0;
        // Per ogni cluster...
        for (size_t k = 0; k < nk; ++k) {
            // Cluster vuoto: non si può fare la media, il centro resta dov'è.
            if (cnt[k] == 0) continue;
            // Inverso del numero di pixel: si fa una divisione sola e poi cinque moltiplicazioni.
            const double inv = 1.0 / cnt[k];
            // Nuovo centro = media dei valori (l, a, b, x, y) dei suoi pixel.
            const float nL = static_cast<float>(sL[k] * inv);
            const float na = static_cast<float>(sa[k] * inv);
            const float nb = static_cast<float>(sb[k] * inv);
            const float nx = static_cast<float>(sx[k] * inv);
            const float ny = static_cast<float>(sy[k] * inv);
            // Aggiunge a E quanto si è spostato il centro (somma dei valori assoluti delle cinque differenze).
            E += std::fabs(nL - c.L[k]) + std::fabs(na - c.a[k]) + std::fabs(nb - c.b[k]) +
                 std::fabs(nx - c.x[k]) + std::fabs(ny - c.y[k]);
            // Sostituisce il vecchio centro con il nuovo.
            c.L[k] = nL; c.a[k] = na; c.b[k] = nb; c.x[k] = nx; c.y[k] = ny;
        }
        // Registra il residuo di questa iterazione e il conteggio delle iterazioni eseguite.
        res.residual.push_back(E);
        ++res.iterationsRun;
        // Accumula il tempo di questo passo.
        res.t.update_s += seconds(t0, Clock::now());

        // Criterio di arresto del paper ("finché E <= soglia"); attivo solo se la soglia è > 0.
        if (p.residualThreshold > 0.0f && E <= p.residualThreshold) break;
    }

    // ---------------- passo 9: connettività ----------------
    if (p.enforceConnectivity) {
        t0 = Clock::now();
        // Rietichetta i frammenti disgiunti.
        enforceConnectivity(res.labels, W, H, static_cast<int>(nk));
        res.t.connectivity_s = seconds(t0, Clock::now());
    }
    // Restituisce etichette, residui e tempi.
    return res;
}

// Calcola quante componenti connesse ci sono e quante etichette diverse sono usate.
ConnectivityStats connectivityStats(const SlicResult& r) {
    // Trova le componenti connesse della mappa di etichette.
    const Components c = findComponents(r.labels, r.width, r.height);
    // used[e] vale 1 se l'etichetta e è già stata contata.
    std::vector<char> used(r.numClusters, 0);
    ConnectivityStats s;
    // Numero di componenti trovate.
    s.components = static_cast<int>(c.label.size());
    // Conta le etichette distinte tra quelle delle componenti.
    for (int lab : c.label) {
        if (lab >= 0 && !used[lab]) { used[lab] = 1; ++s.labelsUsed; }
    }
    return s;
}

// Disegna in rosso i pixel di confine tra superpixel (modifica l'immagine rgb ricevuta).
void drawBoundaries(std::vector<uint8_t>& rgb, const SlicResult& r) {
    const int W = r.width, H = r.height;
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            // Indice lineare del pixel.
            const size_t i = static_cast<size_t>(y) * W + x;
            // Un pixel è di confine se l'etichetta del vicino a destra o di quello sotto è diversa.
            const bool edge = (x + 1 < W && r.labels[i] != r.labels[i + 1]) ||
                              (y + 1 < H && r.labels[i] != r.labels[i + W]);
            if (edge) {
                // Rosso puro: R=255, G=0, B=0 (i canali sono alternati, quindi 3*i + canale).
                rgb[3 * i + 0] = 255;
                rgb[3 * i + 1] = 0;
                rgb[3 * i + 2] = 0;
            }
        }
    }
}

// Crea un'immagine in cui ogni superpixel è riempito con il colore medio dei suoi pixel.
std::vector<uint8_t> meanColorImage(const uint8_t* rgb, const SlicResult& r) {
    // Numero di pixel e numero di cluster.
    const size_t N = static_cast<size_t>(r.width) * r.height;
    const size_t nk = static_cast<size_t>(r.numClusters);
    // Somma dei valori R,G,B di ogni cluster (3 valori per cluster) e numero di pixel.
    std::vector<double> sum(3 * nk, 0.0);
    std::vector<long> cnt(nk, 0);
    // Prima passata: accumula le somme.
    for (size_t i = 0; i < N; ++i) {
        const int k = r.labels[i];
        if (k < 0) continue;
        for (int ch = 0; ch < 3; ++ch) sum[3 * k + ch] += rgb[3 * i + ch];
        ++cnt[k];
    }
    // Immagine di uscita, 3 byte per pixel.
    std::vector<uint8_t> out(3 * N);
    // Seconda passata: scrive in ogni pixel il colore medio del suo cluster.
    for (size_t i = 0; i < N; ++i) {
        const int k = r.labels[i];
        for (int ch = 0; ch < 3; ++ch)
            // Se il pixel non ha cluster valido si lascia il colore originale; altrimenti
            // media = somma / conteggio, con +0,5 per arrotondare all'intero più vicino.
            out[3 * i + ch] = (k < 0 || cnt[k] == 0)
                                  ? rgb[3 * i + ch]
                                  : static_cast<uint8_t>(sum[3 * k + ch] / cnt[k] + 0.5);
    }
    return out;
}

// Hash FNV-1a di tutte le etichette: due mappe uguali danno lo stesso numero.
uint64_t labelsChecksum(const SlicResult& r) {
    // Valore iniziale standard dell'algoritmo FNV-1a a 64 bit.
    uint64_t h = 1469598103934665603ULL;
    // Per ogni etichetta...
    for (int v : r.labels) {
        // ...si fa lo XOR con il valore (convertito a intero a 32 bit senza segno)...
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(v));
        // ...e si moltiplica per il numero primo FNV a 64 bit.
        h *= 1099511628211ULL;
    }
    return h;
}