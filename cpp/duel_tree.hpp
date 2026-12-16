#pragma once
#include "duel_tree_weights.hpp"
#include "game.hpp"
#include "value_model.hpp"

#include <array>
#include <iterator>

namespace burgundy {

// CatBoost was trained on round starts. Feature 0 is shared by both seats,
// all other inputs are signed score or public feature differences.
inline double duelTreeCorrection(const State& s, double planning) {
    using namespace duel_weights;
    static_assert(inputSize == 3 + std::tuple_size<ValueFeatures>::value);
    static_assert(std::size(paths) == std::size(leaves));
    const auto left = valueFeatures(s, 0), right = valueFeatures(s, 1);
    std::array<float, inputSize> x;
    x[0] = (s.phase - 1) * 5 + s.round;
    x[1] = static_cast<float>(planning);
    x[2] = static_cast<float>(securedPoints(s, 0) - securedPoints(s, 1));
    for (std::size_t i = 0; i < left.size(); ++i) x[i + 3] = left[i] - right[i];

    // Compare each distinct split once. The low nibble selects the original
    // leaf, the high nibble its seat-reversed counterpart in the same tree.
    std::array<unsigned char, std::size(splits)> bits;
    for (std::size_t i = 0; i < bits.size(); ++i) {
        const auto [feature, border] = splits[i];
        const float value = x[feature];
        const float reversed = feature == 0 ? value : -value;
        bits[i] = (value > border) | ((reversed > border) << 4);
    }
    double forward = 0, reverse = 0;
    for (std::size_t i = 0; i < std::size(paths); ++i) {
        const auto& p = paths[i];
        const int code = bits[p[0]] | (bits[p[1]] << 1) | (bits[p[2]] << 2) | (bits[p[3]] << 3);
        forward += leaves[i][code & 15];
        reverse += leaves[i][code >> 4];
    }
    return (forward - reverse) * 0.5;
}

} // namespace burgundy
