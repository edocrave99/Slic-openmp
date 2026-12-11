#pragma once
#include <cstdint>
#include <vector>

// Image in CIELab, stored as Structure of Arrays: one contiguous plane per channel.
struct ImageLab {
    int width = 0, height = 0;
    std::vector<float> L, a, b;
};

struct SlicParams {
    int   K          = 1000;   // approximate number of superpixels
    float m          = 10.0f;  // compactness (weight of the spatial distance)
    int   iterations = 10;     // fixed number of iterations: reproducible experiments
};

struct SlicTimings {
    double init_s   = 0.0;     // seed placement
    double assign_s = 0.0;     // assignment step, summed over all iterations
    double update_s = 0.0;     // centre update step, summed over all iterations
};

struct SlicResult {
    int width = 0, height = 0;
    int numClusters = 0;
    std::vector<int> labels;   // one label per pixel, row-major
    SlicTimings t;
};

// sRGB (interleaved, 8 bit) -> CIELab planes (D65 white point)
ImageLab rgbToLab(const uint8_t* rgb, int width, int height);

// Reference sequential SLIC (no OpenMP, no explicit SIMD)
SlicResult slicSequential(const ImageLab& img, const SlicParams& p);

// Output helpers
void drawBoundaries(std::vector<uint8_t>& rgb, const SlicResult& r);
std::vector<uint8_t> meanColorImage(const uint8_t* rgb, const SlicResult& r);

// FNV-1a hash of the label map: quick correctness check between versions
uint64_t labelsChecksum(const SlicResult& r);
