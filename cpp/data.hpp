#pragma once

#include <array>
#include <string>
#include <vector>

namespace burgundy {

enum class Color { Castle, Ship, Mine, Pasture, Building, Knowledge };

// Building and livestock IDs are stable across the engine and browser.
enum Building { Warehouse = 1, Carpenter, Church, Market, BoardingHouse, Bank, CityHall, Watchtower };
enum Animal { Sheep = 1, Pig, Cow, Chicken };

struct Tile {
    Color color = Color::Castle;
    int kind = 0;   // Building 1–8, livestock 1–4, knowledge 1–26.
    int count = 0;  // Number of animals pictured on a livestock tile.
};

struct Cell {
    int q, r, die;
    Color color;
};

const std::vector<Cell>& board(int map = 1);
// Zero-based starting cells in initial turn order for two-player games.
std::array<int, 2> expertCastleStarts(int map);
std::array<std::vector<Tile>, 7> supply();  // Includes the starting castles.
std::vector<Color> depotColors(int players, int depot, int phase); // depot 0–5, phase 1–5.
int blackCount(int players);
int scoringBuilding(int knowledge);
std::string colorName(Color color);
std::string tileName(const Tile& tile);
std::string tileDescription(const Tile& tile);

}
