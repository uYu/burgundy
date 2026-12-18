#include "data.hpp"

#include <algorithm>
#include <stdexcept>

namespace burgundy {
namespace {

constexpr auto castle = Color::Castle;
constexpr auto ship = Color::Ship;
constexpr auto mine = Color::Mine;
constexpr auto pasture = Color::Pasture;
constexpr auto building = Color::Building;
constexpr auto knowledge = Color::Knowledge;

const std::array<const char*, 7> colors{"城堡", "河流", "矿山", "牧场", "城镇", "知识", "客栈"};
const std::array<const char*, Crane + 1> buildings{
    "", "仓库", "木工作坊", "教堂", "集市", "招待所", "银行", "市政厅", "瞭望塔", "白城堡", "起重机"
};
const std::array<const char*, Crane + 1> buildingEffects{
    "", "可立即售出仓储中任意一种货物，按整叠计分并获得银币。",
    "可从任一编号货仓免费拿取一块建筑，放入自己的地块预备区。",
    "可从任一编号货仓免费拿取一块城堡、矿山或知识，放入预备区。",
    "可从任一编号货仓免费拿取一块船只或牲畜，放入预备区。",
    "立即获得 4 名工人。", "立即获得 2 枚银币。",
    "可将预备区的一块地块放入合法的庄园格，忽略点数并结算其效果。",
    "立即获得 4 分。",
    "建于城镇。按本轮白骰点数额外行动一次，可用工人调点，白骰保持原点数。",
    "任选一种建筑效果执行。终局可另外算作一种符合计分知识的建筑，最多计一次。"
};
// The fourth livestock type has the goat artwork from the Special Edition.
const std::array<const char*, Geese + 1> animals{"", "绵羊", "猪", "牛", "山羊", "鹅"};

const std::array<const char*, 16> knowledgeEffects{
    "",
    "同一城镇可以建造多座同名建筑。",
    "每阶段结算时，每座矿山额外提供 1 名工人。",
    "每次出售一整叠货物可获得 2 枚银币。",
    "每次出售一整叠货物额外获得 1 名工人。",
    "船只可同时从两个相邻的编号货仓收货，仓储仍限三种货物。",
    "每回合一次，花 2 名工人从任意编号货仓购买一块米色建筑，放入预备区。不用骰子，不占黑市购买次数。",
    "牲畜得分时，每块参与此次计分的地块额外得 1 分。",
    "每名调骰工人可将点数向上或向下调整最多两点。",
    "放置建筑时，可免费将骰子点数调整一点。",
    "放置船只或牲畜时，可免费将骰子点数调整一点。",
    "放置城堡、矿山或知识时，可免费将骰子点数调整一点。",
    "从编号货仓取地块时，可免费将骰子点数调整一点。",
    "执行招募工人行动时，额外获得 1 枚银币。",
    "执行招募工人行动时，获得 4 名工人。",
    "终局时，每种曾经售出的货物得 3 分。"
};

}

std::string boardLabel(int map) {
    if (map < 1 || map > boardCount) throw std::invalid_argument("invalid estate");
    if (map <= originalBoards) return std::to_string(map);
    return map == boardCount ? "14" : std::string("10") + char('a' + map - 10);
}

const std::vector<Cell>& board(int map) {
    // The nine original estates share their dice and axial coordinates. Each string
    // literal below is one printed row, read left to right from the top of the map.
    // Board reference: https://www.yucata.de/en/Rules/CastlesOfBurgundy2#ch_13
    static const auto maps = [] {
        constexpr const char* terrain[] = {
            "PCCK" "PPCKB" "PPBKBB" "SSSCSSS" "BBMBBP" "BMKBB" "MKKB",
            "SBPC" "PSBPB" "PPPBKB" "BBBBBKC" "KKMKMS" "BBMKS" "CSSC",
            "PPPP" "SSCSS" "BMKKSB" "BBKCKBB" "BBKKBB" "CPMMC" "BPSB",
            "CPBS" "PPBSS" "BBBSCM" "PPPKKMS" "BCKBBB" "BMBKK" "SBKC",
            "PBBS" "PPBMM" "BCKSSS" "BBPKCBB" "KCPKSB" "BPBCS" "KKBM",
            "KKCS" "KBBSB" "PPMSBB" "KBBCSBB" "KBBMSB" "KMPPS" "CPPC",
            "KCCS" "KPPPS" "SMBBMP" "SKBBBPB" "BKBBPB" "BSMKB" "SCCK",
            "BBSB" "SCKCB" "BKMKKS" "BPKMPKB" "SPPPMB" "BCPCS" "BSBB",
            "BBCK" "BBPPS" "BBPPSS" "CKKMSCK" "SSKMBP" "KBBBP" "MCBB",
            // Placement constraints, Spielbox 10a–10h and championship 14.
            "BBBB" "KKCPP" "KKSSPP" "CBBBBBC" "SPPKKM" "SSCMM" "SBBB",
            "PPPP" "BBBPB" "SMMCBB" "SCSPSSM" "SKBBKC" "KKBKB" "KCBB",
            "BBKB" "MCKKB" "MBKKKC" "CPBPPPB" "BMCSPB" "BSBSP" "SSBS",
            "MBBS" "BCMCB" "BPPMPB" "KBPKPBS" "KBPKBS" "KCSCS" "KBBS",
            "MKKC" "CKBBP" "SPBBBP" "SPMBBBP" "SSMSSP" "KCBBC" "KKBB",
            "BBBB" "CKKKP" "KBKKPP" "BBMMCSS" "BMSSPP" "CBBBP" "SSBC",
            "KKCB" "SSBBB" "BSPPPC" "BBCMPPK" "SSSPMK" "BBCMK" "BKBB",
            "BBBB" "BBCSS" "PPPCSS" "MMMCBBB" "SSCKKB" "KKPPB" "KKPB",
            "BBBC" "CBBMM" "KKPMKK" "SSPBKPP" "BSBPPC" "BCSBB" "BSSK"
        };
        static_assert(std::size(terrain) == boardCount);
        constexpr char dice[] = "6543" "21654" "543123" "6126541" "254312" "61256" "3413";
        constexpr char championship[] = "2543" "61654" "543123" "6123541" "254612" "61256" "3413";
        auto color = [](char symbol) {
            switch (symbol) {
                case 'C': return Color::Castle;
                case 'S': return Color::Ship;
                case 'M': return Color::Mine;
                case 'P': return Color::Pasture;
                case 'B': return Color::Building;
                case 'K': return Color::Knowledge;
                default: throw std::logic_error("invalid printed terrain");
            }
        };
        std::array<std::vector<Cell>,boardCount> result;
        for (int id = 0; id < boardCount; ++id) {
            const auto faces = id + 1 == boardCount ? championship : dice;
            int i = 0;
            for (int r = -3; r <= 3; ++r) {
                for (int q = std::max(-3, -3 - r); q <= std::min(3, 3 - r); ++q, ++i)
                    result[id].push_back({q, r, faces[i] - '0', color(terrain[id][i])});
            }
        }
        return result;
    }();
    if (map < 1 || map > boardCount) throw std::invalid_argument("invalid estate");
    return maps[map - 1];
}

std::array<int, 2> expertCastleStarts(int map) {
    // No expert records on expansion layouts. Prefer central castles
    // with access to several different terrains, without consuming a roll.
    if (map > originalBoards) {
        const auto& cells = board(map);
        int best = -1, high = -1;
        for (int i = 0; i < 37; ++i) {
            const auto& c = cells[i];
            if (c.color != castle) continue;
            std::array<bool, 6> seen{};
            int score = 0;
            for (const auto& other : cells) {
                const int q = c.q - other.q, r = c.r - other.r;
                if (std::max({std::abs(q), std::abs(r), std::abs(q + r)}) != 1) continue;
                auto& visited = seen[static_cast<int>(other.color)];
                score += 2 + !visited + (other.color == mine);
                visited = true;
            }
            if (score > high) { high = score; best = i; }
        }
        return {best, best};
    }
    // Most frequent BGA expert picks, first / second, in the UI's 1-based numbering.
    // Original board 2 is BGA board 10. https://www.youtube.com/watch?v=y3i2xqCJHQ0
    static constexpr std::array<std::array<int, 2>, 9> starts{{
        {19, 19}, {22, 22}, {33, 33}, {24, 14}, {32, 32},
        {19,  3}, {35, 35}, {32,  6}, {35, 21}
    }};
    const auto& cells = starts.at(map - 1);
    return {cells[0] - 1, cells[1] - 1};
}

std::array<std::vector<Tile>, 7> supply(int expansions) {
    if (expansions & ~AllExpansions) throw std::invalid_argument("invalid expansions");
    std::array<std::vector<Tile>, 7> bags;
    auto add = [&](Tile tile, int regular, int black) {
        auto& coloredBag = bags[static_cast<int>(tile.color)];
        coloredBag.insert(coloredBag.end(), regular, tile);
        bags[6].insert(bags[6].end(), black, tile);
    };
    add({castle}, 14, 2);
    add({ship}, 20, 6);
    add({mine}, 10, 2);
    for (int kind = Warehouse; kind <= Watchtower; ++kind) add({building, kind}, 5, 2);
    for (int animal = Sheep; animal <= Chicken; ++animal) {
        add({pasture, animal, 2}, 2, 0);
        add({pasture, animal, 3}, 2, 1);
        add({pasture, animal, 4}, 1, 1);
    }
    constexpr std::array<int,6> blackKnowledge{7, 12, 14, 15, 24, 25};
    for (int number = 1; number <= 26; ++number) {
        bool black = std::find(blackKnowledge.begin(), blackKnowledge.end(), number) != blackKnowledge.end();
        add({knowledge, number}, black ? 0 : 1, black ? 1 : 0);
    }
    if (expansions & NewTiles) {
        add({knowledge, 27}, 1, 0);
        add({knowledge, 28}, 1, 0);
        add({building, Crane}, 0, 1);
        add({pasture, Geese, 2}, 0, 1);
    }
    if (expansions & WhiteCastles) {
        add({building, WhiteCastle}, 6, 2);
        add({knowledge, 29}, 1, 0);
    }
    return bags;
}

std::vector<Color> depotColors(int players, int depot, int phase) {
    if (players < 2 || players > 4 || depot < 0 || depot > 5 || phase < 1 || phase > 5)
        throw std::invalid_argument("invalid depot setup");
    // First two spaces are always used. The next two are marked 3 and 4 on the board.
    static constexpr Color slots[6][4] = {
        {building, ship, knowledge, pasture},
        {knowledge, castle, building, building},
        {pasture, building, ship, knowledge},
        {ship, building, pasture, mine},
        {mine, knowledge, building, building},
        {building, pasture, castle, ship}
    };
    std::vector<Color> result(slots[depot], slots[depot] + players);
    if (players == 3 && depot == 5 && phase % 2 == 0) result.back() = mine;
    return result;
}

int blackCount(int players) { return 2 * players; }

int scoringBuilding(int number) {
    if (number == 29) return WhiteCastle;
    constexpr int kinds[]{Warehouse, Watchtower, Carpenter, Church, Market, BoardingHouse, Bank, CityHall};
    return number >= 16 && number <= 23 ? kinds[number - 16] : 0;
}

std::string colorName(Color color) { return colors.at(static_cast<int>(color)); }

std::string tileName(const Tile& tile) {
    switch (tile.color) {
    case Color::Building: return buildings.at(tile.kind);
    case Color::Pasture: return std::string(animals.at(tile.kind)) + " ×" + std::to_string(tile.count);
    case Color::Knowledge: return "知识 " + std::to_string(tile.kind);
    case Color::Ship: return "船只";
    default: return colorName(tile.color);
    }
}

std::string tileDescription(const Tile& tile) {
    switch (tile.color) {
    case Color::Inn: return "可建于任意颜色的合法空格，每个连通区域限一间。无地形效果，区域完成时按多一格计分，最多八格。";
    case Color::Castle: return "获得一次额外行动，可任选骰子点数。";
    case Color::Ship: return "从一个编号货仓收取可容纳的货物，并在顺位轨道前进一格。";
    case Color::Mine: return "在每个阶段结束时获得 1 枚银币，包含最后一个阶段。";
    case Color::Building: return buildingEffects.at(tile.kind);
    case Color::Pasture:
        if (tile.kind == Geese) return "得 2 分，并重计同牧场得分最高的一种牲畜。之后每次向此牧场放牲畜，鹅都再次计分。";
        return "放置时，为本块上的每只牲畜得 1 分，并再次计算同一片牧场内所有同种牲畜。";
    case Color::Knowledge:
        if (tile.kind >= 1 && tile.kind <= 15) return knowledgeEffects[tile.kind];
        if (int kind = scoringBuilding(tile.kind)) return std::string("终局时，庄园内每座") + buildings[kind] + "得 4 分。";
        if (tile.kind == 24) return "终局时，庄园中每种不同的牲畜得 4 分。";
        if (tile.kind == 25) return "终局时，每枚已售出的货物得 1 分。";
        if (tile.kind == 26) return "终局时，每枚颜色奖励牌得 2 分。";
        if (tile.kind == 27) return "顺位轨上与其他领主同格时，你始终排在最前。本轮已确定的行动顺序不变。";
        if (tile.kind == 28) return "自己的回合内，可反复花 1 银币换取 2 名工人。不用骰子，不占黑市购买次数。";
    }
    throw std::invalid_argument("invalid tile");
}

}
