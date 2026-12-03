// 六角格回合制的规则回归（33×25 / 统一规则）：
//   · 地形 0..7、加权最短路、岩石远程遮挡、高差修正；
//   · 2D20 先攻与并列重掷、seed 确定性；
//   · 部署延迟激活、独立 AP、攻击耗 1 AP 且攻击后仍可移动；
//   · 大小资源点、中立守军、两回合占领与当回合收入；
//   · 钱包 / earned / 粘性被动 / 可回退的进化资格；
//   · 最后存活、加时平局、全 AI 快速对局。
#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <string>
#include <vector>

#include "rts/hex_ai.h"
#include "rts/hex_match.h"
#include "test_framework.h"

namespace {

using kingdom_fight::rts::AiLevel;
using kingdom_fight::rts::PlayResult;
using namespace kingdom_fight::rts::hex;

constexpr int kSiteSmall = 0;  // 左上小点（近 seat 0）
constexpr int kSiteLarge = 6;  // 左上大点（2 守军）

HexMatch make_match(std::array<int, kHexPlayers> core_hp = {1800, 1800, 1800, 1800},
                    std::uint32_t seed = 20261203u, int normal_rounds = 16,
                    int overtime_rounds = 8,
                    std::vector<std::uint8_t> terrain = {}) {
    HexMatch match;
    HexConfig config;
    config.seed = seed;
    config.core_hp = core_hp;
    config.normal_rounds = normal_rounds;
    config.overtime_rounds = overtime_rounds;
    config.terrain_override = std::move(terrain);
    const std::array<int, kHexPlayers> colors{0, 1, 2, 3};
    CHECK(match.start(config, colors));
    return match;
}

std::vector<std::uint8_t> all_plain() {
    return std::vector<std::uint8_t>(static_cast<std::size_t>(kHexCols * kHexRows),
                                     kHexTerrainPlain);
}

int index_of(const HexMatch& match, Axial cell) {
    const auto offset = axial_to_offset(cell);
    return offset[1] * match.map().cols + offset[0];
}

int index_in(const HexMap& map, Axial cell) {
    const auto offset = axial_to_offset(cell);
    return offset[1] * map.cols + offset[0];
}

void end_active(HexMatch& match) {
    if (match.finished() || match.active() < 0) return;
    CHECK(match.end_turn(match.active()) == PlayResult::Ok);
}

void advance_to(HexMatch& match, int seat) {
    for (int guard = 0; guard < 64; ++guard) {
        if (match.finished() || match.active() == seat) return;
        const int active = match.active();
        if (active < 0) return;
        CHECK(match.end_turn(active) == PlayResult::Ok);
    }
    CHECK(match.active() == seat);
}

const HexSquad* first_squad(const HexMatch& match, int owner) {
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner == owner) return &squad;
    }
    return nullptr;
}

std::uint16_t first_id(const HexMatch& match, int owner) {
    const HexSquad* squad = first_squad(match, owner);
    return squad != nullptr ? squad->id : 0;
}

bool deploy_near(HexMatch& match, int owner, Axial target, int card) {
    const HexPlayer& player = match.player(owner);
    int slot = -1;
    for (int index = 0; index < kHexHandSize; ++index) {
        const int hand_card = player.hand[static_cast<std::size_t>(index)];
        if (hand_card != card) continue;
        if (player.wallet < hex_card_cost(card)) continue;
        slot = index;
        break;
    }
    if (slot < 0) return false;
    const std::vector<Axial> cells = match.deploy_cells(owner);
    if (cells.empty()) return false;
    Axial best = cells.front();
    int best_distance = hex_distance(best, target);
    for (const Axial cell : cells) {
        const int distance = hex_distance(cell, target);
        if (distance < best_distance) {
            best_distance = distance;
            best = cell;
        }
    }
    return match.deploy(owner, slot, best) == PlayResult::Ok;
}

// 用真实加权最短路把兵团往目标推进一格/一段（跨河会绕桥）。
bool move_toward(HexMatch& match, int owner, std::uint16_t id, Axial target) {
    const HexSquad* squad = match.squad_by_id(owner, id);
    if (squad == nullptr || !squad->ready || squad->ap <= 0) return false;
    const std::vector<MoveOption> options = match.moves_for(*squad);
    if (options.empty()) return false;
    std::vector<int> costs(static_cast<std::size_t>(match.map().cols * match.map().rows),
                           INT_MAX);
    for (const HexReach& reach : hex_bfs(match.map(), target, 400, {})) {
        costs[static_cast<std::size_t>(index_of(match, reach.cell))] = reach.cost;
    }
    const int current = costs[static_cast<std::size_t>(index_of(match, squad->pos))];
    int best_index = -1;
    int best_goal_cost = current;
    int best_move_cost = -1;
    for (std::size_t i = 0; i < options.size(); ++i) {
        const int goal_cost =
            costs[static_cast<std::size_t>(index_of(match, options[i].cell))];
        if (goal_cost == INT_MAX || goal_cost >= current) continue;
        if (best_index < 0 || goal_cost < best_goal_cost ||
            (goal_cost == best_goal_cost && options[i].cost > best_move_cost)) {
            best_index = static_cast<int>(i);
            best_goal_cost = goal_cost;
            best_move_cost = options[i].cost;
        }
    }
    if (best_index < 0) return false;
    return match.move_squad(owner, id, options[static_cast<std::size_t>(best_index)].cell) ==
           PlayResult::Ok;
}

std::vector<const HexSquad*> site_guards(const HexMatch& match, int site_id) {
    std::vector<const HexSquad*> out;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner == -1 && squad.guard_site == site_id && squad.hp > 0) {
            out.push_back(&squad);
        }
    }
    return out;
}

const HexSquad* nearest_guard(const HexMatch& match, int site_id, Axial from) {
    const HexSquad* best = nullptr;
    int best_distance = INT_MAX;
    for (const HexSquad* guard : site_guards(match, site_id)) {
        const int distance = hex_distance(from, guard->pos);
        if (best == nullptr || distance < best_distance ||
            (distance == best_distance && guard->id < best->id)) {
            best = guard;
            best_distance = distance;
        }
    }
    return best;
}

bool attack_guard_in_range(HexMatch& match, int seat, std::uint16_t id, int site_id) {
    const HexSquad* squad = match.squad_by_id(seat, id);
    if (squad == nullptr || !squad->can_attack || squad->ap < kHexAttackCost) return false;
    for (const Axial cell : match.targets_for(*squad)) {
        for (const HexSquad* guard : site_guards(match, site_id)) {
            if (guard->pos != cell) continue;
            return match.attack(seat, id, cell) == PlayResult::Ok;
        }
    }
    return false;
}

// 把某家的部队推到目标资源点并清掉守军。返回时通常停在 seat 的回合。
bool clear_site_guards(HexMatch& match, int seat, int site_id, int max_turns = 64) {
    const Axial center = match.sites()[static_cast<std::size_t>(site_id)].center;
    for (int turn = 0; turn < max_turns; ++turn) {
        advance_to(match, seat);
        if (match.finished()) return false;
        if (match.guards_remaining(site_id) == 0) return true;

        int own_count = 0;
        for (const HexSquad& squad : match.squads()) {
            if (squad.owner == seat && squad.hp > 0) ++own_count;
        }
        if (own_count < 3) {
            (void)(deploy_near(match, seat, center, kHexCardSpear) ||
                   deploy_near(match, seat, center, kHexCardArcher));
        }

        std::vector<std::uint16_t> ids;
        for (const HexSquad& squad : match.squads()) {
            if (squad.owner == seat && squad.hp > 0) ids.push_back(squad.id);
        }
        for (const std::uint16_t id : ids) {
            if (attack_guard_in_range(match, seat, id, site_id)) continue;
            const HexSquad* squad = match.squad_by_id(seat, id);
            if (squad == nullptr) continue;
            const HexSquad* guard = nearest_guard(match, site_id, squad->pos);
            if (guard != nullptr) {
                (void)move_toward(match, seat, id, guard->pos);
            } else if (!match.in_site_region(site_id, squad->pos)) {
                (void)move_toward(match, seat, id, center);
            }
        }
        if (match.end_turn(seat) != PlayResult::Ok) return false;
    }
    return match.guards_remaining(site_id) == 0;
}

bool capture_site(HexMatch& match, int seat, int site_id, int max_turns = 64) {
    if (!clear_site_guards(match, seat, site_id, max_turns)) return false;
    const Axial center = match.sites()[static_cast<std::size_t>(site_id)].center;
    for (int turn = 0; turn < max_turns; ++turn) {
        advance_to(match, seat);
        if (match.finished()) return false;
        if (match.sites()[static_cast<std::size_t>(site_id)].owner == seat) return true;
        // 保证至少有一支己方部队；无守军时 helper 可能一支都没派出来。
        int own_count = 0;
        for (const HexSquad& squad : match.squads()) {
            if (squad.owner == seat && squad.hp > 0) ++own_count;
        }
        if (own_count == 0) {
            (void)(deploy_near(match, seat, center, kHexCardSpear) ||
                   deploy_near(match, seat, center, kHexCardArcher));
        }
        bool inside = false;
        std::vector<std::uint16_t> ids;
        for (const HexSquad& squad : match.squads()) {
            if (squad.owner != seat || squad.hp <= 0) continue;
            ids.push_back(squad.id);
            if (match.in_site_region(site_id, squad.pos)) inside = true;
        }
        if (!inside) {
            for (const std::uint16_t id : ids) {
                (void)move_toward(match, seat, id, center);
            }
        }
        if (match.end_turn(seat) != PlayResult::Ok) return false;
    }
    return match.sites()[static_cast<std::size_t>(site_id)].owner == seat;
}

}  // namespace

// ---- 地图 / 几何 / 地形 ----------------------------------------------------

TEST(HexMapContractAndLayout) {
    const HexMap map = make_default_map();
    CHECK(map.cols == 33);
    CHECK(map.rows == 25);
    CHECK(map.terrain.size() == static_cast<std::size_t>(kHexCols * kHexRows));
    CHECK(map.terrain_rotation.size() == map.terrain.size());

    std::array<int, 8> counts{};
    for (const std::uint8_t terrain : map.terrain) {
        CHECK(terrain < 8);
        ++counts[terrain];
    }
    for (int i = 0; i < 8; ++i) CHECK(counts[static_cast<std::size_t>(i)] > 0);
    CHECK(counts[kHexTerrainBridge] >= 2);
    CHECK(counts[kHexTerrainFord] >= 2);
    for (const std::uint8_t rotation : map.terrain_rotation) CHECK(rotation <= 5);

    // 两条河各有两个以上过河口。
    for (const int row : {7, 17}) {
        int crossings = 0;
        for (int col = 0; col < kHexCols; ++col) {
            const std::uint8_t terrain = map.terrain[static_cast<std::size_t>(row * kHexCols + col)];
            if (terrain == kHexTerrainBridge || terrain == kHexTerrainFord) ++crossings;
            else CHECK(terrain == kHexTerrainRiver);
        }
        CHECK(crossings >= 2);
    }

    const std::array<std::array<int, 2>, kHexPlayers> cores{{
        {3, 3}, {29, 3}, {3, 21}, {29, 21},
    }};
    const std::array<std::array<int, 2>, 9> sites{{
        {9, 5}, {23, 5}, {9, 19}, {23, 19}, {16, 9}, {16, 15}, {6, 12}, {26, 12}, {16, 12},
    }};
    for (const auto& core : cores) {
        const Axial cell = offset_to_axial(core[0], core[1]);
        CHECK(map.at(cell) == kHexTerrainPlain);
        for (const Axial home : hex_range(cell, kHexHomeRadius)) {
            if (home == cell) continue;
            CHECK(map.at(home) == kHexTerrainPlain);  // 部署区平地
        }
    }

    const HexMatch match = make_match();
    int small = 0;
    int large = 0;
    for (std::size_t i = 0; i < sites.size(); ++i) {
        const Axial center = offset_to_axial(sites[i][0], sites[i][1]);
        const HexSite& site = match.sites()[i];
        CHECK(site.center == center);
        CHECK(map.at(center) == kHexTerrainPlain);  // 点中心平地
        int standable = 0;
        for (const Axial neighbor : hex_neighbors(center)) {
            if (map.passable(neighbor)) ++standable;
        }
        CHECK(standable >= 4);
        if (site.size == SiteSize::Small) {
            ++small;
            CHECK(site.income == kHexSmallSiteIncome);
        } else {
            ++large;
            CHECK(site.income == kHexLargeSiteIncome);
        }
        // 每个点从四家基地都可到达（跨河走桥/浅滩）。
        for (const auto& core : cores) {
            const std::vector<HexReach> reach =
                hex_bfs(map, offset_to_axial(core[0], core[1]), 400, {});
            bool found = false;
            for (const HexReach& step : reach) {
                if (step.cell == center) found = true;
            }
            CHECK(found);
        }
    }
    CHECK(small == kHexSmallSiteCount);
    CHECK(large == kHexLargeSiteCount);

    // 小点：最近部署格到合法争夺格的最省 AP <= 6。
    for (int i = 0; i < kHexSmallSiteCount; ++i) {
        const Axial core = offset_to_axial(cores[static_cast<std::size_t>(i)][0],
                                           cores[static_cast<std::size_t>(i)][1]);
        const Axial center = offset_to_axial(sites[static_cast<std::size_t>(i)][0],
                                             sites[static_cast<std::size_t>(i)][1]);
        int best = INT_MAX;
        for (const HexReach& deploy : hex_bfs(map, core, kHexHomeRadius, {})) {
            if (deploy.cost == 0 || !map.passable(deploy.cell)) continue;
            for (const HexReach& contest : hex_bfs(map, deploy.cell, 12, {})) {
                if (contest.cell == center ||
                    (contest.cost > 0 && hex_distance(contest.cell, center) <= kHexSiteRadius)) {
                    if (contest.cost > 0) best = std::min(best, contest.cost);
                }
            }
        }
        CHECK(best <= 6);
    }

    CHECK(hex_buildable_terrain(kHexTerrainPlain));
    CHECK(hex_buildable_terrain(kHexTerrainForest));
    CHECK(hex_buildable_terrain(kHexTerrainHighland));
    CHECK(!hex_buildable_terrain(kHexTerrainBridge));
    CHECK(!hex_buildable_terrain(kHexTerrainFord));
    CHECK(!hex_buildable_terrain(kHexTerrainRock));
    CHECK(!hex_buildable_terrain(kHexTerrainRiver));
    CHECK(!hex_buildable_terrain(kHexTerrainLake));
}

TEST(HexWeightedBfsTerrainAndBlocking) {
    HexMap map;
    map.cols = 33;
    map.rows = 25;
    map.terrain.assign(static_cast<std::size_t>(kHexCols * kHexRows), kHexTerrainPlain);
    const Axial start = offset_to_axial(10, 10);
    const Axial forest = offset_to_axial(11, 10);
    const Axial ford = offset_to_axial(12, 10);
    const Axial bridge = offset_to_axial(13, 10);
    map.set(forest, kHexTerrainForest);
    map.set(ford, kHexTerrainFord);
    map.set(bridge, kHexTerrainBridge);
    CHECK(hex_terrain_cost(kHexTerrainForest) == 2);
    CHECK(hex_terrain_cost(kHexTerrainFord) == 2);
    CHECK(hex_terrain_cost(kHexTerrainBridge) == 1);

    const std::vector<HexReach> reach = hex_bfs(map, start, 6, {});
    int forest_cost = -1;
    int ford_cost = -1;
    int bridge_cost = -1;
    for (const HexReach& step : reach) {
        if (step.cell == forest) forest_cost = step.cost;
        if (step.cell == ford) ford_cost = step.cost;
        if (step.cell == bridge) bridge_cost = step.cost;
    }
    CHECK(forest_cost == 2);         // 进入林地一步代价 2
    CHECK(ford_cost >= 3);           // 浅滩本身 2
    CHECK(bridge_cost >= 1);         // 桥本身 1
    CHECK(ford_cost >= bridge_cost);  // 浅滩不便宜于桥
    CHECK(reach.front().cell == start);
    CHECK(reach.front().cost == 0);

    // 单步桥 / 浅滩代价直接验证。
    HexMap shallow;
    shallow.cols = 33;
    shallow.rows = 25;
    shallow.terrain.assign(static_cast<std::size_t>(kHexCols * kHexRows), kHexTerrainPlain);
    const Axial east = offset_to_axial(11, 10);
    shallow.set(east, kHexTerrainFord);
    for (const HexReach& step : hex_bfs(shallow, start, 2, {})) {
        if (step.cell == east) CHECK(step.cost == 2);
    }
    shallow.set(east, kHexTerrainBridge);
    for (const HexReach& step : hex_bfs(shallow, start, 2, {})) {
        if (step.cell == east) CHECK(step.cost == 1);
    }

    // 占用格不能进入，也不能作为跳板。
    const Axial wall = offset_to_axial(11, 10);
    std::vector<std::uint8_t> blocked(static_cast<std::size_t>(kHexCols * kHexRows), 0);
    blocked[static_cast<std::size_t>(index_in(map, wall))] = 1;
    const std::vector<HexReach> blocked_reach = hex_bfs(map, start, 6, blocked);
    for (const HexReach& step : blocked_reach) CHECK(step.cell != wall);

    // 不可走地形同样排除。
    map.set(forest, kHexTerrainLake);
    const std::vector<HexReach> lake_reach = hex_bfs(map, start, 6, {});
    for (const HexReach& step : lake_reach) CHECK(step.cell != forest);
}

TEST(HexLineOfSightRockAndElevation) {
    HexMap map;
    map.cols = 33;
    map.rows = 25;
    map.terrain.assign(static_cast<std::size_t>(kHexCols * kHexRows), kHexTerrainPlain);
    const Axial a = offset_to_axial(5, 10);
    const Axial b = offset_to_axial(9, 10);
    CHECK(hex_has_clear_shot(map, a, b));
    CHECK(hex_has_clear_shot(map, b, a));

    // 在直线中间放一块岩石：两个方向都必须被遮挡。
    const std::vector<Axial> line = hex_line_between(a, b);
    CHECK(!line.empty());
    map.set(line[line.size() / 2], kHexTerrainRock);
    CHECK(!hex_has_clear_shot(map, a, b));
    CHECK(!hex_has_clear_shot(map, b, a));

    // 水 / 林 / 桥 / 浅滩都不阻断远程。
    const Axial water = offset_to_axial(6, 12);
    const Axial forest = offset_to_axial(7, 12);
    const Axial from = offset_to_axial(5, 12);
    const Axial to = offset_to_axial(9, 12);
    map.set(water, kHexTerrainLake);
    map.set(forest, kHexTerrainForest);
    CHECK(hex_has_clear_shot(map, from, to));

    // 高打低 +1、低打高 -1、最低 1；同高不变。
    HexMap elevation;
    elevation.cols = 33;
    elevation.rows = 25;
    elevation.terrain.assign(static_cast<std::size_t>(kHexCols * kHexRows),
                             kHexTerrainPlain);
    const Axial low = offset_to_axial(5, 5);
    const Axial high = offset_to_axial(8, 5);
    elevation.set(high, kHexTerrainHighland);
    CHECK(hex_effective_range(elevation, high, low, 2) == 3);
    CHECK(hex_effective_range(elevation, low, high, 2) == 1);
    CHECK(hex_effective_range(elevation, low, offset_to_axial(7, 8), 2) == 2);
    CHECK(hex_effective_range(elevation, low, high, 1) == 1);  // 再低也不小于 1
    CHECK(hex_terrain_height_at(elevation, high) == 1);
    CHECK(hex_terrain_height_at(elevation, low) == 0);
}

// ---- 掷骰 / 确定性 ---------------------------------------------------------

TEST(HexInitiativeTieRerollAndSeedDeterminism) {
    const std::array<int, kHexPlayers> expected_collision_order{3, 0, 2, 1};
    CHECK(roll_initiative(1964003556u).order == expected_collision_order);
    const std::array<int, kHexPlayers> seats{0, 1, 2, 3};
    for (std::uint32_t seed = 1; seed <= 512; ++seed) {
        auto order = roll_initiative(seed).order;
        std::sort(order.begin(), order.end());
        CHECK(order == seats);
    }

    HexMatch left = make_match({1800, 1800, 1800, 1800}, 1964003556u);
    HexMatch right = make_match({1800, 1800, 1800, 1800}, 1964003556u);
    CHECK(left.debug_signature() == right.debug_signature());
    for (int i = 0; i < 8; ++i) {
        CHECK(left.end_turn(left.active()) == PlayResult::Ok);
        CHECK(right.end_turn(right.active()) == PlayResult::Ok);
    }
    CHECK(left.debug_signature() == right.debug_signature());
}

// ---- 延迟激活 / AP ---------------------------------------------------------

TEST(HexDeployDelayedActivationAndIndependentAp) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 777u);
    advance_to(match, 0);
    const Axial site = match.sites()[kSiteSmall].center;
    CHECK(deploy_near(match, 0, site, kHexCardSpear));
    CHECK(deploy_near(match, 0, site, kHexCardSpear));
    CHECK(match.player(0).wallet == 0);
    int own_squads = 0;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner != 0) continue;
        ++own_squads;
        CHECK(!squad.ready);
        CHECK(!squad.can_attack);
        CHECK(squad.ap == 0);
        CHECK(match.moves_for(squad).empty());
    }
    CHECK(own_squads == 2);

    end_active(match);
    advance_to(match, 0);
    CHECK(match.player(0).wallet == 1);  // 第一回合无收入，第二回合 +1 家园
    CHECK(match.player(0).earned == 0);
    const HexSquad* first = nullptr;
    const HexSquad* second = nullptr;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner != 0) continue;
        if (first == nullptr) {
            first = &squad;
        } else {
            second = &squad;
        }
    }
    CHECK(first != nullptr && second != nullptr);
    if (first == nullptr || second == nullptr) return;
    CHECK(first->ready && second->ready);
    CHECK(first->ap == first->max_ap);
    CHECK(second->ap == second->max_ap);
    CHECK(first->can_attack && second->can_attack);
    CHECK(!match.moves_for(*first).empty());

    const std::uint16_t first_id = first->id;
    const std::uint16_t second_id = second->id;
    const int first_ap = first->ap;
    const int second_ap = second->ap;
    CHECK(move_toward(match, 0, first_id, site));
    const HexSquad* moved = match.squad_by_id(0, first_id);
    const HexSquad* untouched = match.squad_by_id(0, second_id);
    CHECK(moved != nullptr && untouched != nullptr);
    if (moved != nullptr && untouched != nullptr) {
        CHECK(moved->ap < first_ap);
        CHECK(untouched->ap == second_ap);  // AP 各算各的
    }
}

TEST(HexWeightedMovesRespectForestFordAndOccupancy) {
    std::vector<std::uint8_t> terrain = all_plain();
    HexMap map;
    map.cols = kHexCols;
    map.rows = kHexRows;
    map.terrain = terrain;
    const Axial core = offset_to_axial(3, 3);
    const std::vector<Axial> home = hex_range(core, kHexHomeRadius);
    std::vector<Axial> chosen;
    for (const Axial cell : home) {
        if (cell == core) continue;
        chosen.push_back(cell);
    }
    CHECK(chosen.size() >= 6);
    if (chosen.size() < 6) return;
    // 让整片部署区变成林/浅滩/桥，确保加权代价被 UI 选项带出。
    for (std::size_t i = 0; i < chosen.size(); ++i) {
        const std::uint8_t value = (i % 3 == 0) ? kHexTerrainForest
                                  : (i % 3 == 1) ? kHexTerrainFord
                                                 : kHexTerrainBridge;
        map.set(chosen[i], value);
    }
    HexMatch match = make_match({1800, 1800, 0, 0}, 123u, 16, 8, map.terrain);
    advance_to(match, 0);

    const HexPlayer& player = match.player(0);
    int slot = -1;
    for (int i = 0; i < kHexHandSize; ++i) {
        if (player.hand[static_cast<std::size_t>(i)] == kHexCardSpear) slot = i;
    }
    CHECK(slot >= 0);
    if (slot < 0) return;
    const std::vector<Axial> deploy = match.deploy_cells(0);
    CHECK(!deploy.empty());
    if (deploy.empty()) return;
    CHECK(match.deploy(0, slot, deploy.front()) == PlayResult::Ok);
    // 第二支占住另一格。
    int slot2 = -1;
    for (int i = 0; i < kHexHandSize; ++i) {
        if (match.player(0).hand[static_cast<std::size_t>(i)] == kHexCardSpear) slot2 = i;
    }
    if (slot2 >= 0 && match.player(0).wallet >= kHexSpearCost) {
        const std::vector<Axial> deploy2 = match.deploy_cells(0);
        if (!deploy2.empty()) CHECK(match.deploy(0, slot2, deploy2.front()) == PlayResult::Ok);
    }

    end_active(match);
    advance_to(match, 0);
    const HexSquad* squad = first_squad(match, 0);
    CHECK(squad != nullptr);
    if (squad == nullptr) return;
    const std::vector<MoveOption> moves = match.moves_for(*squad);
    CHECK(!moves.empty());
    bool saw_two = false;
    for (const MoveOption& move : moves) {
        CHECK(move.cost >= 1 && move.cost <= squad->ap);
        if (move.cost == 2) saw_two = true;
        CHECK(!match.cell_occupied(move.cell));
    }
    CHECK(saw_two);  // 林地/浅滩的 2 代价确实出现在合法选项里
}

// ---- 攻击 AP / 速射 --------------------------------------------------------

TEST(HexAttackCostsOneApAndAllowsMoveAfter) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 4242u, 40, 8);
    advance_to(match, 0);
    CHECK(deploy_near(match, 0, match.sites()[kSiteSmall].center, kHexCardSpear));
    end_active(match);

    const Axial center = match.sites()[kSiteSmall].center;
    std::uint16_t id = first_id(match, 0);
    for (int turn = 0; turn < 8; ++turn) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, id);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        if (hex_distance(squad->pos, center) <= 1) break;
        CHECK(move_toward(match, 0, id, center));
        end_active(match);
    }
    advance_to(match, 0);
    const HexSquad* squad = match.squad_by_id(0, id);
    CHECK(squad != nullptr);
    if (squad == nullptr) return;
    CHECK(squad->can_attack);
    const int ap_before = squad->ap;
    CHECK(ap_before >= 3);  // 本回合还没行动
    const Axial guard_cell = match.sites()[kSiteSmall].center;

    // 非法目标（远处空地/自家核心）：不扣 AP、不消耗攻击次数。
    const int core_hp_before = match.core_hp(1);
    CHECK(match.attack(0, id, match.player(1).core) == PlayResult::BadTarget);
    CHECK(match.squad_by_id(0, id)->ap == ap_before);
    CHECK(match.squad_by_id(0, id)->can_attack);

    CHECK(match.attack(0, id, guard_cell) == PlayResult::Ok);
    const HexSquad* after = match.squad_by_id(0, id);
    CHECK(after != nullptr);
    if (after == nullptr) return;
    CHECK(after->ap == ap_before - kHexAttackCost);
    CHECK(!after->can_attack);
    CHECK(match.core_hp(1) == core_hp_before);

    // 攻击后仍可移动（只要还有 AP）。
    if (after->ap > 0) {
        const std::vector<MoveOption> moves = match.moves_for(*after);
        CHECK(!moves.empty());
        if (!moves.empty()) {
            CHECK(match.move_squad(0, id, moves.front().cell) == PlayResult::Ok);
        }
    }
    const int ap_after_move = match.squad_by_id(0, id)->ap;
    CHECK(match.attack(0, id, guard_cell) != PlayResult::Ok);  // 不能连打
    CHECK(match.squad_by_id(0, id)->ap == ap_after_move);      // 拒绝不改状态
}

TEST(HexRapidFireIsOneAttack) {
    HexMatch match;
    HexConfig config;
    config.seed = 999u;
    config.normal_rounds = 40;
    config.archer_form_override = {2, 0, 0, 0};
    const std::array<int, kHexPlayers> colors{0, 1, 2, 3};
    CHECK(match.start(config, colors));
    advance_to(match, 0);
    const Axial center = match.sites()[kSiteSmall].center;
    CHECK(deploy_near(match, 0, center, kHexCardArcher));
    end_active(match);
    const std::uint16_t id = first_id(match, 0);
    for (int turn = 0; turn < 8; ++turn) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, id);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        CHECK(squad->shots == 2);
        const std::vector<Axial> targets = match.targets_for(*squad);
        if (!targets.empty()) {
            const HexSquad* guard = nearest_guard(match, kSiteSmall, squad->pos);
            CHECK(guard != nullptr);
            const int hp_before = guard->hp;
            const int ap_before = squad->ap;
            CHECK(match.attack(0, id, guard->pos) == PlayResult::Ok);
            CHECK(match.squad_by_id(0, id)->ap == ap_before - kHexAttackCost);
            // 两发合计伤害 160（120 × 4/3），不是两倍 AP。
            CHECK(nearest_guard(match, kSiteSmall, squad->pos) == nullptr ||
                  nearest_guard(match, kSiteSmall, squad->pos)->hp == hp_before - 160);
            return;
        }
        if (!move_toward(match, 0, id, center)) break;
        end_active(match);
    }
    CHECK(false);
}
// ---- 箭塔 / 地形 -----------------------------------------------------------

TEST(HexTowerBuildTerrainAndCompletion) {
    std::vector<std::uint8_t> terrain = all_plain();
    HexMap map;
    map.cols = kHexCols;
    map.rows = kHexRows;
    map.terrain = terrain;
    const Axial core = offset_to_axial(3, 3);
    std::vector<Axial> home;
    for (const Axial cell : hex_range(core, kHexHomeRadius)) {
        if (cell != core) home.push_back(cell);
    }
    CHECK(home.size() >= 4);
    if (home.size() < 4) return;
    map.set(home[0], kHexTerrainForest);
    map.set(home[1], kHexTerrainHighland);
    map.set(home[2], kHexTerrainBridge);
    map.set(home[3], kHexTerrainFord);
    const Axial forest_cell = home[0];
    const Axial highland_cell = home[1];
    const Axial bridge_cell = home[2];
    const Axial ford_cell = home[3];

    HexMatch match = make_match({1800, 1800, 0, 0}, 31u, 40, 8, map.terrain);
    advance_to(match, 0);
    const std::vector<Axial> build = match.build_cells(0);
    const auto has = [&](Axial cell) {
        return std::find(build.begin(), build.end(), cell) != build.end();
    };
    CHECK(has(forest_cell));
    CHECK(has(highland_cell));
    CHECK(!has(bridge_cell));
    CHECK(!has(ford_cell));
    CHECK(match.build_arrow(0, bridge_cell) == PlayResult::BadPlacement);
    CHECK(match.build_arrow(0, ford_cell) == PlayResult::BadPlacement);

    CHECK(match.build_arrow(0, forest_cell) == PlayResult::Ok);
    bool found = false;
    for (const HexTower& tower : match.towers()) {
        if (tower.pos != forest_cell) continue;
        found = true;
        CHECK(tower.owner == 0);
        CHECK(!tower.ready);
        CHECK(tower.hp < tower.max_hp);
    }
    CHECK(found);
    CHECK(match.player(0).wallet == 0);
    CHECK(match.build_cells(0).empty());  // 一个区域只能一座塔

    // 攒回 2 资源再试同区域第二座塔：塔位限制优先于地形。
    end_active(match);
    advance_to(match, 0);
    end_active(match);
    advance_to(match, 0);
    CHECK(match.player(0).wallet >= kHexArrowCost);
    CHECK(match.build_arrow(0, highland_cell) == PlayResult::TowerLimit);
    for (const HexTower& tower : match.towers()) {
        if (tower.pos != forest_cell) continue;
        CHECK(tower.ready);
        CHECK(tower.hp == tower.max_hp);
    }
}

// ---- 守军 / 占领 / 经济 -----------------------------------------------------

TEST(HexGuardRegionBlocksCaptureUntilCleared) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 9191u, 100, 8, all_plain());
    const int site_id = kSiteSmall;
    const Axial center = match.sites()[site_id].center;

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, center, kHexCardSpear));
    CHECK(deploy_near(match, 0, center, kHexCardSpear));
    end_active(match);

    std::uint16_t intruder = first_id(match, 0);
    for (int turn = 0; turn < 12; ++turn) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, intruder);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        if (match.in_site_region(site_id, squad->pos)) break;
        CHECK(move_toward(match, 0, intruder, center));
        end_active(match);
    }
    advance_to(match, 0);
    const HexSquad* squad = match.squad_by_id(0, intruder);
    CHECK(squad != nullptr && match.in_site_region(site_id, squad->pos));
    if (squad == nullptr) return;
    CHECK(match.guards_remaining(site_id) > 0);
    CHECK(match.end_turn(0) == PlayResult::Ok);
    CHECK(match.sites()[site_id].capturer == -1);
    CHECK(match.sites()[site_id].progress == 0);
    CHECK(match.sites()[site_id].owner == -1);

    CHECK(clear_site_guards(match, 0, site_id, 100));
    advance_to(match, 0);
    bool inside = false;
    for (const HexSquad& own : match.squads()) {
        if (own.owner == 0 && match.in_site_region(site_id, own.pos)) inside = true;
    }
    CHECK(inside);
    CHECK(match.sites()[site_id].owner != 0);
    if (match.sites()[site_id].capturer != 0) {
        CHECK(match.end_turn(0) == PlayResult::Ok);
        advance_to(match, 0);
    }
    CHECK(match.sites()[site_id].capturer == 0);
    CHECK(match.sites()[site_id].progress >= 1);
    CHECK(match.sites()[site_id].progress < kHexCaptureChecks);
    CHECK(match.territory(0) == 1);

    const int wallet_before_income = match.player(0).wallet;
    const int earned_before_income = match.player(0).earned;
    CHECK(match.end_turn(0) == PlayResult::Ok);
    advance_to(match, 0);
    CHECK(match.sites()[site_id].owner == 0);
    CHECK(match.sites()[site_id].progress == 0);
    CHECK(match.territory(0) == 2);
    // 占领成功发生在收入之前：当回合就有家园 1 + 小点 1。
    CHECK(match.player(0).wallet == wallet_before_income + kHexHomeTerritory + 1);
    CHECK(match.player(0).earned == earned_before_income + 1);
}

TEST(HexGuardsStrikeOnlyCurrentPlayerIntruders) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 8282u, 60, 8, all_plain());
    const int site_id = kSiteSmall;
    const Axial center = match.sites()[site_id].center;

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, center, kHexCardSpear));
    CHECK(deploy_near(match, 0, center, kHexCardSpear));
    end_active(match);

    std::uint16_t intruder = 0;
    std::uint16_t home_guard = 0;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner != 0) continue;
        if (intruder == 0) intruder = squad.id;
        else home_guard = squad.id;
    }
    CHECK(intruder != 0 && home_guard != 0);
    if (intruder == 0 || home_guard == 0) return;

    for (int turn = 0; turn < 12; ++turn) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, intruder);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        if (match.in_site_region(site_id, squad->pos)) break;
        CHECK(move_toward(match, 0, intruder, center));
        end_active(match);
    }
    advance_to(match, 0);
    const HexSquad* intruder_squad = match.squad_by_id(0, intruder);
    const HexSquad* home_squad = match.squad_by_id(0, home_guard);
    CHECK(intruder_squad != nullptr && home_squad != nullptr);
    if (intruder_squad == nullptr || home_squad == nullptr) return;
    CHECK(match.in_site_region(site_id, intruder_squad->pos));
    CHECK(!match.in_site_region(site_id, home_squad->pos));
    const int intruder_before = intruder_squad->hp;
    const int home_before = home_squad->hp;
    CHECK(match.end_turn(0) == PlayResult::Ok);

    const HexSquad* after_intruder = match.squad_by_id(0, intruder);
    const HexSquad* after_home = match.squad_by_id(0, home_guard);
    CHECK(after_intruder != nullptr && after_home != nullptr);
    if (after_intruder == nullptr || after_home == nullptr) return;
    CHECK(after_intruder->hp == intruder_before - kHexSpearDamage);
    CHECK(after_home->hp == home_before);

    while (!match.finished() && match.active() != 0) {
        const int active = match.active();
        CHECK(match.end_turn(active) == PlayResult::Ok);
        const HexSquad* unchanged = match.squad_by_id(0, intruder);
        CHECK(unchanged != nullptr);
        if (unchanged != nullptr) CHECK(unchanged->hp == after_intruder->hp);
    }
}

TEST(HexEvolutionNeedsThreeTerritoryAndDropsWhenLost) {
    HexMatch match = make_match({1800, 1800, 1800, 1800}, 20261203u, 200, 8, all_plain());
    advance_to(match, 0);
    // 未满足资格时进化必须被拒。
    CHECK(match.evolve(0, 0) == PlayResult::EvolutionUnavailable);
    if (!capture_site(match, 0, kSiteSmall, 120)) {
        CHECK(false);
        return;
    }
    if (!capture_site(match, 0, kSiteLarge, 120)) {
        CHECK(false);
        return;
    }
    CHECK(match.sites()[kSiteSmall].owner == 0);
    CHECK(match.sites()[kSiteLarge].owner == 0);
    CHECK(match.territory(0) == 3);
    for (int turn = 0; turn < 12; ++turn) {
        advance_to(match, 0);
        if (match.player(0).earned >= kHexEvolutionEarned &&
            match.player(0).wallet >= kHexEvolutionCost) {
            break;
        }
        end_active(match);
    }
    advance_to(match, 0);
    CHECK(match.player(0).earned >= kHexEvolutionEarned);
    CHECK(match.player(0).wallet >= kHexEvolutionCost);
    CHECK(match.player(0).passive_unlocked);
    CHECK(match.player(0).evolution_unlocked);
    const int earned_before = match.player(0).earned;
    const int wallet_before = match.player(0).wallet;
    CHECK(match.evolve(0, 1) == PlayResult::Ok);  // 长矛突击形态
    CHECK(match.player(0).spear_form == 2);
    CHECK(match.player(0).wallet == wallet_before - kHexEvolutionCost);

    // 让 seat 1 夺走小点：seat 0 的部队已在大点区域。
    if (!capture_site(match, 1, kSiteSmall, 180)) {
        CHECK(false);
        return;
    }
    CHECK(match.sites()[kSiteSmall].owner == 1);
    CHECK(match.territory(0) == 2);
    CHECK(match.player(0).earned >= earned_before);    // 累计收入不回退
    CHECK(match.player(0).passive_unlocked);           // 被动仍粘性保留
    CHECK(match.player(0).spear_form == 2);            // 已选形态保留
    CHECK(!match.player(0).evolution_unlocked);        // 当前资格随领地回落
    advance_to(match, 0);
    CHECK(match.evolve(0, 2) == PlayResult::EvolutionUnavailable);
}

TEST(HexSquadDeathRecyclesCardToDeckTail) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 6161u, 40, 8, all_plain());
    const Axial rally = offset_to_axial(16, 0);  // 顶边空地，避开据点守军。

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, rally, kHexCardSpear));
    const std::uint16_t attacker = first_id(match, 0);
    end_active(match);
    advance_to(match, 1);
    CHECK(deploy_near(match, 1, rally, kHexCardSpear));
    const std::uint16_t victim = first_id(match, 1);
    end_active(match);
    CHECK(match.player(1).deck.size() == 2);

    int hits = 0;
    for (int turn = 0; turn < 40 && match.squad_by_id(1, victim) != nullptr; ++turn) {
        const int seat = match.active();
        const HexSquad* hunter = match.squad_by_id(0, attacker);
        const HexSquad* target = match.squad_by_id(1, victim);
        CHECK(hunter != nullptr && target != nullptr);
        if (hunter == nullptr || target == nullptr) return;
        if (seat == 0 && hex_distance(hunter->pos, target->pos) == 1) {
            CHECK(match.attack(0, attacker, target->pos) == PlayResult::Ok);
            ++hits;
            // 一次攻击后本回合不能再打。
            CHECK(match.attack(0, attacker, target->pos) != PlayResult::Ok);
        } else {
            (void)move_toward(match, seat, seat == 0 ? attacker : victim, rally);
        }
        end_active(match);
    }

    CHECK(hits == 4);
    CHECK(match.squad_by_id(1, victim) == nullptr);
    CHECK(match.player(1).deck.size() == 3);
    CHECK(match.player(1).deck.back() == kHexCardSpear);  // 原始身份回队尾
}

TEST(HexCaptureContestedAndOwnershipTransfer) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 909u, 100, 8, all_plain());
    const int site_id = kSiteSmall;
    const Axial center = match.sites()[site_id].center;
    const Axial rally = offset_to_axial(13, 2);  // 从北边绕开另一处小点的守军。

    CHECK(capture_site(match, 0, site_id));
    CHECK(match.site_owner(site_id) == 0);
    advance_to(match, 1);
    CHECK(deploy_near(match, 1, rally, kHexCardSpear));
    const std::uint16_t intruder = first_id(match, 1);
    bool reached_rally = false;
    for (int turn = 0; turn < 20; ++turn) {
        advance_to(match, 1);
        const HexSquad* squad = match.squad_by_id(1, intruder);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        if (match.in_site_region(site_id, squad->pos)) break;
        if (hex_distance(squad->pos, rally) <= 1) reached_rally = true;
        (void)move_toward(match, 1, intruder, reached_rally ? center : rally);
        end_active(match);
    }
    CHECK(match.sites()[site_id].contested);
    CHECK(match.site_owner(site_id) == 0);

    advance_to(match, 0);
    const std::vector<Axial> cells = match.build_cells(0);
    const auto tower_cell = std::find_if(cells.begin(), cells.end(), [&](Axial cell) {
        return match.in_site_region(site_id, cell);
    });
    CHECK(tower_cell != cells.end());
    if (tower_cell == cells.end()) return;
    CHECK(match.build_arrow(0, *tower_cell) == PlayResult::Ok);

    for (int turn = 0; turn < 8 && match.site_owner(site_id) != 1; ++turn) {
        advance_to(match, 0);
        std::vector<std::uint16_t> ids;
        for (const auto& squad : match.squads()) {
            if (squad.owner == 0 && match.in_site_region(site_id, squad.pos)) {
                ids.push_back(squad.id);
            }
        }
        for (const auto id : ids) {
            (void)move_toward(match, 0, id, match.player(0).core);
        }
        end_active(match);
        advance_to(match, 1);
        if (match.site_owner(site_id) != 1) end_active(match);
    }
    CHECK(match.site_owner(site_id) == 1);
    CHECK(!match.sites()[site_id].contested);
    CHECK(match.territory(0) == 1);
    CHECK(match.territory(1) == 2);
    CHECK(std::none_of(match.towers().begin(), match.towers().end(), [&](const HexTower& tower) {
        return tower.owner == 0 && match.in_site_region(site_id, tower.pos);
    }));
}

// ---- 最后存活 / 加时 / AI --------------------------------------------------

TEST(HexLastSurvivorByCoreAttack) {
    HexMatch match = make_match({1800, 1, 0, 0}, 8181u, 40, 8, all_plain());
    CHECK(match.alive_count() == 2);
    advance_to(match, 0);
    CHECK(deploy_near(match, 0, match.player(1).core, kHexCardSpear));
    const std::uint16_t id = first_id(match, 0);
    end_active(match);

    bool won = false;
    for (int guard = 0; guard < 40 && !won; ++guard) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, id);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        const Axial core = match.player(1).core;
        if (hex_distance(squad->pos, core) <= 1) {
            CHECK(match.attack(0, id, core) == PlayResult::Ok);
            won = match.finished();
            break;
        }
        CHECK(move_toward(match, 0, id, core));
        end_active(match);
    }
    CHECK(won);
    CHECK(match.winner() == 0);
    CHECK(match.player(1).eliminated);
    CHECK(match.sites()[kSiteSmall].owner == -1);
    for (const HexSquad& squad : match.squads()) CHECK(squad.owner != 1);
}

TEST(HexOvertimeDrawAtLastRound) {
    HexMatch match = make_match({1800, 1800, 1800, 1800}, 31337u, 1, 1, all_plain());
    CHECK(match.round() == 1);
    for (int guard = 0; guard < 20 && !match.finished(); ++guard) end_active(match);
    CHECK(match.finished());
    CHECK(match.winner() == -1);
    CHECK(match.round() == match.last_round());
    CHECK(match.overtime());
}

TEST(HexAiCapturesGuardedSite) {
    HexMatch match = make_match({1800, 1800, 1800, 1800}, 20261203u, 40, 8, all_plain());
    HexAi brain;
    brain.reset(0, AiLevel::Hard);
    bool captured = false;
    for (int guard = 0; guard < 4000 && !match.finished() && !captured; ++guard) {
        const int active = match.active();
        CHECK(active >= 0);
        if (active < 0) break;
        if (active == 0) {
            if (!brain.step(match)) CHECK(match.end_turn(0) == PlayResult::Ok);
        } else {
            CHECK(match.end_turn(active) == PlayResult::Ok);
        }
        captured = match.owned_site_count(0) > 0;
    }
    CHECK(captured);
}

TEST(HexAllAiSimulationFinishes) {
    HexMatch match = make_match({1800, 1800, 1800, 1800}, 0x9E3779B9u + 12345u, 16, 8);
    std::array<HexAi, kHexPlayers> brains{};
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        brains[static_cast<std::size_t>(seat)].reset(seat, AiLevel::Hard);
    }
    int guard = 0;
    while (!match.finished() && guard < 200000) {
        const int active = match.active();
        CHECK(active >= 0 && active < kHexPlayers);
        if (active < 0) break;
        if (!brains[static_cast<std::size_t>(active)].step(match)) {
            CHECK(match.end_turn(active) == PlayResult::Ok);
        }
        ++guard;
    }
    CHECK(match.finished());
    CHECK(match.winner() >= -1 && match.winner() < kHexPlayers);
    CHECK(match.round() <= match.last_round());
    int owned_total = 0;
    for (int seat = 0; seat < kHexPlayers; ++seat) owned_total += match.owned_site_count(seat);
    CHECK(owned_total >= 1);
    int eliminated = 0;
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        if (match.player(seat).eliminated) ++eliminated;
    }
    CHECK(eliminated <= kHexPlayers - 1);
}
