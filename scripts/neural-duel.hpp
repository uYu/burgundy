#pragma once
#include "tabm-weights.hpp"
#include <algorithm>
#include <array>

namespace burgundy::neural {
using Hidden = std::array<float, 64>;

// Store the shared matrices in input-major order for contiguous SIMD updates.
inline void add(Hidden& h, float x, const float (&row)[64]) {
    if (x != 0)
        for (int j = 0; j < 64; ++j) h[j] += x * row[j];
}

inline double correction(std::array<float, 143> x) {
    x[0] -= 13;
    for (int i = 0; i < 143; ++i) x[i] = std::clamp(x[i] / scale[i], -6.f, 6.f);
    double diff = 0;
    for (int k = 0; k < 4; ++k) {
        // Only the round and bias are invariant. Reuse the signed projection.
        Hidden signedPart{}, a{}, b{};
        for (int i = 1; i < 143; ++i) add(signedPart, x[i] * r0[k][i], w0[i]);
        const float round = x[0] * r0[k][0];
        for (int j = 0; j < 64; ++j) {
            const float shared = round * w0[0][j];
            const float l = (shared + signedPart[j]) * s0[k][j] + b0[k][j];
            const float r = (shared - signedPart[j]) * s0[k][j] + b0[k][j];
            add(a, std::max(0.f, l) * r1[k][j], w1[j]);
            add(b, std::max(0.f, r) * r1[k][j], w1[j]);
        }
        for (int j = 0; j < 64; ++j) {
            const float l = std::max(0.f, a[j] * s1[k][j] + b1[k][j]);
            const float r = std::max(0.f, b[j] * s1[k][j] + b1[k][j]);
            diff += (l - r) * head[k][j];
        }
    }
    // Output biases cancel. Undo target scaling, seat subtraction and member mean.
    return diff * (16.0 / (2 * 4));
}
} // namespace burgundy::neural
