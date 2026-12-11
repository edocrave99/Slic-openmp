#include "slic.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>

namespace {

using Clock = std::chrono::steady_clock;

double seconds(Clock::time_point t0, Clock::time_point t1) {
    return std::chrono::duration<double>(t1 - t0).count();
}

// Cluster centres, SoA as well: five parallel arrays.
struct Centers {
    std::vector<float> L, a, b, x, y;
    size_t size() const { return L.size(); }
};

float labF(float t) {
    const float eps = 216.0f / 24389.0f;
    const float kappa = 24389.0f / 27.0f;
    return t > eps ? std::cbrt(t) : (kappa * t + 16.0f) / 116.0f;
}

// Sum over the three channels of the squared central differences.
float gradient(const ImageLab& img, int x, int y) {
    const int W = img.width, H = img.height;
    auto at = [&](const std::vector<float>& p, int xx, int yy) {
        xx = std::clamp(xx, 0, W - 1);
        yy = std::clamp(yy, 0, H - 1);
        return p[static_cast<size_t>(yy) * W + xx];
    };
    float g = 0.0f;
    for (const std::vector<float>* p : {&img.L, &img.a, &img.b}) {
        const float dx = at(*p, x + 1, y) - at(*p, x - 1, y);
        const float dy = at(*p, x, y + 1) - at(*p, x, y - 1);
        g += dx * dx + dy * dy;
    }
    return g;
}

// Regular grid with step S, each seed moved to the lowest-gradient pixel of its 3x3 neighbourhood.
Centers initCenters(const ImageLab& img, int S) {
    const int W = img.width, H = img.height;
    Centers c;
    for (int cy = S / 2; cy < H; cy += S) {
        for (int cx = S / 2; cx < W; cx += S) {
            int bx = cx, by = cy;
            float bestG = std::numeric_limits<float>::max();
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int x = std::clamp(cx + dx, 0, W - 1);
                    const int y = std::clamp(cy + dy, 0, H - 1);
                    const float g = gradient(img, x, y);
                    if (g < bestG) { bestG = g; bx = x; by = y; }
                }
            }
            const size_t i = static_cast<size_t>(by) * W + bx;
            c.L.push_back(img.L[i]);
            c.a.push_back(img.a[i]);
            c.b.push_back(img.b[i]);
            c.x.push_back(static_cast<float>(bx));
            c.y.push_back(static_cast<float>(by));
        }
    }
    return c;
}

} // namespace

ImageLab rgbToLab(const uint8_t* rgb, int width, int height) {
    // Lookup table: 8-bit sRGB -> linear RGB
    std::array<float, 256> lin{};
    for (int v = 0; v < 256; ++v) {
        const float c = static_cast<float>(v) / 255.0f;
        lin[v] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    const float Xn = 0.95047f, Yn = 1.0f, Zn = 1.08883f; // D65

    ImageLab img;
    img.width = width;
    img.height = height;
    const size_t n = static_cast<size_t>(width) * height;
    img.L.resize(n);
    img.a.resize(n);
    img.b.resize(n);

    for (size_t i = 0; i < n; ++i) {
        const float r = lin[rgb[3 * i + 0]];
        const float g = lin[rgb[3 * i + 1]];
        const float b = lin[rgb[3 * i + 2]];
        const float X = 0.4124564f * r + 0.3575761f * g + 0.1804375f * b;
        const float Y = 0.2126729f * r + 0.7151522f * g + 0.0721750f * b;
        const float Z = 0.0193339f * r + 0.1191920f * g + 0.9503041f * b;
        const float fx = labF(X / Xn), fy = labF(Y / Yn), fz = labF(Z / Zn);
        img.L[i] = 116.0f * fy - 16.0f;
        img.a[i] = 500.0f * (fx - fy);
        img.b[i] = 200.0f * (fy - fz);
    }
    return img;
}

SlicResult slicSequential(const ImageLab& img, const SlicParams& p) {
    const int W = img.width, H = img.height;
    const size_t N = static_cast<size_t>(W) * H;

    SlicResult res;
    res.width = W;
    res.height = H;
    res.labels.assign(N, -1);

    // --- initialisation ---
    auto t0 = Clock::now();
    const int S = std::max(1, static_cast<int>(std::lround(std::sqrt(static_cast<double>(N) / p.K))));
    Centers c = initCenters(img, S);
    const size_t nk = c.size();
    res.numClusters = static_cast<int>(nk);
    res.t.init_s = seconds(t0, Clock::now());

    // Squared distance: D = dc^2 + (m/S)^2 * ds^2 (same ordering as the sqrt form of the paper)
    const float wSpatial = (p.m * p.m) / (static_cast<float>(S) * static_cast<float>(S));

    std::vector<float> dist(N);
    std::vector<double> sL(nk), sa(nk), sb(nk), sx(nk), sy(nk);
    std::vector<int> cnt(nk);

    for (int it = 0; it < p.iterations; ++it) {
        // --- assignment: each centre looks at a window around itself ---
        t0 = Clock::now();
        std::fill(dist.begin(), dist.end(), std::numeric_limits<float>::max());
        for (size_t k = 0; k < nk; ++k) {
            const int cx = static_cast<int>(std::lround(c.x[k]));
            const int cy = static_cast<int>(std::lround(c.y[k]));
            const int x0 = std::max(0, cx - S), x1 = std::min(W - 1, cx + S);
            const int y0 = std::max(0, cy - S), y1 = std::min(H - 1, cy + S);
            for (int y = y0; y <= y1; ++y) {
                const size_t row = static_cast<size_t>(y) * W;
                const float dy = static_cast<float>(y) - c.y[k];
                for (int x = x0; x <= x1; ++x) {
                    const size_t i = row + x;
                    const float dL = img.L[i] - c.L[k];
                    const float da = img.a[i] - c.a[k];
                    const float db = img.b[i] - c.b[k];
                    const float dx = static_cast<float>(x) - c.x[k];
                    const float D = dL * dL + da * da + db * db + wSpatial * (dx * dx + dy * dy);
                    if (D < dist[i]) {
                        dist[i] = D;
                        res.labels[i] = static_cast<int>(k);
                    }
                }
            }
        }
        res.t.assign_s += seconds(t0, Clock::now());

        // --- update: new centre = mean of its pixels ---
        t0 = Clock::now();
        std::fill(sL.begin(), sL.end(), 0.0);
        std::fill(sa.begin(), sa.end(), 0.0);
        std::fill(sb.begin(), sb.end(), 0.0);
        std::fill(sx.begin(), sx.end(), 0.0);
        std::fill(sy.begin(), sy.end(), 0.0);
        std::fill(cnt.begin(), cnt.end(), 0);
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                const size_t i = static_cast<size_t>(y) * W + x;
                const int k = res.labels[i];
                if (k < 0) continue;
                sL[k] += img.L[i];
                sa[k] += img.a[i];
                sb[k] += img.b[i];
                sx[k] += x;
                sy[k] += y;
                ++cnt[k];
            }
        }
        for (size_t k = 0; k < nk; ++k) {
            if (cnt[k] == 0) continue; // empty cluster: keep the old centre
            const double inv = 1.0 / cnt[k];
            c.L[k] = static_cast<float>(sL[k] * inv);
            c.a[k] = static_cast<float>(sa[k] * inv);
            c.b[k] = static_cast<float>(sb[k] * inv);
            c.x[k] = static_cast<float>(sx[k] * inv);
            c.y[k] = static_cast<float>(sy[k] * inv);
        }
        res.t.update_s += seconds(t0, Clock::now());
    }
    return res;
}

void drawBoundaries(std::vector<uint8_t>& rgb, const SlicResult& r) {
    const int W = r.width, H = r.height;
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const size_t i = static_cast<size_t>(y) * W + x;
            const bool edge = (x + 1 < W && r.labels[i] != r.labels[i + 1]) ||
                              (y + 1 < H && r.labels[i] != r.labels[i + W]);
            if (edge) {
                rgb[3 * i + 0] = 255;
                rgb[3 * i + 1] = 0;
                rgb[3 * i + 2] = 0;
            }
        }
    }
}

std::vector<uint8_t> meanColorImage(const uint8_t* rgb, const SlicResult& r) {
    const size_t N = static_cast<size_t>(r.width) * r.height;
    const size_t nk = static_cast<size_t>(r.numClusters);
    std::vector<double> sum(3 * nk, 0.0);
    std::vector<long> cnt(nk, 0);
    for (size_t i = 0; i < N; ++i) {
        const int k = r.labels[i];
        if (k < 0) continue;
        for (int ch = 0; ch < 3; ++ch) sum[3 * k + ch] += rgb[3 * i + ch];
        ++cnt[k];
    }
    std::vector<uint8_t> out(3 * N);
    for (size_t i = 0; i < N; ++i) {
        const int k = r.labels[i];
        for (int ch = 0; ch < 3; ++ch)
            out[3 * i + ch] = (k < 0 || cnt[k] == 0)
                                  ? rgb[3 * i + ch]
                                  : static_cast<uint8_t>(sum[3 * k + ch] / cnt[k] + 0.5);
    }
    return out;
}

uint64_t labelsChecksum(const SlicResult& r) {
    uint64_t h = 1469598103934665603ULL; // FNV-1a offset basis
    for (int v : r.labels) {
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(v));
        h *= 1099511628211ULL;
    }
    return h;
}
