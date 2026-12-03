#include "rts/hex_match.h"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdlib>
#include <queue>
#include <string>
#include <utility>

namespace kingdom_fight::rts::hex {
namespace {

constexpr int kMapCells = kHexCols * kHexRows;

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
constexpr std::array<std::array<int, 2>, kHexPlayers> kCoreOffsets{{
    {3, 3}, {21, 3}, {3, 15}, {21, 15},
}};

// 物理对称：奇数行右移半格，镜像轴 x=12.5 → 7 的镜像为 18。
// 前四个是靠近各家基地的角位据点（小点）；后五个是中央/边中大点。
constexpr std::array<std::array<int, 2>, 9> kSiteOffsets{{
    {7, 6}, {18, 6}, {7, 12}, {18, 12}, {12, 3}, {12, 15}, {3, 9}, {21, 9}, {12, 9},
}};

// 大点的弓兵守军放在中心旁边。规则：取离地图中心最近的可通行邻居，
// 平手按行优先，保证左右/上下大点镜像后站位同样偏向地图中央，对近邻基地公平。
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
    return index < terrain.size() && terrain[index] == 0;
}

std::uint8_t HexMap::at(Axial cell) const {
    if (!in_bounds(cell)) return 1;
    const auto offset = axial_to_offset(cell);
    const std::size_t index = static_cast<std::size_t>(offset[1] * cols + offset[0]);
    return index < terrain.size() ? terrain[index] : 1;
}

void HexMap::set(Axial cell, std::uint8_t value) {
    if (!in_bounds(cell)) return;
    const auto offset = axial_to_offset(cell);
    const std::size_t index = static_cast<std::size_t>(offset[1] * cols + offset[0]);
    if (index < terrain.size()) terrain[index] = value;
}

HexMap make_default_map() {
    HexMap map;
    map.cols = kHexCols;
    map.rows = kHexRows;
    map.terrain.assign(static_cast<std::size_t>(kMapCells), 0);
    return map;
}

std::vector<HexReach> hex_bfs(const HexMap& map, Axial start, int max_cost,
                              const std::vector<std::uint8_t>& blocked) {
    std::vector<HexReach> out;
    if (max_cost < 0 || !map.passable(start)) return out;
    const int cols = map.cols;
    const int rows = map.rows;
    const std::size_t cells = static_cast<std::size_t>(cols * rows);
    std::vector<int> cost(cells, -1);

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

    std::queue<Axial> frontier;
    cost[static_cast<std::size_t>(index_of(start))] = 0;
    frontier.push(start);
    while (!frontier.empty()) {
        const Axial current = frontier.front();
        frontier.pop();
        const int current_cost = cost[static_cast<std::size_t>(index_of(current))];
        if (current_cost >= max_cost) continue;
        for (const Axial direction : kHexDirections) {
            const Axial next{current.q + direction.q, current.r + direction.r};
            if (!map.passable(next) || blocked_at(next)) continue;
            const std::size_t index = static_cast<std::size_t>(index_of(next));
            if (cost[index] != -1) continue;
            cost[index] = current_cost + 1;
            frontier.push(next);
        }
    }

    out.push_back(HexReach{start, 0});
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            const Axial cell = offset_to_axial(col, row);
            const int distance =
                cost[static_cast<std::size_t>(index_of(cell))];
            if (distance > 0) out.push_back(HexReach{cell, distance});
        }
    }
    // 保持起点在第一位，其余按行优先排序（调用方语义：out[0] 一定是起点）。
    if (out.size() > 1) {
        std::sort(out.begin() + 1, out.end(), [](const HexReach& a, const HexReach& b) {
            return offset_less(a.cell, b.cell);
        });
    }
    return out;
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

    // 分组依据在进入每一层时冻结。组内重掷只决定该组内部的名次。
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

int hex_card_cost(int card) {
    if (card == kHexCardArcher) return kHexArcherCost;
    return kHexSpearCost;
}

bool hex_card_valid(int card) {
    return card == kHexCardSpear || card == kHexCardArcher;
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
        // 契约：四个角位小点 + 五个大点。income 随规模固定为 1 / 2。
        site.size = i < kHexSmallSiteCount ? SiteSize::Small : SiteSize::Large;
        site.income = site.size == SiteSize::Small ? kHexSmallSiteIncome
                                                   : kHexLargeSiteIncome;
        sites_[static_cast<std::size_t>(i)] = site;
    }
    squads_.clear();
    towers_.clear();
    order_ = {0, 1, 2, 3};
    rolls_.clear();
    normal_rounds_ = kHexNormalRounds;
    last_round_ = kHexLastRound;
    round_ = 1;
    turn_index_ = 0;
    active_ = -1;
    winner_ = -2;
    started_ = false;
    finished_ = false;
    revision_ = 0;
    next_squad_id_ = 1;
    next_tower_id_ = 1;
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
    normal_rounds_ = config.normal_rounds;
    last_round_ = config.normal_rounds + config.overtime_rounds;
    round_ = 1;

    for (int seat = 0; seat < kHexPlayers; ++seat) {
        HexPlayer player;
        player.color = colors[static_cast<std::size_t>(seat)];
        player.core = cores_[static_cast<std::size_t>(seat)];
        player.hp = config.core_hp[static_cast<std::size_t>(seat)];
        player.max_hp = player.hp;
        player.wallet = kHexStartWallet;
        player.earned = 0;
        player.territory = kHexHomeTerritory;
        player.passive_unlocked = false;
        player.evolution_unlocked = false;
        player.spear_form = 0;
        player.archer_form = 0;
        player.hand = {-1, -1, -1};
        player.deck = {kHexCardSpear, kHexCardArcher, kHexCardSpear,
                       kHexCardArcher, kHexCardSpear, kHexCardArcher};
        for (int slot = 0; slot < kHexHandSize; ++slot) {
            player.hand[static_cast<std::size_t>(slot)] = player.deck.front();
            player.deck.erase(player.deck.begin());
        }
        player.turns_taken = 0;
        player.eliminated = false;
        players_[static_cast<std::size_t>(seat)] = player;
    }

    // 真正开局才放中立守军：reset()/空闲状态没有守军，重开也不残留。
    spawn_site_guards();

    const InitiativeResult initiative = roll_initiative(config.seed);
    order_ = initiative.order;
    rolls_ = initiative.rolls;

    started_ = true;
    finished_ = false;
    winner_ = -2;
    active_ = -1;
    revision_ = 1;

    // 允许测试 / 快速模式把某个核心初始血量设为 0（仍走同一套淘汰流程）。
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
    // seat = -1 只用于内部查询中立守军；公共入口绝不把 -1 当玩家下标。
    if (seat < -1 || seat >= kHexPlayers) return -1;
    for (std::size_t i = 0; i < squads_.size(); ++i) {
        if (squads_[i].id == id && squads_[i].owner == seat) return static_cast<int>(i);
    }
    return -1;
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
            if (hex_distance(tower.pos, cores_[static_cast<std::size_t>(seat)]) <=
                kHexHomeRadius) {
                return true;
            }
        } else if (in_site_region(site_id, tower.pos)) {
            return true;
        }
    }
    return false;
}

std::vector<Axial> HexMatch::build_cells(int seat) const {
    std::vector<Axial> out;
    if (!started_ || finished_ || active_ != seat) return out;
    if (players_[static_cast<std::size_t>(seat)].wallet < kHexArrowCost) return out;

    const auto add_region = [&](const std::vector<Axial>& cells) {
        for (const Axial cell : cells) {
            if (!map_.passable(cell)) continue;
            if (cell_occupied(cell)) continue;
            out.push_back(cell);
        }
    };

    if (!has_tower_in_region(seat, -1)) add_region(home_cells(seat));
    for (int site_id = 0; site_id < 9; ++site_id) {
        if (sites_[static_cast<std::size_t>(site_id)].owner != seat) continue;
        if (has_tower_in_region(seat, site_id)) continue;
        add_region(hex_range(sites_[static_cast<std::size_t>(site_id)].center,
                             kHexSiteRadius));
    }
    std::sort(out.begin(), out.end(), offset_less);
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<MoveOption> HexMatch::compute_moves(const HexSquad& squad) const {
    std::vector<MoveOption> out;
    if (!map_.in_bounds(squad.pos) || !map_.passable(squad.pos)) return out;
    if (squad.ap <= 0) return out;

    std::vector<std::uint8_t> blocked(static_cast<std::size_t>(kMapCells), 0);
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        const HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
        if (player_state.eliminated || player_state.hp <= 0) continue;
        blocked[static_cast<std::size_t>(cell_index(player_state.core))] = 1;
    }
    for (const HexSquad& other : squads_) {
        if (other.hp <= 0 || other.id == squad.id) continue;
        blocked[static_cast<std::size_t>(cell_index(other.pos))] = 1;
    }
    for (const HexTower& tower : towers_) {
        if (tower.hp <= 0) continue;
        blocked[static_cast<std::size_t>(cell_index(tower.pos))] = 1;
    }

    for (const HexReach& reach : hex_bfs(map_, squad.pos, squad.ap, blocked)) {
        if (reach.cost > 0) out.push_back(MoveOption{reach.cell, reach.cost});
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

std::vector<Axial> HexMatch::compute_targets(const HexSquad& squad) const {
    std::vector<Axial> out;
    if (!squad.can_attack || squad.range < 0) return out;
    for (const HexSquad& other : squads_) {
        if (other.owner == squad.owner || other.hp <= 0) continue;
        if (hex_distance(squad.pos, other.pos) <= squad.range) out.push_back(other.pos);
    }
    for (const HexTower& tower : towers_) {
        if (tower.owner == squad.owner || tower.hp <= 0) continue;
        if (hex_distance(squad.pos, tower.pos) <= squad.range) out.push_back(tower.pos);
    }
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        const HexPlayer& p = players_[static_cast<std::size_t>(seat)];
        if (p.eliminated || p.hp <= 0 || seat == squad.owner) continue;
        if (hex_distance(squad.pos, p.core) <= squad.range) out.push_back(p.core);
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

// ---- 客户端指令 ------------------------------------------------------------

PlayResult HexMatch::validate_common(int seat) const {
    if (!started_) return PlayResult::NotPlaying;
    if (finished_) return PlayResult::MatchOver;
    if (seat < 0 || seat >= kHexPlayers) return PlayResult::NotPlaying;
    if (players_[static_cast<std::size_t>(seat)].eliminated) return PlayResult::NotPlaying;
    if (active_ != seat) return PlayResult::NotYourTurn;
    return PlayResult::Ok;
}

PlayResult HexMatch::deploy(int seat, int slot, Axial cell) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    if (slot < 0 || slot >= kHexHandSize) return PlayResult::BadSlot;

    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    const int card = player_state.hand[static_cast<std::size_t>(slot)];
    if (!hex_card_valid(card)) return PlayResult::BadSlot;
    const int cost = hex_card_cost(card);
    if (player_state.wallet < cost) return PlayResult::NotEnoughResources;

    if (cell == cores_[static_cast<std::size_t>(seat)]) return PlayResult::BadPlacement;
    if (!in_home_region(seat, cell)) return PlayResult::BadPlacement;
    if (!map_.passable(cell) || cell_occupied(cell)) return PlayResult::BadPlacement;

    const int form = card == kHexCardSpear ? player_state.spear_form : player_state.archer_form;
    const DeployedStats stats = stats_for(seat, card, form);

    HexSquad squad;
    squad.id = next_squad_id_++;
    squad.owner = seat;
    squad.card = card;
    squad.form = form;
    squad.pos = cell;
    squad.hp = stats.hp;
    squad.max_hp = stats.hp;
    squad.damage = stats.damage;
    squad.range = stats.range;
    squad.shots = stats.shots;
    squad.ap = 0;  // 本回合部署：下一次自己回合开始才激活
    squad.max_ap = stats.move;
    squad.ready = false;
    squad.can_attack = false;
    squads_.push_back(squad);

    player_state.wallet -= cost;
    discard_hand_slot(seat, slot);
    mark_contested();
    ++revision_;
    return PlayResult::Ok;
}

PlayResult HexMatch::build_arrow(int seat, Axial cell) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    if (players_[static_cast<std::size_t>(seat)].wallet < kHexArrowCost) {
        return PlayResult::NotEnoughResources;
    }
    if (!map_.passable(cell) || cell_occupied(cell)) return PlayResult::BadPlacement;

    int region = -2;
    if (in_home_region(seat, cell)) {
        region = -1;
    } else {
        for (int site_id = 0; site_id < 9; ++site_id) {
            if (sites_[static_cast<std::size_t>(site_id)].owner == seat &&
                in_site_region(site_id, cell)) {
                region = site_id;
                break;
            }
        }
    }
    if (region == -2) return PlayResult::BadPlacement;
    if (has_tower_in_region(seat, region)) return PlayResult::TowerLimit;

    HexTower tower;
    tower.id = next_tower_id_++;
    tower.owner = seat;
    tower.pos = cell;
    tower.max_hp = kHexArrowHp;
    tower.hp = std::max(1, tower.max_hp * kHexTowerSiteHpPercent / 100);
    tower.ready = false;
    tower.range = kHexArrowRange;
    towers_.push_back(tower);

    players_[static_cast<std::size_t>(seat)].wallet -= kHexArrowCost;
    ++revision_;
    return PlayResult::Ok;
}

PlayResult HexMatch::evolve(int seat, int branch) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    if (branch < 0 || branch > 3) return PlayResult::BadSlot;

    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (!player_state.evolution_unlocked) return PlayResult::EvolutionUnavailable;
    const bool spear = branch < 2;
    if (spear && player_state.spear_form != 0) return PlayResult::EvolutionUnavailable;
    if (!spear && player_state.archer_form != 0) return PlayResult::EvolutionUnavailable;
    if (player_state.wallet < kHexEvolutionCost) return PlayResult::NotEnoughResources;

    player_state.wallet -= kHexEvolutionCost;
    const int form = (branch == 0 || branch == 2) ? 1 : 2;
    if (spear) {
        player_state.spear_form = form;
    } else {
        player_state.archer_form = form;
    }
    ++revision_;
    return PlayResult::Ok;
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
    if (cell_occupied(cell)) return PlayResult::BadTarget;

    const std::vector<MoveOption> options = compute_moves(squad);
    int cost = -1;
    for (const MoveOption& option : options) {
        if (option.cell == cell) {
            cost = option.cost;
            break;
        }
    }
    if (cost < 0 || cost > squad.ap) return PlayResult::BadTarget;

    squad.pos = cell;
    squad.ap -= cost;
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
    if (hex_distance(squad.pos, cell) > squad.range) return PlayResult::BadTarget;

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

    const int shots = squad.shots;
    const int damage = squad.damage;
    // 攻击一旦接受：剩余 AP 清零、本回合不能再攻击/移动。
    squad.ap = 0;
    squad.can_attack = false;

    if (target_squad >= 0) {
        const std::uint16_t target_id = squads_[static_cast<std::size_t>(target_squad)].id;
        const int per_shot = shots > 0 ? damage / shots : damage;
        for (int shot = 0; shot < shots; ++shot) {
            int live_index = -1;
            for (std::size_t i = 0; i < squads_.size(); ++i) {
                if (squads_[i].id == target_id) {
                    live_index = static_cast<int>(i);
                    break;
                }
            }
            if (live_index < 0) break;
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

    mark_contested();
    ++revision_;
    return PlayResult::Ok;
}

PlayResult HexMatch::end_turn(int seat) {
    const PlayResult common = validate_common(seat);
    if (common != PlayResult::Ok) return common;
    fire_towers(seat);
    // 当前玩家回合结束：中立守军各攻击一次自己区域内的当前玩家部队。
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
    apply_income(seat);
    run_capture_checks(seat);
    refresh_economy(seat);

    for (HexTower& tower : towers_) {
        if (tower.owner != seat || tower.ready || tower.hp <= 0) continue;
        tower.ready = true;
        tower.hp = tower.max_hp;  // 完工瞬间补满（既有工地语义）
    }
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
        // 口径与 HUD「累计获得」一致：钱包 = 家园 1 + 据点收入之和（小点 1 /
        // 大点 2）；earned = 同一笔据点收入之和（不含家园）。领地仍按实占
        // 据点数，被动/进化的原阈值不变，不另设“据点回合数”计数。
        int site_income = 0;
        for (const HexSite& site : sites_) {
            if (site.owner == seat) site_income += site.income;
        }
        player_state.wallet += kHexHomeTerritory + site_income;
        player_state.earned += site_income;
    }
    ++player_state.turns_taken;
}

void HexMatch::run_capture_checks(int seat) {
    for (HexSite& site : sites_) {
        if (site.owner == seat) continue;
        // 守军存活时区域受保护：既不能开始，也不能完成占领进度。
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
        if (hostile_present(site.id, seat)) continue;  // 有敌对存在：暂停
        ++site.progress;
        if (site.progress >= kHexCaptureChecks) {
            const int previous = site.owner;
            if (previous >= 0) free_towers_in_site(site.id, previous);
            site.owner = seat;
            site.capturer = -1;
            site.progress = 0;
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
        // 受守军保护的区域不得开始占领；残留尝试当场清除。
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
            // 发起者已经完全离开：清除这次尝试。
            site.capturer = -1;
            site.progress = 0;
        }
        // present && hostile：暂停；!present 且 capturer 不是自己：留给对方自己的检查。
    }
}

void HexMatch::spawn_site_guards() {
    // 长矛 / 弓兵守军只在占用牌、数值和站位上不同，其余初始化完全一致。
    // 所有大点都额外配一名弓兵；ID 仍按“长矛 -> 弓兵、资源点顺序”递增。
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
        spawn_guard(site.id, site.center, kHexCardSpear, kHexSpearHp, kHexSpearDamage,
                    kHexSpearRange);
        if (site.size != SiteSize::Large) continue;
        const Axial archer_pos = guard_archer_position(map_, site.center);
        if (archer_pos == site.center || !map_.passable(archer_pos) ||
            cell_occupied(archer_pos)) {
            continue;  // 默认地图不会走到这里；保持守军绝不重叠。
        }
        spawn_guard(site.id, archer_pos, kHexCardArcher, kHexArcherHp, kHexArcherDamage,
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
        for (std::size_t i = 0; i < squads_.size(); ++i) {
            const HexSquad& squad = squads_[i];
            if (squad.owner != seat || squad.hp <= 0) continue;
            // 只打站在该守军所属资源点区域内的当前玩家部队。
            if (!in_site_region(guard.guard_site, squad.pos)) continue;
            const int distance = hex_distance(guard.pos, squad.pos);
            if (distance > guard.range) continue;
            if (distance < best_distance ||
                (distance == best_distance && squad.id < best_id)) {
                best = static_cast<int>(i);
                best_distance = distance;
                best_id = squad.id;
            }
        }
        if (best < 0) continue;
        // 守军各至多攻击一次；伤害走普通兵团路径（可能触发阵亡与牌堆回收）。
        damage_squad(static_cast<std::size_t>(best), guard.damage);
    }
}

void HexMatch::fire_towers(int seat) {
    for (std::size_t tower_index = 0; tower_index < towers_.size(); ++tower_index) {
        const HexTower& tower = towers_[tower_index];
        if (tower.owner != seat || !tower.ready || tower.hp <= 0) continue;

        int best = -1;
        int best_distance = INT_MAX;
        int best_owner = kHexPlayers;
        std::uint16_t best_id = 0;
        for (std::size_t i = 0; i < squads_.size(); ++i) {
            const HexSquad& squad = squads_[i];
            if (squad.hp <= 0 || squad.owner == seat) continue;
            const int distance = hex_distance(tower.pos, squad.pos);
            if (distance > kHexArrowRange) continue;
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
        squads_[static_cast<std::size_t>(best)].hp -= kHexArrowDamage;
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
                finish_match(-1);  // 最后一回合结束仍有多名存活：平局
                return;
            }
            ++round_;
        }
        turn_index_ = next;
        begin_turn(seat);
        return;
    }
    // 只剩当前席位（正常路径不会到这里，因为淘汰时已判胜）。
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

    squads_.erase(std::remove_if(squads_.begin(), squads_.end(),
                                 [seat](const HexSquad& squad) { return squad.owner == seat; }),
                  squads_.end());
    towers_.erase(std::remove_if(towers_.begin(), towers_.end(),
                                 [seat](const HexTower& tower) { return tower.owner == seat; }),
                  towers_.end());
    for (HexSite& site : sites_) {
        if (site.owner == seat) site.owner = -1;
        if (site.capturer == seat) {
            site.capturer = -1;
            site.progress = 0;
        }
    }
    mark_contested();
}

void HexMatch::remove_squad_at(std::size_t index) {
    if (index >= squads_.size()) return;
    const HexSquad squad = squads_[index];
    squads_.erase(squads_.begin() + static_cast<std::ptrdiff_t>(index));
    // 中立守军没有手牌/牌堆，owner=-1 绝不能拿去做 players_ 下标。
    if (squad.owner < 0 || squad.owner >= kHexPlayers) return;
    HexPlayer& owner = players_[static_cast<std::size_t>(squad.owner)];
    if (owner.eliminated) return;
    owner.deck.push_back(squad.card);  // 原始身份回牌堆队尾
    refill_hand(squad.owner);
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
        return;
    }
    player_state.territory = kHexHomeTerritory + owned_site_count(seat);
    if (player_state.territory >= kHexPassiveTerritory &&
        player_state.earned >= kHexPassiveEarned) {
        player_state.passive_unlocked = true;  // 粘性：解锁后永不回退
    }
    if (player_state.territory >= kHexEvolutionTerritory &&
        player_state.earned >= kHexEvolutionEarned) {
        player_state.evolution_unlocked = true;
    }
}

void HexMatch::refill_hand(int seat) {
    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    for (int slot = 0; slot < kHexHandSize; ++slot) {
        if (player_state.hand[static_cast<std::size_t>(slot)] >= 0) continue;
        if (player_state.deck.empty()) return;
        player_state.hand[static_cast<std::size_t>(slot)] = player_state.deck.front();
        player_state.deck.erase(player_state.deck.begin());
    }
}

void HexMatch::discard_hand_slot(int seat, int slot) {
    HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (slot < 0 || slot >= kHexHandSize) return;
    if (player_state.deck.empty()) {
        player_state.hand[static_cast<std::size_t>(slot)] = -1;
        return;
    }
    player_state.hand[static_cast<std::size_t>(slot)] = player_state.deck.front();
    player_state.deck.erase(player_state.deck.begin());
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
                                     return tower.owner == owner &&
                                            in_site_region(site_id, tower.pos);
                                 }),
                  towers_.end());
}

void HexMatch::mark_contested() {
    for (HexSite& site : sites_) {
        const std::vector<int> factions = presence_factions(site.id);
        if (site.capturer >= 0 &&
            std::find(factions.begin(), factions.end(), site.capturer) == factions.end()) {
            // 发起者已经完全没有存活兵团在该区域：当场清除这次尝试。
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

HexMatch::DeployedStats HexMatch::stats_for(int seat, int card, int form) const {
    DeployedStats stats;
    const HexPlayer& player_state = players_[static_cast<std::size_t>(seat)];
    if (card == kHexCardSpear) {
        stats.hp = kHexSpearHp;
        stats.damage = kHexSpearDamage;
        stats.range = kHexSpearRange;
        stats.move = kHexSpearMove;
        stats.shots = 1;
        if (player_state.passive_unlocked) {
            stats.hp = stats.hp * kHexSpearPassiveHpPercent / 100;
        }
        if (form == 1) {
            stats.hp = stats.hp * kHexSpearGuardHpPercent / 100;
            stats.move = kHexSpearGuardMove;
        } else if (form == 2) {
            stats.damage = stats.damage * kHexSpearAssaultDamagePercent / 100;
            stats.move = kHexSpearAssaultMove;
        }
    } else {
        stats.hp = kHexArcherHp;
        stats.damage = kHexArcherDamage;
        stats.range = kHexArcherRange;
        stats.move = kHexArcherMove;
        stats.shots = 1;
        if (player_state.passive_unlocked) {
            stats.range += kHexArcherPassiveRange;
        }
        if (form == 1) {
            stats.range += kHexArcherLongRange;
        } else if (form == 2) {
            stats.shots = 2;
            stats.damage = stats.damage * 4 / 3;  // 两发合计 4/3 伤害
        }
    }
    return stats;
}

// ---- 确定性签名 ------------------------------------------------------------

std::string HexMatch::debug_signature() const {
    std::string out;
    out.reserve(2048);
    const auto add = [&](const std::string& value) { out += value; };
    add("started=" + std::to_string(started_ ? 1 : 0));
    add(";finished=" + std::to_string(finished_ ? 1 : 0));
    add(";winner=" + std::to_string(winner_));
    add(";active=" + std::to_string(active_));
    add(";round=" + std::to_string(round_));
    add(";rev=" + std::to_string(revision_));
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
            std::to_string(p.passive_unlocked ? 1 : 0) +
            std::to_string(p.evolution_unlocked ? 1 : 0) + ":" +
            std::to_string(p.spear_form) + ":" + std::to_string(p.archer_form) + ":" +
            std::to_string(p.turns_taken) + ":" +
            std::to_string(p.eliminated ? 1 : 0));
        add(":hand");
        for (const int card : p.hand) add("," + std::to_string(card));
        add(":deck");
        for (const int card : p.deck) add("," + std::to_string(card));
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
            std::to_string(tower.pos.q) + "," + std::to_string(tower.pos.r) + ":" +
            std::to_string(tower.hp) + ":" + std::to_string(tower.ready ? 1 : 0));
    }
    for (const HexSite& site : sites_) {
        add(";c" + std::to_string(site.id) + "=" + std::to_string(site.owner) + ":" +
            std::to_string(site.capturer) + ":" + std::to_string(site.progress) + ":" +
            std::to_string(site.contested ? 1 : 0) + ":" +
            std::to_string(site.size == SiteSize::Small ? 1 : 2) + ":" +
            std::to_string(site.income) + ":" + std::to_string(guards_remaining(site.id)));
    }
    return out;
}

}  // namespace kingdom_fight::rts::hex
