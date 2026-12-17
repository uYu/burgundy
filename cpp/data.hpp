#pragma once

#include <array>
#include <string>
#include <vector>

namespace burgundy {

enum class Color { Castle, Ship, Mine, Pasture, Building, Knowledge, Inn };

enum Expansion { NewTiles = 1, WhiteCastles = 2, Inns = 4, AllExpansions = 7 };
constexpr int originalBoards = 9, boardCount = 18;
std::string boardLabel(int map);

// Building and livestock IDs are stable across the engine and browser.
enum Building { Warehouse = 1, Carpenter, Church, Market, BoardingHouse, Bank, CityHall, Watchtower, WhiteCastle, Crane };
enum Animal { Sheep = 1, Pig, Cow, Chicken, Geese };
using BuildingCounts = std::array<int, Crane + 1>;

struct Tile {
    Color color = Color::Castle;
    int kind = 0;   // Building 1–10, livestock 1–5, knowledge 1–29.
    int count = 0;  // Number of animals pictured on a livestock tile.
};

struct Cell {
    int q, r, die;
    Color color;
};

const std::vector<Cell>& board(int map = 1);
// Zero-based starting cells in initial turn order for two-player games.
std::array<int, 2> expertCastleStarts(int map);
std::array<std::vector<Tile>, 7> supply(int expansions = 0);  // Inns are supplied separately.
std::vector<Color> depotColors(int players, int depot, int phase); // depot 0–5, phase 1–5.
int blackCount(int players);
int scoringBuilding(int knowledge);
std::string colorName(Color color);
std::string tileName(const Tile& tile);
std::string tileDescription(const Tile& tile);

}
