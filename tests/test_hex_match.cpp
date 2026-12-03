// 六角格回合制的规则回归：
//   · 几何（邻居 / 射程 / 有界 BFS）；
//   · 2D20 先攻与并列重掷、seed 确定性；
//   · 延迟激活、独立 AP、一回合一次攻击；
//   · 两回合占领、争夺标记、易主拆塔；
//   · 钱包 / earned / 粘性门槛 / 牌库循环；
//   · 最后存活、加时平局、全 AI 快速对局。
#include <algorithm>
#include <array>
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

constexpr int kSiteCaptureTest = 4;  // 中央偏左的资源点，到两个核心等距

HexMatch make_match(std::array<int, kHexPlayers> core_hp = {1800, 1800, 1800, 1800},
                    std::uint32_t seed = 20261203u, int normal_rounds = 16,
                    int overtime_rounds = 8) {
    HexMatch match;
    HexConfig config;
    config.seed = seed;
    config.core_hp = core_hp;
    config.normal_rounds = normal_rounds;
    config.overtime_rounds = overtime_rounds;
    const std::array<int, kHexPlayers> colors{0, 1, 2, 3};
    CHECK(match.start(config, colors));
    return match;
}

void end_active(HexMatch& match) {
    if (match.finished() || match.active() < 0) return;
    CHECK(match.end_turn(match.active()) == PlayResult::Ok);
}

void advance_to(HexMatch& match, int seat) {
    for (int guard = 0; guard < 32; ++guard) {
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

bool move_toward(HexMatch& match, int owner, std::uint16_t id, Axial target) {
    const HexSquad* squad = match.squad_by_id(owner, id);
    if (squad == nullptr || !squad->ready || squad->ap <= 0) return false;
    const std::vector<MoveOption> options = match.moves_for(*squad);
    if (options.empty()) return false;
    const int current = hex_distance(squad->pos, target);
    int best_index = -1;
    int best_distance = current;
    int best_cost = -1;
    for (std::size_t i = 0; i < options.size(); ++i) {
        const int distance = hex_distance(options[i].cell, target);
        if (distance > best_distance) continue;
        if (distance < best_distance ||
            (distance == best_distance && options[i].cost > best_cost)) {
            best_index = static_cast<int>(i);
            best_distance = distance;
            best_cost = options[i].cost;
        }
    }
    if (best_index < 0 || best_distance >= current) return false;
    return match.move_squad(owner, id, options[static_cast<std::size_t>(best_index)].cell) ==
           PlayResult::Ok;
}

bool in_region(const HexMatch& match, int site_id, const HexSquad* squad) {
    return squad != nullptr && match.in_site_region(site_id, squad->pos);
}

Axial free_region_cell(const HexMatch& match, int site_id) {
    for (const Axial cell : hex_range(match.sites()[static_cast<std::size_t>(site_id)].center,
                                      kHexSiteRadius)) {
        if (!match.cell_occupied(cell)) return cell;
    }
    return match.sites()[static_cast<std::size_t>(site_id)].center;
}

std::vector<HexReach> reachable(const HexMap& map, Axial start, int max_cost,
                                const std::vector<std::uint8_t>& blocked) {
    return hex_bfs(map, start, max_cost, blocked);
}

int index_of(Axial cell) {
    const auto offset = axial_to_offset(cell);
    return offset[1] * kHexCols + offset[0];
}

}  // namespace

// ---- 几何 ------------------------------------------------------------------

TEST(HexNeighborsRangeAndBoundedBfs) {
    const Axial center = offset_to_axial(12, 9);
    CHECK(hex_neighbors(center).size() == 6);
    CHECK(hex_distance(center, center) == 0);
    for (const Axial neighbor : hex_neighbors(center)) {
        CHECK(hex_distance(center, neighbor) == 1);
    }
    CHECK(hex_range(center, 1).size() == 7);
    CHECK(hex_range(center, 2).size() == 19);

    for (int row = 0; row < kHexRows; ++row) {
        for (int col = 0; col < kHexCols; ++col) {
            const auto back = axial_to_offset(offset_to_axial(col, row));
            CHECK(back[0] == col);
            CHECK(back[1] == row);
        }
    }

    const HexMap map = make_default_map();
    std::vector<std::uint8_t> blocked(static_cast<std::size_t>(kHexCols * kHexRows), 0);
    const std::vector<HexReach> open = reachable(map, center, 2, blocked);
    CHECK(open.size() == 19);
    CHECK(open.front().cell == center);
    CHECK(open.front().cost == 0);
    for (const HexReach& reach : open) CHECK(reach.cost <= 2);

    // 六邻居全堵死：只有起点可达。
    for (const Axial neighbor : hex_neighbors(center)) {
        blocked[static_cast<std::size_t>(index_of(neighbor))] = 1;
    }
    const std::vector<HexReach> walled = reachable(map, center, 2, blocked);
    CHECK(walled.size() == 1);
    CHECK(walled.front().cell == center);

    // 地形不可走：一格变水后它被排除，但其余邻居仍可达。
    HexMap water = make_default_map();
    const Axial blocked_cell = hex_neighbors(center).front();
    water.set(blocked_cell, 1);
    const std::vector<HexReach> one_water =
        reachable(water, center, 1, std::vector<std::uint8_t>{});
    CHECK(one_water.size() == 6);
    for (const HexReach& reach : one_water) CHECK(reach.cell != blocked_cell);
}

// ---- 掷骰 ------------------------------------------------------------------

TEST(HexInitiativeTieRerollAndSeedDeterminism) {
    const std::array<int, kHexPlayers> expected_collision_order{3, 0, 2, 1};
    CHECK(roll_initiative(1964003556u).order == expected_collision_order);
    const std::array<int, kHexPlayers> seats{0, 1, 2, 3};
    for (std::uint32_t seed = 1; seed <= 2048; ++seed) {
        auto order = roll_initiative(seed).order;
        std::sort(order.begin(), order.end());
        CHECK(order == seats);
    }

    std::uint32_t tie_seed = 0;
    std::array<int, kHexPlayers> first_totals{};
    for (std::uint32_t seed = 1; seed <= 5000 && tie_seed == 0; ++seed) {
        const InitiativeResult probe = roll_initiative(seed);
        for (int i = 0; i < kHexPlayers; ++i) {
            first_totals[static_cast<std::size_t>(i)] =
                probe.rolls[static_cast<std::size_t>(i)].total;
        }
        for (int a = 0; a < kHexPlayers; ++a) {
            for (int b = a + 1; b < kHexPlayers; ++b) {
                if (first_totals[static_cast<std::size_t>(a)] ==
                    first_totals[static_cast<std::size_t>(b)]) {
                    tie_seed = seed;
                }
            }
        }
    }
    CHECK(tie_seed != 0);
    const InitiativeResult result = roll_initiative(tie_seed);
    CHECK(result.rolls.size() >= 5);

    std::array<bool, kHexPlayers> tied{};
    int initial_count = 0;
    for (int a = 0; a < kHexPlayers; ++a) {
        for (int b = a + 1; b < kHexPlayers; ++b) {
            if (first_totals[static_cast<std::size_t>(a)] ==
                first_totals[static_cast<std::size_t>(b)]) {
                tied[static_cast<std::size_t>(a)] = true;
                tied[static_cast<std::size_t>(b)] = true;
            }
        }
    }
    for (int i = 0; i < kHexPlayers; ++i) {
        const InitiativeRoll& roll = result.rolls[static_cast<std::size_t>(i)];
        CHECK(roll.player == i);
        CHECK(roll.a >= 1 && roll.a <= 20);
        CHECK(roll.b >= 1 && roll.b <= 20);
        CHECK(roll.total == roll.a + roll.b);
        initial_count += 1;
    }
    CHECK(initial_count == 4);

    // 并列重掷只发生在并列组内：非并列席位只应有一条开局记录。
    std::array<int, kHexPlayers> per_player_rolls{};
    for (const InitiativeRoll& roll : result.rolls) {
        ++per_player_rolls[static_cast<std::size_t>(roll.player)];
    }
    for (int player = 0; player < kHexPlayers; ++player) {
        if (tied[static_cast<std::size_t>(player)]) {
            CHECK(per_player_rolls[static_cast<std::size_t>(player)] >= 2);
        } else {
            CHECK(per_player_rolls[static_cast<std::size_t>(player)] == 1);
        }
    }
    for (std::size_t i = 4; i < result.rolls.size(); ++i) {
        CHECK(tied[static_cast<std::size_t>(result.rolls[i].player)]);
    }

    // 同位重掷：非并列席位的原始 total 不被改写。
    for (int player = 0; player < kHexPlayers; ++player) {
        if (tied[static_cast<std::size_t>(player)]) continue;
        CHECK(result.rolls[static_cast<std::size_t>(player)].total ==
              first_totals[static_cast<std::size_t>(player)]);
    }

    const InitiativeResult again = roll_initiative(tie_seed);
    CHECK(again.order == result.order);
    CHECK(again.rolls.size() == result.rolls.size());
    for (std::size_t i = 0; i < result.rolls.size(); ++i) {
        CHECK(again.rolls[i].player == result.rolls[i].player);
        CHECK(again.rolls[i].a == result.rolls[i].a);
        CHECK(again.rolls[i].b == result.rolls[i].b);
        CHECK(again.rolls[i].total == result.rolls[i].total);
    }

    // 同 seed + 同指令 = 同状态。
    HexMatch left = make_match({1800, 1800, 1800, 1800}, tie_seed);
    HexMatch right = make_match({1800, 1800, 1800, 1800}, tie_seed);
    CHECK(left.debug_signature() == right.debug_signature());
    for (int i = 0; i < 6; ++i) {
        CHECK(left.end_turn(left.active()) == PlayResult::Ok);
        CHECK(right.end_turn(right.active()) == PlayResult::Ok);
    }
    CHECK(left.debug_signature() == right.debug_signature());
}

// ---- 延迟激活 / AP ---------------------------------------------------------

TEST(HexDeployDelayedActivationAndIndependentAp) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 777u);
    advance_to(match, 0);
    const Axial site = match.sites()[kSiteCaptureTest].center;
    CHECK(deploy_near(match, 0, site, kHexCardSpear));
    CHECK(deploy_near(match, 0, site, kHexCardSpear));
    CHECK(match.player(0).wallet == 0);
    CHECK(match.squads().size() == 2);
    for (const HexSquad& squad : match.squads()) {
        CHECK(squad.owner == 0);
        CHECK(!squad.ready);
        CHECK(!squad.can_attack);
        CHECK(squad.ap == 0);
        CHECK(match.moves_for(squad).empty());
    }

    end_active(match);  // 交给 seat 1
    advance_to(match, 0);  // 转到下一轮 seat 0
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

    const int second_ap = second->ap;
    const std::uint16_t first_id = first->id;
    const std::uint16_t second_id = second->id;
    CHECK(move_toward(match, 0, first_id, site));
    const HexSquad* moved = match.squad_by_id(0, first_id);
    const HexSquad* untouched = match.squad_by_id(0, second_id);
    CHECK(moved != nullptr && untouched != nullptr);
    if (moved != nullptr && untouched != nullptr) {
        CHECK(moved->ap < moved->max_ap);
        CHECK(untouched->ap == second_ap);  // AP 各算各的
    }
}

// ---- 攻击 / 核心 -----------------------------------------------------------

TEST(HexOneAttackPerTurnAndCoreDamage) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 4242u);
    advance_to(match, 0);
    const Axial enemy_core = match.player(1).core;
    CHECK(deploy_near(match, 0, enemy_core, kHexCardSpear));
    const std::uint16_t id = first_id(match, 0);
    // 部署当回合不激活；先过掉 seat 0/1 的回合，让兵团在下一次自己回合就绪。
    end_active(match);
    advance_to(match, 1);
    end_active(match);

    bool in_range = false;
    for (int guard = 0; guard < 16 && !in_range; ++guard) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, id);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        if (hex_distance(squad->pos, enemy_core) <= squad->range) {
            in_range = true;
            break;
        }
        CHECK(move_toward(match, 0, id, enemy_core));
        end_active(match);
        advance_to(match, 1);
        end_active(match);
    }
    CHECK(in_range);
    if (!in_range) return;

    const int core_before = match.core_hp(1);
    const HexSquad* squad = match.squad_by_id(0, id);
    CHECK(squad != nullptr && squad->can_attack);
    CHECK(match.attack(0, id, enemy_core) == PlayResult::Ok);
    CHECK(match.core_hp(1) == core_before - 120);  // 160 × 75%（非加时）
    squad = match.squad_by_id(0, id);
    CHECK(squad != nullptr);
    if (squad != nullptr) {
        CHECK(squad->ap == 0);
        CHECK(!squad->can_attack);
    }
    const int core_after = match.core_hp(1);
    CHECK(match.attack(0, id, enemy_core) == PlayResult::SquadUnavailable);
    CHECK(match.core_hp(1) == core_after);  // 拒绝不改变状态
    CHECK(match.move_squad(0, id, match.player(0).core) != PlayResult::Ok);

    // 下一自己回合：一次攻击恢复。
    end_active(match);
    for (int guard = 0; guard < 8; ++guard) {
        advance_to(match, 0);
        const HexSquad* refreshed = match.squad_by_id(0, id);
        CHECK(refreshed != nullptr);
        if (refreshed == nullptr) return;
        if (refreshed->can_attack) {
            CHECK(refreshed->ap == refreshed->max_ap);
            CHECK(match.attack(0, id, enemy_core) == PlayResult::Ok);
            CHECK(match.core_hp(1) == core_after - 120);
            return;
        }
        end_active(match);
        advance_to(match, 1);
        end_active(match);
    }
    CHECK(false);
}

// ---- 占领 / 争夺 / 易主 ----------------------------------------------------

TEST(HexCaptureContestedAndOwnershipTransfer) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 909u, 32, 8);
    const Axial center = match.sites()[kSiteCaptureTest].center;
    const Axial wait = offset_to_axial(12, 5);  // 距中心 2 格：区域外

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, center, kHexCardSpear));
    const std::uint16_t attacker = first_id(match, 0);
    end_active(match);
    advance_to(match, 1);
    CHECK(deploy_near(match, 1, center, kHexCardSpear));
    const std::uint16_t defender = first_id(match, 1);
    end_active(match);

    // seat 0 进入资源点区域；seat 1 留在家里（只结束回合）。
    for (int guard = 0; guard < 8; ++guard) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, attacker);
        CHECK(squad != nullptr);
        if (squad != nullptr && match.in_site_region(kSiteCaptureTest, squad->pos)) break;
        CHECK(move_toward(match, 0, attacker, center));
        end_active(match);
        advance_to(match, 1);
        end_active(match);
    }
    CHECK(in_region(match, kSiteCaptureTest, match.squad_by_id(0, attacker)));
    CHECK(match.sites()[kSiteCaptureTest].capturer == 0);
    CHECK(!in_region(match, kSiteCaptureTest, match.squad_by_id(1, defender)));

    // 两次“自己回合开始”确认后易主。
    for (int guard = 0; guard < 6 && match.sites()[kSiteCaptureTest].owner != 0; ++guard) {
        advance_to(match, 0);
        CHECK(in_region(match, kSiteCaptureTest, match.squad_by_id(0, attacker)));
        end_active(match);
        advance_to(match, 1);
        end_active(match);
    }
    CHECK(match.sites()[kSiteCaptureTest].owner == 0);
    CHECK(match.sites()[kSiteCaptureTest].progress == 0);
    CHECK(match.territory(0) == 2);
    CHECK(match.player(0).wallet >= kHexArrowCost);

    // 在刚拿下的资源点里修一座箭塔（工地）。
    const Axial tower_cell = free_region_cell(match, kSiteCaptureTest);
    CHECK(match.build_arrow(0, tower_cell) == PlayResult::Ok);
    bool tower_in_site = false;
    for (const HexTower& tower : match.towers()) {
        if (tower.owner == 0 && match.in_site_region(kSiteCaptureTest, tower.pos)) {
            tower_in_site = true;
        }
    }
    CHECK(tower_in_site);
    CHECK(!match.towers().empty());
    end_active(match);

    // seat 1 进入同一区域：争夺可视化 = contested true。
    for (int guard = 0; guard < 10; ++guard) {
        advance_to(match, 1);
        const HexSquad* squad = match.squad_by_id(1, defender);
        CHECK(squad != nullptr);
        if (squad != nullptr && match.in_site_region(kSiteCaptureTest, squad->pos)) break;
        CHECK(move_toward(match, 1, defender, center));
        end_active(match);
        advance_to(match, 0);
        end_active(match);
    }
    CHECK(in_region(match, kSiteCaptureTest, match.squad_by_id(1, defender)));
    if (match.active() == 1) end_active(match);  // 让 seat 1 的回合完整结束
    CHECK(match.sites()[kSiteCaptureTest].contested);
    CHECK(match.sites()[kSiteCaptureTest].owner == 0);

    // seat 0 离开区域：争夺解除；seat 1 单独开始易主尝试。
    advance_to(match, 0);
    CHECK(match.sites()[kSiteCaptureTest].contested);
    CHECK(move_toward(match, 0, attacker, wait));
    const HexSquad* left = match.squad_by_id(0, attacker);
    CHECK(left != nullptr && !match.in_site_region(kSiteCaptureTest, left->pos));
    end_active(match);
    CHECK(!match.sites()[kSiteCaptureTest].contested);

    advance_to(match, 1);
    end_active(match);  // seat 1 回合结束：单方在场，开始易主尝试
    CHECK(match.sites()[kSiteCaptureTest].capturer == 1);

    advance_to(match, 1);
    CHECK(match.sites()[kSiteCaptureTest].progress == 1);
    end_active(match);
    advance_to(match, 0);
    end_active(match);

    advance_to(match, 1);
    CHECK(match.sites()[kSiteCaptureTest].owner == 1);
    CHECK(match.sites()[kSiteCaptureTest].progress == 0);
    CHECK(match.territory(1) == 2);
    // 易主瞬间删除前主人在该区域的塔（含工地）。
    for (const HexTower& tower : match.towers()) {
        CHECK(!(tower.owner == 0 &&
                match.in_site_region(kSiteCaptureTest, tower.pos)));
    }
}

// ---- 钱包 / 粘性门槛 -------------------------------------------------------

TEST(HexWalletIncomeAndStickyGates) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 5150u, 32, 8);
    const Axial site = match.sites()[kSiteCaptureTest].center;

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, site, kHexCardSpear));
    CHECK(match.player(0).wallet == 1);  // 开局 2，长矛 1
    CHECK(match.player(0).earned == 0);
    const std::uint16_t id = first_id(match, 0);
    end_active(match);

    advance_to(match, 0);
    CHECK(match.player(0).wallet == 2);  // 第一个自己回合无收入；第二回合 +1 家园
    CHECK(match.player(0).earned == 0);

    bool owned = false;
    for (int guard = 0; guard < 12 && !owned; ++guard) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, id);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        if (match.sites()[kSiteCaptureTest].owner != 0) {
            if (!match.in_site_region(kSiteCaptureTest, squad->pos)) {
                CHECK(move_toward(match, 0, id, site));
            }
        }
        owned = match.sites()[kSiteCaptureTest].owner == 0;
        if (owned) break;  // 停在“刚拿下”的回合，收入还没结算
        end_active(match);
        advance_to(match, 1);
        end_active(match);
    }
    CHECK(owned);
    if (!owned) return;
    CHECK(match.territory(0) == 2);
    CHECK(match.player(0).earned == 0);  // 收入在新占点的下一个自己回合才结算

    const int wallet_at_capture = match.player(0).wallet;
    end_active(match);
    advance_to(match, 0);  // 下一自己回合开始：家园 + 1 资源点
    CHECK(match.player(0).wallet == wallet_at_capture + 2);
    CHECK(match.player(0).earned == 1);
    CHECK(match.territory(0) == 2);

    bool saw_passive = false;
    bool saw_evolution = false;
    for (int guard = 0; guard < 24 && !saw_evolution; ++guard) {
        advance_to(match, 0);
        const HexPlayer& player = match.player(0);
        CHECK(player.territory == 2);
        if (player.earned >= kHexPassiveEarned) {
            CHECK(player.passive_unlocked);
            saw_passive = true;
        }
        if (player.earned >= kHexEvolutionEarned) {
            CHECK(player.passive_unlocked);
            CHECK(player.evolution_unlocked);
            saw_evolution = true;
        }
        end_active(match);
        advance_to(match, 1);
        end_active(match);
    }
    CHECK(saw_passive);
    CHECK(saw_evolution);
    CHECK(match.player(0).territory == 2);

    // 粘性：再过两轮（收入继续增加）门槛标志不回退。
    for (int i = 0; i < 2; ++i) {
        advance_to(match, 0);
        end_active(match);
        advance_to(match, 1);
        end_active(match);
    }
    CHECK(match.player(0).passive_unlocked);
    CHECK(match.player(0).evolution_unlocked);
    CHECK(match.player(0).territory == 2);
}

// ---- 击杀回收牌 ------------------------------------------------------------

TEST(HexSquadDeathRecyclesCardToDeckTail) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 6161u);

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, match.sites()[kSiteCaptureTest].center, kHexCardSpear));
    const std::uint16_t killer = first_id(match, 0);
    end_active(match);
    advance_to(match, 1);
    CHECK(deploy_near(match, 1, match.sites()[kSiteCaptureTest].center, kHexCardSpear));
    const std::uint16_t victim = first_id(match, 1);
    end_active(match);
    CHECK(match.player(1).deck.size() == 2);

    // 双方都走到中央资源点；seat 1 不反抗，只结束回合。
    const Axial center = match.sites()[kSiteCaptureTest].center;
    for (int guard = 0; guard < 10; ++guard) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, killer);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        const HexSquad* target = match.squad_by_id(1, victim);
        CHECK(target != nullptr);
        if (target == nullptr) return;
        if (hex_distance(squad->pos, target->pos) > 1) {
            CHECK(move_toward(match, 0, killer, target->pos));
        }
        end_active(match);
        advance_to(match, 1);
        const HexSquad* other = match.squad_by_id(1, victim);
        if (other != nullptr && !match.in_site_region(kSiteCaptureTest, other->pos)) {
            CHECK(move_toward(match, 1, victim, center));
        }
        end_active(match);
        if (hex_distance(match.squad_by_id(0, killer)->pos,
                         match.squad_by_id(1, victim)->pos) <= 1) {
            break;
        }
    }

    int hits = 0;
    for (int guard = 0; guard < 10 && match.squad_by_id(1, victim) != nullptr; ++guard) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, killer);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        const HexSquad* target = match.squad_by_id(1, victim);
        if (target == nullptr) break;
        if (hex_distance(squad->pos, target->pos) > 1) {
            CHECK(move_toward(match, 0, killer, target->pos));
        }
        if (hex_distance(match.squad_by_id(0, killer)->pos,
                         match.squad_by_id(1, victim)->pos) <= 1) {
            const int hp_before = match.squad_by_id(1, victim)->hp;
            CHECK(match.attack(0, killer, match.squad_by_id(1, victim)->pos) ==
                  PlayResult::Ok);
            ++hits;
            if (match.squad_by_id(1, victim) != nullptr) {
                CHECK(match.squad_by_id(1, victim)->hp == hp_before - 160);
                CHECK(match.squad_by_id(0, killer)->ap == 0);
                CHECK(!match.squad_by_id(0, killer)->can_attack);
                // 同一回合第二次攻击必须拒绝，且不改变目标血量。
                CHECK(match.attack(0, killer, match.squad_by_id(1, victim)->pos) !=
                      PlayResult::Ok);
                CHECK(match.squad_by_id(1, victim)->hp == hp_before - 160);
            }
        }
        end_active(match);
        advance_to(match, 1);
        end_active(match);
    }

    CHECK(hits >= 3);
    CHECK(match.squad_by_id(1, victim) == nullptr);
    CHECK(match.player(1).deck.size() == 3);
    CHECK(match.player(1).deck.back() == kHexCardSpear);  // 原始身份回队尾
}

// ---- 最后存活 / 加时 -------------------------------------------------------

TEST(HexLastSurvivorByCoreAttack) {
    // 两个席位开局面就已被淘汰；seat 0 用真实核心攻击打掉 seat 1 的最后核心。
    HexMatch match = make_match({1800, 1, 0, 0}, 8181u);
    CHECK(match.alive_count() == 2);
    CHECK(match.winner() == -2);

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, match.player(1).core, kHexCardSpear));
    const std::uint16_t id = first_id(match, 0);
    end_active(match);

    // seat 1 也出一个兵，验证淘汰时清空兵团。
    advance_to(match, 1);
    CHECK(deploy_near(match, 1, match.player(1).core, kHexCardSpear));
    end_active(match);
    CHECK(match.squads().size() == 2);

    bool won = false;
    for (int guard = 0; guard < 20 && !won; ++guard) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, id);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        const Axial core = match.player(1).core;
        if (hex_distance(squad->pos, core) <= squad->range) {
            CHECK(match.attack(0, id, core) == PlayResult::Ok);
            won = match.finished();
            break;
        }
        CHECK(move_toward(match, 0, id, core));
        end_active(match);
        advance_to(match, 1);
        end_active(match);
    }

    CHECK(won);
    CHECK(match.winner() == 0);
    CHECK(match.finished());
    CHECK(match.player(1).eliminated);
    CHECK(match.round() <= match.normal_rounds());  // 没有拖到加时耗尽
    for (const HexSquad& squad : match.squads()) CHECK(squad.owner != 1);
}

TEST(HexOvertimeDrawAtLastRound) {
    HexMatch match = make_match({1800, 1800, 1800, 1800}, 31337u, 1, 1);
    CHECK(match.round() == 1);
    for (int guard = 0; guard < 20 && !match.finished(); ++guard) {
        end_active(match);
    }
    CHECK(match.finished());
    CHECK(match.winner() == -1);  // 24 轮结束仍多存活 = 平局
    CHECK(match.round() == match.last_round());
    CHECK(match.overtime());
}

// ---- 全 AI 快速对局 --------------------------------------------------------

TEST(HexAllAiSimulationFinishes) {
    HexMatch match;
    HexConfig config;
    config.seed = 2654435761u + 12345u;  // 平衡探针里能打到胜者的 seed
    const std::array<int, kHexPlayers> colors{0, 1, 2, 3};
    CHECK(match.start(config, colors));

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
    CHECK(match.winner() >= 0);
    CHECK(match.winner() < kHexPlayers);
    CHECK(match.round() <= match.last_round());
    int eliminated = 0;
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        if (match.player(seat).eliminated) ++eliminated;
    }
    CHECK(eliminated == kHexPlayers - 1);
}
