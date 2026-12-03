// 六角格回合制的规则回归：
//   · 几何（邻居 / 射程 / 有界 BFS）；
//   · 2D20 先攻与并列重掷、seed 确定性；
//   · 延迟激活、独立 AP、一回合一次攻击；
//   · 两回合占领、争夺标记、易主拆塔；
//   · 钱包 / earned / 粘性门槛 / 牌库循环；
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

constexpr int kSiteCaptureTest = 4;  // 顶部中央大点，到两个顶部核心等距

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
    if (squad == nullptr || !squad->can_attack) return false;
    for (const Axial cell : match.targets_for(*squad)) {
        for (const HexSquad* guard : site_guards(match, site_id)) {
            if (guard->pos != cell) continue;
            return match.attack(seat, id, cell) == PlayResult::Ok;
        }
    }
    return false;
}

// 把 seat 的兵团推到 site 的守军身边/区域内并清掉守军：
// 每回合优先攻击射程内的守军，否则朝最近守军移动；守军清空后留在区域等占领。
// 调用返回时对局停在 seat 的回合；不保证已有占领进度。
bool clear_site_guards(HexMatch& match, int seat, int site_id, int max_turns = 48) {
    const Axial center = match.sites()[static_cast<std::size_t>(site_id)].center;
    for (int turn = 0; turn < max_turns; ++turn) {
        advance_to(match, seat);
        if (match.finished()) return false;
        if (match.guards_remaining(site_id) == 0) return true;

        int own_count = 0;
        for (const HexSquad& squad : match.squads()) {
            if (squad.owner == seat && squad.hp > 0) ++own_count;
        }
        if (own_count < 4) {
            // 长矛优先，缺牌/钱时退回弓兵；就近空位由 deploy_near 选。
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
            Axial goal = center;
            const HexSquad* guard = nearest_guard(match, site_id, squad->pos);
            if (guard != nullptr) {
                goal = guard->pos;
            } else if (match.in_site_region(site_id, squad->pos)) {
                continue;  // 守军已清空：留在区域等两次占领检查
            }
            (void)move_toward(match, seat, id, goal);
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
        std::vector<std::uint16_t> ids;
        for (const HexSquad& squad : match.squads()) {
            if (squad.owner == seat && squad.hp > 0) ids.push_back(squad.id);
        }
        for (const std::uint16_t id : ids) {
            const HexSquad* squad = match.squad_by_id(seat, id);
            if (squad == nullptr) continue;
            if (match.in_site_region(site_id, squad->pos)) continue;
            (void)move_toward(match, seat, id, center);
        }
        if (match.end_turn(seat) != PlayResult::Ok) return false;
    }
    return match.sites()[static_cast<std::size_t>(site_id)].owner == seat;
}

// 绕开所有资源点区域移动（用于验证与守军无关的旧行为）。
bool move_toward_safe(HexMatch& match, int seat, std::uint16_t id, Axial target) {
    const HexSquad* squad = match.squad_by_id(seat, id);
    if (squad == nullptr || !squad->ready || squad->ap <= 0) return false;
    std::vector<std::uint8_t> blocked(static_cast<std::size_t>(kHexCols * kHexRows), 0);
    for (int other = 0; other < kHexPlayers; ++other) {
        const HexPlayer& player = match.player(other);
        if (player.eliminated || player.hp <= 0) continue;
        blocked[static_cast<std::size_t>(index_of(player.core))] = 1;
    }
    for (const HexSquad& other : match.squads()) {
        if (other.hp > 0) blocked[static_cast<std::size_t>(index_of(other.pos))] = 1;
    }
    for (const HexTower& tower : match.towers()) {
        if (tower.hp > 0) blocked[static_cast<std::size_t>(index_of(tower.pos))] = 1;
    }
    for (const HexSite& site : match.sites()) {
        for (const Axial cell : hex_range(site.center, kHexSiteRadius)) {
            blocked[static_cast<std::size_t>(index_of(cell))] = 1;
        }
    }
    const std::vector<HexReach> reaches = hex_bfs(match.map(), squad->pos, squad->ap, blocked);
    const int current = hex_distance(squad->pos, target);
    bool found = false;
    Axial best{};
    int best_distance = current;
    int best_cost = -1;
    for (const HexReach& reach : reaches) {
        if (reach.cost == 0) continue;
        const int distance = hex_distance(reach.cell, target);
        if (distance > best_distance) continue;
        if (!found || distance < best_distance ||
            (distance == best_distance && reach.cost > best_cost)) {
            found = true;
            best_distance = distance;
            best = reach.cell;
            best_cost = reach.cost;
        }
    }
    if (!found) return false;
    return match.move_squad(seat, id, best) == PlayResult::Ok;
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

// ---- 大小资源点与中立守军 --------------------------------------------------

TEST(HexInitialNeutralGuards) {
    // 空闲状态（未 start）不应残留守军。
    HexMatch idle;
    CHECK(!idle.started());
    CHECK(idle.squads().empty());

    HexMatch match = make_match({1800, 1800, 1800, 1800}, 7001u);
    CHECK(match.started());
    int small_sites = 0;
    int large_sites = 0;
    for (const HexSite& site : match.sites()) {
        const bool small = site.id < kHexSmallSiteCount;
        CHECK(site.size == (small ? SiteSize::Small : SiteSize::Large));
        CHECK(site.income == (small ? kHexSmallSiteIncome : kHexLargeSiteIncome));
        CHECK(match.site_guarded(site.id));
        CHECK(match.guards_remaining(site.id) == (small ? 1 : 2));
        if (small) {
            ++small_sites;
        } else {
            ++large_sites;
        }
    }
    CHECK(small_sites == kHexSmallSiteCount);
    CHECK(large_sites == kHexLargeSiteCount);

    std::vector<Axial> occupied;
    std::vector<std::uint16_t> guard_ids;
    int guards = 0;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner != -1) continue;
        ++guards;
        CHECK(squad.guard_site >= 0 && squad.guard_site < 9);
        CHECK(match.map().passable(squad.pos));
        CHECK(std::find(occupied.begin(), occupied.end(), squad.pos) == occupied.end());
        occupied.push_back(squad.pos);
        CHECK(std::find(guard_ids.begin(), guard_ids.end(), squad.id) == guard_ids.end());
        guard_ids.push_back(squad.id);
        CHECK(squad.ap == 0);
        CHECK(squad.max_ap == 0);
        const HexSite& site = match.sites()[static_cast<std::size_t>(squad.guard_site)];
        if (squad.card == kHexCardSpear) {
            CHECK(squad.pos == site.center);
            CHECK(squad.hp == kHexSpearHp);
            CHECK(squad.damage == kHexSpearDamage);
            CHECK(squad.range == kHexSpearRange);
        } else {
            CHECK(squad.card == kHexCardArcher);
            CHECK(hex_distance(squad.pos, site.center) == 1);
            CHECK(squad.hp == kHexArcherHp);
            CHECK(squad.damage == kHexArcherDamage);
            CHECK(squad.range == kHexArcherRange);
        }
    }
    CHECK(guards == kHexSmallSiteCount + 2 * kHexLargeSiteCount);

    // 部署 ID 必须继续用同一个计数器，不能和守军 ID 冲突。
    advance_to(match, 0);
    CHECK(deploy_near(match, 0, match.sites()[0].center, kHexCardSpear));
    bool deployed = false;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner != 0) continue;
        deployed = true;
        CHECK(std::find(guard_ids.begin(), guard_ids.end(), squad.id) == guard_ids.end());
    }
    CHECK(deployed);

    // 固定站位：整个轮转周期后守军位置不变。
    std::vector<Axial> before;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner == -1) before.push_back(squad.pos);
    }
    for (int turn = 0; turn < kHexPlayers && !match.finished(); ++turn) end_active(match);
    std::vector<Axial> after;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner == -1) after.push_back(squad.pos);
    }
    CHECK(before == after);
}

TEST(HexGuardRegionBlocksCaptureUntilCleared) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 9191u, 40, 8);
    const int site_id = 0;  // 小点：中心一队长矛
    const Axial center = match.sites()[site_id].center;

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, center, kHexCardSpear));
    CHECK(deploy_near(match, 0, center, kHexCardSpear));
    std::vector<std::uint16_t> ids;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner == 0 && squad.hp > 0) ids.push_back(squad.id);
    }
    CHECK(ids.size() == 2);
    end_active(match);  // 部署当回合没有 AP，下一自己回合再推进

    // 推进到区域里。守军占着中心，最远只能停在中心邻格。
    for (int turn = 0; turn < 8; ++turn) {
        advance_to(match, 0);
        for (const std::uint16_t id : ids) {
            const HexSquad* squad = match.squad_by_id(0, id);
            CHECK(squad != nullptr);
            if (squad == nullptr) return;
            if (!match.in_site_region(site_id, squad->pos)) {
                CHECK(move_toward(match, 0, id, center));
            }
        }
        bool all_inside = true;
        for (const std::uint16_t id : ids) {
            const HexSquad* squad = match.squad_by_id(0, id);
            if (squad == nullptr || !match.in_site_region(site_id, squad->pos)) {
                all_inside = false;
            }
        }
        end_active(match);  // 结束回合：守军只在此刻出手
        if (all_inside) break;
    }

    advance_to(match, 0);
    int hp_before = 0;
    for (const std::uint16_t id : ids) {
        const HexSquad* squad = match.squad_by_id(0, id);
        CHECK(squad != nullptr);
        if (squad == nullptr) return;
        CHECK(match.in_site_region(site_id, squad->pos));
        hp_before += squad->hp;
    }
    CHECK(match.end_turn(0) == PlayResult::Ok);
    int hp_after = 0;
    for (const std::uint16_t id : ids) {
        const HexSquad* squad = match.squad_by_id(0, id);
        if (squad != nullptr) hp_after += squad->hp;
    }
    CHECK(hp_before - hp_after == kHexSpearDamage);  // 一队守军只攻击一次
    // 守军存活期间：不能开始占领，也没有进度。
    CHECK(match.guards_remaining(site_id) == 1);
    CHECK(match.sites()[site_id].capturer == -1);
    CHECK(match.sites()[site_id].progress == 0);
    CHECK(match.sites()[site_id].owner == -1);

    // 用真实攻击清掉守军；清空当回合结束即可开始原来的占领。
    for (int turn = 0; turn < 12 && match.guards_remaining(site_id) > 0; ++turn) {
        advance_to(match, 0);
        for (const std::uint16_t id : ids) {
            if (attack_guard_in_range(match, 0, id, site_id)) continue;
            const HexSquad* squad = match.squad_by_id(0, id);
            const HexSquad* guard = nearest_guard(match, site_id, squad != nullptr ? squad->pos
                                                                                  : center);
            if (squad == nullptr || guard == nullptr || squad->ap <= 0) continue;
            move_toward(match, 0, id, guard->pos);
        }
        const bool dead = match.guards_remaining(site_id) == 0;
        CHECK(match.end_turn(0) == PlayResult::Ok);
        if (dead) break;
    }
    CHECK(match.guards_remaining(site_id) == 0);
    CHECK(match.sites()[site_id].capturer == 0);

    advance_to(match, 0);
    CHECK(match.sites()[site_id].progress == 1);  // 第一次自己回合开始确认
    CHECK(match.sites()[site_id].owner == -1);
    end_active(match);
    advance_to(match, 0);
    CHECK(match.sites()[site_id].owner == 0);  // 第二次确认后按原规则易主
    CHECK(match.sites()[site_id].progress == 0);
    CHECK(match.territory(0) == 2);
}

TEST(HexGuardsStrikeOnlyCurrentPlayerIntruders) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 8282u, 40, 8);
    const int site_id = 0;
    const Axial center = match.sites()[site_id].center;

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, center, kHexCardSpear));
    CHECK(deploy_near(match, 0, center, kHexCardSpear));
    std::uint16_t intruder = 0;
    std::uint16_t home_guard = 0;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner != 0) continue;
        if (intruder == 0) {
            intruder = squad.id;
        } else {
            home_guard = squad.id;
        }
    }
    CHECK(intruder != 0 && home_guard != 0);
    end_active(match);  // 部署当回合没有 AP

    // 只把第一支部队送进区域；第二支留在家里。
    for (int turn = 0; turn < 8; ++turn) {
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

    const Axial guard_cell = match.sites()[site_id].center;
    const int intruder_before = intruder_squad->hp;
    const int home_before = home_squad->hp;
    CHECK(match.end_turn(0) == PlayResult::Ok);

    const HexSquad* after_intruder = match.squad_by_id(0, intruder);
    const HexSquad* after_home = match.squad_by_id(0, home_guard);
    CHECK(after_intruder != nullptr && after_home != nullptr);
    if (after_intruder == nullptr || after_home == nullptr) return;
    CHECK(after_intruder->hp == intruder_before - kHexSpearDamage);  // 只打侵入者
    CHECK(after_home->hp == home_before);                            // 不碰区域外部队
    CHECK(match.squads()[0].owner == -1);  // 守军仍是固定中立单位
    bool guard_still_at_center = false;
    for (const HexSquad* guard : site_guards(match, site_id)) {
        if (guard->pos == guard_cell) guard_still_at_center = true;
    }
    CHECK(guard_still_at_center);

    // 其他玩家回合：当前玩家不是 seat 0，守军不能再打 seat 0 的侵入者。
    for (int step = 0; step < kHexPlayers && match.active() != 0; ++step) {
        const int active = match.active();
        CHECK(active >= 0);
        if (active < 0) break;
        CHECK(match.end_turn(active) == PlayResult::Ok);
        const HexSquad* unchanged = match.squad_by_id(0, intruder);
        CHECK(unchanged != nullptr);
        if (unchanged != nullptr) CHECK(unchanged->hp == after_intruder->hp);
    }
    CHECK(match.active() == 0);
    // 守军不创建俘获进度。
    CHECK(match.sites()[site_id].capturer == -1);
    CHECK(match.sites()[site_id].progress == 0);
}

TEST(HexLargeSiteIncome) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 3333u, 48, 8);
    const int site_id = kSiteCaptureTest;  // 大点：收入 2
    CHECK(match.sites()[site_id].size == SiteSize::Large);
    CHECK(match.sites()[site_id].income == kHexLargeSiteIncome);

    CHECK(capture_site(match, 0, site_id));
    CHECK(match.sites()[site_id].owner == 0);
    CHECK(match.guards_remaining(site_id) == 0);
    CHECK(match.territory(0) == 2);
    const int wallet_at_capture = match.player(0).wallet;
    const int earned_at_capture = match.player(0).earned;

    end_active(match);
    advance_to(match, 0);
    // 家园 1 + 大点 2；earned 与钱包同一笔据点收入（不含家园）。
    CHECK(match.player(0).wallet == wallet_at_capture + kHexHomeTerritory + 2);
    CHECK(match.player(0).earned == earned_at_capture + 2);
    CHECK(match.territory(0) == 2);
}

TEST(HexAiCapturesGuardedSite) {
    HexMatch match;
    HexConfig config;
    config.seed = 20261203u;
    config.normal_rounds = 40;
    config.overtime_rounds = 8;
    const std::array<int, kHexPlayers> colors{0, 1, 2, 3};
    CHECK(match.start(config, colors));

    HexAi brain;
    brain.reset(0, AiLevel::Hard);
    bool captured = false;
    for (int guard = 0; guard < 4000 && !match.finished() && !captured; ++guard) {
        const int active = match.active();
        CHECK(active >= 0);
        if (active < 0) break;
        if (active == 0) {
            if (!brain.step(match)) {
                CHECK(match.end_turn(0) == PlayResult::Ok);
            }
        } else {
            CHECK(match.end_turn(active) == PlayResult::Ok);
        }
        captured = match.owned_site_count(0) > 0;
    }
    CHECK(captured);  // AI 必须能打掉守军并占下受保护资源点
    CHECK(match.owned_site_count(0) > 0);
}

// ---- 占领 / 争夺 / 易主 ----------------------------------------------------

TEST(HexCaptureContestedAndOwnershipTransfer) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 909u, 40, 8);
    const int site_id = kSiteCaptureTest;
    const Axial center = match.sites()[site_id].center;
    const Axial wait = offset_to_axial(9, 3);  // 距中心 >1：区域外

    // 先用真实战斗清掉中立守军，再按原两回合节奏占领。
    CHECK(capture_site(match, 0, site_id));
    CHECK(match.sites()[site_id].owner == 0);
    CHECK(match.guards_remaining(site_id) == 0);
    CHECK(match.sites()[site_id].progress == 0);
    CHECK(match.territory(0) == 2);

    // 在刚拿下的资源点里修一座箭塔（工地），下一个自己回合完工。
    for (int guard = 0; guard < 6 && match.player(0).wallet < kHexArrowCost; ++guard) {
        end_active(match);
        advance_to(match, 0);
    }
    CHECK(match.player(0).wallet >= kHexArrowCost);
    const Axial tower_cell = free_region_cell(match, site_id);
    CHECK(match.build_arrow(0, tower_cell) == PlayResult::Ok);
    bool tower_in_site = false;
    for (const HexTower& tower : match.towers()) {
        if (tower.owner == 0 && match.in_site_region(site_id, tower.pos)) {
            tower_in_site = true;
        }
    }
    CHECK(tower_in_site);
    end_active(match);
    advance_to(match, 0);
    bool tower_ready = false;
    for (const HexTower& tower : match.towers()) {
        if (tower.owner == 0 && match.in_site_region(site_id, tower.pos) && tower.ready) {
            tower_ready = true;
        }
    }
    CHECK(tower_ready);

    // seat 1 派两支部队进入同一区域：争夺可视化 = contested true。
    // 两支部队是刻意的：seat 0 的箭塔会持续点掉最近的侵入者，一支不一定够撑到易主。
    advance_to(match, 1);
    CHECK(deploy_near(match, 1, center, kHexCardSpear));
    CHECK(deploy_near(match, 1, center, kHexCardSpear));
    std::vector<std::uint16_t> defenders;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner == 1 && squad.hp > 0) defenders.push_back(squad.id);
    }
    CHECK(defenders.size() == 2);
    end_active(match);  // 部署当回合没有 AP
    bool any_inside = false;
    for (int guard = 0; guard < 12 && !any_inside; ++guard) {
        advance_to(match, 1);
        for (const std::uint16_t id : defenders) {
            const HexSquad* squad = match.squad_by_id(1, id);
            if (squad != nullptr && !match.in_site_region(site_id, squad->pos)) {
                move_toward(match, 1, id, center);
            }
        }
        for (const std::uint16_t id : defenders) {
            const HexSquad* squad = match.squad_by_id(1, id);
            if (squad != nullptr && match.in_site_region(site_id, squad->pos)) {
                any_inside = true;
            }
        }
        end_active(match);
    }
    CHECK(any_inside);
    if (!any_inside) return;
    CHECK(match.sites()[site_id].contested);
    CHECK(match.sites()[site_id].owner == 0);

    // seat 0 全军离开区域：争夺解除；seat 1 单独开始易主尝试。
    for (int guard = 0; guard < 12; ++guard) {
        advance_to(match, 0);
        bool any_owner_inside = false;
        std::vector<std::uint16_t> ids;
        for (const HexSquad& squad : match.squads()) {
            if (squad.owner == 0 && squad.hp > 0) ids.push_back(squad.id);
        }
        for (const std::uint16_t id : ids) {
            const HexSquad* squad = match.squad_by_id(0, id);
            if (squad == nullptr || !match.in_site_region(site_id, squad->pos)) continue;
            any_owner_inside = true;
            move_toward(match, 0, id, wait);
        }
        end_active(match);
        advance_to(match, 1);
        end_active(match);
        if (!any_owner_inside) break;
    }
    bool still_inside = false;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner == 0 && squad.hp > 0 && match.in_site_region(site_id, squad.pos)) {
            still_inside = true;
        }
    }
    CHECK(!still_inside);
    CHECK(!match.sites()[site_id].contested);
    int defenders_inside = 0;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner == 1 && squad.hp > 0 && match.in_site_region(site_id, squad.pos)) {
            ++defenders_inside;
        }
    }
    CHECK(defenders_inside >= 1);
    if (defenders_inside < 1) return;

    // seat 1 单方在场后沿用原占领时长完成易主。
    for (int guard = 0; guard < 12 && match.sites()[site_id].owner != 1; ++guard) {
        advance_to(match, 1);
        if (match.sites()[site_id].owner == 1) break;
        end_active(match);
    }
    CHECK(match.sites()[site_id].owner == 1);
    CHECK(match.sites()[site_id].progress == 0);
    CHECK(match.territory(1) == 2);
    // 易主瞬间删除前主人在该区域的塔（含工地）。
    for (const HexTower& tower : match.towers()) {
        CHECK(!(tower.owner == 0 && match.in_site_region(site_id, tower.pos)));
    }
}

// ---- 钱包 / 粘性门槛 -------------------------------------------------------

TEST(HexWalletIncomeAndStickyGates) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 5150u, 40, 8);
    const int site_id = 0;  // 小点：收入 1
    const Axial site = match.sites()[site_id].center;

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, site, kHexCardSpear));
    CHECK(match.player(0).wallet == 1);  // 开局 2，长矛 1
    CHECK(match.player(0).earned == 0);
    end_active(match);

    advance_to(match, 0);
    CHECK(match.player(0).wallet == 2);  // 第一个自己回合无收入；第二回合 +1 家园
    CHECK(match.player(0).earned == 0);

    // 真实战斗清掉守军后按原规则占领小点。
    CHECK(capture_site(match, 0, site_id));
    CHECK(match.sites()[site_id].owner == 0);
    CHECK(match.guards_remaining(site_id) == 0);
    CHECK(match.territory(0) == 2);
    CHECK(match.player(0).earned == 0);  // 收入在新占点的下一个自己回合才结算

    const int wallet_at_capture = match.player(0).wallet;
    end_active(match);
    advance_to(match, 0);  // 下一自己回合开始：家园 1 + 小点 1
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
            break;
        }
        end_active(match);
    }
    CHECK(saw_passive);
    CHECK(saw_evolution);
    CHECK(match.player(0).territory == 2);

    // 粘性：再过两个自己回合（收入继续增加）门槛标志不回退。
    for (int i = 0; i < 2; ++i) {
        advance_to(match, 0);
        end_active(match);
    }
    CHECK(match.player(0).passive_unlocked);
    CHECK(match.player(0).evolution_unlocked);
    CHECK(match.player(0).territory == 2);
}

// ---- 击杀回收牌 ------------------------------------------------------------

TEST(HexSquadDeathRecyclesCardToDeckTail) {
    HexMatch match = make_match({1800, 1800, 0, 0}, 6161u, 40, 8);
    const Axial rally = offset_to_axial(12, 0);  // 顶部空地，避开所有守军区域

    advance_to(match, 0);
    CHECK(deploy_near(match, 0, rally, kHexCardSpear));
    const std::uint16_t killer = first_id(match, 0);
    end_active(match);
    advance_to(match, 1);
    CHECK(deploy_near(match, 1, rally, kHexCardSpear));
    const std::uint16_t victim = first_id(match, 1);
    end_active(match);
    CHECK(match.player(1).deck.size() == 2);

    // 双方绕开资源点区域到顶部空地会合；seat 1 不反抗，只结束回合。
    bool met = false;
    for (int guard = 0; guard < 20 && !met; ++guard) {
        advance_to(match, 0);
        const HexSquad* squad = match.squad_by_id(0, killer);
        const HexSquad* target = match.squad_by_id(1, victim);
        CHECK(squad != nullptr && target != nullptr);
        if (squad == nullptr || target == nullptr) return;
        if (hex_distance(squad->pos, target->pos) <= 1) {
            met = true;
        } else {
            move_toward_safe(match, 0, killer, target->pos);
        }
        end_active(match);

        advance_to(match, 1);
        const HexSquad* other = match.squad_by_id(1, victim);
        const HexSquad* hunter = match.squad_by_id(0, killer);
        CHECK(other != nullptr && hunter != nullptr);
        if (other == nullptr || hunter == nullptr) return;
        if (hex_distance(other->pos, hunter->pos) <= 1) {
            met = true;
        } else {
            move_toward_safe(match, 1, victim, hunter->pos);
        }
        end_active(match);
        if (hex_distance(match.squad_by_id(0, killer)->pos,
                         match.squad_by_id(1, victim)->pos) <= 1) {
            met = true;
        }
    }
    CHECK(met);
    if (!met) return;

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
    int player_squads = 0;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner >= 0) ++player_squads;
    }
    CHECK(player_squads == 2);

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
