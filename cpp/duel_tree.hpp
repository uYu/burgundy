#pragma once
#if defined(BURGUNDY_REFIT_DUEL)
// Both sides use B's feature extractor. Only the frozen weights differ.
#include "refit-weights.hpp"
#include "ability_weights.hpp"
#elif defined(BURGUNDY_REGION_DUEL)
// The offline arena selects the model once per real decision. Search copies
// retain that choice for both sides throughout the simulated continuation.
#include "region-weights.hpp"
#ifdef BURGUNDY_ALIGNED_OPPONENT
#include "aligned-weights.hpp"
#else
#include "ability_weights.hpp"
#endif
#elif defined(BURGUNDY_ABILITY_MODEL)
#include "ability-weights.hpp"
#elif defined(BURGUNDY_F120_MODEL)
#include "duel_tree_weights.hpp"
#else
// Production uses the same region evaluator for all two-player layouts.
#include "region_weights.hpp"
#include "ability_weights.hpp"
#endif
#include "ability_features.hpp"
#include "game.hpp"
#include "region_features.hpp"
#include "value_model.hpp"
#ifdef BURGUNDY_NEURAL_DUEL
#include "neural-duel.hpp"
#endif

#include <array>
#include <iterator>

namespace burgundy {

// CatBoost was trained on round starts. Feature 0 is shared by both seats,
// all other inputs are signed score or public feature differences.
template<int inputSize>
inline std::array<float, inputSize> duelInputs(const State& s, double planning) {
    const auto left = valueFeatures(s, 0), right = valueFeatures(s, 1);
    std::array<float, inputSize> x;
    x[0] = (s.phase - 1) * 5 + s.round;
    x[1] = static_cast<float>(planning);
    x[2] = static_cast<float>(securedPoints(s, 0) - securedPoints(s, 1));
    constexpr int base = 3 + std::tuple_size<ValueFeatures>::value;
    static_assert(base == 120);
    if constexpr (inputSize != base) {
        // B skips identity columns [53, 79) and [86, 120). C keeps F120 intact.
        constexpr int prefix = inputSize == 143 ? 60 :
            inputSize - static_cast<int>(std::tuple_size<abilities::Features>::value);
        static_assert(prefix == 60 || prefix == base);
        for (int j = 3; j < prefix; ++j) {
            const int i = j - 3 + (prefix == 60 && j >= 53 ? 26 : 0);
            x[j] = left[i] - right[i];
        }
        const auto a = abilities::extract(s, 0), b = abilities::extract(s, 1);
        for (std::size_t i = 0; i < a.size(); ++i) x[prefix + i] = a[i] - b[i];
        if constexpr (inputSize == 143) {
            const auto l = regionFeatures(s, 0), r = regionFeatures(s, 1);
            static_assert(60 + std::tuple_size<abilities::Features>::value + l.size() == inputSize);
            for (std::size_t j = 0; j < l.size(); ++j) x[125 + j] = l[j] - r[j];
        }
    } else {
        static_assert(inputSize == base);
        for (std::size_t i = 0; i < left.size(); ++i) x[i + 3] = left[i] - right[i];
    }

    return x;
}

template<const auto& splits, const auto& paths, const auto& leaves, std::size_t N>
inline double predictDuelTree(const std::array<float, N>& x) {
    static_assert(std::size(paths) == std::size(leaves));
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

inline double duelTreeCorrection(const State& s, double planning) {
#if defined(BURGUNDY_NEURAL_DUEL)
    // In this arena the second evaluator is the production region CatBoost.
    using namespace duel_weights;
    const auto x = duelInputs<inputSize>(s, planning);
    if (s.abilityModel) return predictDuelTree<splits, paths, leaves>(x);
#ifdef BURGUNDY_TABM_PERCENT
    static_assert(BURGUNDY_TABM_PERCENT > 0 && BURGUNDY_TABM_PERCENT < 100);
    constexpr double fraction = BURGUNDY_TABM_PERCENT / 100.0;
    return fraction * neural::correction(x) +
           (1 - fraction) * predictDuelTree<splits, paths, leaves>(x);
#else
    return neural::correction(x);
#endif
#else
#if !defined(BURGUNDY_ABILITY_MODEL) && !defined(BURGUNDY_F120_MODEL)
    if (s.abilityModel) {
        using namespace ability_weights;
        return predictDuelTree<splits, paths, leaves>(duelInputs<inputSize>(s, planning));
    }
#endif
    using namespace duel_weights;
    return predictDuelTree<splits, paths, leaves>(duelInputs<inputSize>(s, planning));
#endif
}

} // namespace burgundy
