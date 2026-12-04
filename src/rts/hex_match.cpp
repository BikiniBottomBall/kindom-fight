#include "rts/hex_match.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <queue>
#include <string>
#include <utility>

namespace kingdom_fight::rts::hex {
namespace {

constexpr int kMapCells = kHexCols * kHexRows;
constexpr std::size_t kLogCap = 64;

[[nodiscard]] int cell_index(Axial cell) {
    const auto offset = axial_to_offset(cell);
    return offset[1] * kHexCols + offset[0];
}

[[nodiscard]] bool offset_less(Axial a, Axial b) {
    const auto oa = axial_to_offset(a);
    const auto ob = axial_to_offset(b);
    if (oa[1] != ob[1]) return oa[1] < ob[1];
    return oa[0] < ob[0];
}

[[nodiscard]] std::uint32_t next_random(std::uint32_t& state) {
    // xorshift32：跨平台一致，seed 0 预先换成非零常数。
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

[[nodiscard]] int roll_d20(std::uint32_t& state) {
    return static_cast<int>(next_random(state) % 20u) + 1;
}

// 默认地图：四个核心与九个资源点的坐标由文件契约固定。
// 33×25 odd-r：核心在四角；四个小点在角内，五个大点组成中央十字。
constexpr std::array<std::array<int, 2>, kHexPlayers> kCoreOffsets{{
    {3, 3}, {29, 3}, {3, 21}, {29, 21},
}};

// 前四个是靠近各家基地的角位据点（小点）；后五个是中央/边中大点。
constexpr std::array<std::array<int, 2>, 9> kSiteOffsets{{
    {9, 5}, {23, 5}, {9, 19}, {23, 19}, {16, 9}, {16, 15}, {6, 12}, {26, 12}, {16, 12},
}};

// 每个家园的初始兵营：核心外两格、平地、不与资源点重叠。
constexpr std::array<std::array<int, 2>, kHexPlayers> kBarracksOffsets{{
    {5, 3}, {27, 3}, {5, 21}, {27, 21},
}};

// 四个事件格：靠近四家、到各自核心距离相同（5）、地形保持平地。
constexpr std::array<std::array<int, 2>, 4> kEventOffsets{{
    {8, 4}, {25, 4}, {8, 22}, {25, 22},
}};

// 固定地形底图：0 平地 / 1 岩石 / 2 林地 / 3 高地 / 4 河流 / 5 湖泊 / 6 桥 / 7 浅滩。
constexpr const char* kDefaultTerrainRows[kHexRows] = {
    ".................................",
    ".................................",
    ".................................",
    ".................................",
    ".................................",
    ".....FF...................FF.....",
    ".....FF...................FF.....",
    "~~~~~~~~b~~~~~=~~~=~~~~~b~~~~~~~~",
    ".................................",
    "....R....HHL.........LHH....R....",
    "....R....H...H.....H...H....R....",
    ".............H.....H.............",
    "............RR.....RR............",
    ".............H.....H.............",
    "....R....H...H.....H...H....R....",
    "....R....HHL.........LHH....R....",
    ".................................",
    "~~~~~~~~b~~~~~=~~~=~~~~~b~~~~~~~~",
    ".....FF...................FF.....",
    ".....FF...................FF.....",
    ".................................",
    ".................................",
    ".................................",
    ".................................",
    ".................................",
};

[[nodiscard]] std::uint8_t terrain_from_char(char value) {
    switch (value) {
        case 'R': return kHexTerrainRock;
        case 'F': return kHexTerrainForest;
        case 'H': return kHexTerrainHighland;
        case '~': return kHexTerrainRiver;
        case 'L': return kHexTerrainLake;
        case 'b': return kHexTerrainBridge;
        case '=': return kHexTerrainFord;
        default: return kHexTerrainPlain;
    }
}

// 大点的弓兵守军放在中心旁边。规则：取离地图中心最近的可通行邻居，
// 平手按行优先，保证左右/上下大点镜像后站位同样偏向地图中央。
[[nodiscard]] Axial guard_archer_position(const HexMap& map, Axial center) {
    const Axial map_center = offset_to_axial(kHexCols / 2, kHexRows / 2);
    Axial best = center;
    int best_distance = INT_MAX;
    bool found = false;
    for (const Axial neighbor : hex_neighbors(center)) {
        if (!map.passable(neighbor)) continue;
        const int distance = hex_distance(neighbor, map_center);
        if (!found || distance < best_distance ||
            (distance == best_distance && offset_less(neighbor, best))) {
            best = neighbor;
            best_distance = distance;
            found = true;
        }
    }
    return found ? best : center;
}

// cube 坐标（q, r, s=-q-r）按“到最近整点”取整；并列时固定先修 q、再 r、再 s。
[[nodiscard]] Axial cube_round(double q, double r) {
    const double s = -q - r;
    double rq = std::round(q);
    double rr = std::round(r);
    double rs = std::round(s);
    const double dq = std::abs(rq - q);
    const double dr = std::abs(rr - r);
    const double ds = std::abs(rs - s);
    if (dq > dr && dq > ds) {
        rq = -rr - rs;
    } else if (dr > ds) {
        rr = -rq - rs;
    } else {
        rs = -rq - rr;
    }
    (void)rs;
    return Axial{static_cast<int>(rq), static_cast<int>(rr)};
}

// 卡牌总表：服务端是名称 / 描述 / 费用的唯一权威。
constexpr std::array<HexCardInfo, 15> kCardTable{{
    {40, "长矛兵",
     "近战兵团：攻击 4 / 生命 15 / 3 AP。部署后下个自己回合激活。",
     HexCardKind::Unit, 1, 4, 15, 3, 1, 1, kHexFamilySpear, true},
    {41, "弓箭手",
     "远程兵团：攻击 3 / 生命 12 / 2 AP / 射程 2。部署后下个自己回合激活。",
     HexCardKind::Unit, 2, 3, 12, 2, 2, 1, kHexFamilyArcher, true},
    {42, "行军", "事件奖励：使一支友军 +1 AP。免费打出。", HexCardKind::Event, 0, 0, 0, 0, 0,
     1, kHexFamilyEvent, true},
    {43, "补给", "事件奖励：立即获得 2 资源。免费打出。", HexCardKind::Event, 0, 0, 0, 0, 0, 1,
     kHexFamilyEvent, false},
    {44, "战地维修", "事件奖励：使一支友军 +3 生命并 +1 AP。免费打出。", HexCardKind::Event, 0,
     0, 0, 0, 0, 1, kHexFamilyEvent, true},
    {45, "区域爆裂",
     "对目标格及相邻格内所有兵团造成 3 点伤害（敌我不分）。费用 2。",
     HexCardKind::Spell, 2, 0, 0, 0, 0, 1, kHexFamilyMagic, true},
    {46, "封锁", "封锁一个空格，直到施放者下个回合开始；单位不能进入。费用 2。",
     HexCardKind::Spell, 2, 0, 0, 0, 0, 1, kHexFamilyMagic, true},
    {47, "恶劣天气", "所有远程射程 -1（最低 1），直到施放者下个回合开始。费用 2。",
     HexCardKind::Spell, 2, 0, 0, 0, 0, 1, kHexFamilyMagic, false},
    {48, "地理陷阱", "布置在己方控制区：敌方踏入本格时造成 2 点伤害。费用 1。",
     HexCardKind::Trap, 1, 0, 0, 0, 0, 1, kHexFamilyTrap, true},
    {49, "行为陷阱",
     "布置在己方控制区：敌方在本辖区攻击后造成 2 点伤害。费用 1。",
     HexCardKind::Trap, 1, 0, 0, 0, 0, 1, kHexFamilyTrap, true},
    {50, "守卫英雄", "英雄：攻击 5 / 生命 19；部署时治疗相邻友军 2 点。费用 4。",
     HexCardKind::Hero, 4, 5, 19, 3, 1, 1, kHexFamilyHero, true},
    {51, "远程英雄", "英雄：攻击 4 / 生命 16 / 射程 3。费用 4。", HexCardKind::Hero, 4, 4,
     16, 2, 3, 1, kHexFamilyHero, true},
    {52, "机动英雄", "英雄：攻击 4 / 生命 18 / 4 AP；部署当回合获得 2 AP。费用 4。",
     HexCardKind::Hero, 4, 4, 18, 4, 1, 1, kHexFamilyHero, true},
    {53, "补给英雄", "英雄：攻击 4 / 生命 18；部署时获得 2 资源。费用 4。",
     HexCardKind::Hero, 4, 4, 18, 3, 1, 1, kHexFamilyHero, true},
    {54, "判定陷阱", "布置在己方控制区：敌方踏入本格时进行 d20 判定，11-20 扣 1 AP。费用 1。",
     HexCardKind::Trap, 1, 0, 0, 0, 0, 1, kHexFamilyTrap, true},
}};

[[nodiscard]] int production_turns_for(int card) {
    if (card == kHexCardSpear) return kHexSpearProductionTurns;
    if (card == kHexCardArcher) return kHexArcherProductionTurns;
    if (card >= kHexCardHeroGuard && card <= kHexCardHeroSupply) {
        return kHexHeroProductionTurns;
    }
    if (card >= kHexCardTrapGeo && card <= kHexCardTrapJudgment) {
        return kHexTrapProductionTurns;
    }
    return kHexSpellProductionTurns;
}

[[nodiscard]] bool is_hero_card(int card) {
    return card >= kHexCardHeroGuard && card <= kHexCardHeroSupply;
}

[[nodiscard]] bool is_trap_card(int card) {
    return card == kHexCardTrapGeo || card == kHexCardTrapBehavior ||
           card == kHexCardTrapJudgment;
}

[[nodiscard]] bool is_production_card(int card) {
    return card == kHexCardSpear || card == kHexCardArcher ||
           (card >= kHexCardBlast && card <= kHexCardWeather) || is_trap_card(card) ||
           is_hero_card(card);
}

}  // namespace

// ---- 几何 ------------------------------------------------------------------

Axial offset_to_axial(int col, int row) {
    return Axial{col - (row - (row & 1)) / 2, row};
}

std::array<int, 2> axial_to_offset(Axial cell) {
    return {cell.q + (cell.r - (cell.r & 1)) / 2, cell.r};
}

int hex_distance(Axial a, Axial b) {
    const int dq = a.q - b.q;
    const int dr = a.r - b.r;
    const int ds = -dq - dr;
    return std::max({std::abs(dq), std::abs(dr), std::abs(ds)});
}

bool hex_in_map(Axial cell) {
    const auto offset = axial_to_offset(cell);
    return offset[0] >= 0 && offset[0] < kHexCols && offset[1] >= 0 && offset[1] < kHexRows;
}

std::vector<Axial> hex_neighbors(Axial cell) {
    std::vector<Axial> out;
    out.reserve(6);
    for (const Axial direction : kHexDirections) {
        const Axial neighbor{cell.q + direction.q, cell.r + direction.r};
        if (hex_in_map(neighbor)) out.push_back(neighbor);
    }
    return out;
}

std::vector<Axial> hex_range(Axial center, int radius) {
    std::vector<Axial> out;
    for (int dq = -radius; dq <= radius; ++dq) {
        const int lower = std::max(-radius, -dq - radius);
        const int upper = std::min(radius, -dq + radius);
        for (int dr = lower; dr <= upper; ++dr) {
            const Axial cell{center.q + dq, center.r + dr};
            if (hex_in_map(cell)) out.push_back(cell);
        }
    }
    std::sort(out.begin(), out.end(), offset_less);
    return out;
}

bool HexMap::in_bounds(Axial cell) const {
    const auto offset = axial_to_offset(cell);
    return offset[0] >= 0 && offset[0] < cols && offset[1] >= 0 && offset[1] < rows;
}

bool HexMap::passable(Axial cell) const {
    if (!in_bounds(cell)) return false;
    const auto offset = axial_to_offset(cell);
    const std::size_t index = static_cast<std::size_t>(offset[1] * cols + offset[0]);
    return index < terrain.size() && hex_terrain_cost(terrain[index]) > 0;
}

std::uint8_t HexMap::at(Axial cell) const {
    if (!in_bounds(cell)) return kHexTerrainRock;
    const auto offset = axial_to_offset(cell);
    const std::size_t index = static_cast<std::size_t>(offset[1] * cols + offset[0]);
    return index < terrain.size() ? terrain[index]
                                  : static_cast<std::uint8_t>(kHexTerrainRock);
}

std::uint8_t HexMap::rotation_at(Axial cell) const {
    if (!in_bounds(cell)) return 0;
    const auto offset = axial_to_offset(cell);
    const std::size_t index = static_cast<std::size_t>(offset[1] * cols + offset[0]);
    return index < terrain_rotation.size() ? terrain_rotation[index] : 0;
}

void HexMap::set(Axial cell, std::uint8_t value) {
    if (!in_bounds(cell)) return;
    const auto offset = axial_to_offset(cell);
    const std::size_t index = static_cast<std::size_t>(offset[1] * cols + offset[0]);
    if (index < terrain.size()) terrain[index] = value;
}

void HexMap::set_rotation(Axial cell, std::uint8_t value) {
    if (!in_bounds(cell)) return;
    const auto offset = axial_to_offset(cell);
    const std::size_t index = static_cast<std::size_t>(offset[1] * cols + offset[0]);
    if (index < terrain_rotation.size()) terrain_rotation[index] = value;
}

HexMap make_default_map() {
    HexMap map;
    map.cols = kHexCols;
    map.rows = kHexRows;
    map.terrain.assign(static_cast<std::size_t>(kMapCells), kHexTerrainPlain);
    map.terrain_rotation.assign(static_cast<std::size_t>(kMapCells), 0);
    for (int row = 0; row < kHexRows; ++row) {
        const char* line = kDefaultTerrainRows[row];
        for (int col = 0; col < kHexCols; ++col) {
            map.terrain[static_cast<std::size_t>(row * kHexCols + col)] =
                terrain_from_char(line[col]);
            map.terrain_rotation[static_cast<std::size_t>(row * kHexCols + col)] = 0;
        }
    }
    return map;
}

std::vector<HexReach> hex_bfs(const HexMap& map, Axial start, int max_cost,
                              const std::vector<std::uint8_t>& blocked) {
    std::vector<HexReach> out;
    if (max_cost < 0 || !map.passable(start)) return out;
    const int cols = map.cols;
    const int rows = map.rows;
    const std::size_t cells = static_cast<std::size_t>(cols * rows);
    std::vector<int> cost(cells, INT_MAX);

    const auto index_of = [cols](Axial cell) {
        const auto offset = axial_to_offset(cell);
        return offset[1] * cols + offset[0];
    };
    const auto blocked_at = [&](Axial cell) {
        if (!map.in_bounds(cell)) return true;
        if (blocked.empty()) return false;
        const std::size_t index = static_cast<std::size_t>(index_of(cell));
        return index < blocked.size() && blocked[index] != 0;
    };

    using Node = std::pair<int, int>;  // (cost, offset index)
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> frontier;
    const int start_index = index_of(start);
    cost[static_cast<std::size_t>(start_index)] = 0;
    frontier.push({0, start_index});
    while (!frontier.empty()) {
        const auto [current_cost, current_index] = frontier.top();
        frontier.pop();
        if (current_cost != cost[static_cast<std::size_t>(current_index)]) continue;
        const int col = current_index % cols;
        const int row = current_index / cols;
        const Axial current = offset_to_axial(col, row);
        if (current_cost >= max_cost) continue;
        for (const Axial direction : kHexDirections) {
            const Axial next{current.q + direction.q, current.r + direction.r};
            if (!map.passable(next) || blocked_at(next)) continue;
            const int step = hex_terrain_cost(map.at(next));
            const int next_cost = current_cost + step;
            if (next_cost > max_cost) continue;
            const int next_index = index_of(next);
            if (next_cost >= cost[static_cast<std::size_t>(next_index)]) continue;
            cost[static_cast<std::size_t>(next_index)] = next_cost;
            frontier.push({next_cost, next_index});
        }
    }

    out.push_back(HexReach{start, 0});
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            const Axial cell = offset_to_axial(col, row);
            const int distance = cost[static_cast<std::size_t>(index_of(cell))];
            if (distance > 0 && distance != INT_MAX) out.push_back(HexReach{cell, distance});
        }
    }
    if (out.size() > 1) {
        std::sort(out.begin() + 1, out.end(), [](const HexReach& a, const HexReach& b) {
            return offset_less(a.cell, b.cell);
        });
    }
    return out;
}

std::vector<Axial> hex_line_between(Axial from, Axial to) {
    std::vector<Axial> out;
    const int distance = hex_distance(from, to);
    if (distance <= 1) return out;
    if (offset_less(to, from)) std::swap(from, to);
    out.reserve(static_cast<std::size_t>(distance - 1));
    for (int step = 1; step < distance; ++step) {
        const double t = static_cast<double>(step) / static_cast<double>(distance);
        const double q = static_cast<double>(from.q) +
                         (static_cast<double>(to.q) - static_cast<double>(from.q)) * t;
        const double r = static_cast<double>(from.r) +
                         (static_cast<double>(to.r) - static_cast<double>(from.r)) * t;
        const Axial cell = cube_round(q, r);
        if (out.empty() || out.back() != cell) out.push_back(cell);
    }
    return out;
}

bool hex_has_clear_shot(const HexMap& map, Axial from, Axial to) {
    for (const Axial cell : hex_line_between(from, to)) {
        if (map.at(cell) == kHexTerrainRock) return false;
    }
    return true;
}

int hex_terrain_height_at(const HexMap& map, Axial cell) {
    return hex_terrain_height(map.at(cell));
}

int hex_effective_range(const HexMap& map, Axial from, Axial to, int base_range) {
    const int from_height = hex_terrain_height_at(map, from);
    const int to_height = hex_terrain_height_at(map, to);
    int range = base_range;
    if (from_height > to_height) {
        range += 1;
    } else if (from_height < to_height) {
        range -= 1;
    }
    return std::max(1, range);
}

// ---- 开局掷骰 --------------------------------------------------------------

InitiativeResult roll_initiative(std::uint32_t seed) {
    if (seed == 0) seed = 0x9E3779B9u;
    std::uint32_t state = seed;
    InitiativeResult result;
    std::array<int, kHexPlayers> totals{};

    const auto roll_for = [&](int player) {
        InitiativeRoll roll;
        roll.player = player;
        roll.a = roll_d20(state);
        roll.b = roll_d20(state);
        roll.total = roll.a + roll.b;
        totals[static_cast<std::size_t>(player)] = roll.total;
        result.rolls.push_back(roll);
    };

    for (int player = 0; player < kHexPlayers; ++player) roll_for(player);

    std::vector<int> order;
    order.reserve(kHexPlayers);

    const auto resolve = [&](auto&& self, const std::vector<int>& group, int depth) -> void {
        const auto ranking = totals;
        for (int total = 40; total >= 2; --total) {
            std::vector<int> tied;
            for (const int player : group) {
                if (ranking[static_cast<std::size_t>(player)] == total) tied.push_back(player);
            }
            if (tied.size() > 1 && depth < 64) {
                for (const int player : tied) roll_for(player);
                self(self, tied, depth + 1);
            } else {
                order.insert(order.end(), tied.begin(), tied.end());
            }
        }
    };
    resolve(resolve, {0, 1, 2, 3}, 0);
    std::copy(order.begin(), order.end(), result.order.begin());
    return result;
}

// ---- 卡牌 ------------------------------------------------------------------

const char* hex_card_kind_name(HexCardKind kind) {
    switch (kind) {
        case HexCardKind::Unit: return "unit";
        case HexCardKind::Spell: return "spell";
        case HexCardKind::Hero: return "hero";
        case HexCardKind::Trap: return "trap";
        case HexCardKind::Event: return "event";
    }
    return "unit";
}

const HexCardInfo* hex_card_info(int card) {
    for (const HexCardInfo& info : kCardTable) {
        if (info.id == card) return &info;
    }
    return nullptr;
}

int hex_card_family(int card) {
    const HexCardInfo* info = hex_card_info(card);
    return info != nullptr ? info->family : kHexFamilyEvent;
}

int hex_card_cost(int card) {
    const HexCardInfo* info = hex_card_info(card);
    return info != nullptr ? info->cost : 0;
}

bool hex_card_valid(int card) { return hex_card_info(card) != nullptr; }

int hex_alliance_passive_mask(int color, int family) {
    int mask = 0;
    if (color == 0 && family == kHexFamilySpear) mask |= 1;      // 近战生命 +2
    if (color == 1 && family == kHexFamilyArcher) mask |= 2;     // 远程攻击 +1
    if (color == 2 &&
        (family == kHexFamilySpear || family == kHexFamilyArcher)) {
        mask |= 4;  // 普通兵 AP +1
    }
    if (color == 3 &&
        (family == kHexFamilySpear || family == kHexFamilyArcher)) {
        mask |= 8;  // 普通兵部署费 -1（最低 1）
    }
    return mask;
}

const char* hex_alliance_passive_text(int color) {
    switch (color) {
        case 0: return "近战兵团生命 +2";
        case 1: return "远程兵团攻击 +1";
        case 2: return "普通兵团行动点 +1";
        case 3: return "普通兵团部署费用 -1（最低 1）";
        default: return "";
    }
}

int hex_hero_for_color(int color) {
    switch (color) {
        case 0: return kHexCardHeroGuard;    // 先锋军团：近战守卫
        case 1: return kHexCardHeroSupply;   // 联合商会：补给
        case 2: return kHexCardHeroRanged;   // 灵能教团：远程
        case 3: return kHexCardHeroMobile;   // 蜂群：机动
        default: return -1;
    }
}

// ---- 生命周期 --------------------------------------------------------------

HexMatch::HexMatch() { reset(); }

void HexMatch::reset() {
    config_ = HexConfig{};
    map_ = make_default_map();
    players_ = {};
    cores_ = {};
    for (std::size_t i = 0; i < kCoreOffsets.size(); ++i) {
        cores_[i] = offset_to_axial(kCoreOffsets[i][0], kCoreOffsets[i][1]);
    }
    for (int i = 0; i < 9; ++i) {
        HexSite site;
        site.id = i;
        site.center = offset_to_axial(kSiteOffsets[static_cast<std::size_t>(i)][0],
                                     kSiteOffsets[static_cast<std::size_t>(i)][1]);
        site.size = i < kHexSmallSiteCount ? SiteSize::Small : SiteSize::Large;
        site.income = kHexSiteIncome;
        sites_[static_cast<std::size_t>(i)] = site;
    }
    for (std::size_t i = 0; i < events_.size(); ++i) {
        events_[i].cell = offset_to_axial(kEventOffsets[i][0], kEventOffsets[i][1]);
        events_[i].used = false;
    }
    squads_.clear();
    towers_.clear();
    traps_.clear();
    seals_.clear();
    log_.clear();
    order_ = {0, 1, 2, 3};
    rolls_.clear();
    normal_rounds_ = kHexNormalRounds;
    last_round_ = kHexLastRound;
    round_ = 1;
    turn_index_ = 0;
    active_ = -1;
    winner_ = -2;
    weather_owner_ = -1;
    started_ = false;
    finished_ = false;
    revision_ = 0;
    event_rng_ = 0x9E3779B9u;
    next_squad_id_ = 1;
    next_tower_id_ = 1;
    next_trap_id_ = 1;
}

bool HexMatch::start(const HexConfig& config,
                     const std::array<int, kHexPlayers>& colors) {
    if (config.normal_rounds < 1 || config.overtime_rounds < 0) return false;
    for (const int hp : config.core_hp) {
        if (hp < 0) return false;
    }
    std::array<bool, 4> seen_color{};
    for (const int color : colors) {
        if (color < 0 || color >= kHexPlayers) return false;
        if (seen_color[static_cast<std::size_t>(color)]) return false;
        seen_color[static_cast<std::size_t>(color)] = true;
    }

    reset();
    config_ = config;
    if (config_.terrain_override.size() == map_.terrain.size()) {
        map_.terrain = config_.terrain_override;
        map_.terrain_rotation.assign(map_.terrain.size(), 0);
    }
    normal_rounds_ = config.normal_rounds;
    last_round_ = config.normal_rounds + config.overtime_rounds;
    round_ = 1;
    event_rng_ = config.seed ^ 0x6D2B79F5u;
    if (event_rng_ == 0) event_rng_ = 0x9E3779B9u;

    for (int seat = 0; seat < kHexPlayers; ++seat) {
        HexPlayer player;
        player.color = colors[static_cast<std::size_t>(seat)];
        player.core = cores_[static_cast<std::size_t>(seat)];
        player.hp = config.core_hp[static_cast<std::size_t>(seat)];
        player.max_hp = player.hp;
        player.wallet = config.start_wallet;
        player.earned = 0;
        player.territory = kHexHomeTerritory;
        player.passive_unlocked = false;
        player.evolution_unlocked = false;
        player.hand = {-1, -1, -1};
        player.hand_cards = {};
        player.turns_taken = 0;
        player.eliminated = false;
        player.hero_quota = kHexHeroQuota;
        player.discarded_this_turn = false;
        if (config.spear_form_override[static_cast<std::size_t>(seat)] == 1 ||
            config.spear_form_override[static_cast<std::size_t>(seat)] == 2) {
            player.spear_form = config.spear_form_override[static_cast<std::size_t>(seat)];
        }
        if (config.archer_form_override[static_cast<std::size_t>(seat)] == 1 ||
            config.archer_form_override[static_cast<std::size_t>(seat)] == 2) {
            player.archer_form = config.archer_form_override[static_cast<std::size_t>(seat)];
        }
        players_[static_cast<std::size_t>(seat)] = player;
        // 规则：开局六张牌在生成时全部冻结，进手牌的三张与牌库三张共享同一份
        // 生成时数值；之后不会再读取“当时已变化的形态/被动”。
        const std::array<int, kHexDeckSize> starting_deck{
            kHexCardSpear, kHexCardArcher, kHexCardSpear,
            kHexCardArcher, kHexCardSpear, kHexCardArcher};
        std::array<int, kHexDeckSize> deal = starting_deck;
        const std::vector<int>& override_hand =
            config.hand_override[static_cast<std::size_t>(seat)];
        for (std::size_t i = 0; i < override_hand.size() && i < kHexHandSize; ++i) {
            if (hex_card_valid(override_hand[i])) {
                deal[i] = override_hand[i];
            }
        }
        std::vector<HexCard> frozen;
        frozen.reserve(deal.size());
        for (const int id : deal) frozen.push_back(make_card(seat, id));
        HexPlayer& self = players_[static_cast<std::size_t>(seat)];
        for (int slot = 0; slot < kHexHandSize; ++slot) {
            self.hand[static_cast<std::size_t>(slot)] = frozen[static_cast<std::size_t>(slot)].id;
            self.hand_cards[static_cast<std::size_t>(slot)] =
                frozen[static_cast<std::size_t>(slot)];
        }
        for (std::size_t i = kHexHandSize; i < frozen.size(); ++i) {
            self.deck.push_back(frozen[i]);
        }
        const std::vector<int>& override_deck =
            config.deck_override[static_cast<std::size_t>(seat)];
        if (!override_deck.empty()) {
            self.deck.clear();
            for (const int id : override_deck) {
                if (!hex_card_valid(id)) continue;
                self.deck.push_back(make_card(seat, id));
            }
        }
    }

    // 开局兵营：完成状态、免费；它被杀后可以用 145 kind=5 重建。
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        HexTower barracks;
        barracks.id = next_tower_id_++;
        barracks.owner = seat;
        barracks.pos = offset_to_axial(kBarracksOffsets[static_cast<std::size_t>(seat)][0],
                                      kBarracksOffsets[static_cast<std::size_t>(seat)][1]);
        barracks.max_hp = kHexStructureHp;
        barracks.hp = kHexStructureHp;
        barracks.ready = true;
        barracks.kind = static_cast<int>(HexBuildKind::Barracks);
        barracks.damage = 0;
        barracks.range = 0;
        barracks.site_id = -1;
        barracks.production = -1;
        barracks.training = -1;
        barracks.remaining = 0;
        barracks.research_branch = -1;
        towers_.push_back(barracks);
    }

    spawn_site_guards();

    // 测试夹具：预占据点并移除该点的中立守军（正式服务端不会走这里）。
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        for (const int site_id :
             config.owned_sites_override[static_cast<std::size_t>(seat)]) {
            if (site_id < 0 || site_id >= 9) continue;
            sites_[static_cast<std::size_t>(site_id)].owner = seat;
            sites_[static_cast<std::size_t>(site_id)].capturer = -1;
            sites_[static_cast<std::size_t>(site_id)].progress = 0;
            squads_.erase(std::remove_if(squads_.begin(), squads_.end(),
                                         [site_id](const HexSquad& guard) {
                                             return guard.owner == -1 &&
                                                    guard.guard_site == site_id;
                                         }),
                          squads_.end());
        }
    }

    const InitiativeResult initiative = roll_initiative(config.seed);
    order_ = initiative.order;
    rolls_ = initiative.rolls;

    started_ = true;
    finished_ = false;
    winner_ = -2;
    active_ = -1;
    revision_ = 1;

    for (int seat = 0; seat < kHexPlayers; ++seat) {
        if (players_[static_cast<std::size_t>(seat)].hp <= 0) eliminate(seat);
    }
    resolve_alive();

    if (!finished_) {
        active_ = -1;
        for (int pos = 0; pos < kHexPlayers; ++pos) {
            const int seat = order_[static_cast<std::size_t>(pos)];
            if (!players_[static_cast<std::size_t>(seat)].eliminated) {
                turn_index_ = pos;
                active_ = seat;
                break;
            }
        }
        if (active_ < 0) {
            finish_match(-1);
        } else {
            begin_turn(active_);
        }
    }

    for (int seat = 0; seat < kHexPlayers; ++seat) refresh_economy(seat);
    mark_contested();
    return true;
}

bool HexMatch::start(const HexConfig& config, int color0) {
    if (color0 < 0 || color0 >= kHexPlayers) return false;
    std::array<int, kHexPlayers> colors{};
    colors[0] = color0;
    int cursor = 0;
    for (int seat = 1; seat < kHexPlayers; ++seat) {
        while (cursor == color0) ++cursor;
        colors[static_cast<std::size_t>(seat)] = cursor++;
    }
    return start(config, colors);
}

// ---- 查询 ------------------------------------------------------------------

const HexPlayer& HexMatch::player(int seat) const {
    static const HexPlayer empty{};
    if (seat < 0 || seat >= kHexPlayers) return empty;
    return players_[static_cast<std::size_t>(seat)];
}

const HexCard& HexMatch::hand_card(int seat, int slot) const {
    static const HexCard empty{};
    if (seat < 0 || seat >= kHexPlayers || slot < 0 || slot >= kHexHandSize) return empty;
    return players_[static_cast<std::size_t>(seat)].hand_cards[static_cast<std::size_t>(slot)];
}

int HexMatch::alive_count() const {
    int alive = 0;
    for (const HexPlayer& p : players_) {
        if (!p.eliminated) ++alive;
    }
    return alive;
}

int HexMatch::owned_site_count(int seat) const {
    int count = 0;
    for (const HexSite& site : sites_) {
        if (site.owner == seat) ++count;
    }
    return count;
}

int HexMatch::territory(int seat) const {
    if (seat < 0 || seat >= kHexPlayers) return 0;
    if (players_[static_cast<std::size_t>(seat)].eliminated) return 0;
    return kHexHomeTerritory + owned_site_count(seat);
}

int HexMatch::core_hp(int seat) const { return player(seat).hp; }

const HexSquad* HexMatch::squad_by_id(int seat, std::uint16_t id) const {
    const int index = squad_index(seat, id);
    return index >= 0 ? &squads_[static_cast<std::size_t>(index)] : nullptr;
}

int HexMatch::squad_index(int seat, std::uint16_t id) const {
    if (seat < -1 || seat >= kHexPlayers) return -1;
    for (std::size_t i = 0; i < squads_.size(); ++i) {
        if (squads_[i].id == id && squads_[i].owner == seat) return static_cast<int>(i);
    }
    return -1;
}

const HexTower* HexMatch::tower_by_id(std::uint16_t id) const {
    for (const HexTower& tower : towers_) {
        if (tower.id == id) return &tower;
    }
    return nullptr;
}

bool HexMatch::cell_occupied(Axial cell) const {
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        const HexPlayer& p = players_[static_cast<std::size_t>(seat)];
        if (!p.eliminated && p.hp > 0 && p.core == cell) return true;
    }
    for (const HexSquad& squad : squads_) {
        if (squad.pos == cell && squad.hp > 0) return true;
    }
    for (const HexTower& tower : towers_) {
        if (tower.pos == cell && tower.hp > 0) return true;
    }
    return false;
}

bool HexMatch::occupied_except(Axial cell, std::uint16_t ignore_squad) const {
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        const HexPlayer& p = players_[static_cast<std::size_t>(seat)];
        if (!p.eliminated && p.hp > 0 && p.core == cell) return true;
    }
    for (const HexSquad& squad : squads_) {
        if (squad.pos == cell && squad.hp > 0 && squad.id != ignore_squad) return true;
    }
    for (const HexTower& tower : towers_) {
        if (tower.pos == cell && tower.hp > 0) return true;
    }
    return false;
}

bool HexMatch::in_home_region(int seat, Axial cell) const {
    if (seat < 0 || seat >= kHexPlayers) return false;
    return hex_distance(cell, cores_[static_cast<std::size_t>(seat)]) <= kHexHomeRadius;
}

bool HexMatch::in_site_region(int site_id, Axial cell) const {
    if (site_id < 0 || site_id >= 9) return false;
    return hex_distance(cell, sites_[static_cast<std::size_t>(site_id)].center) <=
           kHexSiteRadius;
}

bool HexMatch::in_controlled_region(int seat, Axial cell) const {
    if (seat < 0 || seat >= kHexPlayers) return false;
    if (in_home_region(seat, cell)) return true;
    for (int site_id = 0; site_id < 9; ++site_id) {
        if (sites_[static_cast<std::size_t>(site_id)].owner == seat &&
            in_site_region(site_id, cell)) {
            return true;
        }
    }
    return false;
}

int HexMatch::site_index_at(Axial cell) const {
    for (int i = 0; i < 9; ++i) {
        if (sites_[static_cast<std::size_t>(i)].center == cell) return i;
    }
    return -1;
}

int HexMatch::site_owner(int site_id) const {
    if (site_id < 0 || site_id >= 9) return -1;
    return sites_[static_cast<std::size_t>(site_id)].owner;
}

int HexMatch::guards_remaining(int site_id) const {
    if (site_id < 0 || site_id >= 9) return 0;
    int count = 0;
    for (const HexSquad& squad : squads_) {
        if (squad.owner == -1 && squad.guard_site == site_id && squad.hp > 0) ++count;
    }
    return count;
}

std::vector<Axial> HexMatch::home_cells(int seat) const {
    std::vector<Axial> out;
    if (seat < 0 || seat >= kHexPlayers) return out;
    for (const Axial cell : hex_range(cores_[static_cast<std::size_t>(seat)], kHexHomeRadius)) {
        if (cell == cores_[static_cast<std::size_t>(seat)]) continue;
        if (!map_.passable(cell)) continue;
        out.push_back(cell);
    }
    return out;
}

bool HexMatch::trap_at(Axial cell) const { return trap_index_at(cell) >= 0; }

int HexMatch::trap_index_at(Axial cell) const {
    for (std::size_t i = 0; i < traps_.size(); ++i) {
        if (traps_[i].pos == cell) return static_cast<int>(i);
    }
    return -1;
}

bool HexMatch::cell_blocked(Axial cell) const {
    if (cell_occupied(cell)) return true;
    for (const HexSeal& seal : seals_) {
        if (seal.cell == cell) return true;
    }
    return false;
}

std::vector<Axial> HexMatch::blocked_cells() const {
    std::vector<Axial> out;
    for (int row = 0; row < map_.rows; ++row) {
        for (int col = 0; col < map_.cols; ++col) {
            const Axial cell = offset_to_axial(col, row);
            if (cell_blocked(cell)) out.push_back(cell);
        }
    }
    std::sort(out.begin(), out.end(), offset_less);
    return out;
}

std::vector<Axial> HexMatch::deploy_cells(int seat) const {
    std::vector<Axial> out;
    if (!started_ || finished_ || active_ != seat) return out;
    for (const Axial cell : home_cells(seat)) {
        if (!cell_occupied(cell)) out.push_back(cell);
    }
    std::sort(out.begin(), out.end(), offset_less);
    return out;
}

bool HexMatch::has_tower_in_region(int seat, int site_id) const {
    for (const HexTower& tower : towers_) {
        if (tower.owner != seat || tower.hp <= 0) continue;
        if (site_id < 0) {
            if (tower.site_id < 0) return true;
        } else if (tower.site_id == site_id) {
            return true;
        }
    }
    return false;
}

std::vector<Axial> HexMatch::build_cells(int seat, int kind) const {
    std::vector<Axial> out;
    if (!started_ || finished_ || active_ != seat) return out;
    if (kind == static_cast<int>(HexBuildKind::Barracks)) {
        if (has_tower_in_region(seat, -1)) return out;
        for (const Axial cell : home_cells(seat)) {
            if (!can_build_on(map_.at(cell))) continue;
            if (cell_occupied(cell)) continue;
            out.push_back(cell);
        }
        std::sort(out.begin(), out.end(), offset_less);
        return out;
    }
    if (!hex_site_tower_kind(kind)) return out;
    for (int site_id = 0; site_id < 9; ++site_id) {
        if (sites_[static_cast<std::size_t>(site_id)].owner != seat) continue;
        if (has_tower_in_region(seat, site_id)) continue;
        for (const Axial cell : hex_range(sites_[static_cast<std::size_t>(site_id)].center,
                                          kHexSiteRadius)) {
            if (!can_build_on(map_.at(cell))) continue;
            if (cell_occupied(cell)) continue;
            out.push_back(cell);
        }
    }
    std::sort(out.begin(), out.end(), offset_less);
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<Axial> HexMatch::build_cells(int seat) const {
    return build_cells(seat, static_cast<int>(HexBuildKind::Defense));
}

std::vector<Axial> HexMatch::barracks_build_cells(int seat) const {
    return build_cells(seat, static_cast<int>(HexBuildKind::Barracks));
}

std::vector<std::uint8_t> HexMatch::occupancy_mask(std::uint16_t ignore_squad) const {
    std::vector<std::uint8_t> blocked(static_cast<std::size_t>(kMapCells), 0);
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        const HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
        if (player_state.eliminated || player_state.hp <= 0) continue;
        blocked[static_cast<std::size_t>(cell_index(player_state.core))] = 1;
    }
    for (const HexSquad& other : squads_) {
        if (other.hp <= 0 || other.id == ignore_squad) continue;
        blocked[static_cast<std::size_t>(cell_index(other.pos))] = 1;
    }
    for (const HexTower& tower : towers_) {
        if (tower.hp <= 0) continue;
        blocked[static_cast<std::size_t>(cell_index(tower.pos))] = 1;
    }
    for (const HexSeal& seal : seals_) {
        blocked[static_cast<std::size_t>(cell_index(seal.cell))] = 1;
    }
    return blocked;
}

HexMatch::HexSearch HexMatch::search_from(Axial start, int max_cost,
                                          std::uint16_t ignore_squad) const {
    HexSearch search;
    search.cols = map_.cols;
    const std::size_t cells =
        static_cast<std::size_t>(map_.cols * map_.rows);
    search.cost.assign(cells, INT_MAX);
    search.pred.assign(cells, -1);
    if (max_cost < 0 || !map_.passable(start)) return search;
    const std::vector<std::uint8_t> blocked = occupancy_mask(ignore_squad);
    const auto index_of = [&](Axial cell) {
        const auto offset = axial_to_offset(cell);
        return offset[1] * map_.cols + offset[0];
    };
    using Node = std::pair<int, int>;
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> frontier;
    const int start_index = index_of(start);
    search.cost[static_cast<std::size_t>(start_index)] = 0;
    frontier.push({0, start_index});
    while (!frontier.empty()) {
        const auto [current_cost, current_index] = frontier.top();
        frontier.pop();
        if (current_cost != search.cost[static_cast<std::size_t>(current_index)]) continue;
        if (current_cost >= max_cost) continue;
        const Axial current =
            offset_to_axial(current_index % map_.cols, current_index / map_.cols);
        for (const Axial direction : kHexDirections) {
            const Axial next{current.q + direction.q, current.r + direction.r};
            if (!map_.passable(next)) continue;
            if (blocked[static_cast<std::size_t>(index_of(next))] != 0) continue;
            const int next_cost = current_cost + hex_terrain_cost(map_.at(next));
            if (next_cost > max_cost) continue;
            const int next_index = index_of(next);
            const int old_cost = search.cost[static_cast<std::size_t>(next_index)];
            if (next_cost < old_cost) {
                search.cost[static_cast<std::size_t>(next_index)] = next_cost;
                search.pred[static_cast<std::size_t>(next_index)] = current_index;
                frontier.push({next_cost, next_index});
            } else if (next_cost == old_cost && old_cost != INT_MAX) {
                const int old_pred = search.pred[static_cast<std::size_t>(next_index)];
                if (old_pred >= 0) {
                    const Axial old_cell =
                        offset_to_axial(old_pred % map_.cols, old_pred / map_.cols);
                    if (offset_less(current, old_cell)) {
                        search.pred[static_cast<std::size_t>(next_index)] = current_index;
                    }
                }
            }
        }
    }
    return search;
}

std::vector<Axial> HexMatch::backtrack(const HexSearch& search, Axial start,
                                       Axial goal) const {
    const auto index_of = [&](Axial cell) {
        const auto offset = axial_to_offset(cell);
        return offset[1] * map_.cols + offset[0];
    };
    const int start_index = index_of(start);
    const int goal_index = index_of(goal);
    if (goal_index == start_index) return {start};
    if (search.cost[static_cast<std::size_t>(goal_index)] == INT_MAX) return {};
    std::vector<Axial> reversed;
    int cursor = goal_index;
    for (int guard = 0; guard < map_.cols * map_.rows && cursor >= 0; ++guard) {
        reversed.push_back(offset_to_axial(cursor % map_.cols, cursor / map_.cols));
        if (cursor == start_index) break;
        cursor = search.pred[static_cast<std::size_t>(cursor)];
    }
    if (cursor != start_index) return {};
    return std::vector<Axial>(reversed.rbegin(), reversed.rend());
}

std::vector<MoveOption> HexMatch::compute_moves(const HexSquad& squad) const {
    std::vector<MoveOption> out;
    if (!map_.in_bounds(squad.pos) || !map_.passable(squad.pos)) return out;
    if (squad.ap <= 0) return out;
    const HexSearch search = search_from(squad.pos, squad.ap, squad.id);
    for (int row = 0; row < map_.rows; ++row) {
        for (int col = 0; col < map_.cols; ++col) {
            const int cost = search.cost[static_cast<std::size_t>(row * map_.cols + col)];
            if (cost <= 0 || cost == INT_MAX) continue;
            out.push_back(MoveOption{offset_to_axial(col, row), cost});
        }
    }
    return out;
}

std::vector<MoveOption> HexMatch::moves_for(const HexSquad& squad) const {
    if (!started_ || finished_ || active_ != squad.owner) return {};
    if (!squad.ready || squad.ap <= 0) return {};
    const HexSquad* live = squad_by_id(squad.owner, squad.id);
    if (live == nullptr) return {};
    return compute_moves(*live);
}

int HexMatch::effective_ranged_range(int base_range) const {
    if (!weather()) return base_range;
    return std::max(1, base_range - 1);
}

bool HexMatch::squad_in_attack_range(const HexSquad& squad, Axial cell) const {
    const int distance = hex_distance(squad.pos, cell);
    if (squad.range > 1) {
        const int range = hex_effective_range(map_, squad.pos, cell,
                                              effective_ranged_range(squad.range));
        return distance <= range && hex_has_clear_shot(map_, squad.pos, cell);
    }
    return distance <= 1;
}

bool HexMatch::can_build_on(std::uint8_t terrain) const {
    return hex_buildable_terrain(terrain);
}

std::vector<Axial> HexMatch::compute_targets(const HexSquad& squad) const {
    std::vector<Axial> out;
    if (!squad.can_attack || squad.ap < kHexAttackCost) return out;
    const auto add = [&](Axial cell) {
        if (squad_in_attack_range(squad, cell)) out.push_back(cell);
    };
    for (const HexSquad& other : squads_) {
        if (other.owner == squad.owner || other.hp <= 0) continue;
        add(other.pos);
    }
    for (const HexTower& tower : towers_) {
        if (tower.owner == squad.owner || tower.hp <= 0) continue;
        add(tower.pos);
    }
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        const HexPlayer& p = players_[static_cast<std::size_t>(seat)];
        if (p.eliminated || p.hp <= 0 || seat == squad.owner) continue;
        add(p.core);
    }
    std::sort(out.begin(), out.end(), offset_less);
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<Axial> HexMatch::targets_for(const HexSquad& squad) const {
    if (!started_ || finished_ || active_ != squad.owner) return {};
    const HexSquad* live = squad_by_id(squad.owner, squad.id);
    if (live == nullptr) return {};
    return compute_targets(*live);
}

// ---- 卡牌目标 / 选项 -------------------------------------------------------

std::vector<Axial> HexMatch::play_targets(int seat, int slot) const {
    std::vector<Axial> out;
    if (!started_ || finished_ || active_ != seat) return out;
    const HexCard& card = hand_card(seat, slot);
    if (!card.valid()) return out;

    if (card.id == kHexCardSpear || card.id == kHexCardArcher ||
        is_hero_card(card.id)) {
        return deploy_cells(seat);
    }
    if (card.id == kHexCardMarch || card.id == kHexCardFieldRepair) {
        for (const HexSquad& squad : squads_) {
            if (squad.owner == seat && squad.hp > 0) out.push_back(squad.pos);
        }
    } else if (card.id == kHexCardBlast) {
        for (int row = 0; row < map_.rows; ++row) {
            for (int col = 0; col < map_.cols; ++col) {
                out.push_back(offset_to_axial(col, row));
            }
        }
    } else if (card.id == kHexCardSeal) {
        for (int row = 0; row < map_.rows; ++row) {
            for (int col = 0; col < map_.cols; ++col) {
                const Axial cell = offset_to_axial(col, row);
                if (!map_.passable(cell) || cell_occupied(cell)) continue;
                bool sealed = false;
                for (const HexSeal& seal : seals_) {
                    if (seal.cell == cell) sealed = true;
                }
                if (!sealed) out.push_back(cell);
            }
        }
    } else if (card.id == kHexCardWeather || card.id == kHexCardSupply) {
        out.push_back(players_[static_cast<std::size_t>(seat)].core);
    } else if (is_trap_card(card.id)) {
        for (int row = 0; row < map_.rows; ++row) {
            for (int col = 0; col < map_.cols; ++col) {
                const Axial cell = offset_to_axial(col, row);
                if (controlled_empty_for_trap(seat, cell)) out.push_back(cell);
            }
        }
    }
    std::sort(out.begin(), out.end(), offset_less);
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

bool HexMatch::can_discard(int seat) const {
    if (!started_ || finished_ || active_ != seat) return false;
    const HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (player_state.eliminated || player_state.discarded_this_turn) return false;
    for (const int card : player_state.hand) {
        if (hex_card_valid(card)) return true;
    }
    return false;
}

std::vector<int> HexMatch::production_choices_for(int kind, int seat) const {
    switch (static_cast<HexBuildKind>(kind)) {
        case HexBuildKind::Defense:
            return {kHexCardTrapGeo, kHexCardTrapBehavior, kHexCardTrapJudgment};
        case HexBuildKind::Barracks:
            return {kHexCardSpear, kHexCardArcher};
        case HexBuildKind::Magic:
            return {kHexCardBlast, kHexCardSeal, kHexCardWeather};
        case HexBuildKind::Hero: {
            if (seat < 0 || seat >= kHexPlayers) return {};
            const int hero = hex_hero_for_color(players_[static_cast<std::size_t>(seat)].color);
            return hero >= 0 ? std::vector<int>{hero} : std::vector<int>{};
        }
        default:
            return {};
    }
}

std::vector<int> HexMatch::available_evolution_branches(int seat) const {
    std::vector<int> out;
    if (seat < 0 || seat >= kHexPlayers) return out;
    const HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (player_state.spear_form == 0) {
        out.push_back(0);
        out.push_back(1);
    }
    if (player_state.archer_form == 0) {
        out.push_back(2);
        out.push_back(3);
    }
    return out;
}

bool HexMatch::evolution_branch_available(int seat, int branch) const {
    if (seat < 0 || seat >= kHexPlayers || branch < 0 || branch > 3) return false;
    const HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (branch < 2) return player_state.spear_form == 0;
    return player_state.archer_form == 0;
}

bool HexMatch::controlled_empty_for_trap(int seat, Axial cell) const {
    if (!map_.passable(cell)) return false;
    if (!in_controlled_region(seat, cell)) return false;
    if (cell_occupied(cell)) return false;
    if (trap_at(cell)) return false;
    return true;
}

// ---- 客户端指令 ------------------------------------------------------------

PlayResult HexMatch::validate_common(int seat) const {
    if (!started_) return PlayResult::NotPlaying;
    if (finished_) return PlayResult::MatchOver;
    if (seat < 0 || seat >= kHexPlayers) return PlayResult::NotPlaying;
    if (players_[static_cast<std::size_t>(seat)].eliminated) return PlayResult::NotPlaying;
    if (active_ != seat) return PlayResult::NotYourTurn;
    return PlayResult::Ok;
}

HexCard HexMatch::make_card(int seat, int card) const {
    HexCard out;
    const HexCardInfo* info = hex_card_info(card);
    if (info == nullptr || seat < 0 || seat >= kHexPlayers) return out;
    const HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    out.id = info->id;
    out.cost = info->cost;
    out.form = 0;
    if (info->kind == HexCardKind::Unit) {
        int damage = info->damage;
        int hp = info->hp;
        int ap = info->ap;
        int range = info->range;
        int shots = info->shots;
        if (info->family == kHexFamilySpear) {
            out.form = player_state.spear_form;
            if (out.form == 1) {
                hp += 4;  // 旧 130% 生命，低整数化
                ap = std::max(1, ap - 1);  // 旧守卫移动 2
            } else if (out.form == 2) {
                damage += 1;  // 旧 +20% 伤害
                ap += 1;      // 旧突击移动 4
            }
        } else if (info->family == kHexFamilyArcher) {
            out.form = player_state.archer_form;
            if (out.form == 1) {
                range += 1;  // 旧长射 +1
            } else if (out.form == 2) {
                shots = 2;    // 旧速射：两发，合计 +1 伤害
                damage += 1;
            }
        }
        const int mask = hex_alliance_passive_mask(player_state.color, info->family);
        if ((mask & 1) != 0) hp += 2;
        if ((mask & 2) != 0) damage += 1;
        if ((mask & 4) != 0) ap += 1;
        if ((mask & 8) != 0) out.cost = std::max(1, out.cost - 1);
        out.damage = damage;
        out.hp = hp;
        out.ap = ap;
        out.range = range;
        out.shots = shots;
    } else if (info->kind == HexCardKind::Hero) {
        out.damage = info->damage;
        out.hp = info->hp;
        out.ap = info->ap;
        out.range = info->range;
        out.shots = 1;
        out.form = 0;
    }
    return out;
}

HexMatch::DeployedStats HexMatch::stats_for_card(const HexCard& card) const {
    DeployedStats stats;
    stats.hp = card.hp;
    stats.damage = card.damage;
    stats.range = card.range;
    stats.move = card.ap;
    stats.shots = card.shots;
    return stats;
}

void HexMatch::refill_hand_slot(int seat, int slot) {
    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (slot < 0 || slot >= kHexHandSize) return;
    player_state.hand[static_cast<std::size_t>(slot)] = -1;
    player_state.hand_cards[static_cast<std::size_t>(slot)] = HexCard{};
    if (player_state.deck.empty()) return;
    player_state.hand_cards[static_cast<std::size_t>(slot)] = player_state.deck.front();
    player_state.hand[static_cast<std::size_t>(slot)] = player_state.deck.front().id;
    player_state.deck.erase(player_state.deck.begin());
}

void HexMatch::fill_empty_hand_slots(int seat) {
    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    for (int slot = 0; slot < kHexHandSize; ++slot) {
        if (player_state.hand[static_cast<std::size_t>(slot)] >= 0) continue;
        if (player_state.deck.empty()) return;
        player_state.hand_cards[static_cast<std::size_t>(slot)] =
            player_state.deck.front();
        player_state.hand[static_cast<std::size_t>(slot)] = player_state.deck.front().id;
        player_state.deck.erase(player_state.deck.begin());
    }
}

void HexMatch::grant_card(int seat, int card) {
    if (seat < 0 || seat >= kHexPlayers) return;
    HexCard instance = make_card(seat, card);
    if (!instance.valid()) return;
    // 单一 FIFO：奖励从队尾入队，空手牌位从队首补。
    players_[static_cast<std::size_t>(seat)].deck.push_back(instance);
    fill_empty_hand_slots(seat);
}

PlayResult HexMatch::play_card(int seat, int slot, Axial cell) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    if (slot < 0 || slot >= kHexHandSize) return PlayResult::BadSlot;
    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    const HexCard card = player_state.hand_cards[static_cast<std::size_t>(slot)];
    if (!card.valid()) return PlayResult::BadSlot;
    const HexCardInfo* info = hex_card_info(card.id);
    if (info == nullptr) return PlayResult::UnknownCard;
    if (player_state.wallet < card.cost) return PlayResult::NotEnoughResources;

    const Axial core = player_state.core;
    if (info->kind == HexCardKind::Unit || info->kind == HexCardKind::Hero) {
        if (cell == core) return PlayResult::BadPlacement;
        if (!in_home_region(seat, cell)) return PlayResult::BadPlacement;
        if (!map_.passable(cell) || cell_occupied(cell)) return PlayResult::BadPlacement;

        HexSquad squad;
        squad.id = next_squad_id_++;
        squad.owner = seat;
        squad.card = card.id;
        squad.form = card.form;
        squad.pos = cell;
        squad.hp = card.hp;
        squad.max_hp = card.hp;
        squad.damage = card.damage;
        squad.range = card.range;
        squad.shots = card.shots;
        squad.max_ap = card.ap;
        squad.ap = 0;
        squad.ready = false;
        squad.can_attack = false;
        squad.guard_site = -1;
        if (card.id == kHexCardHeroMobile) {
            squad.ap = 2;
            squad.ready = true;
            squad.can_attack = true;
        }
        squads_.push_back(squad);
        const std::size_t index = squads_.size() - 1;
        apply_deploy_effects(squads_[index]);
    } else if (info->kind == HexCardKind::Spell) {
        if (card.id == kHexCardBlast) {
            if (!map_.in_bounds(cell)) return PlayResult::BadTarget;
            std::vector<Axial> area = hex_range(cell, 1);
            std::vector<std::uint16_t> ids;
            for (const HexSquad& squad : squads_) {
                if (squad.hp <= 0) continue;
                if (std::find(area.begin(), area.end(), squad.pos) != area.end()) {
                    ids.push_back(squad.id);
                }
            }
            for (const std::uint16_t id : ids) {
                int index = -1;
                for (std::size_t i = 0; i < squads_.size(); ++i) {
                    if (squads_[i].id == id) {
                        index = static_cast<int>(i);
                        break;
                    }
                }
                if (index < 0) continue;
                damage_squad(static_cast<std::size_t>(index), 3);
            }
            add_log("区域爆裂：目标格及相邻格的兵团受到 3 点伤害");
        } else if (card.id == kHexCardSeal) {
            if (!map_.in_bounds(cell) || !map_.passable(cell)) return PlayResult::BadTarget;
            if (cell_occupied(cell)) return PlayResult::BadTarget;
            for (const HexSeal& seal : seals_) {
                if (seal.cell == cell) return PlayResult::BadTarget;
            }
            seals_.push_back(HexSeal{seat, cell});
            add_log("封锁：一个格子直到施放者下个回合开始");
        } else if (card.id == kHexCardWeather) {
            if (cell != core) return PlayResult::BadPlacement;
            weather_owner_ = seat;
            add_log("恶劣天气：远程射程 -1（最低 1）");
        } else {
            return PlayResult::UnknownCard;
        }
    } else if (info->kind == HexCardKind::Trap) {
        if (!controlled_empty_for_trap(seat, cell)) return PlayResult::BadPlacement;
        HexTrap trap;
        trap.id = next_trap_id_++;
        trap.owner = seat;
        trap.card = card.id;
        trap.pos = cell;
        trap.scope_site = -1;
        for (int site_id = 0; site_id < 9; ++site_id) {
            if (sites_[static_cast<std::size_t>(site_id)].owner == seat &&
                in_site_region(site_id, cell)) {
                trap.scope_site = site_id;
                break;
            }
        }
        traps_.push_back(trap);
        // 陷阱对对手隐藏：公开日志不提示具体位置或存在。
    } else if (info->kind == HexCardKind::Event) {
        if (card.id == kHexCardMarch) {
            const int index = squad_index_at(cell);
            if (index < 0 || squads_[static_cast<std::size_t>(index)].owner != seat) {
                return PlayResult::BadTarget;
            }
            squads_[static_cast<std::size_t>(index)].ap += 1;
            add_log("行军：一支友军 +1 AP");
        } else if (card.id == kHexCardFieldRepair) {
            const int index = squad_index_at(cell);
            if (index < 0 || squads_[static_cast<std::size_t>(index)].owner != seat) {
                return PlayResult::BadTarget;
            }
            HexSquad& squad = squads_[static_cast<std::size_t>(index)];
            squad.hp = std::min(squad.max_hp, squad.hp + 3);
            squad.ap += 1;
            add_log("战地维修：一支友军 +3 生命 / +1 AP");
        } else if (card.id == kHexCardSupply) {
            if (cell != core) return PlayResult::BadPlacement;
            player_state.wallet += 2;
            add_log("补给：+2 资源");
        } else {
            return PlayResult::UnknownCard;
        }
    } else {
        return PlayResult::UnknownCard;
    }

    player_state.wallet -= card.cost;
    players_[static_cast<std::size_t>(seat)].hand[static_cast<std::size_t>(slot)] = -1;
    players_[static_cast<std::size_t>(seat)].hand_cards[static_cast<std::size_t>(slot)] =
        HexCard{};
    refill_hand_slot(seat, slot);
    start_pending_jobs(seat);
    mark_contested();
    ++revision_;
    return PlayResult::Ok;
}

PlayResult HexMatch::deploy(int seat, int slot, Axial cell) {
    return play_card(seat, slot, cell);
}

PlayResult HexMatch::build(int seat, int kind, Axial cell) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    if (kind < static_cast<int>(HexBuildKind::Defense) ||
        kind > static_cast<int>(HexBuildKind::Barracks)) {
        return PlayResult::BadSlot;
    }
    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    const HexBuildKind build_kind = static_cast<HexBuildKind>(kind);
    const int cost = build_kind == HexBuildKind::Barracks ? kHexBarracksCost : kHexTowerCost;
    if (player_state.wallet < cost) return PlayResult::NotEnoughResources;

    HexTower tower;
    tower.owner = seat;
    tower.pos = cell;
    tower.max_hp = kHexStructureHp;
    tower.hp = kHexStructureHp;
    tower.ready = false;
    tower.kind = kind;
    tower.damage = build_kind == HexBuildKind::Defense ? kHexDefenseDamage : 0;
    tower.range = build_kind == HexBuildKind::Defense ? kHexDefenseRange : 0;
    tower.production = -1;
    tower.training = -1;
    tower.remaining = 0;
    tower.research_branch = -1;

    if (build_kind == HexBuildKind::Barracks) {
        if (has_tower_in_region(seat, -1)) return PlayResult::TowerLimit;
        if (!in_home_region(seat, cell)) return PlayResult::BadPlacement;
        if (!can_build_on(map_.at(cell)) || cell_occupied(cell)) {
            return PlayResult::BadPlacement;
        }
        tower.site_id = -1;
        add_log("重建家园兵营（下个自己回合完工）");
    } else {
        int site_id = -1;
        for (int i = 0; i < 9; ++i) {
            if (sites_[static_cast<std::size_t>(i)].owner == seat &&
                in_site_region(i, cell)) {
                site_id = i;
                break;
            }
        }
        if (site_id < 0) return PlayResult::BadPlacement;
        if (has_tower_in_region(seat, site_id)) return PlayResult::TowerLimit;
        if (!can_build_on(map_.at(cell)) || cell_occupied(cell)) {
            return PlayResult::BadPlacement;
        }
        tower.site_id = site_id;
        add_log("建造据点塔（下个自己回合完工）");
    }
    // 只有所有校验都通过后才分配稳定 id，拒绝指令不会漂移 id / 改变状态。
    tower.id = next_tower_id_++;
    towers_.push_back(tower);
    player_state.wallet -= cost;
    mark_contested();
    ++revision_;
    return PlayResult::Ok;
}

PlayResult HexMatch::build_arrow(int seat, Axial cell) {
    return build(seat, static_cast<int>(HexBuildKind::Defense), cell);
}

PlayResult HexMatch::build_barracks(int seat, Axial cell) {
    return build(seat, static_cast<int>(HexBuildKind::Barracks), cell);
}

bool HexMatch::start_job(HexTower& tower, int card) {
    if (tower.training >= 0 || tower.research_branch >= 0 || !tower.ready) return false;
    if (!is_production_card(card)) return false;
    const std::vector<int> choices = production_choices_for(tower.kind, tower.owner);
    if (std::find(choices.begin(), choices.end(), card) == choices.end()) return false;

    HexPlayer& player_state = players_[static_cast<std::size_t>(tower.owner)];
    if (player_state.eliminated) return false;
    // 同一张具体卡型：手牌 / 牌库 / 待发队列中已有则不再生产。
    for (const int hand : player_state.hand) {
        if (hand == card) return false;
    }
    for (const HexCard& deck : player_state.deck) {
        if (deck.id == card) return false;
    }
    // 同卡型同时只能有一个在建 job（普通兵的进化形态仍复用 40 / 41）。
    for (const HexTower& other : towers_) {
        if (other.id == tower.id || other.owner != tower.owner) continue;
        if (other.training == card) return false;
    }
    if (is_hero_card(card)) {
        int in_flight = 0;
        for (const HexTower& other : towers_) {
            if (other.owner != tower.owner) continue;
            if (is_hero_card(other.training)) ++in_flight;
        }
        if (player_state.hero_quota - in_flight <= 0) return false;
    }
    tower.training = card;
    tower.remaining = production_turns_for(card);
    return true;
}

bool HexMatch::start_next_job(HexTower& tower) {
    if (tower.production < 0) return false;
    return start_job(tower, tower.production);
}

void HexMatch::finish_job(std::size_t tower_index) {
    if (tower_index >= towers_.size()) return;
    const int card = towers_[tower_index].training;
    if (card < 0) return;
    HexTower& tower = towers_[tower_index];
    const int owner = tower.owner;
    tower.training = -1;
    tower.remaining = 0;
    HexPlayer& player_state = players_[static_cast<std::size_t>(owner)];
    if (is_hero_card(card)) {
        player_state.hero_quota = std::max(0, player_state.hero_quota - 1);
    }
    grant_card(owner, card);
    // 公开日志不暴露对手抽到的具体非事件卡；只说明生产完成。
    add_log("生产完成：一张卡已加入所有者手牌/待发队列");
    const std::uint16_t id = tower.id;
    // 循环生产：若同型已不在手牌/牌库，立刻开始下一轮；否则等玩家用掉再开。
    for (std::size_t i = 0; i < towers_.size(); ++i) {
        if (towers_[i].id == id) {
            (void)start_next_job(towers_[i]);
            break;
        }
    }
}

void HexMatch::start_pending_jobs(int seat) {
    if (seat < 0 || seat >= kHexPlayers) return;
    for (HexTower& tower : towers_) {
        if (tower.owner != seat || !tower.ready) continue;
        if (tower.training >= 0 || tower.research_branch >= 0) continue;
        if (tower.production < 0) continue;
        (void)start_next_job(tower);
    }
}

void HexMatch::resolve_production_and_research(int seat) {
    std::vector<std::uint16_t> ids;
    for (const HexTower& tower : towers_) {
        if (tower.owner == seat) ids.push_back(tower.id);
    }
    // 研究先结算：本回合新完成的形态会用于本回合刚完成的卡牌。
    for (const std::uint16_t id : ids) {
        int index = -1;
        for (std::size_t i = 0; i < towers_.size(); ++i) {
            if (towers_[i].id == id) {
                index = static_cast<int>(i);
                break;
            }
        }
        if (index < 0) continue;
        HexTower& tower = towers_[static_cast<std::size_t>(index)];
        if (tower.research_branch < 0) continue;
        --tower.remaining;
        if (tower.remaining > 0) continue;
        HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
        const int branch = tower.research_branch;
        if (branch < 2) {
            player_state.spear_form = (branch == 0) ? 1 : 2;
        } else {
            player_state.archer_form = (branch == 2) ? 1 : 2;
        }
        tower.research_branch = -1;
        tower.remaining = 0;
        add_log("进化研究完成：永久形态已解锁");
    }

    for (const std::uint16_t id : ids) {
        int index = -1;
        for (std::size_t i = 0; i < towers_.size(); ++i) {
            if (towers_[i].id == id) {
                index = static_cast<int>(i);
                break;
            }
        }
        if (index < 0) continue;
        HexTower& tower = towers_[static_cast<std::size_t>(index)];
        if (tower.training < 0) continue;
        --tower.remaining;
        if (tower.remaining <= 0) finish_job(static_cast<std::size_t>(index));
    }
    start_pending_jobs(seat);
}

PlayResult HexMatch::choose_production(int seat, std::uint16_t building_id, int card) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    int index = -1;
    for (std::size_t i = 0; i < towers_.size(); ++i) {
        if (towers_[i].id == building_id) {
            index = static_cast<int>(i);
            break;
        }
    }
    if (index < 0) return PlayResult::BadTarget;
    HexTower& tower = towers_[static_cast<std::size_t>(index)];
    if (tower.owner != seat) return PlayResult::BadTarget;
    if (!tower.ready) return PlayResult::BadTarget;
    const std::vector<int> choices = production_choices_for(tower.kind, seat);
    if (std::find(choices.begin(), choices.end(), card) == choices.end()) {
        return PlayResult::BadTarget;
    }
    tower.production = card;
    if (tower.training < 0 && tower.research_branch < 0) {
        (void)start_job(tower, card);
    }
    add_log("设置循环生产");
    ++revision_;
    return PlayResult::Ok;
}

PlayResult HexMatch::demolish(int seat, std::uint16_t building_id) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    int index = -1;
    for (std::size_t i = 0; i < towers_.size(); ++i) {
        if (towers_[i].id == building_id) {
            index = static_cast<int>(i);
            break;
        }
    }
    if (index < 0) return PlayResult::BadTarget;
    HexTower& tower = towers_[static_cast<std::size_t>(index)];
    if (tower.owner != seat) return PlayResult::BadTarget;
    const int price = tower.kind == static_cast<int>(HexBuildKind::Barracks)
                          ? kHexBarracksCost
                          : kHexTowerCost;
    const int refund = price / 2;
    players_[static_cast<std::size_t>(seat)].wallet += refund;
    add_log("拆除建筑：返还 " + std::to_string(refund) + " 资源（工作已取消）");
    remove_tower_at(static_cast<std::size_t>(index));
    mark_contested();
    ++revision_;
    return PlayResult::Ok;
}

PlayResult HexMatch::discard(int seat, int slot) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    if (slot < 0 || slot >= kHexHandSize) return PlayResult::BadSlot;
    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (!player_state.hand_cards[static_cast<std::size_t>(slot)].valid()) {
        return PlayResult::BadSlot;
    }
    if (player_state.discarded_this_turn) return PlayResult::Cooldown;
    // 弃掉的牌不回牌库、不触发返还；英雄配额已在生产时消耗，也不返还。
    player_state.hand[static_cast<std::size_t>(slot)] = -1;
    player_state.hand_cards[static_cast<std::size_t>(slot)] = HexCard{};
    player_state.discarded_this_turn = true;
    refill_hand_slot(seat, slot);
    start_pending_jobs(seat);
    add_log("弃牌并补抽一张");
    ++revision_;
    return PlayResult::Ok;
}

PlayResult HexMatch::start_evolution(int seat, std::uint16_t building_id, int branch) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    if (branch < 0 || branch > 3) return PlayResult::BadSlot;
    int index = -1;
    for (std::size_t i = 0; i < towers_.size(); ++i) {
        if (towers_[i].id == building_id) {
            index = static_cast<int>(i);
            break;
        }
    }
    if (index < 0) return PlayResult::BadTarget;
    HexTower& tower = towers_[static_cast<std::size_t>(index)];
    if (tower.owner != seat) return PlayResult::BadTarget;
    if (tower.kind != static_cast<int>(HexBuildKind::Evolution)) {
        return PlayResult::EvolutionUnavailable;
    }
    if (!tower.ready || tower.research_branch >= 0 || tower.training >= 0) {
        return PlayResult::EvolutionUnavailable;
    }
    if (!evolution_branch_available(seat, branch)) return PlayResult::EvolutionUnavailable;
    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (player_state.wallet < kHexEvolutionCost) return PlayResult::NotEnoughResources;
    player_state.wallet -= kHexEvolutionCost;
    tower.research_branch = branch;
    tower.remaining = 1;
    add_log("开始进化研究：下个自己回合完成，永久生效");
    ++revision_;
    return PlayResult::Ok;
}

PlayResult HexMatch::evolve(int seat, int branch) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    if (branch < 0 || branch > 3) return PlayResult::BadSlot;
    for (const HexTower& tower : towers_) {
        if (tower.owner != seat) continue;
        if (tower.kind != static_cast<int>(HexBuildKind::Evolution)) continue;
        if (!tower.ready || tower.research_branch >= 0 || tower.training >= 0) continue;
        return start_evolution(seat, tower.id, branch);
    }
    return PlayResult::EvolutionUnavailable;
}

PlayResult HexMatch::move_squad(int seat, std::uint16_t squad_id, Axial cell) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    const int index = squad_index(seat, squad_id);
    if (index < 0) return PlayResult::NoSquad;

    HexSquad& squad = squads_[static_cast<std::size_t>(index)];
    if (!squad.ready) return PlayResult::SquadUnavailable;
    if (squad.ap <= 0) return PlayResult::SquadUnavailable;
    if (cell == squad.pos) return PlayResult::BadTarget;
    if (!map_.passable(cell)) return PlayResult::BadTarget;
    if (cell_blocked(cell)) return PlayResult::BadTarget;

    const std::vector<MoveOption> options = compute_moves(squad);
    int cost = -1;
    for (const MoveOption& option : options) {
        if (option.cell == cell) {
            cost = option.cost;
            break;
        }
    }
    if (cost < 0 || cost > squad.ap) return PlayResult::BadTarget;

    const HexSearch search = search_from(squad.pos, squad.ap, squad_id);
    const std::vector<Axial> path = backtrack(search, squad.pos, cell);
    if (path.empty() || path.back() != cell) return PlayResult::BadTarget;

    // 逐格结算：付 AP → 陷阱 → 事件；只对仍存活且还有 AP 的部队继续。
    for (std::size_t step = 1; step < path.size(); ++step) {
        const int live_index = squad_index(seat, squad_id);
        if (live_index < 0) break;
        HexSquad& live = squads_[static_cast<std::size_t>(live_index)];
        const int step_cost = hex_terrain_cost(map_.at(path[step]));
        if (live.ap < step_cost) break;
        live.ap -= step_cost;
        live.pos = path[step];
        trigger_ground_trap(live);
        if (squad_index(seat, squad_id) < 0) break;
        for (const HexEventCell& event : events_) {
            if (!event.used && event.cell == path[step]) {
                const int event_index = squad_index(seat, squad_id);
                if (event_index >= 0) {
                    trigger_event(squads_[static_cast<std::size_t>(event_index)]);
                }
                break;
            }
        }
        const int after = squad_index(seat, squad_id);
        if (after < 0 || squads_[static_cast<std::size_t>(after)].ap <= 0) break;
    }

    mark_contested();
    ++revision_;
    return PlayResult::Ok;
}

PlayResult HexMatch::attack(int seat, std::uint16_t squad_id, Axial cell) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    const int index = squad_index(seat, squad_id);
    if (index < 0) return PlayResult::NoSquad;

    HexSquad& squad = squads_[static_cast<std::size_t>(index)];
    if (!squad.ready) return PlayResult::SquadUnavailable;
    if (!squad.can_attack) return PlayResult::SquadUnavailable;
    if (squad.ap < kHexAttackCost) return PlayResult::SquadUnavailable;

    int target_squad = squad_index_at(cell);
    if (target_squad >= 0 && squads_[static_cast<std::size_t>(target_squad)].owner == seat) {
        target_squad = -1;
    }
    int target_tower = -1;
    int target_core = -1;
    if (target_squad < 0) {
        const int tower_index = tower_index_at(cell);
        if (tower_index >= 0 && towers_[static_cast<std::size_t>(tower_index)].owner != seat) {
            target_tower = tower_index;
        }
    }
    if (target_squad < 0 && target_tower < 0) {
        int core_owner = -1;
        if (core_at(cell, core_owner) && core_owner != seat) target_core = core_owner;
    }
    if (target_squad < 0 && target_tower < 0 && target_core < 0) return PlayResult::BadTarget;
    if (!squad_in_attack_range(squad, cell)) return PlayResult::BadTarget;

    const int shots = std::max(1, squad.shots);
    const int damage = squad.damage;
    squad.ap -= kHexAttackCost;
    squad.can_attack = false;

    if (target_squad >= 0) {
        const std::uint16_t target_id = squads_[static_cast<std::size_t>(target_squad)].id;
        for (int shot = 0; shot < shots; ++shot) {
            int live_index = -1;
            for (std::size_t i = 0; i < squads_.size(); ++i) {
                if (squads_[i].id == target_id) {
                    live_index = static_cast<int>(i);
                    break;
                }
            }
            if (live_index < 0) break;
            const int per_shot = damage / shots + (shot < damage % shots ? 1 : 0);
            squads_[static_cast<std::size_t>(live_index)].hp -= per_shot;
            if (squads_[static_cast<std::size_t>(live_index)].hp <= 0) {
                remove_squad_at(static_cast<std::size_t>(live_index));
                break;
            }
        }
    } else if (target_tower >= 0) {
        HexTower& tower = towers_[static_cast<std::size_t>(target_tower)];
        tower.hp -= structure_damage(damage);
        if (tower.hp <= 0) remove_tower_at(static_cast<std::size_t>(target_tower));
    } else {
        damage_core(target_core, structure_damage(damage));
    }

    // 行为陷阱：攻击结算后，若攻击者仍在本辖区，扣 2 点生命。
    const HexSquad* attacker = squad_by_id(seat, squad_id);
    if (attacker != nullptr) trigger_behavior_traps(seat, *attacker, cell);

    mark_contested();
    ++revision_;
    return PlayResult::Ok;
}

PlayResult HexMatch::end_turn(int seat) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    fire_towers(seat);
    fire_guards(seat);
    start_capture_attempts(seat);
    mark_contested();
    advance_turn();
    ++revision_;
    return PlayResult::Ok;
}

// ---- 回合流程 --------------------------------------------------------------

void HexMatch::begin_turn(int seat) {
    active_ = seat;
    // 定稿顺序：占领 → 失效效果 → 研究/生产 → 完工 → 收入 → 激活。
    run_capture_checks(seat);
    expire_effects(seat);

    for (HexTower& tower : towers_) {
        if (tower.owner != seat || tower.ready || tower.hp <= 0) continue;
        tower.ready = true;
        tower.hp = tower.max_hp;
    }
    resolve_production_and_research(seat);
    apply_income(seat);
    players_[static_cast<std::size_t>(seat)].discarded_this_turn = false;

    for (HexSquad& squad : squads_) {
        if (squad.owner != seat || squad.hp <= 0) continue;
        squad.ap = squad.max_ap;
        squad.ready = true;
        squad.can_attack = true;
    }
    mark_contested();
}

void HexMatch::apply_income(int seat) {
    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (player_state.eliminated) return;
    if (player_state.turns_taken > 0) {
        const int sites = owned_site_count(seat);
        int towers = 0;
        for (const HexTower& tower : towers_) {
            if (tower.owner != seat || tower.hp <= 0 || !tower.ready) continue;
            if (tower.kind == static_cast<int>(HexBuildKind::Resource)) ++towers;
        }
        const int income = kHexIncomeCore + sites * kHexIncomeSite +
                           towers * kHexIncomeResourceTower;
        player_state.wallet += income;
        player_state.earned += sites * kHexIncomeSite + towers * kHexIncomeResourceTower;
    }
    ++player_state.turns_taken;
}

void HexMatch::expire_effects(int seat) {
    const std::size_t before = seals_.size();
    seals_.erase(std::remove_if(seals_.begin(), seals_.end(),
                                [seat](const HexSeal& seal) { return seal.owner == seat; }),
                 seals_.end());
    if (seals_.size() != before) add_log("封锁到期");
    if (weather_owner_ == seat) {
        weather_owner_ = -1;
        add_log("恶劣天气结束");
    }
}

void HexMatch::run_capture_checks(int seat) {
    for (HexSite& site : sites_) {
        if (site.owner == seat) continue;
        if (site_guarded(site.id)) {
            if (site.capturer == seat) {
                site.capturer = -1;
                site.progress = 0;
            }
            continue;
        }
        if (site.capturer != seat) continue;
        if (!squad_present(site.id, seat)) {
            site.capturer = -1;
            site.progress = 0;
            continue;
        }
        if (hostile_present(site.id, seat)) continue;
        ++site.progress;
        if (site.progress >= kHexCaptureChecks) {
            const int previous = site.owner;
            if (previous >= 0) {
                free_towers_in_site(site.id, previous);
                free_traps_in_site(site.id, previous);
            }
            site.owner = seat;
            site.capturer = -1;
            site.progress = 0;
            add_log("占领资源点 " + std::to_string(site.id));
            if (previous >= 0) refresh_economy(previous);
        }
    }
    refresh_economy(seat);
}

void HexMatch::start_capture_attempts(int seat) {
    for (HexSite& site : sites_) {
        if (site.owner == seat) {
            if (site.capturer == seat) {
                site.capturer = -1;
                site.progress = 0;
            }
            continue;
        }
        if (site_guarded(site.id)) {
            if (site.capturer == seat) {
                site.capturer = -1;
                site.progress = 0;
            }
            continue;
        }
        const bool present = squad_present(site.id, seat);
        const bool hostile = hostile_present(site.id, seat);
        if (present && !hostile) {
            if (site.capturer != seat) {
                site.capturer = seat;
                site.progress = 0;
            }
        } else if (!present && site.capturer == seat) {
            site.capturer = -1;
            site.progress = 0;
        }
    }
}

void HexMatch::spawn_site_guards() {
    const bool only_listed = !config_.guard_sites_override.empty();
    const bool none = only_listed &&
                      std::find(config_.guard_sites_override.begin(),
                                config_.guard_sites_override.end(), -1) !=
                          config_.guard_sites_override.end();
    if (none) return;
    const auto allowed = [&](int site_id) {
        if (!only_listed) return true;
        return std::find(config_.guard_sites_override.begin(),
                         config_.guard_sites_override.end(), site_id) !=
               config_.guard_sites_override.end();
    };
    const auto spawn_guard = [this](int site_id, Axial pos, int card, int hp, int damage,
                                    int range) {
        HexSquad guard;
        guard.id = next_squad_id_++;
        guard.owner = -1;
        guard.card = card;
        guard.form = 0;
        guard.pos = pos;
        guard.hp = hp;
        guard.max_hp = hp;
        guard.damage = damage;
        guard.range = range;
        guard.shots = 1;
        guard.ap = 0;
        guard.max_ap = 0;
        guard.ready = true;
        guard.can_attack = true;
        guard.guard_site = site_id;
        squads_.push_back(guard);
    };

    for (const HexSite& site : sites_) {
        if (!allowed(site.id)) continue;
        const int spear_damage = config_.guard_damage_override >= 0
                                     ? config_.guard_damage_override
                                     : kHexSpearDamage;
        const int archer_damage = config_.guard_damage_override >= 0
                                      ? config_.guard_damage_override
                                      : kHexArcherDamage;
        spawn_guard(site.id, site.center, kHexCardSpear, kHexSpearHp, spear_damage,
                    kHexSpearRange);
        if (site.size != SiteSize::Large) continue;
        const Axial archer_pos = guard_archer_position(map_, site.center);
        if (archer_pos == site.center || !map_.passable(archer_pos) ||
            cell_occupied(archer_pos)) {
            continue;
        }
        spawn_guard(site.id, archer_pos, kHexCardArcher, kHexArcherHp, archer_damage,
                    kHexArcherRange);
    }
}

void HexMatch::fire_guards(int seat) {
    if (seat < 0 || seat >= kHexPlayers) return;
    std::vector<std::uint16_t> guard_ids;
    for (const HexSquad& squad : squads_) {
        if (squad.owner == -1 && squad.guard_site >= 0 && squad.hp > 0) {
            guard_ids.push_back(squad.id);
        }
    }
    std::sort(guard_ids.begin(), guard_ids.end());

    for (const std::uint16_t guard_id : guard_ids) {
        const int guard_index = squad_index(-1, guard_id);
        if (guard_index < 0) continue;
        const HexSquad guard = squads_[static_cast<std::size_t>(guard_index)];
        if (guard.guard_site < 0 || guard.guard_site >= 9) continue;

        int best = -1;
        int best_distance = INT_MAX;
        std::uint16_t best_id = 0;
        const bool ranged = guard.range > 1;
        for (std::size_t i = 0; i < squads_.size(); ++i) {
            const HexSquad& squad = squads_[i];
            if (squad.owner != seat || squad.hp <= 0) continue;
            if (!in_site_region(guard.guard_site, squad.pos)) continue;
            const int distance = hex_distance(guard.pos, squad.pos);
            if (ranged) {
                const int range = hex_effective_range(map_, guard.pos, squad.pos,
                                                      effective_ranged_range(guard.range));
                if (distance > range) continue;
                if (!hex_has_clear_shot(map_, guard.pos, squad.pos)) continue;
            } else if (distance > 1) {
                continue;
            }
            if (distance < best_distance ||
                (distance == best_distance && squad.id < best_id)) {
                best = static_cast<int>(i);
                best_distance = distance;
                best_id = squad.id;
            }
        }
        if (best < 0) continue;
        damage_squad(static_cast<std::size_t>(best), guard.damage);
    }
}

void HexMatch::fire_towers(int seat) {
    for (std::size_t tower_index = 0; tower_index < towers_.size(); ++tower_index) {
        const HexTower& tower = towers_[tower_index];
        if (tower.owner != seat || !tower.ready || tower.hp <= 0) continue;
        if (tower.kind != static_cast<int>(HexBuildKind::Defense)) continue;

        int best = -1;
        int best_distance = INT_MAX;
        int best_owner = kHexPlayers;
        std::uint16_t best_id = 0;
        for (std::size_t i = 0; i < squads_.size(); ++i) {
            const HexSquad& squad = squads_[i];
            if (squad.hp <= 0 || squad.owner == seat) continue;
            const int distance = hex_distance(tower.pos, squad.pos);
            if (distance > effective_ranged_range(tower.range)) continue;
            if (!hex_has_clear_shot(map_, tower.pos, squad.pos)) continue;
            if (distance < best_distance ||
                (distance == best_distance &&
                 (squad.owner < best_owner ||
                  (squad.owner == best_owner && squad.id < best_id)))) {
                best = static_cast<int>(i);
                best_distance = distance;
                best_owner = squad.owner;
                best_id = squad.id;
            }
        }
        if (best < 0) continue;
        squads_[static_cast<std::size_t>(best)].hp -= tower.damage;
        if (squads_[static_cast<std::size_t>(best)].hp <= 0) {
            remove_squad_at(static_cast<std::size_t>(best));
        }
    }
}

void HexMatch::advance_turn() {
    if (finished_) return;
    for (int step = 1; step <= kHexPlayers; ++step) {
        const int next = (turn_index_ + step) % kHexPlayers;
        const bool wrapped = next <= turn_index_;
        const int seat = order_[static_cast<std::size_t>(next)];
        if (players_[static_cast<std::size_t>(seat)].eliminated) continue;
        if (wrapped) {
            if (round_ >= last_round_) {
                finish_match(-1);
                return;
            }
            ++round_;
        }
        turn_index_ = next;
        begin_turn(seat);
        return;
    }
    finish_match(active_);
}

void HexMatch::finish_match(int result) {
    winner_ = result;
    finished_ = true;
    active_ = -1;
}

void HexMatch::resolve_alive() {
    if (finished_) return;
    int alive = 0;
    int survivor = -1;
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        if (!players_[static_cast<std::size_t>(seat)].eliminated) {
            ++alive;
            survivor = seat;
        }
    }
    if (alive <= 1) finish_match(alive == 1 ? survivor : -1);
}

// ---- 伤害 / 淘汰 -----------------------------------------------------------

void HexMatch::damage_core(int seat, int amount) {
    if (seat < 0 || seat >= kHexPlayers) return;
    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (player_state.eliminated) return;
    player_state.hp -= amount;
    if (player_state.hp <= 0) {
        player_state.hp = 0;
        eliminate(seat);
        resolve_alive();
    }
}

void HexMatch::damage_squad(std::size_t index, int amount) {
    if (index >= squads_.size()) return;
    squads_[index].hp -= amount;
    if (squads_[index].hp <= 0) remove_squad_at(index);
}

void HexMatch::damage_tower(std::size_t index, int amount) {
    if (index >= towers_.size()) return;
    towers_[index].hp -= amount;
    if (towers_[index].hp <= 0) remove_tower_at(index);
}

void HexMatch::eliminate(int seat) {
    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (player_state.eliminated) return;
    player_state.eliminated = true;
    player_state.hp = 0;
    player_state.territory = 0;
    player_state.hand = {-1, -1, -1};
    player_state.hand_cards = {};
    player_state.deck.clear();

    squads_.erase(std::remove_if(squads_.begin(), squads_.end(),
                                 [seat](const HexSquad& squad) { return squad.owner == seat; }),
                  squads_.end());
    towers_.erase(std::remove_if(towers_.begin(), towers_.end(),
                                 [seat](const HexTower& tower) { return tower.owner == seat; }),
                  towers_.end());
    traps_.erase(std::remove_if(traps_.begin(), traps_.end(),
                                [seat](const HexTrap& trap) { return trap.owner == seat; }),
                 traps_.end());
    seals_.erase(std::remove_if(seals_.begin(), seals_.end(),
                                [seat](const HexSeal& seal) { return seal.owner == seat; }),
                 seals_.end());
    if (weather_owner_ == seat) weather_owner_ = -1;
    for (HexSite& site : sites_) {
        if (site.owner == seat) site.owner = -1;
        if (site.capturer == seat) {
            site.capturer = -1;
            site.progress = 0;
        }
    }
    add_log("席位 " + std::to_string(seat) + " 被淘汰");
    mark_contested();
}

void HexMatch::remove_squad_at(std::size_t index) {
    if (index >= squads_.size()) return;
    const HexSquad squad = squads_[index];
    squads_.erase(squads_.begin() + static_cast<std::ptrdiff_t>(index));
    if (squad.owner < 0 || squad.owner >= kHexPlayers) return;
    HexPlayer& owner = players_[static_cast<std::size_t>(squad.owner)];
    if (owner.eliminated) return;
    // 速射弓手死亡：只触发作者写明的死亡效果；原卡永不回牌库。
    if (squad.card == kHexCardArcher && squad.form == 2) {
        owner.wallet += 1;
        add_log("速射弓手阵亡：其所有者获得 1 资源");
    }
}

void HexMatch::remove_tower_at(std::size_t index) {
    if (index >= towers_.size()) return;
    towers_.erase(towers_.begin() + static_cast<std::ptrdiff_t>(index));
}

// ---- 经济 / 手牌 -----------------------------------------------------------

void HexMatch::refresh_economy(int seat) {
    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (player_state.eliminated) {
        player_state.territory = 0;
        player_state.passive_unlocked = false;
        player_state.evolution_unlocked = false;
        return;
    }
    player_state.territory = kHexHomeTerritory + owned_site_count(seat);
    player_state.passive_unlocked = false;
    player_state.evolution_unlocked = false;
}

// ---- 占领 / 塔辅助 ---------------------------------------------------------

std::vector<int> HexMatch::presence_factions(int site_id) const {
    std::vector<int> factions;
    if (site_id < 0 || site_id >= 9) return factions;
    std::array<bool, kHexPlayers> seen{};
    const Axial center = sites_[static_cast<std::size_t>(site_id)].center;
    for (const HexSquad& squad : squads_) {
        if (squad.hp <= 0 || squad.owner < 0 || squad.owner >= kHexPlayers) continue;
        if (hex_distance(squad.pos, center) > kHexSiteRadius) continue;
        seen[static_cast<std::size_t>(squad.owner)] = true;
    }
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        if (seen[static_cast<std::size_t>(seat)]) factions.push_back(seat);
    }
    return factions;
}

bool HexMatch::squad_present(int site_id, int seat) const {
    if (site_id < 0 || site_id >= 9) return false;
    const Axial center = sites_[static_cast<std::size_t>(site_id)].center;
    for (const HexSquad& squad : squads_) {
        if (squad.owner == seat && squad.hp > 0 &&
            hex_distance(squad.pos, center) <= kHexSiteRadius) {
            return true;
        }
    }
    return false;
}

bool HexMatch::hostile_present(int site_id, int seat) const {
    if (site_id < 0 || site_id >= 9) return false;
    const Axial center = sites_[static_cast<std::size_t>(site_id)].center;
    for (const HexSquad& squad : squads_) {
        if (squad.owner != seat && squad.hp > 0 &&
            hex_distance(squad.pos, center) <= kHexSiteRadius) {
            return true;
        }
    }
    return false;
}

void HexMatch::free_towers_in_site(int site_id, int owner) {
    if (site_id < 0 || site_id >= 9) return;
    towers_.erase(std::remove_if(towers_.begin(), towers_.end(),
                                 [&](const HexTower& tower) {
                                     return tower.owner == owner && tower.site_id == site_id;
                                 }),
                  towers_.end());
}

void HexMatch::free_traps_in_site(int site_id, int owner) {
    if (site_id < 0 || site_id >= 9) return;
    traps_.erase(std::remove_if(traps_.begin(), traps_.end(),
                                [&](const HexTrap& trap) {
                                    return trap.owner == owner && trap.scope_site == site_id;
                                }),
                 traps_.end());
}

void HexMatch::mark_contested() {
    for (HexSite& site : sites_) {
        const std::vector<int> factions = presence_factions(site.id);
        if (site.capturer >= 0 &&
            std::find(factions.begin(), factions.end(), site.capturer) == factions.end()) {
            site.capturer = -1;
            site.progress = 0;
        }
        site.contested = factions.size() >= 2;
    }
}

// ---- 私有查询 --------------------------------------------------------------

int HexMatch::tower_index_at(Axial cell) const {
    for (std::size_t i = 0; i < towers_.size(); ++i) {
        if (towers_[i].pos == cell && towers_[i].hp > 0) return static_cast<int>(i);
    }
    return -1;
}

int HexMatch::squad_index_at(Axial cell) const {
    for (std::size_t i = 0; i < squads_.size(); ++i) {
        if (squads_[i].pos == cell && squads_[i].hp > 0) return static_cast<int>(i);
    }
    return -1;
}

bool HexMatch::core_at(Axial cell, int& owner) const {
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        const HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
        if (player_state.eliminated || player_state.hp <= 0) continue;
        if (player_state.core == cell) {
            owner = seat;
            return true;
        }
    }
    return false;
}

int HexMatch::structure_damage(int raw) const {
    const int permille = overtime() ? kHexOvertimeStructureDamagePermille
                                    : kHexStructureDamagePermille;
    return raw * permille / 1000;
}

// ---- 部署效果 / 陷阱 / 事件 ------------------------------------------------

void HexMatch::apply_deploy_effects(HexSquad& squad) {
    const int seat = squad.owner;
    const std::uint16_t id = squad.id;
    const auto heal_adjacent = [&](int amount) {
        for (HexSquad& other : squads_) {
            if (other.id == id || other.owner != seat || other.hp <= 0) continue;
            if (hex_distance(other.pos, squad.pos) > 1) continue;
            other.hp = std::min(other.max_hp, other.hp + amount);
        }
    };
    if (squad.card == kHexCardHeroGuard) {
        heal_adjacent(2);
        add_log("守卫英雄部署：相邻友军回复 2 生命");
    } else if (squad.card == kHexCardSpear && squad.form == 1) {
        heal_adjacent(1);
        add_log("守卫长矛部署：相邻友军回复 1 生命");
    } else if (squad.card == kHexCardHeroSupply) {
        players_[static_cast<std::size_t>(seat)].wallet += 2;
        add_log("补给英雄部署：+2 资源");
    }
}

void HexMatch::trigger_ground_trap(HexSquad& squad) {
    const int trap_index = trap_index_at(squad.pos);
    if (trap_index < 0) return;
    const int trap_owner = traps_[static_cast<std::size_t>(trap_index)].owner;
    if (trap_owner == squad.owner) return;
    const int card = traps_[static_cast<std::size_t>(trap_index)].card;
    const std::uint16_t squad_id = squad.id;
    const int squad_owner = squad.owner;

    if (card == kHexCardTrapGeo) {
        traps_.erase(traps_.begin() + static_cast<std::ptrdiff_t>(trap_index));
        const int index = squad_index(squad_owner, squad_id);
        if (index < 0) return;
        add_log("地理陷阱触发：2 点伤害");
        damage_squad(static_cast<std::size_t>(index), 2);
    } else if (card == kHexCardTrapJudgment) {
        traps_.erase(traps_.begin() + static_cast<std::ptrdiff_t>(trap_index));
        const int roll = roll_event_d20();
        const int index = squad_index(squad_owner, squad_id);
        if (index < 0) return;
        if (roll >= 11) {
            squads_[static_cast<std::size_t>(index)].ap =
                std::max(0, squads_[static_cast<std::size_t>(index)].ap - 1);
            add_log("判定陷阱：d20=" + std::to_string(roll) + "，扣 1 AP");
        } else {
            add_log("判定陷阱：d20=" + std::to_string(roll) + "，未生效");
        }
    }
    // 行为陷阱不在踏入时触发（只在辖区攻击后触发）。
}

void HexMatch::trigger_behavior_traps(int attacker_seat, const HexSquad& attacker,
                                      Axial attack_cell) {
    (void)attack_cell;
    const std::uint16_t attacker_id = attacker.id;
    const Axial attacker_pos = attacker.pos;
    std::vector<std::uint16_t> triggered;
    for (const HexTrap& trap : traps_) {
        if (trap.card != kHexCardTrapBehavior) continue;
        if (trap.owner == attacker_seat) continue;
        const bool in_scope =
            trap.scope_site >= 0
                ? in_site_region(trap.scope_site, attacker_pos)
                : in_home_region(trap.owner, attacker_pos);
        if (in_scope) triggered.push_back(trap.id);
    }
    for (const std::uint16_t trap_id : triggered) {
        const int index = squad_index(attacker_seat, attacker_id);
        if (index < 0) return;
        for (std::size_t i = 0; i < traps_.size(); ++i) {
            if (traps_[i].id != trap_id) continue;
            traps_.erase(traps_.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
        add_log("行为陷阱触发：2 点伤害");
        damage_squad(static_cast<std::size_t>(index), 2);
    }
}

void HexMatch::trigger_event(HexSquad& squad) {
    for (HexEventCell& event : events_) {
        if (event.used || event.cell != squad.pos) continue;
        event.used = true;
        const std::uint16_t squad_id = squad.id;
        const int owner = squad.owner;
        const int roll = roll_event_d20();
        if (roll <= 4) {
            players_[static_cast<std::size_t>(owner)].wallet += 2;
            add_log("事件 d20=" + std::to_string(roll) + "：路边补给 +2 资源（无卡牌）");
        } else if (roll <= 8) {
            grant_card(owner, kHexCardMarch);
            add_log("事件 d20=" + std::to_string(roll) + "：获得免费「行军」");
        } else if (roll <= 15) {
            grant_card(owner, kHexCardSupply);
            add_log("事件 d20=" + std::to_string(roll) + "：获得免费「补给」");
        } else {
            grant_card(owner, kHexCardFieldRepair);
            add_log("事件 d20=" + std::to_string(roll) + "：获得免费「战地维修」");
        }
        (void)squad_id;
        return;
    }
}

void HexMatch::roll_event(HexSquad& squad) { trigger_event(squad); }

void HexMatch::add_log(std::string line) {
    if (log_.size() >= kLogCap) log_.erase(log_.begin());
    log_.push_back(std::move(line));
}

int HexMatch::roll_event_d20() {
    if (config_.event_roll_override >= 1 && config_.event_roll_override <= 20) {
        return config_.event_roll_override;
    }
    return roll_d20(event_rng_);
}

// ---- 确定性签名 ------------------------------------------------------------

std::string HexMatch::debug_signature() const {
    std::string out;
    out.reserve(4096);
    const auto add = [&](const std::string& value) { out += value; };
    add("started=" + std::to_string(started_ ? 1 : 0));
    add(";finished=" + std::to_string(finished_ ? 1 : 0));
    add(";winner=" + std::to_string(winner_));
    add(";active=" + std::to_string(active_));
    add(";round=" + std::to_string(round_));
    add(";rev=" + std::to_string(revision_));
    add(";weather=" + std::to_string(weather_owner_));
    add(";order=");
    for (const int seat : order_) add(std::to_string(seat) + ",");
    add(";rolls=");
    for (const InitiativeRoll& roll : rolls_) {
        add(std::to_string(roll.player) + ":" + std::to_string(roll.a) + ":" +
            std::to_string(roll.b) + ":" + std::to_string(roll.total) + ",");
    }
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        const HexPlayer& p = players_[static_cast<std::size_t>(seat)];
        add(";p" + std::to_string(seat) + "=" + std::to_string(p.color) + ":" +
            std::to_string(p.hp) + ":" + std::to_string(p.wallet) + ":" +
            std::to_string(p.earned) + ":" + std::to_string(p.territory) + ":" +
            std::to_string(p.spear_form) + ":" + std::to_string(p.archer_form) + ":" +
            std::to_string(p.turns_taken) + ":" + std::to_string(p.hero_quota) + ":" +
            std::to_string(p.eliminated ? 1 : 0));
        add(":hand");
        for (const HexCard& card : p.hand_cards) {
            add("," + std::to_string(card.id) + "/" + std::to_string(card.form) + "/" +
                std::to_string(card.hp) + "/" + std::to_string(card.damage));
        }
        add(":deck");
        for (const HexCard& card : p.deck) add("," + std::to_string(card.id));
    }
    for (const HexSquad& squad : squads_) {
        add(";s" + std::to_string(squad.id) + "=" + std::to_string(squad.owner) + ":" +
            std::to_string(squad.card) + ":" + std::to_string(squad.form) + ":" +
            std::to_string(squad.pos.q) + "," + std::to_string(squad.pos.r) + ":" +
            std::to_string(squad.hp) + ":" + std::to_string(squad.ap) + ":" +
            std::to_string(squad.ready ? 1 : 0) + std::to_string(squad.can_attack ? 1 : 0) +
            ":" + std::to_string(squad.guard_site));
    }
    for (const HexTower& tower : towers_) {
        add(";t" + std::to_string(tower.id) + "=" + std::to_string(tower.owner) + ":" +
            std::to_string(tower.kind) + ":" + std::to_string(tower.pos.q) + "," +
            std::to_string(tower.pos.r) + ":" + std::to_string(tower.hp) + ":" +
            std::to_string(tower.ready ? 1 : 0) + ":" + std::to_string(tower.production) +
            ":" + std::to_string(tower.training) + ":" + std::to_string(tower.remaining) +
            ":" + std::to_string(tower.research_branch));
    }
    for (const HexTrap& trap : traps_) {
        add(";x" + std::to_string(trap.id) + "=" + std::to_string(trap.owner) + ":" +
            std::to_string(trap.card) + ":" + std::to_string(trap.pos.q) + "," +
            std::to_string(trap.pos.r) + ":" + std::to_string(trap.scope_site));
    }
    for (const HexSite& site : sites_) {
        add(";c" + std::to_string(site.id) + "=" + std::to_string(site.owner) + ":" +
            std::to_string(site.capturer) + ":" + std::to_string(site.progress) + ":" +
            std::to_string(site.contested ? 1 : 0) + ":" +
            std::to_string(site.size == SiteSize::Small ? 1 : 2) + ":" +
            std::to_string(site.income) + ":" + std::to_string(guards_remaining(site.id)));
    }
    for (const HexEventCell& event : events_) {
        add(";e" + std::to_string(event.cell.q) + "," + std::to_string(event.cell.r) + ":" +
            std::to_string(event.used ? 1 : 0));
    }
    add(";seals=");
    for (const HexSeal& seal : seals_) {
        add(std::to_string(seal.owner) + "@" + std::to_string(seal.cell.q) + "," +
            std::to_string(seal.cell.r) + ";");
    }
    add(";log=" + std::to_string(log_.size()));
    return out;
}

}  // namespace kingdom_fight::rts::hex
