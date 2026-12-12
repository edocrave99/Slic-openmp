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
    float m          = 10.0f;  // compactness; paper: range [1,20], uses 10
    int   iterations = 10;     // paper: 4-10 iterations suffice, uses 10
    // Paper: "repeat until E <= threshold". 0 = disabled: always run all the
    // iterations (fixed work, reproducible experiments).
    float residualThreshold = 0.0f;
    bool  enforceConnectivity = true;  // last step of the paper's Algorithm 1
};

struct SlicTimings {
    double init_s         = 0.0;   // seed placement
    double assign_s       = 0.0;   // assignment step, summed over all iterations
    double update_s       = 0.0;   // centre update + residual, summed over all iterations
    double connectivity_s = 0.0;   // connectivity enforcement
};

struct SlicResult {
    int width = 0, height = 0;
    int numClusters = 0;
    int S = 0;                      // grid step
    int iterationsRun = 0;
    std::vector<double> residual;   // E of each iteration (L1 distance between old and new centres)
    std::vector<int> labels;        // one label per pixel, row-major
    SlicTimings t;
};

struct ConnectivityStats {
    int components = 0;             // 4-connected components of equal label
    int labelsUsed = 0;             // distinct labels present
};                                  // components == labelsUsed <=> every superpixel is connected

// sRGB (interleaved, 8 bit) -> CIELab planes (D65 white point)
ImageLab rgbToLab(const uint8_t* rgb, int width, int height);

// Reference sequential SLIC (no OpenMP, no explicit SIMD)
SlicResult slicSequential(const ImageLab& img, const SlicParams& p);

ConnectivityStats connectivityStats(const SlicResult& r);

// Output helpers
void drawBoundaries(std::vector<uint8_t>& rgb, const SlicResult& r);
std::vector<uint8_t> meanColorImage(const uint8_t* rgb, const SlicResult& r);

// FNV-1a hash of the label map: quick correctness check between versions
uint64_t labelsChecksum(const SlicResult& r);