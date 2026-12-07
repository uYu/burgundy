#include "value_model.hpp"
#include "game.hpp"
#include "search.hpp"
#include "value_weights.hpp"

#include <algorithm>
#include <stdexcept>

namespace burgundy {
namespace {

double predictedScore(const State& s, int seat) {
    const auto x = valueFeatures(s, seat);
    static_assert(value_weights::inputSize == std::tuple_size<ValueFeatures>::value);
    float residual = value_weights::outputBias;
    for (int h = 0; h < value_weights::hiddenSize; ++h) {
        float sum = value_weights::hiddenBias[h];
        for (int i = 0; i < value_weights::inputSize; ++i)
            sum += x[i] * value_weights::hiddenWeights[h * value_weights::inputSize + i];
        residual += std::max(0.f, sum) * value_weights::outputWeights[h];
    }
    return heuristicPlayerValue(s, seat) + residual;
}

} // namespace

double predictedFinalMargin(const State& s, int seat) {
    if (s.players.size() != 2 || seat < 0 || seat >= 2)
        throw std::invalid_argument("a two-player value estimate requires seat 0 or 1");
    if (s.finished) return s.players.at(seat).score - s.players.at(1 - seat).score;
    return predictedScore(s, seat) - predictedScore(s, 1 - seat);
}

} // namespace burgundy
