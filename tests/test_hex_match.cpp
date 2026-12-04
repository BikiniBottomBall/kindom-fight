// 六角格回合制 + 牌组构筑回归（33×25 / 统一规则）：
//   · 地形 0..7、加权最短路、岩石远程遮挡、高差修正；
//   · 2D20 先攻、seed 确定性、4 联盟被动与冻结卡牌；
//   · 手牌 FIFO、生产/拆除/兵营重建、英雄配额；
//   · 法术/陷阱/事件、逐格移动结算、占领转移；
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

constexpr std::array<int, kHexPlayers> kColors{0, 1, 2, 3};

HexConfig base_config(std::uint32_t seed = 20261204u, int normal_rounds = 60) {
    HexConfig config;
    config.seed = seed;
    config.normal_rounds = normal_rounds;
    config.overtime_rounds = 8;
    return config;
}

HexMatch start_with(HexConfig config,
                    std::array<int, kHexPlayers> colors = kColors) {
    HexMatch match;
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

void advance_to(HexMatch& match, int seat, int max_steps = 400) {
    for (int guard = 0; guard < max_steps; ++guard) {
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

int slot_of(const HexMatch& match, int seat, int card) {
    const HexPlayer& player = match.player(seat);
    for (int slot = 0; slot < kHexHandSize; ++slot) {
        if (player.hand[static_cast<std::size_t>(slot)] == card) return slot;
    }
    return -1;
}

Axial nearest_cell(const std::vector<Axial>& cells, Axial target) {
    CHECK(!cells.empty());
    Axial best = cells.front();
    int best_distance = hex_distance(best, target);
    for (const Axial cell : cells) {
        const int distance = hex_distance(cell, target);
        if (distance < best_distance) {
            best_distance = distance;
            best = cell;
        }
    }
    return best;
}

bool deploy_near(HexMatch& match, int owner, Axial target, int card) {
    const int slot = slot_of(match, owner, card);
    if (slot < 0) return false;
    if (match.player(owner).wallet < match.hand_card(owner, slot).cost) return false;
    const std::vector<Axial> cells = match.deploy_cells(owner);
    if (cells.empty()) return false;
    return match.play_card(owner, slot, nearest_cell(cells, target)) == PlayResult::Ok;
}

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

bool walk_to(HexMatch& match, int seat, std::uint16_t id, Axial target,
             int max_turns = 80) {
    for (int guard = 0; guard < max_turns * 8; ++guard) {
        if (match.finished()) return false;
        if (match.active() != seat) {
            end_active(match);
            continue;
        }
        const HexSquad* squad = match.squad_by_id(seat, id);
        if (squad == nullptr) return false;
        if (squad->pos == target) return true;
        if (!move_toward(match, seat, id, target)) {
            if (match.end_turn(seat) != PlayResult::Ok) return false;
        }
    }
    return false;
}

bool capture_site(HexMatch& match, int seat, int site_id, int max_turns = 80) {
    const Axial center = match.sites()[static_cast<std::size_t>(site_id)].center;
    for (int guard = 0; guard < max_turns * 6; ++guard) {
        if (match.finished()) return false;
        if (match.active() != seat) {
            end_active(match);
            continue;
        }
        if (match.sites()[static_cast<std::size_t>(site_id)].owner == seat) return true;
        std::uint16_t id = 0;
        for (const HexSquad& squad : match.squads()) {
            if (squad.owner == seat && squad.hp > 0) {
                id = squad.id;
                break;
            }
        }
        if (id == 0) {
            if (!deploy_near(match, seat, center, kHexCardSpear)) return false;
        } else if (hex_distance(match.squad_by_id(seat, id)->pos, center) >
                   kHexSiteRadius) {
            if (!move_toward(match, seat, id, center)) {
                if (match.end_turn(seat) != PlayResult::Ok) return false;
            }
        } else if (match.end_turn(seat) != PlayResult::Ok) {
            return false;
        }
    }
    return match.sites()[static_cast<std::size_t>(site_id)].owner == seat;
}

std::uint16_t building_of_kind(const HexMatch& match, int owner, HexBuildKind kind) {
    for (const HexTower& tower : match.towers()) {
        if (tower.owner == owner && tower.kind == static_cast<int>(kind)) return tower.id;
    }
    return 0;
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
            CHECK(map.at(home) == kHexTerrainPlain);
        }
    }

    HexConfig config = base_config();
    const HexMatch match = start_with(config);
    CHECK(match.event_cells().size() == 4);
    for (const HexEventCell& event : match.event_cells()) {
        CHECK(map.at(event.cell) == kHexTerrainPlain);
        int best = INT_MAX;
        for (const auto& core : cores) {
            const std::vector<HexReach> reach =
                hex_bfs(map, offset_to_axial(core[0], core[1]), 400, {});
            for (const HexReach& step : reach) {
                if (step.cell == event.cell) best = std::min(best, step.cost);
            }
        }
        CHECK(best <= 7);  // 四个事件格到最近核心都不远
    }
    // 四个事件格到最近核心的代价一致（对称）。
    std::array<int, 4> event_costs{};
    for (std::size_t i = 0; i < match.event_cells().size(); ++i) {
        int best = INT_MAX;
        for (const auto& core : cores) {
            for (const HexReach& step :
                 hex_bfs(map, offset_to_axial(core[0], core[1]), 400, {})) {
                if (step.cell == match.event_cells()[i].cell) {
                    best = std::min(best, step.cost);
                }
            }
        }
        event_costs[i] = best;
    }
    CHECK(event_costs[0] == event_costs[1]);
    CHECK(event_costs[0] == event_costs[2]);
    CHECK(event_costs[0] == event_costs[3]);

    for (std::size_t i = 0; i < sites.size(); ++i) {
        const Axial center = offset_to_axial(sites[i][0], sites[i][1]);
        const HexSite& site = match.sites()[i];
        CHECK(site.center == center);
        CHECK(site.income == kHexSiteIncome);
        CHECK(map.at(center) == kHexTerrainPlain);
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

    // 初始兵营：完成、在各自家园内、平地。
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        const std::uint16_t id = building_of_kind(match, seat, HexBuildKind::Barracks);
        CHECK(id != 0);
        const HexTower* barracks = match.tower_by_id(id);
        CHECK(barracks != nullptr);
        if (barracks == nullptr) continue;
        CHECK(barracks->ready);
        CHECK(match.in_home_region(seat, barracks->pos));
        CHECK(map.at(barracks->pos) == kHexTerrainPlain);
        CHECK(barracks->hp == kHexStructureHp);
    }
    CHECK(match.core_hp(0) == kHexCoreHp);
    CHECK(kHexCoreHp == 45);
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
    CHECK(forest_cost == 2);
    CHECK(ford_cost >= 3);
    CHECK(bridge_cost >= 1);
    CHECK(ford_cost >= bridge_cost);
    CHECK(reach.front().cell == start);
    CHECK(reach.front().cost == 0);

    const Axial wall = offset_to_axial(11, 10);
    std::vector<std::uint8_t> blocked(static_cast<std::size_t>(kHexCols * kHexRows), 0);
    blocked[static_cast<std::size_t>(index_in(map, wall))] = 1;
    for (const HexReach& step : hex_bfs(map, start, 6, blocked)) {
        CHECK(step.cell != wall);
    }
    map.set(forest, kHexTerrainLake);
    for (const HexReach& step : hex_bfs(map, start, 6, {})) CHECK(step.cell != forest);
}

TEST(HexLineOfSightRockAndElevation) {
    HexMap map;
    map.cols = 33;
    map.rows = 25;
    map.terrain.assign(static_cast<std::size_t>(kHexCols * kHexRows), kHexTerrainPlain);
    const Axial a = offset_to_axial(5, 10);
    const Axial b = offset_to_axial(9, 10);
    CHECK(hex_has_clear_shot(map, a, b));
    const std::vector<Axial> line = hex_line_between(a, b);
    CHECK(!line.empty());
    map.set(line[line.size() / 2], kHexTerrainRock);
    CHECK(!hex_has_clear_shot(map, a, b));
    CHECK(!hex_has_clear_shot(map, b, a));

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
    CHECK(hex_effective_range(elevation, low, high, 1) == 1);
    CHECK(hex_terrain_height_at(elevation, high) == 1);
    CHECK(hex_terrain_height_at(elevation, low) == 0);
}

// ---- 掷骰 / 初始状态 / 被动 ------------------------------------------------

TEST(HexInitiativeTieRerollAndSeedDeterminism) {
    const std::array<int, kHexPlayers> expected_collision_order{3, 0, 2, 1};
    CHECK(roll_initiative(1964003556u).order == expected_collision_order);
    const std::array<int, kHexPlayers> seats{0, 1, 2, 3};
    for (std::uint32_t seed = 1; seed <= 512; ++seed) {
        auto order = roll_initiative(seed).order;
        std::sort(order.begin(), order.end());
        CHECK(order == seats);
    }
    HexConfig config = base_config(1964003556u);
    HexMatch left = start_with(config);
    HexMatch right = start_with(config);
    CHECK(left.debug_signature() == right.debug_signature());
    for (int i = 0; i < 8; ++i) {
        CHECK(left.end_turn(left.active()) == PlayResult::Ok);
        CHECK(right.end_turn(right.active()) == PlayResult::Ok);
    }
    CHECK(left.debug_signature() == right.debug_signature());
}

TEST(HexInitialDeckHandBarracksAndPassives) {
    HexConfig config = base_config();
    HexMatch match = start_with(config);
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        const HexPlayer& player = match.player(seat);
        CHECK(player.hand[0] == kHexCardSpear);
        CHECK(player.hand[1] == kHexCardArcher);
        CHECK(player.hand[2] == kHexCardSpear);
        CHECK(player.deck.size() == 3);
        CHECK(player.deck[0].id == kHexCardArcher);
        CHECK(player.deck[1].id == kHexCardSpear);
        CHECK(player.deck[2].id == kHexCardArcher);
        CHECK(player.wallet == kHexStartWallet);
    }
    // 只有当前行动方已经历自己的第一个回合开始。
    CHECK(match.player(match.active()).turns_taken == 1);

    // 联盟被动按 color 顺序：先锋近战生命、商会远程攻击、教团 AP、蜂群费用。
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        const std::uint16_t barracks_id =
            building_of_kind(match, seat, HexBuildKind::Barracks);
        CHECK(barracks_id != 0);
        if (barracks_id != 0) CHECK(match.tower_by_id(barracks_id)->production == -1);
    }
    const HexCard& vanguard_spear = match.hand_card(0, 0);
    CHECK(vanguard_spear.hp == 17);
    CHECK(vanguard_spear.damage == 4);
    CHECK(vanguard_spear.ap == 3);
    CHECK(vanguard_spear.cost == 1);
    const HexCard& combine_archer = match.hand_card(1, 1);
    CHECK(combine_archer.damage == 4);
    CHECK(combine_archer.hp == 12);
    const HexCard& order_spear = match.hand_card(2, 0);
    CHECK(order_spear.ap == 4);
    const HexCard& order_archer = match.hand_card(2, 1);
    CHECK(order_archer.ap == 3);
    const HexCard& swarm_archer = match.hand_card(3, 1);
    CHECK(swarm_archer.cost == 1);
    const HexCard& swarm_spear = match.hand_card(3, 0);
    CHECK(swarm_spear.cost == 1);
    CHECK(hex_hero_for_color(0) == kHexCardHeroGuard);
    CHECK(hex_hero_for_color(1) == kHexCardHeroSupply);
    CHECK(hex_hero_for_color(2) == kHexCardHeroRanged);
    CHECK(hex_hero_for_color(3) == kHexCardHeroMobile);
    CHECK(kHexHeroQuota == 1);
}

// ---- 旧机制回归：延迟激活 / 独立 AP / 攻击 1 AP ---------------------------

TEST(HexDeployDelayedActivationAndIndependentAp) {
    HexConfig config = base_config();
    config.start_wallet = 12;
    config.terrain_override = all_plain();
    HexMatch match = start_with(config);
    advance_to(match, 0);
    CHECK(deploy_near(match, 0, match.sites()[0].center, kHexCardSpear));
    CHECK(deploy_near(match, 0, match.sites()[0].center, kHexCardSpear));
    int own = 0;
    std::array<std::uint16_t, 2> ids{};
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner != 0) continue;
        CHECK(!squad.ready);
        CHECK(!squad.can_attack);
        CHECK(squad.ap == 0);
        CHECK(match.moves_for(squad).empty());
        if (own < 2) ids[static_cast<std::size_t>(own)] = squad.id;
        ++own;
    }
    CHECK(own == 2);
    end_active(match);
    advance_to(match, 0);
    const HexSquad* first = match.squad_by_id(0, ids[0]);
    const HexSquad* second = match.squad_by_id(0, ids[1]);
    CHECK(first != nullptr && second != nullptr);
    if (first == nullptr || second == nullptr) return;
    CHECK(first->ready && second->ready);
    CHECK(first->ap == first->max_ap);
    CHECK(second->ap == second->max_ap);
    CHECK(first->can_attack && second->can_attack);
    CHECK(!match.moves_for(*first).empty());
    const int first_ap = first->ap;
    const int second_ap = second->ap;
    CHECK(move_toward(match, 0, ids[0], match.sites()[0].center));
    const HexSquad* moved = match.squad_by_id(0, ids[0]);
    const HexSquad* untouched = match.squad_by_id(0, ids[1]);
    CHECK(moved != nullptr && untouched != nullptr);
    if (moved != nullptr && untouched != nullptr) {
        CHECK(moved->ap < first_ap);
        CHECK(untouched->ap == second_ap);  // AP 各算各的
    }
}

TEST(HexAttackCostsOneApAndAllowsMoveAfter) {
    HexConfig config = base_config();
    config.start_wallet = 20;
    config.terrain_override = all_plain();
    HexMatch match = start_with(config);
    advance_to(match, 0);
    CHECK(deploy_near(match, 0, match.sites()[0].center, kHexCardSpear));
    const std::uint16_t id = first_id(match, 0);
    end_active(match);
    const Axial center = match.sites()[0].center;
    for (int turn = 0; turn < 20; ++turn) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, id);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        if (hex_distance(squad->pos, center) <= 1) break;
        if (!move_toward(match, 0, id, center)) break;
        end_active(match);
    }
    advance_to(match, 0);
    HexSquad* squad = const_cast<HexSquad*>(match.squad_by_id(0, id));
    CHECK(squad != nullptr);
    if (squad == nullptr) return;
    if (squad->ap < 1 || !squad->can_attack) {
        end_active(match);
        advance_to(match, 0);
        squad = const_cast<HexSquad*>(match.squad_by_id(0, id));
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
    }
    CHECK(squad->can_attack);
    CHECK(squad->ap >= kHexAttackCost);
    const int ap_before = squad->ap;
    const HexSquad* guard = nullptr;
    for (const HexSquad& other : match.squads()) {
        if (other.owner == -1 && other.guard_site == 0) guard = &other;
    }
    CHECK(guard != nullptr);
    if (guard == nullptr) return;
    const int guard_hp = guard->hp;
    CHECK(match.attack(0, id, guard->pos) == PlayResult::Ok);
    CHECK(match.squad_by_id(0, id)->ap == ap_before - kHexAttackCost);
    CHECK(!match.squad_by_id(0, id)->can_attack);
    const HexSquad* guard_after = nullptr;
    for (const HexSquad& other : match.squads()) {
        if (other.owner == -1 && other.guard_site == 0) guard_after = &other;
    }
    CHECK(guard_after != nullptr);
    if (guard_after != nullptr) CHECK(guard_after->hp == guard_hp - kHexSpearDamage);
    // 攻击后仍能移动；同一回合不能再攻击。
    const int ap_after_attack = match.squad_by_id(0, id)->ap;
    if (ap_after_attack > 0 && !match.moves_for(*match.squad_by_id(0, id)).empty()) {
        CHECK(match.move_squad(0, id,
                               match.moves_for(*match.squad_by_id(0, id)).front().cell) ==
              PlayResult::Ok);
    }
    const int ap_after_move = match.squad_by_id(0, id)->ap;
    const Axial guard_cell = guard->pos;
    CHECK(match.attack(0, id, guard_cell) != PlayResult::Ok);
    CHECK(match.squad_by_id(0, id)->ap == ap_after_move);
}

TEST(HexGuardBlocksCaptureAndShootsOnlyCurrentIntruder) {
    HexConfig config = base_config();
    config.start_wallet = 40;
    config.terrain_override = all_plain();
    config.guard_sites_override = {0};  // 只保留目标点守军，避免长途行军被别的点误伤
    config.guard_damage_override = 1;   // 夹具降低守军伤害，专测目标选择与占领阻挡
    HexMatch match = start_with(config);
    const Axial center = match.sites()[0].center;
    const std::vector<Axial> neighbors = hex_neighbors(center);
    CHECK(neighbors.size() >= 2);
    if (neighbors.size() < 2) return;

    // 先走远路的一方：否则近方会在对方长途行军期间被守军反复射击。
    advance_to(match, 1);
    CHECK(deploy_near(match, 1, center, kHexCardSpear));
    const std::uint16_t other = first_id(match, 1);
    CHECK(walk_to(match, 1, other, neighbors[1], 60));
    end_active(match);

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, center, kHexCardSpear));
    const std::uint16_t intruder = first_id(match, 0);
    CHECK(walk_to(match, 0, intruder, neighbors[0], 60));

    const HexSquad* seat0_squad = match.squad_by_id(0, intruder);
    const HexSquad* seat1_squad = match.squad_by_id(1, other);
    CHECK(seat0_squad != nullptr && seat1_squad != nullptr);
    if (seat0_squad == nullptr || seat1_squad == nullptr) return;
    CHECK(match.in_site_region(0, seat0_squad->pos));
    CHECK(match.in_site_region(0, seat1_squad->pos));
    const int seat0_hp = seat0_squad->hp;
    const int seat1_hp = seat1_squad->hp;
    CHECK(match.end_turn(0) == PlayResult::Ok);
    const HexSquad* after0 = match.squad_by_id(0, intruder);
    const HexSquad* other_after = match.squad_by_id(1, other);
    CHECK(after0 != nullptr && other_after != nullptr);
    if (after0 != nullptr) CHECK(after0->hp == seat0_hp - 1);
    if (other_after != nullptr) CHECK(other_after->hp == seat1_hp);  // 只打当前玩家
    // 守军存活时不能开始/推进占领。
    CHECK(match.guards_remaining(0) > 0);
    CHECK(match.sites()[0].owner == -1);
    CHECK(match.sites()[0].capturer == -1);
    CHECK(match.sites()[0].progress == 0);
}

// ---- 地形建设限制 / 争夺易主 -----------------------------------------------

TEST(HexTerrainBuildRejection) {
    std::vector<std::uint8_t> terrain = all_plain();
    HexConfig config = base_config();
    config.start_wallet = 40;
    config.owned_sites_override[0] = {0};
    config.terrain_override = terrain;
    HexMatch match = start_with(config);
    const Axial center = match.sites()[0].center;
    std::vector<Axial> region;
    for (const Axial cell : hex_range(center, kHexSiteRadius)) region.push_back(cell);
    CHECK(region.size() >= 5);
    if (region.size() < 5) return;
    const Axial forest = region[1];
    const Axial highland = region[2];
    const Axial bridge = region[3];
    // 直接改地图，再重建对局夹具以让规则读取新地形。
    HexConfig tweaked = config;
    tweaked.terrain_override[static_cast<std::size_t>(index_in(match.map(), forest))] =
        kHexTerrainForest;
    tweaked.terrain_override[static_cast<std::size_t>(index_in(match.map(), highland))] =
        kHexTerrainHighland;
    tweaked.terrain_override[static_cast<std::size_t>(index_in(match.map(), bridge))] =
        kHexTerrainBridge;
    HexMatch built = start_with(tweaked);
    advance_to(built, 0);
    const std::vector<Axial> cells =
        built.build_cells(0, static_cast<int>(HexBuildKind::Defense));
    const auto has = [&](Axial cell) {
        return std::find(cells.begin(), cells.end(), cell) != cells.end();
    };
    CHECK(has(forest));
    CHECK(has(highland));
    CHECK(!has(bridge));
    CHECK(built.build(0, static_cast<int>(HexBuildKind::Defense), bridge) ==
          PlayResult::BadPlacement);

    // 家园兵营同样拒绝桥/浅滩。
    const std::uint16_t barracks = building_of_kind(built, 0, HexBuildKind::Barracks);
    CHECK(built.demolish(0, barracks) == PlayResult::Ok);
    const std::vector<Axial> home = built.home_cells(0);
    CHECK(!home.empty());
    if (home.empty()) return;
    HexConfig home_tweaked = tweaked;
    const Axial ford = home.front();
    home_tweaked.terrain_override[static_cast<std::size_t>(index_in(built.map(), ford))] =
        kHexTerrainFord;
    HexMatch barracks_match = start_with(home_tweaked);
    advance_to(barracks_match, 0);
    const std::uint16_t opening =
        building_of_kind(barracks_match, 0, HexBuildKind::Barracks);
    CHECK(barracks_match.demolish(0, opening) == PlayResult::Ok);
    const std::vector<Axial> barracks_cells = barracks_match.barracks_build_cells(0);
    CHECK(std::find(barracks_cells.begin(), barracks_cells.end(), ford) ==
          barracks_cells.end());
    CHECK(barracks_match.build(0, static_cast<int>(HexBuildKind::Barracks), ford) ==
          PlayResult::BadPlacement);
}

TEST(HexCaptureContestedAndTakeoverClearsTower) {
    HexConfig config = base_config();
    config.start_wallet = 60;
    config.terrain_override = all_plain();
    config.owned_sites_override[0] = {0};
    HexMatch match = start_with(config);
    advance_to(match, 0);
    const Axial center = match.sites()[0].center;
    const std::vector<Axial> cells = match.build_cells(0, static_cast<int>(HexBuildKind::Defense));
    CHECK(!cells.empty());
    if (cells.empty()) return;
    const Axial tower_cell = cells.front();
    CHECK(match.build(0, static_cast<int>(HexBuildKind::Defense), tower_cell) ==
          PlayResult::Ok);
    const std::uint16_t tower_id = 0;
    (void)tower_id;
    const std::vector<Axial> neighbors = hex_neighbors(center);
    Axial seat0_cell = center;
    Axial seat1_cell = center;
    for (const Axial cell : neighbors) {
        if (cell == tower_cell) continue;
        if (seat0_cell == center) {
            seat0_cell = cell;
        } else if (seat1_cell == center) {
            seat1_cell = cell;
        }
    }
    CHECK(seat0_cell != center && seat1_cell != center);
    if (seat0_cell == center || seat1_cell == center) return;

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, center, kHexCardSpear));
    const std::uint16_t defender = first_id(match, 0);
    CHECK(walk_to(match, 0, defender, seat0_cell, 40));
    end_active(match);
    advance_to(match, 1);
    CHECK(deploy_near(match, 1, center, kHexCardSpear));
    const std::uint16_t attacker = first_id(match, 1);
    CHECK(walk_to(match, 1, attacker, seat1_cell, 40));
    end_active(match);

    advance_to(match, 0);
    CHECK(match.in_site_region(0, match.squad_by_id(0, defender)->pos));
    CHECK(match.in_site_region(0, match.squad_by_id(1, attacker)->pos));
    CHECK(match.sites()[0].contested);
    CHECK(match.sites()[0].owner == 0);
    // 防守方离开区域：不再 contested，随后由攻击方完成两次占领检查。
    const Axial retreat = offset_to_axial(4, 4);
    CHECK(walk_to(match, 0, defender, retreat, 80));
    CHECK(!match.in_site_region(0, match.squad_by_id(0, defender)->pos));
    end_active(match);
    CHECK(!match.sites()[0].contested);
    for (int guard = 0; guard < 20 && match.sites()[0].owner != 1; ++guard) {
        advance_to(match, 1);
        if (match.sites()[0].owner == 1) break;
        const HexSquad* squad = match.squad_by_id(1, attacker);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        CHECK(match.end_turn(1) == PlayResult::Ok);
    }
    CHECK(match.sites()[0].owner == 1);
    CHECK(match.territory(0) == 1);
    CHECK(match.territory(1) == 2);
    bool tower_left = false;
    for (const HexTower& tower : match.towers()) {
        if (tower.owner == 0 && tower.site_id == 0) tower_left = true;
    }
    CHECK(!tower_left);
}

// ---- 经济 / 收入 -----------------------------------------------------------

TEST(HexIncomeStartsSecondOwnTurnAndResourceTower) {
    HexConfig config = base_config();
    config.start_wallet = 2;
    config.owned_sites_override[0] = {0};
    HexMatch match = start_with(config);
    CHECK(match.player(0).wallet == 2);

    advance_to(match, 0);
    CHECK(match.player(0).wallet == 2);  // 第一个自己回合没有收入
    const int first_turn = match.player(0).turns_taken;
    end_active(match);
    advance_to(match, 0);
    CHECK(match.player(0).turns_taken == first_turn + 1);
    CHECK(match.player(0).wallet == 4);  // 核心 1 + 小点 1
    CHECK(match.player(0).earned == 1);

    const std::vector<Axial> cells = match.build_cells(0, static_cast<int>(HexBuildKind::Resource));
    CHECK(!cells.empty());
    if (cells.empty()) return;
    CHECK(match.build(0, static_cast<int>(HexBuildKind::Resource), cells.front()) ==
          PlayResult::Ok);
    CHECK(match.player(0).wallet == 2);
    end_active(match);
    advance_to(match, 0);
    CHECK(match.player(0).wallet == 5);  // 核心 1 + 据点 1 + 资源塔 1
    CHECK(match.player(0).earned == 3);  // 1（据点）+ 1（据点）+ 1（资源塔）
}

// ---- 建筑 / 生产 / 拆除 ----------------------------------------------------

TEST(HexBuildTowerKindsCompletionAndDemolish) {
    HexConfig config = base_config();
    config.start_wallet = 30;
    config.owned_sites_override[0] = {0, 4, 5, 6, 7};
    HexMatch match = start_with(config);
    advance_to(match, 0);
    CHECK(match.player(0).wallet == 30);

    const std::array<HexBuildKind, 5> kinds{
        HexBuildKind::Defense, HexBuildKind::Resource, HexBuildKind::Evolution,
        HexBuildKind::Magic, HexBuildKind::Hero};
    std::vector<std::pair<std::uint16_t, Axial>> built;
    for (const HexBuildKind kind : kinds) {
        const std::vector<Axial> cells = match.build_cells(0, static_cast<int>(kind));
        CHECK(!cells.empty());
        if (cells.empty()) return;
        const Axial cell = cells.front();
        CHECK(match.build(0, static_cast<int>(kind), cell) == PlayResult::Ok);
        std::uint16_t id = 0;
        for (const HexTower& tower : match.towers()) {
            if (tower.pos == cell && tower.owner == 0) id = tower.id;
        }
        CHECK(id != 0);
        built.push_back({id, cell});
    }
    CHECK(match.player(0).wallet == 30 - 5 * kHexTowerCost);
    for (const auto& entry : built) {
        const HexTower* tower = match.tower_by_id(entry.first);
        CHECK(tower != nullptr);
        if (tower == nullptr) continue;
        CHECK(!tower->ready);
        CHECK(tower->hp == kHexStructureHp);
        if (tower->kind == static_cast<int>(HexBuildKind::Defense)) {
            CHECK(tower->damage == kHexDefenseDamage);
            CHECK(tower->range == kHexDefenseRange);
        }
    }
    // 一个据点只能一座塔。
    const Axial first_cell = built.front().second;
    const HexTower* first_tower = match.tower_by_id(built.front().first);
    CHECK(first_tower != nullptr);
    if (first_tower != nullptr) {
        CHECK(match.build(0, static_cast<int>(HexBuildKind::Resource), first_cell) ==
              PlayResult::TowerLimit);
    }
    // 未占据点 / 非法 kind：拒绝且不改变状态。
    const std::uint32_t revision = match.revision();
    CHECK(match.build(0, static_cast<int>(HexBuildKind::Defense),
                      match.sites()[1].center) == PlayResult::BadPlacement);
    CHECK(match.build(0, 9, first_cell) == PlayResult::BadSlot);
    CHECK(match.revision() == revision);

    end_active(match);
    advance_to(match, 0);
    for (const auto& entry : built) {
        const HexTower* tower = match.tower_by_id(entry.first);
        CHECK(tower != nullptr);
        if (tower != nullptr) {
            CHECK(tower->ready);
            CHECK(tower->hp == tower->max_hp);
        }
    }
    // 拆除返还原价一半。
    const int wallet_before = match.player(0).wallet;
    const std::uint16_t defense_id = built[0].first;
    CHECK(match.demolish(0, defense_id) == PlayResult::Ok);
    CHECK(match.player(0).wallet == wallet_before + kHexTowerCost / 2);
    CHECK(match.tower_by_id(defense_id) == nullptr);

    // 兵营拆除返还 2，随后可重建（下个自己回合完工）。
    const std::uint16_t barracks = building_of_kind(match, 0, HexBuildKind::Barracks);
    CHECK(barracks != 0);
    const int wallet_before_barracks = match.player(0).wallet;
    CHECK(match.demolish(0, barracks) == PlayResult::Ok);
    CHECK(match.player(0).wallet == wallet_before_barracks + kHexBarracksCost / 2);
    CHECK(building_of_kind(match, 0, HexBuildKind::Barracks) == 0);
    const std::vector<Axial> barracks_cells = match.barracks_build_cells(0);
    CHECK(!barracks_cells.empty());
    if (barracks_cells.empty()) return;
    CHECK(match.build(0, static_cast<int>(HexBuildKind::Barracks),
                      barracks_cells.front()) == PlayResult::Ok);
    CHECK(match.player(0).wallet == wallet_before_barracks + 2 - kHexBarracksCost);
    const std::uint16_t rebuilt = building_of_kind(match, 0, HexBuildKind::Barracks);
    CHECK(rebuilt != 0);
    CHECK(!match.tower_by_id(rebuilt)->ready);
    end_active(match);
    advance_to(match, 0);
    CHECK(match.tower_by_id(rebuilt) != nullptr &&
          match.tower_by_id(rebuilt)->ready);
}

TEST(HexProductionFifoSwitchAndDemolishCancelsWork) {
    HexConfig config = base_config();
    config.start_wallet = 30;
    config.hand_override[0] = {kHexCardArcher, kHexCardArcher, kHexCardArcher};
    config.deck_override[0] = {-1};  // 明确空牌库
    HexMatch match = start_with(config);
    const std::uint16_t barracks = building_of_kind(match, 0, HexBuildKind::Barracks);
    CHECK(barracks != 0);

    advance_to(match, 0);
    CHECK(match.choose_production(0, barracks, kHexCardSpear) == PlayResult::Ok);
    const HexTower* tower = match.tower_by_id(barracks);
    CHECK(tower != nullptr);
    if (tower == nullptr) return;
    CHECK(tower->production == kHexCardSpear);
    CHECK(tower->training == kHexCardSpear);
    CHECK(tower->remaining == kHexSpearProductionTurns);

    // 切换生产选择不取消在途工作。
    CHECK(match.choose_production(0, barracks, kHexCardArcher) == PlayResult::Ok);
    CHECK(match.tower_by_id(barracks)->training == kHexCardSpear);
    CHECK(match.tower_by_id(barracks)->production == kHexCardArcher);
    CHECK(match.choose_production(0, barracks, kHexCardSpear) == PlayResult::Ok);
    CHECK(match.tower_by_id(barracks)->training == kHexCardSpear);
    CHECK(match.tower_by_id(barracks)->production == kHexCardSpear);

    // 空出一个手牌槽：本轮打出一张弓手（牌库为空）。
    CHECK(match.play_card(0, 0, match.deploy_cells(0).front()) == PlayResult::Ok);
    CHECK(match.player(0).hand[0] == -1);
    end_active(match);
    advance_to(match, 0);
    tower = match.tower_by_id(barracks);
    CHECK(match.player(0).hand[0] == kHexCardSpear);  // 生产完成填进空槽
    CHECK(tower->training == -1);
    CHECK(tower->remaining == 0);
    CHECK(tower->production == kHexCardSpear);

    // 打掉刚拿到长矛：同型已离开 FIFO，循环生产重新启动。
    CHECK(match.play_card(0, 0, match.deploy_cells(0).front()) == PlayResult::Ok);
    tower = match.tower_by_id(barracks);
    CHECK(tower->training == kHexCardSpear);

    // 生产中拆除：工作取消，不再产出。
    const int wallet_before = match.player(0).wallet;
    CHECK(match.demolish(0, barracks) == PlayResult::Ok);
    CHECK(match.tower_by_id(barracks) == nullptr);
    CHECK(match.player(0).wallet == wallet_before + kHexBarracksCost / 2);
    CHECK(slot_of(match, 0, kHexCardSpear) < 0);
}

TEST(HexProductionDedupeBySpecificCardAndSpellInHand) {
    HexConfig config = base_config();
    config.start_wallet = 30;
    config.owned_sites_override[0] = {0, 4, 5};
    config.hand_override[0] = {kHexCardSeal, kHexCardArcher, kHexCardArcher};
    config.deck_override[0] = {};
    HexMatch match = start_with(config);
    advance_to(match, 0);

    const std::vector<Axial> site0 = match.build_cells(0, static_cast<int>(HexBuildKind::Magic));
    CHECK(!site0.empty());
    if (site0.empty()) return;
    CHECK(match.build(0, static_cast<int>(HexBuildKind::Magic), site0.front()) ==
          PlayResult::Ok);
    const std::uint16_t tower0 = building_of_kind(match, 0, HexBuildKind::Magic);
    CHECK(tower0 != 0);

    end_active(match);
    advance_to(match, 0);
    CHECK(match.tower_by_id(tower0)->ready);
    // 手里有「封锁」，不阻止生产另一种法术「爆裂」。
    CHECK(match.choose_production(0, tower0, kHexCardBlast) == PlayResult::Ok);
    CHECK(match.tower_by_id(tower0)->training == kHexCardBlast);

    // 第二座法术塔：同卡型不能并行；换天气则可以。
    const std::vector<Axial> site4 = match.build_cells(0, static_cast<int>(HexBuildKind::Magic));
    CHECK(!site4.empty());
    if (site4.empty()) return;
    CHECK(match.build(0, static_cast<int>(HexBuildKind::Magic), site4.front()) ==
          PlayResult::Ok);
    std::uint16_t tower1 = 0;
    for (const HexTower& tower : match.towers()) {
        if (tower.owner == 0 && tower.kind == static_cast<int>(HexBuildKind::Magic) &&
            tower.id != tower0) {
            tower1 = tower.id;
        }
    }
    CHECK(tower1 != 0);
    end_active(match);
    advance_to(match, 0);
    CHECK(match.tower_by_id(tower1)->ready);
    CHECK(match.choose_production(0, tower1, kHexCardBlast) == PlayResult::Ok);
    CHECK(match.tower_by_id(tower1)->training == -1);  // 同卡型已有在途
    CHECK(match.choose_production(0, tower1, kHexCardWeather) == PlayResult::Ok);
    CHECK(match.tower_by_id(tower1)->training == kHexCardWeather);
    // 非法卡型。
    CHECK(match.choose_production(0, tower1, kHexCardSpear) ==
          PlayResult::BadTarget);
}

TEST(HexHeroTowerColorLockAndQuota) {
    HexConfig config = base_config();
    config.start_wallet = 40;
    config.owned_sites_override[0] = {0};
    config.hand_override[0] = {kHexCardArcher, kHexCardArcher, kHexCardArcher};
    config.deck_override[0] = {-1};
    HexMatch match = start_with(config);
    advance_to(match, 0);

    const std::vector<Axial> cells = match.build_cells(0, static_cast<int>(HexBuildKind::Hero));
    CHECK(!cells.empty());
    if (cells.empty()) return;
    CHECK(match.build(0, static_cast<int>(HexBuildKind::Hero), cells.front()) ==
          PlayResult::Ok);
    const std::uint16_t hero_tower = building_of_kind(match, 0, HexBuildKind::Hero);
    CHECK(hero_tower != 0);
    end_active(match);
    advance_to(match, 0);
    CHECK(match.tower_by_id(hero_tower)->ready);

    // 只有本联盟对应的英雄可选。
    CHECK(match.choose_production(0, hero_tower, kHexCardHeroRanged) ==
          PlayResult::BadTarget);
    CHECK(match.choose_production(0, hero_tower, kHexCardHeroGuard) == PlayResult::Ok);
    CHECK(match.tower_by_id(hero_tower)->training == kHexCardHeroGuard);
    CHECK(match.tower_by_id(hero_tower)->remaining == kHexHeroProductionTurns);

    // 3 个自己回合开始后产出；配额 1 被消耗。
    for (int i = 0; i < 3; ++i) {
        end_active(match);
        advance_to(match, 0);
    }
    CHECK(match.player(0).hero_quota == 0);
    bool got_hero = false;
    for (const HexCard& card : match.player(0).deck) {
        if (card.id == kHexCardHeroGuard) got_hero = true;
    }
    for (const HexCard& card : match.player(0).hand_cards) {
        if (card.id == kHexCardHeroGuard) got_hero = true;
    }
    CHECK(got_hero);
    CHECK(match.choose_production(0, hero_tower, kHexCardHeroGuard) == PlayResult::Ok);
    CHECK(match.tower_by_id(hero_tower)->training == -1);

    // 英雄配额在生产时已消耗：把英雄弃掉也不返还。
    CHECK(match.play_card(0, 0, match.deploy_cells(0).front()) == PlayResult::Ok);
    CHECK(match.player(0).hand[0] == kHexCardHeroGuard);
    CHECK(match.discard(0, 0) == PlayResult::Ok);
    CHECK(match.player(0).hero_quota == 0);
    CHECK(match.tower_by_id(hero_tower)->training == -1);
}

// ---- 进化 / 冻结卡牌 -------------------------------------------------------

TEST(HexEvolutionResearchAndFrozenCardStats) {
    HexConfig config = base_config();
    config.start_wallet = 40;
    config.owned_sites_override[0] = {0};
    config.hand_override[0] = {kHexCardSpear, kHexCardArcher, kHexCardSpear};
    config.deck_override[0] = {kHexCardArcher, kHexCardArcher};
    HexMatch match = start_with(config);
    CHECK(match.hand_card(0, 0).form == 0);
    advance_to(match, 0);
    CHECK(match.hand_card(0, 0).damage == 4);
    CHECK(match.hand_card(0, 0).hp == 17);  // 先锋被动 +2

    const std::vector<Axial> cells = match.build_cells(0, static_cast<int>(HexBuildKind::Evolution));
    CHECK(!cells.empty());
    if (cells.empty()) return;
    CHECK(match.build(0, static_cast<int>(HexBuildKind::Evolution), cells.front()) ==
          PlayResult::Ok);
    const std::uint16_t evolution_tower = building_of_kind(match, 0, HexBuildKind::Evolution);
    CHECK(evolution_tower != 0);
    end_active(match);
    advance_to(match, 0);
    CHECK(match.tower_by_id(evolution_tower)->ready);
    CHECK(match.start_evolution(0, evolution_tower, 1) == PlayResult::Ok);
    CHECK(match.tower_by_id(evolution_tower)->remaining == 1);
    end_active(match);
    advance_to(match, 0);
    CHECK(match.player(0).spear_form == 2);

    // 研究前生成的旧牌保持旧形态。
    CHECK(match.hand_card(0, 0).form == 0);
    CHECK(match.hand_card(0, 0).damage == 4);
    const std::uint16_t old_id = first_id(match, 0);
    (void)old_id;
    CHECK(deploy_near(match, 0, match.player(0).core, kHexCardSpear));
    const HexSquad* old_squad = first_squad(match, 0);
    CHECK(old_squad != nullptr);
    if (old_squad == nullptr) return;
    CHECK(old_squad->form == 0);
    CHECK(old_squad->damage == 4);
    // 第二张旧矛也出掉，清空 FIFO 中的长矛。
    CHECK(deploy_near(match, 0, match.player(0).core, kHexCardSpear));

    // 新生产的卡在生成时冻结当前形态。
    const std::uint16_t barracks = building_of_kind(match, 0, HexBuildKind::Barracks);
    CHECK(barracks != 0);
    CHECK(match.choose_production(0, barracks, kHexCardSpear) == PlayResult::Ok);
    CHECK(match.tower_by_id(barracks)->training == kHexCardSpear);
    end_active(match);
    advance_to(match, 0);
    bool found_new = false;
    for (const HexCard& card : match.player(0).hand_cards) {
        if (card.id != kHexCardSpear) continue;
        found_new = true;
        CHECK(card.form == 2);
        CHECK(card.damage == 5);  // 突击 +1
        CHECK(card.ap == 4);      // 3 + 1
    }
    for (const HexCard& card : match.player(0).deck) {
        if (card.id != kHexCardSpear) continue;
        found_new = true;
        CHECK(card.form == 2);
        CHECK(card.damage == 5);
        CHECK(card.ap == 4);
    }
    CHECK(found_new);
}

// ---- 移动逐格结算 / 事件 ---------------------------------------------------

TEST(HexMoveThroughEventConsumesItAndSupportsCardVsNoCard) {
    HexConfig config = base_config();
    config.start_wallet = 5;
    config.terrain_override = all_plain();
    config.event_roll_override = 1;  // 1-4：+2 资源，无卡
    const std::array<int, kHexPlayers> order_colors{2, 0, 1, 3};
    HexMatch match = start_with(config, order_colors);
    advance_to(match, 0);
    const Axial start = offset_to_axial(5, 4);
    CHECK(deploy_near(match, 0, start, kHexCardSpear));
    const std::uint16_t id = first_id(match, 0);
    CHECK(id != 0);
    end_active(match);
    advance_to(match, 0);
    const Axial destination = offset_to_axial(9, 4);  // 越过事件格 (8,4)
    const int hand_before = match.player(0).hand[0];
    const int wallet_before = match.player(0).wallet;
    CHECK(match.move_squad(0, id, destination) == PlayResult::Ok);
    CHECK(match.squad_by_id(0, id) != nullptr);
    CHECK(match.squad_by_id(0, id)->pos == destination);
    CHECK(match.event_cells()[0].used);  // 事件格 (8,4) 在路径中间被触发
    CHECK(match.player(0).wallet == wallet_before + 2);
    CHECK(match.player(0).hand[0] == hand_before);  // 1-4 不自动给卡
    bool log_ok = false;
    for (const std::string& line : match.log()) {
        if (line.find("d20=1") != std::string::npos &&
            line.find("无卡牌") != std::string::npos) {
            log_ok = true;
        }
    }
    CHECK(log_ok);

    // 同 seed / 同路径 / 同骰子覆盖：结果确定。
    HexMatch second = start_with(config, order_colors);
    advance_to(second, 0);
    CHECK(deploy_near(second, 0, start, kHexCardSpear));
    const std::uint16_t second_id = first_id(second, 0);
    end_active(second);
    advance_to(second, 0);
    CHECK(second.move_squad(0, second_id, destination) == PlayResult::Ok);
    CHECK(second.event_cells()[0].used);
    CHECK(second.player(0).wallet == wallet_before + 2);

    // 5-8：事件给免费「行军」卡。
    HexConfig card_config = config;
    card_config.event_roll_override = 6;
    HexMatch card_match = start_with(card_config, order_colors);
    advance_to(card_match, 0);
    CHECK(deploy_near(card_match, 0, start, kHexCardSpear));
    const std::uint16_t card_id = first_id(card_match, 0);
    end_active(card_match);
    advance_to(card_match, 0);
    CHECK(card_match.move_squad(0, card_id, destination) == PlayResult::Ok);
    bool saw_march = false;
    for (const HexCard& card : card_match.player(0).deck) {
        if (card.id == kHexCardMarch) saw_march = true;
    }
    for (const HexCard& card : card_match.player(0).hand_cards) {
        if (card.id == kHexCardMarch) saw_march = true;
    }
    CHECK(saw_march);
    // 事件格全局一次性。
    end_active(card_match);
    advance_to(card_match, 0);
    const int wallet_after = card_match.player(0).wallet;
    const HexSquad* squad = card_match.squad_by_id(0, card_id);
    if (squad != nullptr && squad->ap > 0) {
        (void)card_match.move_squad(0, card_id, offset_to_axial(10, 4));
        CHECK(card_match.player(0).wallet == wallet_after);
    }
}

// ---- 法术 ------------------------------------------------------------------

TEST(HexBlastHitsBothSidesAndSealAndWeatherExpire) {
    HexConfig config = base_config();
    config.start_wallet = 40;
    config.terrain_override = all_plain();
    config.hand_override[0] = {kHexCardBlast, kHexCardSpear, kHexCardSpear};
    config.deck_override[0] = {};
    HexMatch match = start_with(config);
    advance_to(match, 0);
    CHECK(deploy_near(match, 0, offset_to_axial(5, 4), kHexCardSpear));
    end_active(match);
    advance_to(match, 0);
    CHECK(deploy_near(match, 0, offset_to_axial(4, 4), kHexCardSpear));
    const HexSquad* first = first_squad(match, 0);
    CHECK(first != nullptr);
    if (first == nullptr) return;
    const Axial first_pos = first->pos;
    // 目标选在两张牌中间，自己的两个兵团都在范围里。
    const int blast_slot = slot_of(match, 0, kHexCardBlast);
    CHECK(blast_slot >= 0);
    CHECK(match.play_card(0, blast_slot, first_pos) == PlayResult::Ok);
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner != 0) continue;
        CHECK(squad.hp == squad.max_hp - 3);
    }

    // 封锁：合法空格被服务器路径校验排除；施放者下个回合开始解除。
    HexConfig seal_config = base_config();
    seal_config.start_wallet = 40;
    seal_config.terrain_override = all_plain();
    seal_config.hand_override[0] = {kHexCardSeal, kHexCardSpear, kHexCardSpear};
    seal_config.deck_override[0] = {};
    HexMatch seal_match = start_with(seal_config);
    advance_to(seal_match, 0);
    CHECK(deploy_near(seal_match, 0, offset_to_axial(5, 4), kHexCardSpear));
    const std::uint16_t seal_squad = first_id(seal_match, 0);
    end_active(seal_match);
    advance_to(seal_match, 0);
    const Axial sealed_cell = offset_to_axial(4, 4);
    const int seal_slot = slot_of(seal_match, 0, kHexCardSeal);
    CHECK(seal_slot >= 0);
    CHECK(seal_match.play_card(0, seal_slot, sealed_cell) == PlayResult::Ok);
    CHECK(seal_match.cell_blocked(sealed_cell));
    for (const MoveOption& option : seal_match.moves_for(*seal_match.squad_by_id(0, seal_squad))) {
        CHECK(option.cell != sealed_cell);
    }
    CHECK(seal_match.move_squad(0, seal_squad, sealed_cell) == PlayResult::BadTarget);
    end_active(seal_match);
    advance_to(seal_match, 0);
    CHECK(!seal_match.cell_blocked(sealed_cell));
}

TEST(HexWeatherReducesRangedReachUntilNextOwnTurn) {
    HexConfig config = base_config();
    config.start_wallet = 40;
    config.terrain_override = all_plain();
    config.hand_override[0] = {kHexCardWeather, kHexCardArcher, kHexCardArcher};
    config.deck_override[0] = {kHexCardWeather, kHexCardWeather};
    HexMatch match = start_with(config);
    advance_to(match, 0);
    CHECK(deploy_near(match, 0, offset_to_axial(8, 5), kHexCardArcher));
    const std::uint16_t id = first_id(match, 0);
    end_active(match);
    const Axial site = match.sites()[0].center;
    // 把弓手推到距守军 2 格的位置，然后结束回合等下一次自己回合。
    for (int turn = 0; turn < 12; ++turn) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, id);
        if (squad == nullptr) return;
        if (hex_distance(squad->pos, site) <= 2) break;
        if (!move_toward(match, 0, id, site)) break;
        end_active(match);
    }
    if (!match.finished() && match.active() == 0) end_active(match);
    advance_to(match, 0);
    const HexSquad* squad = match.squad_by_id(0, id);
    CHECK(squad != nullptr);
    if (squad == nullptr) return;
    CHECK(hex_distance(squad->pos, site) <= 2);
    CHECK(squad->ready);
    const int weather_slot = slot_of(match, 0, kHexCardWeather);
    CHECK(weather_slot >= 0);
    CHECK(match.play_card(0, weather_slot, match.player(0).core) == PlayResult::Ok);
    CHECK(match.weather());
    // 天气下射程 2 → 1：距离 2 的守军不再在目标列表里。
    if (hex_distance(squad->pos, site) == 2) {
        const std::vector<Axial> targets = match.targets_for(*squad);
        for (const Axial target : targets) {
            CHECK(hex_distance(squad->pos, target) != 2);
        }
    }
    end_active(match);
    advance_to(match, 0);
    CHECK(!match.weather());
    const HexSquad* after = match.squad_by_id(0, id);
    if (after != nullptr && after->ready && after->can_attack &&
        hex_distance(after->pos, site) == 2) {
        const std::vector<Axial> targets = match.targets_for(*after);
        bool saw_guard = false;
        for (const Axial target : targets) {
            for (const HexSquad& guard : match.squads()) {
                if (guard.owner == -1 && guard.pos == target) saw_guard = true;
            }
        }
        CHECK(saw_guard);
    }
}

// ---- 陷阱 ------------------------------------------------------------------

TEST(HexTrapsGeoBehaviorJudgment) {
    // 地理陷阱：敌方踏入本格扣 2 点。
    HexConfig geo = base_config();
    geo.start_wallet = 60;
    geo.terrain_override = all_plain();
    geo.hand_override[0] = {kHexCardTrapGeo, kHexCardArcher, kHexCardArcher};
    geo.deck_override[0] = {};
    HexMatch geo_match = start_with(geo);
    advance_to(geo_match, 0);
    const Axial trap_cell = offset_to_axial(4, 2);
    CHECK(geo_match.play_card(0, 0, trap_cell) == PlayResult::Ok);
    CHECK(geo_match.traps().size() == 1);
    CHECK(geo_match.traps()[0].owner == 0);
    end_active(geo_match);
    advance_to(geo_match, 1);
    CHECK(deploy_near(geo_match, 1, trap_cell, kHexCardSpear));
    const std::uint16_t enemy = first_id(geo_match, 1);
    CHECK(walk_to(geo_match, 1, enemy, trap_cell, 80));
    const HexSquad* hit = geo_match.squad_by_id(1, enemy);
    CHECK(hit != nullptr);
    if (hit != nullptr) CHECK(hit->hp == hit->max_hp - 2);
    CHECK(geo_match.traps().empty());

    // 行为陷阱：敌方在本辖区攻击后扣 2 点。
    HexConfig behavior = geo;
    behavior.hand_override[0] = {kHexCardTrapBehavior, kHexCardArcher, kHexCardArcher};
    HexMatch behavior_match = start_with(behavior);
    advance_to(behavior_match, 0);
    CHECK(behavior_match.play_card(0, 0, trap_cell) == PlayResult::Ok);
    end_active(behavior_match);
    advance_to(behavior_match, 1);
    CHECK(deploy_near(behavior_match, 1, offset_to_axial(4, 3), kHexCardSpear));
    const std::uint16_t attacker = first_id(behavior_match, 1);
    CHECK(walk_to(behavior_match, 1, attacker, offset_to_axial(4, 3), 80));
    if (!behavior_match.finished() && behavior_match.active() == 1) {
        const HexSquad* ready = behavior_match.squad_by_id(1, attacker);
        if (ready == nullptr || ready->ap < 1 || !ready->can_attack) {
            end_active(behavior_match);
        }
    }
    advance_to(behavior_match, 1);
    const HexSquad* before = behavior_match.squad_by_id(1, attacker);
    CHECK(before != nullptr);
    if (before == nullptr) return;
    const int hp_before = before->hp;
    CHECK(behavior_match.attack(1, attacker, behavior_match.player(0).core) ==
          PlayResult::Ok);
    const HexSquad* after = behavior_match.squad_by_id(1, attacker);
    CHECK(after != nullptr);
    if (after != nullptr) CHECK(after->hp == hp_before - 2);
    CHECK(behavior_match.traps().empty());

    // 判定陷阱：d20 11-20 扣 1 AP；5 不扣。
    HexConfig judgment = geo;
    judgment.hand_override[0] = {kHexCardTrapJudgment, kHexCardArcher, kHexCardArcher};
    judgment.event_roll_override = 15;
    HexMatch judgment_match = start_with(judgment);
    advance_to(judgment_match, 0);
    CHECK(judgment_match.play_card(0, 0, trap_cell) == PlayResult::Ok);
    end_active(judgment_match);
    advance_to(judgment_match, 1);
    CHECK(deploy_near(judgment_match, 1, trap_cell, kHexCardSpear));
    const std::uint16_t judged = first_id(judgment_match, 1);
    const Axial approach = offset_to_axial(5, 2);  // 陷阱东侧邻格
    CHECK(walk_to(judgment_match, 1, judged, approach, 80));
    end_active(judgment_match);
    advance_to(judgment_match, 1);
    CHECK(judgment_match.move_squad(1, judged, trap_cell) == PlayResult::Ok);
    const HexSquad* judged_squad = judgment_match.squad_by_id(1, judged);
    CHECK(judged_squad != nullptr);
    if (judged_squad != nullptr) CHECK(judged_squad->ap == 1);  // 走 1 格后剩 2，再扣 1
    CHECK(judgment_match.traps().empty());

    HexConfig unlucky = judgment;
    unlucky.event_roll_override = 5;
    HexMatch unlucky_match = start_with(unlucky);
    advance_to(unlucky_match, 0);
    CHECK(unlucky_match.play_card(0, 0, trap_cell) == PlayResult::Ok);
    end_active(unlucky_match);
    advance_to(unlucky_match, 1);
    CHECK(deploy_near(unlucky_match, 1, trap_cell, kHexCardSpear));
    const std::uint16_t lucky = first_id(unlucky_match, 1);
    CHECK(walk_to(unlucky_match, 1, lucky, approach, 80));
    end_active(unlucky_match);
    advance_to(unlucky_match, 1);
    CHECK(unlucky_match.move_squad(1, lucky, trap_cell) == PlayResult::Ok);
    const HexSquad* lucky_squad = unlucky_match.squad_by_id(1, lucky);
    CHECK(lucky_squad != nullptr);
    if (lucky_squad != nullptr) CHECK(lucky_squad->ap == 2);
}

// ---- 英雄 / 部署效果 -------------------------------------------------------

TEST(HexHeroesDeployEffects) {
    // 守卫英雄：部署治疗相邻友军 2。
    HexConfig guard = base_config();
    guard.start_wallet = 30;
    guard.terrain_override = all_plain();
    guard.hand_override[0] = {kHexCardHeroGuard, kHexCardSpear, kHexCardBlast};
    guard.deck_override[0] = {};
    HexMatch guard_match = start_with(guard);
    advance_to(guard_match, 0);
    CHECK(deploy_near(guard_match, 0, offset_to_axial(5, 4), kHexCardSpear));
    const std::uint16_t soldier = first_id(guard_match, 0);
    end_active(guard_match);
    advance_to(guard_match, 0);
    const int blast_slot = slot_of(guard_match, 0, kHexCardBlast);
    CHECK(blast_slot >= 0);
    CHECK(guard_match.play_card(0, blast_slot, guard_match.squad_by_id(0, soldier)->pos) ==
          PlayResult::Ok);
    CHECK(guard_match.squad_by_id(0, soldier)->hp == 14);  // 17 - 3
    CHECK(deploy_near(guard_match, 0, offset_to_axial(4, 4), kHexCardHeroGuard));
    const HexSquad* healed = guard_match.squad_by_id(0, soldier);
    CHECK(healed != nullptr);
    if (healed != nullptr) CHECK(healed->hp == 16);

    // 机动英雄：部署当回合 2 AP。
    HexConfig mobile = base_config();
    mobile.start_wallet = 30;
    mobile.hand_override[0] = {kHexCardHeroMobile, kHexCardArcher, kHexCardArcher};
    mobile.deck_override[0] = {};
    HexMatch mobile_match = start_with(mobile);
    advance_to(mobile_match, 0);
    CHECK(deploy_near(mobile_match, 0, mobile_match.player(0).core, kHexCardHeroMobile));
    const HexSquad* hero = first_squad(mobile_match, 0);
    CHECK(hero != nullptr);
    if (hero != nullptr) {
        CHECK(hero->ready);
        CHECK(hero->ap == 2);
        CHECK(hero->max_ap == 4);
    }

    // 补给英雄：部署 +2 资源。
    HexConfig supply = base_config();
    supply.start_wallet = 30;
    supply.hand_override[0] = {kHexCardHeroSupply, kHexCardArcher, kHexCardArcher};
    supply.deck_override[0] = {};
    HexMatch supply_match = start_with(supply);
    advance_to(supply_match, 0);
    const int wallet_before = supply_match.player(0).wallet;
    CHECK(deploy_near(supply_match, 0, supply_match.player(0).core, kHexCardHeroSupply));
    CHECK(supply_match.player(0).wallet == wallet_before - 4 + 2);

    // 守卫长矛（形态 1）：部署治疗相邻友军 1。
    HexConfig spear_guard = base_config();
    spear_guard.start_wallet = 30;
    spear_guard.terrain_override = all_plain();
    spear_guard.spear_form_override = {1, 0, 0, 0};
    spear_guard.hand_override[0] = {kHexCardSpear, kHexCardSpear, kHexCardBlast};
    spear_guard.deck_override[0] = {};
    HexMatch spear_match = start_with(spear_guard);
    advance_to(spear_match, 0);
    CHECK(deploy_near(spear_match, 0, offset_to_axial(5, 4), kHexCardSpear));
    const std::uint16_t vet = first_id(spear_match, 0);
    end_active(spear_match);
    advance_to(spear_match, 0);
    const int spear_blast_slot = slot_of(spear_match, 0, kHexCardBlast);
    CHECK(spear_blast_slot >= 0);
    CHECK(spear_match.play_card(0, spear_blast_slot,
                                spear_match.squad_by_id(0, vet)->pos) == PlayResult::Ok);
    CHECK(spear_match.squad_by_id(0, vet)->hp == 18);  // 21 - 3
    CHECK(deploy_near(spear_match, 0, offset_to_axial(4, 4), kHexCardSpear));
    CHECK(spear_match.squad_by_id(0, vet)->hp == 19);  // +1
}

TEST(HexRapidFireDeathGivesResource) {
    HexConfig config = base_config();
    config.start_wallet = 40;
    config.terrain_override = all_plain();
    config.archer_form_override = {2, 0, 0, 0};
    config.hand_override[0] = {kHexCardArcher, kHexCardArcher, kHexCardArcher};
    config.deck_override[0] = {kHexCardBlast, kHexCardBlast, kHexCardBlast, kHexCardBlast};
    HexMatch match = start_with(config);
    advance_to(match, 0);
    CHECK(deploy_near(match, 0, offset_to_axial(5, 4), kHexCardArcher));
    const std::uint16_t archer = first_id(match, 0);
    CHECK(archer != 0);
    for (int i = 0; i < 4; ++i) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, archer);
        if (squad == nullptr) break;
        const int slot = slot_of(match, 0, kHexCardBlast);
        CHECK(slot >= 0);
        const int wallet_before = match.player(0).wallet;
        CHECK(match.play_card(0, slot, squad->pos) == PlayResult::Ok);
        if (i == 3) {
            CHECK(match.player(0).wallet == wallet_before - 2 + 1);
        }
        end_active(match);
    }
    CHECK(match.squad_by_id(0, archer) == nullptr);
    bool death_log = false;
    for (const std::string& line : match.log()) {
        if (line.find("速射弓手阵亡") != std::string::npos) death_log = true;
    }
    CHECK(death_log);
}

TEST(HexSquadDeathDoesNotRecycleCard) {
    HexConfig config = base_config();
    config.start_wallet = 20;
    config.terrain_override = all_plain();
    config.guard_sites_override = {0};
    HexMatch match = start_with(config);
    const Axial center = match.sites()[0].center;
    advance_to(match, 0);
    CHECK(deploy_near(match, 0, center, kHexCardSpear));
    const std::uint16_t id = first_id(match, 0);
    CHECK(id != 0);
    end_active(match);
    // 走进守军区域；之后每回合结束挨一次 4 点，直到阵亡。
    const Axial neighbor = hex_neighbors(center).front();
    CHECK(walk_to(match, 0, id, neighbor, 40));
    const std::size_t deck_before_death = match.player(0).deck.size();
    const std::array<int, kHexHandSize> hand_before_death = match.player(0).hand;
    for (int turn = 0; turn < 6 && match.squad_by_id(0, id) != nullptr; ++turn) {
        advance_to(match, 0);
        CHECK(match.end_turn(0) == PlayResult::Ok);
    }
    CHECK(match.squad_by_id(0, id) == nullptr);
    // 阵亡不回牌库、不补手牌：原卡永不回收。
    CHECK(match.player(0).deck.size() == deck_before_death);
    CHECK(match.player(0).hand == hand_before_death);
}

// ---- 占领转移 --------------------------------------------------------------

TEST(HexCaptureTransferClearsTowersTrapsButKeepsResearch) {
    HexConfig config = base_config();
    config.start_wallet = 60;
    config.terrain_override = all_plain();
    config.owned_sites_override[1] = {0};
    config.hand_override[1] = {kHexCardTrapGeo, kHexCardSpear, kHexCardSpear};
    config.deck_override[1] = {};
    HexMatch match = start_with(config);

    advance_to(match, 1);
    const std::vector<Axial> tower_cells =
        match.build_cells(1, static_cast<int>(HexBuildKind::Evolution));
    CHECK(!tower_cells.empty());
    if (tower_cells.empty()) return;
    CHECK(match.build(1, static_cast<int>(HexBuildKind::Evolution), tower_cells.front()) ==
          PlayResult::Ok);
    const std::uint16_t tower_id = building_of_kind(match, 1, HexBuildKind::Evolution);
    CHECK(tower_id != 0);
    const int trap_slot = slot_of(match, 1, kHexCardTrapGeo);
    CHECK(trap_slot >= 0);
    CHECK(match.play_card(1, trap_slot, match.sites()[0].center) == PlayResult::Ok);
    CHECK(match.traps().size() == 1);
    end_active(match);

    advance_to(match, 1);
    CHECK(match.tower_by_id(tower_id)->ready);
    CHECK(match.start_evolution(1, tower_id, 1) == PlayResult::Ok);
    end_active(match);
    advance_to(match, 1);
    CHECK(match.player(1).spear_form == 2);  // 研究完成

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, match.sites()[0].center, kHexCardSpear));
    CHECK(capture_site(match, 0, 0, 80));
    CHECK(match.sites()[0].owner == 0);
    CHECK(match.tower_by_id(tower_id) == nullptr);  // 前主塔被清
    CHECK(match.traps().empty());                    // 前主陷阱被清
    CHECK(match.player(1).spear_form == 2);          // 已完成研究保留
}

// ---- 最后存活 / 加时 / 负面路径 --------------------------------------------

TEST(HexLastSurvivorByCoreAttack) {
    HexConfig config = base_config(8181u, 80);
    config.terrain_override = all_plain();
    config.guard_sites_override = {-1};
    config.core_hp = {45, 3, 0, 0};
    HexMatch match = start_with(config);
    CHECK(match.alive_count() == 2);
    advance_to(match, 0);
    CHECK(deploy_near(match, 0, match.player(1).core, kHexCardSpear));
    const std::uint16_t id = first_id(match, 0);
    end_active(match);  // 刚部署的兵团下个自己回合才激活
    bool won = false;
    for (int guard = 0; guard < 80 && !won; ++guard) {
        advance_to(match, 0);
        if (match.finished()) break;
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
}

TEST(HexOvertimeDrawAtLastRound) {
    HexConfig config = base_config(31337u, 1);
    config.overtime_rounds = 1;
    config.terrain_override = all_plain();
    HexMatch match = start_with(config);
    CHECK(match.round() == 1);
    for (int guard = 0; guard < 20 && !match.finished(); ++guard) end_active(match);
    CHECK(match.finished());
    CHECK(match.winner() == -1);
    CHECK(match.round() == match.last_round());
    CHECK(match.overtime());
}

TEST(HexNegativePathsDoNotMutateState) {
    HexConfig poor = base_config();
    poor.start_wallet = 0;
    poor.hand_override[0] = {kHexCardBlast, kHexCardSpear, kHexCardSpear};
    poor.deck_override[0] = {-1};
    HexMatch poor_match = start_with(poor);
    advance_to(poor_match, 0);
    const std::uint32_t poor_revision = poor_match.revision();
    CHECK(poor_match.play_card(0, 0, poor_match.player(0).core) ==
          PlayResult::NotEnoughResources);
    CHECK(poor_match.revision() == poor_revision);

    HexConfig config = base_config();
    config.start_wallet = 20;
    config.hand_override[0] = {kHexCardBlast, kHexCardSpear, kHexCardSpear};
    config.deck_override[0] = {};
    HexMatch match = start_with(config);
    advance_to(match, 0);
    const std::uint32_t revision = match.revision();
    CHECK(match.play_card(0, -1, match.player(0).core) == PlayResult::BadSlot);
    CHECK(match.play_card(0, 3, match.player(0).core) == PlayResult::BadSlot);
    CHECK(match.revision() == revision);

    // 非当前行动方。
    CHECK(match.play_card(1, 0, match.player(1).core) == PlayResult::NotYourTurn);
    CHECK(match.build(1, 0, match.player(1).core) == PlayResult::NotYourTurn);
    CHECK(match.revision() == revision);

    // 兵营已经存在 / 非法 kind / 非己方建筑。
    const std::uint16_t barracks = building_of_kind(match, 0, HexBuildKind::Barracks);
    CHECK(barracks != 0);
    CHECK(match.build(0, static_cast<int>(HexBuildKind::Barracks),
                      match.home_cells(0).front()) == PlayResult::TowerLimit);
    CHECK(match.build(0, 99, match.home_cells(0).front()) == PlayResult::BadSlot);
    CHECK(match.demolish(0, 9999) == PlayResult::BadTarget);
    const std::uint16_t enemy_barracks = building_of_kind(match, 1, HexBuildKind::Barracks);
    CHECK(match.demolish(0, enemy_barracks) == PlayResult::BadTarget);
    CHECK(match.start_evolution(0, barracks, 1) == PlayResult::EvolutionUnavailable);
    CHECK(match.choose_production(0, barracks, kHexCardBlast) ==
          PlayResult::BadTarget);
    CHECK(match.revision() == revision);

    // 弃牌每回合一次。
    CHECK(match.discard(0, 0) == PlayResult::Ok);
    CHECK(match.discard(0, 1) != PlayResult::Ok);
}

// ---- AI --------------------------------------------------------------------

TEST(HexAiCapturesGuardedSite) {
    HexConfig config = base_config(20261203u, 80);
    config.terrain_override = all_plain();
    HexMatch match = start_with(config);
    HexAi brain;
    brain.reset(0, AiLevel::Hard);
    bool captured = false;
    for (int guard = 0; guard < 20000 && !match.finished() && !captured; ++guard) {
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
    HexConfig config = base_config(0x9E3779B9u + 12345u, 16);
    HexMatch match = start_with(config);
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
    // AI 会设置循环生产（补员）并建造据点设施。
    bool any_production = false;
    for (const HexTower& tower : match.towers()) {
        if (tower.owner >= 0 && tower.production >= 0) any_production = true;
    }
    CHECK(any_production);
    CHECK(match.towers().size() > static_cast<std::size_t>(kHexPlayers));
}
