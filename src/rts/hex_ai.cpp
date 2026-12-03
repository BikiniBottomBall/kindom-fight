#include "rts/hex_ai.h"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <vector>

namespace kingdom_fight::rts::hex {
namespace {

constexpr int kCorePushRound = 8;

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

[[nodiscard]] const HexSquad* enemy_squad_at(const HexMatch& match, Axial cell, int seat) {
    for (const HexSquad& squad : match.squads()) {
        if (squad.hp > 0 && squad.owner != seat && squad.pos == cell) return &squad;
    }
    return nullptr;
}

[[nodiscard]] const HexTower* enemy_tower_at(const HexMatch& match, Axial cell, int seat) {
    for (const HexTower& tower : match.towers()) {
        if (tower.hp > 0 && tower.owner != seat && tower.pos == cell) return &tower;
    }
    return nullptr;
}

[[nodiscard]] int enemy_core_at(const HexMatch& match, Axial cell, int seat) {
    for (int player = 0; player < kHexPlayers; ++player) {
        if (player == seat) continue;
        const HexPlayer& owner = match.player(player);
        if (owner.eliminated || owner.hp <= 0) continue;
        if (owner.core == cell) return player;
    }
    return -1;
}

}  // namespace

void HexAi::reset(int seat, AiLevel level) {
    seat_ = seat;
    level_ = level;
    last_round_ = -1;
    last_seat_ = -1;
    deployed_ = 0;
    built_ = false;
    evolved_ = false;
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
    built_ = false;
    evolved_ = false;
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
    int best_priority = 3;
    int best_distance = INT_MAX;
    for (const HexSite& site : match.sites()) {
        if (site.owner == seat_) continue;
        const int priority = site.capturer == seat_ ? 0 : (site.owner < 0 ? 1 : 2);
        const int distance = hex_distance(from, site.center);
        const bool sooner = distance == best_distance &&
            offset_less(site.center, best, match.order().front());
        if (priority < best_priority ||
            (priority == best_priority && (distance < best_distance || sooner))) {
            best_priority = priority;
            best_distance = distance;
            best = site.center;
        }
    }
    return best;
}

Axial HexAi::objective_for(const HexMatch& match, const HexSquad& squad) const {
    if (prioritizes_cores(match)) return nearest_enemy_core(match, match.player(seat_).core);
    const int owned = match.owned_site_count(seat_);
    if (owned < 2 || ((squad.id % 3u) == 0 && owned < 5)) {
        return nearest_capture_site(match, squad.pos);
    }
    return nearest_enemy_core(match, squad.pos);
}

bool HexAi::should_hold_capture(const HexMatch& match, const HexSquad& squad) const {
    for (const HexSite& site : match.sites()) {
        if (site.capturer != seat_ || site.owner == seat_) continue;
        if (match.in_site_region(site.id, squad.pos)) return true;
    }
    return false;
}

bool HexAi::try_evolve(HexMatch& match) {
    if (evolved_) return false;
    const HexPlayer& self = match.player(seat_);
    if (!self.evolution_unlocked) return false;
    const int threshold = level_ == AiLevel::Easy ? 10
                          : level_ == AiLevel::Hard ? 7
                                                    : 8;
    if (self.wallet < threshold) return false;
    int branch = -1;
    if (self.spear_form == 0) {
        branch = level_ == AiLevel::Easy ? 0 : 1;
    } else if (self.archer_form == 0) {
        branch = level_ == AiLevel::Easy ? 2 : 3;
    }
    if (branch < 0) return false;
    if (match.evolve(seat_, branch) != PlayResult::Ok) return false;
    evolved_ = true;
    return true;
}

bool HexAi::try_attack(HexMatch& match) {
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner != seat_ || !squad.ready || !squad.can_attack) continue;
        const std::vector<Axial> targets = match.targets_for(squad);
        if (targets.empty()) continue;

        bool found = false;
        int best_rank = 99;
        int best_value = INT_MAX;
        Axial best{};
        for (const Axial cell : targets) {
            int rank = 3;
            int value = 0;
            if (enemy_core_at(match, cell, seat_) >= 0) {
                rank = 0;
            } else if (const HexSquad* target = enemy_squad_at(match, cell, seat_)) {
                rank = 1;
                value = target->hp;
            } else if (const HexTower* tower = enemy_tower_at(match, cell, seat_)) {
                rank = 2;
                value = tower->hp;
            } else {
                continue;
            }
            if (rank < best_rank || (rank == best_rank && value < best_value)) {
                best_rank = rank;
                best_value = value;
                best = cell;
                found = true;
            }
        }
        if (!found) continue;
        if (match.attack(seat_, squad.id, best) == PlayResult::Ok) return true;
    }
    return false;
}

bool HexAi::try_deploy(HexMatch& match) {
    if (deployed_ >= deploy_limit()) return false;
    const HexPlayer& self = match.player(seat_);
    const int wallet = self.wallet;
    if (wallet < kHexSpearCost) return false;
    const std::vector<Axial> cells = match.deploy_cells(seat_);
    if (cells.empty()) return false;

    const int preferred = wallet >= 5 && (deployed_ % 2 == 1) ? kHexCardArcher
                                                              : kHexCardSpear;
    const int secondary = preferred == kHexCardSpear ? kHexCardArcher : kHexCardSpear;
    int slot = -1;
    for (const int card : {preferred, secondary}) {
        if (wallet < hex_card_cost(card)) continue;
        for (int index = 0; index < kHexHandSize; ++index) {
            if (self.hand[static_cast<std::size_t>(index)] == card) {
                slot = index;
                break;
            }
        }
        if (slot >= 0) break;
    }
    if (slot < 0) return false;

    Axial objective = self.core;
    if (match.overtime() || match.owned_site_count(seat_) >= 2) {
        objective = nearest_enemy_core(match, self.core);
    } else {
        objective = nearest_capture_site(match, self.core);
    }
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
    if (match.deploy(seat_, slot, best) != PlayResult::Ok) return false;
    ++deployed_;
    return true;
}

bool HexAi::try_build(HexMatch& match) {
    if (built_) return false;
    const int min_wallet = level_ == AiLevel::Easy ? 6
                           : level_ == AiLevel::Hard ? 3
                                                     : 4;
    if (match.player(seat_).wallet < min_wallet) return false;
    const std::vector<Axial> cells = match.build_cells(seat_);
    if (cells.empty()) return false;

    const Axial objective = nearest_enemy_core(match, match.player(seat_).core);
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

bool HexAi::try_move(HexMatch& match) {
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner != seat_ || !squad.ready || squad.ap <= 0) continue;
        if (attempted(squad.id)) continue;
        if (!prioritizes_cores(match) && should_hold_capture(match, squad)) {
            mark_attempted(squad.id);
            continue;
        }
        const Axial objective = objective_for(match, squad);
        const int objective_site = match.site_index_at(objective);
        const int current_distance = hex_distance(squad.pos, objective);
        const int desired_distance = objective_site >= 0 ? kHexSiteRadius : squad.range;
        if (current_distance <= desired_distance) {
            mark_attempted(squad.id);
            continue;
        }
        const std::vector<MoveOption> options = match.moves_for(squad);
        if (options.empty()) {
            mark_attempted(squad.id);
            continue;
        }
        bool found = false;
        MoveOption best{};
        int best_distance = current_distance;
        for (const MoveOption& option : options) {
            const int distance = hex_distance(option.cell, objective);
            if (distance > best_distance) continue;
            if (!found || distance < best_distance ||
                (distance == best_distance && option.cost > best.cost) ||
                (distance == best_distance && option.cost == best.cost &&
                 offset_less(option.cell, best.cell, match.order().front()))) {
                found = true;
                best_distance = distance;
                best = option;
            }
        }
        if (!found || best_distance >= current_distance) {
            mark_attempted(squad.id);
            continue;
        }
        if (match.move_squad(seat_, squad.id, best.cell) == PlayResult::Ok) {
            mark_attempted(squad.id);
            return true;
        }
        mark_attempted(squad.id);
    }
    return false;
}

bool HexAi::step(HexMatch& match) {
    if (!match.started() || match.finished()) return false;
    if (match.active() != seat_) return false;
    begin_turn_if_needed(match);
    if (try_evolve(match)) return true;
    // 攻坚阶段先推进到核心射程，再花掉本回合的攻击机会。
    const bool push = prioritizes_cores(match);
    if (push && try_move(match)) return true;
    if (try_attack(match)) return true;
    if (try_deploy(match)) return true;
    if (try_build(match)) return true;
    return !push && try_move(match);
}

}  // namespace kingdom_fight::rts::hex
