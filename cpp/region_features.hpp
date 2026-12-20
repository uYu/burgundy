#pragma once
#include "game.hpp"
#include <algorithm>

namespace burgundy {
// Layout model columns 125..142, evaluated on the same projected reserves as B.
// Public supply is a count of opportunities, not a promise of affordability.
inline std::array<int,18> regionFeatures(const State& s, int seat) {
    std::array<int,18> f{};
    const auto& p = s.players[seat];
    const auto& b = boardIndex(p.map);
    CellMask occupied = 0, open = 0;
    for (int i = 0; i < 37; ++i) if (p.estate[i]) {
        occupied |= cellBit(i);
        open |= b.adjacent[i];
    }
    open &= ~occupied;
    int stock[6]{}, supply[6]{};
    for (const auto& t : p.storage)
        if (t.color != Color::Inn) ++stock[int(t.color)];
    for (const auto& depot : s.depots)
        for (const auto& t : depot)
            if (t.color != Color::Inn) ++supply[int(t.color)];
    for (const auto& g : b.groups) {
        const auto region = b.region[g.head];
        const int left = __builtin_popcountll(region & ~occupied);
        if (!left) continue;
        const int n = b.size[g.head], c = int(g.color);
        const int points = n * (n + 1) / 2 + 12 - 2 * s.phase;
        const bool reachable = region & open;
        f[0] += n - left;
        f[1] += left < n;
        f[2] += left == 1 && reachable;
        f[3] += points * (left == 2 && reachable);
        f[4] += points * (left == 1 && reachable && stock[c] > 0);
        f[5] += points * (left == 1 && reachable && stock[c] + supply[c] > 0);
        f[6] += points * (left == 2 && reachable && stock[c] + supply[c] >= 2);
        f[7] += n == 1;
        f[8] += n == 1 && reachable;
        f[9] += points * (left == 1 && !reachable);
        f[10] += points * (left >= 3 && left < n);
        f[11] += points * (n > 1 && !reachable);
        if (g.color == Color::Pasture && reachable) {
            int herd[Geese + 1]{};
            for (auto mask = region & occupied; mask; mask &= mask - 1) {
                const auto& t = *p.estate[firstCell(mask)];
                herd[t.kind] += t.count;
            }
            for (int k = 1; k < Geese; ++k)
                f[12] = std::max(f[12], herd[k] + herd[Geese]);
        }
    }
    for (int c = 0; c < 6; ++c) {
        const int left = __builtin_popcountll(b.colors[c] & ~occupied);
        if (!left) continue;
        f[13] += left == 1 && stock[c] + supply[c] > 0;
        f[14] += left <= 2 && left <= stock[c] + supply[c] && !s.bonusClaims[c];
        f[15] += left == 2;
    }
    f[16] = __builtin_popcountll(open);
    f[17] = int(b.groups.size());
    return f;
}
}
