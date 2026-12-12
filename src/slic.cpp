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

// Cluster centres C_k = [l a b x y], stored as SoA: five parallel arrays.
struct Centers {
    std::vector<float> L, a, b, x, y;
    size_t size() const { return L.size(); }
};

float labF(float t) {
    const float eps = 216.0f / 24389.0f;
    const float kappa = 24389.0f / 27.0f;
    return t > eps ? std::cbrt(t) : (kappa * t + 16.0f) / 116.0f;
}

// Paper, Eq. (2): G(x,y) = |I(x+1,y)-I(x-1,y)|^2 + |I(x,y+1)-I(x,y-1)|^2,
// where I is the Lab vector and |.| the L2 norm. Indices are clamped at the borders.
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

// Algorithm 1, steps 1-2: regular grid with step S, then each seed is moved
// to the lowest-gradient pixel of its 3x3 neighbourhood.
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

// 4-connected components of pixels that share the same label.
struct Components {
    std::vector<int> id;     // component of each pixel
    std::vector<int> label;  // label shared by the pixels of each component
    std::vector<int> size;   // number of pixels of each component
};

Components findComponents(const std::vector<int>& labels, int W, int H) {
    const size_t N = labels.size();
    Components c;
    c.id.assign(N, -1);
    std::vector<size_t> stack;
    for (size_t s = 0; s < N; ++s) {
        if (c.id[s] >= 0) continue;
        const int id = static_cast<int>(c.label.size());
        const int lab = labels[s];
        c.label.push_back(lab);
        c.size.push_back(0);
        c.id[s] = id;
        stack.push_back(s);
        while (!stack.empty()) {            // iterative flood fill
            const size_t i = stack.back();
            stack.pop_back();
            ++c.size[id];
            const int x = static_cast<int>(i % W);
            const int y = static_cast<int>(i / W);
            auto visit = [&](size_t j) {
                if (c.id[j] < 0 && labels[j] == lab) {
                    c.id[j] = id;
                    stack.push_back(j);
                }
            };
            if (x > 0)     visit(i - 1);
            if (x + 1 < W) visit(i + 1);
            if (y > 0)     visit(i - W);
            if (y + 1 < H) visit(i + W);
        }
    }
    return c;
}

// Algorithm 1, step 9. For every label the largest connected component is kept;
// each remaining (stray) component takes the label of the largest neighbouring cluster.
void enforceConnectivity(std::vector<int>& labels, int W, int H, int nk) {
    const Components c = findComponents(labels, W, H);
    const size_t nc = c.label.size();

    // adjacency between components (two neighbouring pixels with different component ids)
    std::vector<std::vector<int>> adj(nc);
    auto link = [&](int a, int b) {
        if (a == b) return;
        if (adj[a].empty() || adj[a].back() != b) adj[a].push_back(b);
        if (adj[b].empty() || adj[b].back() != a) adj[b].push_back(a);
    };
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const size_t i = static_cast<size_t>(y) * W + x;
            if (x + 1 < W) link(c.id[i], c.id[i + 1]);
            if (y + 1 < H) link(c.id[i], c.id[i + W]);
        }
    }

    // main component of each label = the largest one
    std::vector<int> mainComp(nk, -1);
    for (size_t k = 0; k < nc; ++k) {
        const int lab = c.label[k];
        if (lab < 0) continue;
        if (mainComp[lab] < 0 || c.size[k] > c.size[mainComp[lab]]) mainComp[lab] = static_cast<int>(k);
    }
    std::vector<int> finalLabel(nc, -1);
    for (int lab = 0; lab < nk; ++lab)
        if (mainComp[lab] >= 0) finalLabel[mainComp[lab]] = lab;

    std::vector<int> pending;
    for (size_t k = 0; k < nc; ++k)
        if (finalLabel[k] < 0) pending.push_back(static_cast<int>(k));

    // a stray component can only join a neighbour that already has its final label
    while (!pending.empty()) {
        std::vector<int> next;
        for (int k : pending) {
            int best = -1, bestSize = -1;
            for (int nb : adj[k]) {
                const int f = finalLabel[nb];
                if (f < 0) continue;
                const int sz = c.size[mainComp[f]];
                if (sz > bestSize || (sz == bestSize && f < best)) { best = f; bestSize = sz; }
            }
            if (best >= 0) finalLabel[k] = best; else next.push_back(k);
        }
        if (next.size() == pending.size()) break; // no progress (cannot happen on a connected image)
        pending.swap(next);
    }

    for (size_t i = 0; i < labels.size(); ++i) {
        const int f = finalLabel[c.id[i]];
        if (f >= 0) labels[i] = f;
    }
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

    // --- initialisation (steps 1-2) ---
    auto t0 = Clock::now();
    const int S = std::max(1, static_cast<int>(std::lround(std::sqrt(static_cast<double>(N) / p.K))));
    Centers c = initCenters(img, S);
    const size_t nk = c.size();
    res.S = S;
    res.numClusters = static_cast<int>(nk);
    res.t.init_s = seconds(t0, Clock::now());

    // Paper, Eq. (1): Ds = d_lab + (m/S) * d_xy
    const float wSpatial = p.m / static_cast<float>(S);

    std::vector<float> dist(N);  // distance of each pixel from its nearest centre (1xN memory, as in the paper)
    std::vector<double> sL(nk), sa(nk), sb(nk), sx(nk), sy(nk);
    std::vector<int> cnt(nk);

    for (int it = 0; it < p.iterations; ++it) {
        // --- steps 4-6: assignment, each centre looks at a window around itself ---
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
                    const float dLab = std::sqrt(dL * dL + da * da + db * db);
                    const float dXY  = std::sqrt(dx * dx + dy * dy);
                    const float D = dLab + wSpatial * dXY;
                    if (D < dist[i]) {
                        dist[i] = D;
                        res.labels[i] = static_cast<int>(k);
                    }
                }
            }
        }
        res.t.assign_s += seconds(t0, Clock::now());

        // --- step 7: new centre = mean labxy of its pixels, residual error E ---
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
        double E = 0.0; // L1 distance between previous and recomputed centres
        for (size_t k = 0; k < nk; ++k) {
            if (cnt[k] == 0) continue; // empty cluster: keep the old centre
            const double inv = 1.0 / cnt[k];
            const float nL = static_cast<float>(sL[k] * inv);
            const float na = static_cast<float>(sa[k] * inv);
            const float nb = static_cast<float>(sb[k] * inv);
            const float nx = static_cast<float>(sx[k] * inv);
            const float ny = static_cast<float>(sy[k] * inv);
            E += std::fabs(nL - c.L[k]) + std::fabs(na - c.a[k]) + std::fabs(nb - c.b[k]) +
                 std::fabs(nx - c.x[k]) + std::fabs(ny - c.y[k]);
            c.L[k] = nL; c.a[k] = na; c.b[k] = nb; c.x[k] = nx; c.y[k] = ny;
        }
        res.residual.push_back(E);
        ++res.iterationsRun;
        res.t.update_s += seconds(t0, Clock::now());

        if (p.residualThreshold > 0.0f && E <= p.residualThreshold) break; // "until E <= threshold"
    }

    // --- step 9: connectivity ---
    if (p.enforceConnectivity) {
        t0 = Clock::now();
        enforceConnectivity(res.labels, W, H, static_cast<int>(nk));
        res.t.connectivity_s = seconds(t0, Clock::now());
    }
    return res;
}

ConnectivityStats connectivityStats(const SlicResult& r) {
    const Components c = findComponents(r.labels, r.width, r.height);
    std::vector<char> used(r.numClusters, 0);
    ConnectivityStats s;
    s.components = static_cast<int>(c.label.size());
    for (int lab : c.label) {
        if (lab >= 0 && !used[lab]) { used[lab] = 1; ++s.labelsUsed; }
    }
    return s;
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