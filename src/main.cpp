#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "slic.hpp"

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "Uso: %s <immagine> [K=1000] [m=10] [iterazioni=10] [prefisso_output=out]\n", argv[0]);
        return 1;
    }
    const char* path = argv[1];
    SlicParams p;
    if (argc > 2) p.K = std::atoi(argv[2]);
    if (argc > 3) p.m = static_cast<float>(std::atof(argv[3]));
    if (argc > 4) p.iterations = std::atoi(argv[4]);
    const std::string prefix = argc > 5 ? argv[5] : "out";

    // Load as 3-channel 8-bit RGB, whatever the file format
    int w = 0, h = 0, channels = 0;
    uint8_t* data = stbi_load(path, &w, &h, &channels, 3);
    if (!data) {
        std::fprintf(stderr, "Impossibile leggere %s: %s\n", path, stbi_failure_reason());
        return 1;
    }
    std::printf("Immagine %dx%d (%d pixel), K=%d, m=%.1f, iterazioni=%d\n", w, h, w * h, p.K, p.m, p.iterations);

    using Clock = std::chrono::steady_clock;
    auto t0 = Clock::now();
    ImageLab lab = rgbToLab(data, w, h);
    const double tLab = std::chrono::duration<double>(Clock::now() - t0).count();

    t0 = Clock::now();
    SlicResult res = slicSequential(lab, p);
    const double tSlic = std::chrono::duration<double>(Clock::now() - t0).count();

    std::printf("Passo griglia S=%d, superpixel: %d\n", res.S, res.numClusters);
    std::printf("Residuo E per iterazione:");
    for (double e : res.residual) std::printf(" %.1f", e);
    std::printf("\n");
    std::printf("Tempi [s]: conversione Lab %.4f | SLIC totale %.4f (init %.4f, assegnamento %.4f, update %.4f, connettivita' %.4f)\n",
                tLab, tSlic, res.t.init_s, res.t.assign_s, res.t.update_s, res.t.connectivity_s);
    const ConnectivityStats cs = connectivityStats(res); // not timed
    std::printf("Componenti connesse: %d, etichette usate: %d%s\n", cs.components, cs.labelsUsed,
                cs.components == cs.labelsUsed ? " (tutti i superpixel sono connessi)" : " (ci sono superpixel non connessi)");
    std::printf("Checksum etichette: %016llx\n", static_cast<unsigned long long>(labelsChecksum(res)));

    // Outputs (not part of the timed region)
    std::vector<uint8_t> boundaries(data, data + static_cast<size_t>(3) * w * h);
    drawBoundaries(boundaries, res);
    stbi_write_png((prefix + "_boundaries.png").c_str(), w, h, 3, boundaries.data(), w * 3);
    std::vector<uint8_t> mean = meanColorImage(data, res);
    stbi_write_png((prefix + "_mean.png").c_str(), w, h, 3, mean.data(), w * 3);

    stbi_image_free(data);
    return 0;
}