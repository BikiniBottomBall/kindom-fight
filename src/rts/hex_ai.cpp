#include "rts/hex_ai.h"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <vector>

namespace kingdom_fight::rts::hex {
namespace {

constexpr int kCorePushRound = 9;
constexpr int kStepBudget = 600;

[[nodiscard]] bool prioritizes_cores(const HexMatch& match) {
    return match.overtime() || match.round() >= kCorePushRound;
}

// 用开局先手改变距离相同时的比较方向，减少固定地图坐标带来的方向偏好。
[[nodiscard]] bool offset_less(Axial a, Axial b, int orientation) {
    const auto oa = axial_to_offset(a);
    const auto ob = axial_to_offset(b);
    if (oa[1] != ob[1]) return (orientation & 2) ? oa[1] > ob[1] : oa[1] < ob[1];
    return (orientation & 1) ? oa[0] > ob[0] : oa[0] < ob[0];
}

[[nodiscard]] bool ranged_card(int card) { return card == kHexCardArcher; }

// 以目标格为源做一次加权最短路，得到每格到目标的真实路径代价。
// 这样跨河行军会主动绕到桥/浅滩，而不是被直线距离卡在河岸。
[[nodiscard]] std::vector<int> cost_to_goal(const HexMap& map, Axial goal) {
    std::vector<int> costs(static_cast<std::size_t>(map.cols * map.rows), INT_MAX);
    for (const HexReach& reach : hex_bfs(map, goal, 400, {})) {
        const auto offset = axial_to_offset(reach.cell);
        costs[static_cast<std::size_t>(offset[1] * map.cols + offset[0])] = reach.cost;
    }
    return costs;
}

[[nodiscard]] int cost_at(const std::vector<int>& costs, const HexMap& map, Axial cell) {
    const auto offset = axial_to_offset(cell);
    const std::size_t index = static_cast<std::size_t>(offset[1] * map.cols + offset[0]);
    return index < costs.size() ? costs[index] : INT_MAX;
}

}  // namespace

void HexAi::reset(int seat, AiLevel level) {
    seat_ = seat;
    level_ = level;
    last_round_ = -1;
    last_seat_ = -1;
    deployed_ = 0;
    steps_this_turn_ = 0;
    built_ = false;
    evolved_ = false;
    pending_move_squad_ = 0;
    attempted_.clear();
}

int HexAi::deploy_limit() const {
    switch (level_) {
        case AiLevel::Easy: return 1;
        case AiLevel::Normal: return 2;
        case AiLevel::Hard: return 3;
    }
    return 2;
}

bool HexAi::attempted(std::uint16_t id) const {
    return std::find(attempted_.begin(), attempted_.end(), id) != attempted_.end();
}

void HexAi::mark_attempted(std::uint16_t id) {
    if (!attempted(id)) attempted_.push_back(id);
}

void HexAi::begin_turn_if_needed(const HexMatch& match) {
    if (match.round() == last_round_ && match.active() == last_seat_) return;
    last_round_ = match.round();
    last_seat_ = match.active();
    deployed_ = 0;
    steps_this_turn_ = 0;
    built_ = false;
    evolved_ = false;
    pending_move_squad_ = 0;
    attempted_.clear();
}

Axial HexAi::nearest_enemy_core(const HexMatch& match, Axial from) const {
    Axial best = from;
    int best_score = INT_MAX;
    for (int player = 0; player < kHexPlayers; ++player) {
        if (player == seat_) continue;
        const HexPlayer& owner = match.player(player);
        if (owner.eliminated || owner.hp <= 0) continue;
        const int score = hex_distance(from, owner.core) * 90 +
            (prioritizes_cores(match) ? owner.hp : 0);
        if (score < best_score) {
            best_score = score;
            best = owner.core;
        }
    }
    return best;
}

Axial HexAi::nearest_capture_site(const HexMatch& match, Axial from) const {
    Axial best = from;
    int best_score = INT_MAX;
    for (const HexSite& site : match.sites()) {
        if (site.owner == seat_) continue;
        const int distance = hex_distance(from, site.center);
        // 距离是主项：优先拿近点，避免为了一个远处的空点横穿地图。
        // 已开始的占领、无人防守、大点只做小幅加权。
        int score = distance * 10;
        if (site.capturer == seat_) {
            score -= 40;
        } else if (match.guards_remaining(site.id) == 0) {
            score += site.owner < 0 ? 0 : 10;
        } else {
            score += 20;
        }
        if (site.size == SiteSize::Large) score -= 2;
        const bool sooner = score == best_score &&
            offset_less(site.center, best, match.order().front());
        if (score < best_score || sooner) {
            best_score = score;
            best = site.center;
        }
    }
    return best;
}

Axial HexAi::objective_for(const HexMatch& match, const HexSquad& squad) const {
    if (prioritizes_cores(match)) {
        return nearest_enemy_core(match, match.player(seat_).core);
    }
    const int owned = match.owned_site_count(seat_);
    // 先拿两个点凑出进化领地，再继续扩到 5 个；中央大点价值更高，
    // 但最近点优先，避免跨半张图的无目标长距离行军。
    if (owned < 5) return nearest_capture_site(match, squad.pos);
    return nearest_enemy_core(match, squad.pos);
}

bool HexAi::should_hold_capture(const HexMatch& match, const HexSquad& squad) const {
    for (const HexSite& site : match.sites()) {
        if (site.capturer != seat_ || site.owner == seat_) continue;
        if (match.in_site_region(site.id, squad.pos)) return true;
    }
    return false;
}

bool HexAi::hostile_near(const HexMatch& match, Axial cell, int radius) const {
    for (const HexSquad& squad : match.squads()) {
        if (squad.hp <= 0 || squad.owner == seat_) continue;
        if (hex_distance(cell, squad.pos) <= radius) return true;
    }
    for (const HexTower& tower : match.towers()) {
        if (tower.hp <= 0 || tower.owner == seat_) continue;
        if (hex_distance(cell, tower.pos) <= radius) return true;
    }
    for (int player = 0; player < kHexPlayers; ++player) {
        if (player == seat_) continue;
        const HexPlayer& owner = match.player(player);
        if (owner.eliminated || owner.hp <= 0) continue;
        if (hex_distance(cell, owner.core) <= radius) return true;
    }
    return false;
}

bool HexAi::try_evolve(HexMatch& match) {
    if (evolved_) return false;
    const HexPlayer& self = match.player(seat_);
    if (!self.evolution_unlocked) return false;
    if (self.wallet < kHexEvolutionCost) return false;
    int branch = -1;
    if (self.spear_form == 0) {
        branch = level_ == AiLevel::Easy ? 0 : 1;  // 守卫形态更稳
    } else if (self.archer_form == 0) {
        branch = level_ == AiLevel::Easy ? 2 : 3;  // 速射形态
    }
    if (branch < 0) return false;
    if (match.evolve(seat_, branch) != PlayResult::Ok) return false;
    evolved_ = true;
    return true;
}

int HexAi::attack_priority(const HexMatch& match, const HexSquad& squad, Axial target) const {
    (void)squad;
    for (const HexSquad& other : match.squads()) {
        if (other.hp <= 0 || other.pos != target) continue;
        if (other.owner == seat_) return 99;
        if (other.owner == -1) return 2;  // 先清守军才能占点
        return 1;
    }
    for (const HexTower& tower : match.towers()) {
        if (tower.hp <= 0 || tower.pos != target) continue;
        if (tower.owner != seat_) return 3;
    }
    for (int player = 0; player < kHexPlayers; ++player) {
        if (player == seat_) continue;
        const HexPlayer& owner = match.player(player);
        if (owner.eliminated || owner.hp <= 0 || owner.core != target) continue;
        return prioritizes_cores(match) ? 0 : 4;
    }
    return 99;
}

bool HexAi::try_attack(HexMatch& match) {
    std::vector<std::uint16_t> ids;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner == seat_ && squad.ready && squad.can_attack &&
            squad.ap >= kHexAttackCost && squad.hp > 0) {
            ids.push_back(squad.id);
        }
    }
    std::sort(ids.begin(), ids.end());
    for (const std::uint16_t id : ids) {
        const HexSquad* squad = match.squad_by_id(seat_, id);
        if (squad == nullptr) continue;
        const std::vector<Axial> targets = match.targets_for(*squad);
        if (targets.empty()) continue;
        Axial best{};
        int best_rank = 99;
        int best_value = INT_MAX;
        for (const Axial cell : targets) {
            const int rank = attack_priority(match, *squad, cell);
            int value = 0;
            for (const HexSquad& other : match.squads()) {
                if (other.hp > 0 && other.pos == cell) value = other.hp;
            }
            if (rank < best_rank || (rank == best_rank && value < best_value)) {
                best_rank = rank;
                best_value = value;
                best = cell;
            }
        }
        if (best_rank >= 99) continue;
        if (match.attack(seat_, id, best) == PlayResult::Ok) {
            // 攻击只花 1 AP，剩余行动力在下一步继续用于靠近目标。
            if (match.squad_by_id(seat_, id) != nullptr &&
                match.squad_by_id(seat_, id)->ap > 0) {
                pending_move_squad_ = id;
            }
            return true;
        }
    }
    return false;
}

bool HexAi::finish_post_attack_move(HexMatch& match) {
    if (pending_move_squad_ == 0) return false;
    const std::uint16_t id = pending_move_squad_;
    pending_move_squad_ = 0;
    const HexSquad* squad = match.squad_by_id(seat_, id);
    if (squad == nullptr || !squad->ready || squad->ap <= 0) return false;
    const Axial objective = objective_for(match, *squad);
    return move_toward_objective(match, *squad, objective, true);
}

bool HexAi::try_deploy(HexMatch& match) {
    if (deployed_ >= deploy_limit()) return false;
    const HexPlayer& self = match.player(seat_);
    if (self.wallet < kHexSpearCost) return false;
    int own_squads = 0;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner == seat_ && squad.hp > 0) ++own_squads;
    }
    // 防守规模：每占一个点加 2 个编制，基础 4；最多 12，避免挤满通路。
    const int army_cap = std::min(14, 6 + 2 * match.owned_site_count(seat_));
    if (own_squads >= army_cap) return false;
    const std::vector<Axial> cells = match.deploy_cells(seat_);
    if (cells.empty()) return false;

    // 手里有弓兵且钱包允许时优先出弓：能越河/隔林清守军，少挨守军反击。
    const bool prefer_archer = self.wallet >= kHexArcherCost + 2;
    const int preferred = prefer_archer ? kHexCardArcher : kHexCardSpear;
    const int secondary = preferred == kHexCardSpear ? kHexCardArcher : kHexCardSpear;
    int slot = -1;
    for (const int card : {preferred, secondary}) {
        if (self.wallet < hex_card_cost(card)) continue;
        for (int index = 0; index < kHexHandSize; ++index) {
            if (self.hand[static_cast<std::size_t>(index)] == card) {
                slot = index;
                break;
            }
        }
        if (slot >= 0) break;
    }
    if (slot < 0) return false;

    const Axial objective = self.core;
    Axial goal = match.owned_site_count(seat_) < 2
                     ? nearest_capture_site(match, objective)
                     : nearest_enemy_core(match, objective);
    Axial best = cells.front();
    int best_distance = hex_distance(best, goal);
    for (const Axial cell : cells) {
        const int distance = hex_distance(cell, goal);
        if (distance < best_distance ||
            (distance == best_distance && offset_less(cell, best, match.order().front()))) {
            best_distance = distance;
            best = cell;
        }
    }
    if (match.deploy(seat_, slot, best) != PlayResult::Ok) return false;
    ++deployed_;
    return true;
}

bool HexAi::try_build(HexMatch& match) {
    if (built_) return false;
    const HexPlayer& self = match.player(seat_);
    const int min_wallet = level_ == AiLevel::Easy ? 6
                           : level_ == AiLevel::Hard ? 4
                                                     : 5;
    if (self.wallet < min_wallet) return false;
    // 正在攒进化钱时不修塔。
    if (self.evolution_unlocked && self.wallet < kHexEvolutionCost + kHexArrowCost &&
        (self.spear_form == 0 || self.archer_form == 0)) {
        return false;
    }
    const std::vector<Axial> cells = match.build_cells(seat_);
    if (cells.empty()) return false;

    const Axial objective = nearest_enemy_core(match, self.core);
    Axial best = cells.front();
    int best_distance = hex_distance(best, objective);
    for (const Axial cell : cells) {
        const int distance = hex_distance(cell, objective);
        if (distance < best_distance ||
            (distance == best_distance && offset_less(cell, best, match.order().front()))) {
            best_distance = distance;
            best = cell;
        }
    }
    if (match.build_arrow(seat_, best) != PlayResult::Ok) return false;
    built_ = true;
    return true;
}

bool HexAi::move_toward_objective(HexMatch& match, const HexSquad& squad, Axial objective,
                                  bool reserve_for_attack) {
    const std::vector<MoveOption> options = match.moves_for(squad);
    if (options.empty() || squad.ap <= 0) return false;

    const int objective_site = match.site_index_at(objective);
    const bool site_goal = objective_site >= 0;
    const auto reaches_goal = [&](Axial cell) {
        if (site_goal) {
            return hex_distance(cell, objective) <= kHexSiteRadius;
        }
        const int distance = hex_distance(cell, objective);
        if (ranged_card(squad.card)) {
            return distance <=
                       hex_effective_range(match.map(), cell, objective, squad.range) &&
                   hex_has_clear_shot(match.map(), cell, objective);
        }
        return distance <= 1;
    };
    if (reaches_goal(squad.pos)) return false;

    const std::vector<int> costs = cost_to_goal(match.map(), objective);
    const int current_cost = cost_at(costs, match.map(), squad.pos);

    // 接敌时保留 1 AP：优先选花掉 AP-1 以内仍能接近目标的位置；
    // 只有在没有任何可保留方案时才允许把 AP 花光。
    const bool nearby_hostile = hostile_near(match, squad.pos, 5);
    const bool must_reserve = reserve_for_attack && nearby_hostile;

    MoveOption best{};
    bool found = false;
    bool found_reserving = false;
    int best_goal_cost = INT_MAX;
    int best_cost = -1;
    for (const MoveOption& option : options) {
        const int goal_cost = cost_at(costs, match.map(), option.cell);
        if (goal_cost == INT_MAX) continue;
        const bool closer = goal_cost < current_cost;
        const bool goal = reaches_goal(option.cell);
        if (!closer && !goal) continue;
        const int remaining = squad.ap - option.cost;
        const bool dangerous = goal || hostile_near(match, option.cell, 2);
        const bool keeps_ap = remaining >= kHexAttackCost;
        const bool reserve_ok = !must_reserve || !dangerous || keeps_ap;
        if (found && !reserve_ok && found_reserving) continue;
        const bool better = !found ||
            (reserve_ok && !found_reserving) ||
            (reserve_ok == found_reserving &&
             (goal_cost < best_goal_cost ||
              (goal_cost == best_goal_cost && option.cost > best_cost) ||
              (goal_cost == best_goal_cost && option.cost == best_cost &&
               offset_less(option.cell, best.cell, match.order().front()))));
        if (!better) continue;
        found = true;
        found_reserving = reserve_ok;
        best = option;
        best_goal_cost = goal_cost;
        best_cost = option.cost;
    }
    if (!found) return false;
    return match.move_squad(seat_, squad.id, best.cell) == PlayResult::Ok;
}

bool HexAi::try_move(HexMatch& match) {
    std::vector<std::uint16_t> ids;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner == seat_ && squad.hp > 0 && squad.ready && squad.ap > 0) {
            ids.push_back(squad.id);
        }
    }
    std::sort(ids.begin(), ids.end());
    for (const std::uint16_t id : ids) {
        if (attempted(id)) continue;
        const HexSquad* squad = match.squad_by_id(seat_, id);
        if (squad == nullptr) continue;
        if (should_hold_capture(match, *squad)) {
            mark_attempted(id);
            continue;
        }
        const Axial objective = objective_for(match, *squad);
        if (move_toward_objective(match, *squad, objective, true)) {
            // 不标记 attempted：同一回合还有 AP 时下一步继续沿最短路推进。
            return true;
        }
        mark_attempted(id);
    }
    return false;
}

bool HexAi::step(HexMatch& match) {
    if (!match.started() || match.finished()) return false;
    if (match.active() != seat_) return false;
    begin_turn_if_needed(match);
    if (++steps_this_turn_ > kStepBudget) return false;
    if (finish_post_attack_move(match)) return true;
    if (try_evolve(match)) return true;
    if (try_attack(match)) return true;
    if (try_deploy(match)) return true;
    if (try_build(match)) return true;
    return try_move(match);
}

}  // namespace kingdom_fight::rts::hex
