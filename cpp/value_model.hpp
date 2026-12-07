#pragma once

#include <array>

namespace burgundy {

struct State;

// Schema for the shared player network: 32 scalars, three six-color groups,
// 26 printed knowledge abilities, seven pending action types, and the
// individual building and knowledge types held in reserve.
using ValueFeatures = std::array<float, 32 + 3 * 6 + 26 + 7 + 8 + 26>;

ValueFeatures valueFeatures(const State& state, int seat);
double securedPoints(const State& state, int seat);
// Two-player estimate in victory points, including the score already earned.
double predictedFinalMargin(const State& state, int seat);

} // namespace burgundy
