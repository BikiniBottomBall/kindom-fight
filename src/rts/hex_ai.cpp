#include "rts/hex_ai.h"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <vector>

namespace kingdom_fight::rts::hex {
namespace {

constexpr int kCorePushRound = 9;
constexpr int kStepBudget = 800;

[[nodiscard]] bool prioritizes_cores(const HexMatch& match) {
    return match.overtime() || match.round() >= kCorePushRound;
}

[[nodiscard]] bool offset_less(Axial a, Axial b, int orientation) {
    const auto oa = axial_to_offset(a);
    const auto ob = axial_to_offset(b);
    if (oa[1] != ob[1]) return (orientation & 2) ? oa[1] > ob[1] : oa[1] < ob[1];
    return (orientation & 1) ? oa[0] > ob[0] : oa[0] < ob[0];
}

[[nodiscard]] bool ranged_squad(const HexSquad& squad) { return squad.range > 1; }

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
    casts_ = 0;
    traps_played_ = 0;
    events_played_ = 0;
    steps_this_turn_ = 0;
    built_ = false;
    researched_ = false;
    discarded_ = false;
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

int HexAi::hand_slot_of(const HexMatch& match, int card) const {
    const HexPlayer& self = match.player(seat_);
    for (int slot = 0; slot < kHexHandSize; ++slot) {
        if (self.hand[static_cast<std::size_t>(slot)] == card) return slot;
    }
    return -1;
}

bool HexAi::hand_has(const HexMatch& match, int card) const {
    return hand_slot_of(match, card) >= 0;
}

bool HexAi::already_in_fifo(const HexMatch& match, int card) const {
    const HexPlayer& self = match.player(seat_);
    for (const int hand : self.hand) {
        if (hand == card) return true;
    }
    for (const HexCard& deck : self.deck) {
        if (deck.id == card) return true;
    }
    return false;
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
        int score = hex_distance(from, site.center) * 10;
        if (site.capturer == seat_) {
            score -= 40;
        } else if (match.guards_remaining(site.id) == 0) {
            score += site.owner < 0 ? 0 : 10;
        } else {
            score += 20;
        }
        if (site.size == SiteSize::Large) score -= 2;
        const bool sooner =
            score == best_score && offset_less(site.center, best, match.order().front());
        if (score < best_score || sooner) {
            best_score = score;
            best = site.center;
        }
    }
    return best;
}

bool HexAi::in_site_region(const HexMatch& match, int site_id, Axial cell) const {
    return hex_distance(cell, match.sites()[static_cast<std::size_t>(site_id)].center) <=
           kHexSiteRadius;
}

Axial HexAi::objective_for(const HexMatch& match, const HexSquad& squad) const {
    if (prioritizes_cores(match)) {
        return nearest_enemy_core(match, match.player(seat_).core);
    }
    if (match.owned_site_count(seat_) < 4) {
        return nearest_capture_site(match, squad.pos);
    }
    return nearest_enemy_core(match, squad.pos);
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

std::vector<int> HexAi::own_production_kinds(const HexMatch& match, int kind) const {
    std::vector<int> out;
    for (const HexTower& tower : match.towers()) {
        if (tower.owner == seat_ && tower.kind == kind) out.push_back(tower.id);
    }
    return out;
}

void HexAi::select_production(HexMatch& match) {
    std::vector<HexTower> snapshot = match.towers();
    for (const HexTower& tower : snapshot) {
        if (tower.owner != seat_ || !tower.ready || tower.production >= 0) continue;
        int card = -1;
        switch (static_cast<HexBuildKind>(tower.kind)) {
            case HexBuildKind::Barracks:
                card = !already_in_fifo(match, kHexCardSpear) ? kHexCardSpear
                       : !already_in_fifo(match, kHexCardArcher) ? kHexCardArcher
                                                                 : kHexCardSpear;
                break;
            case HexBuildKind::Defense:
                card = !already_in_fifo(match, kHexCardTrapGeo) ? kHexCardTrapGeo
                       : !already_in_fifo(match, kHexCardTrapBehavior)
                           ? kHexCardTrapBehavior
                           : !already_in_fifo(match, kHexCardTrapJudgment)
                                 ? kHexCardTrapJudgment
                                 : kHexCardTrapGeo;
                break;
            case HexBuildKind::Magic:
                card = !already_in_fifo(match, kHexCardBlast) ? kHexCardBlast
                       : !already_in_fifo(match, kHexCardSeal) ? kHexCardSeal
                                                               : kHexCardWeather;
                break;
            case HexBuildKind::Hero: {
                const std::vector<int> choices = match.production_choices_for(tower.kind, seat_);
                if (!choices.empty()) card = choices.front();
                break;
            }
            default:
                break;
        }
        if (card < 0) continue;
        (void)match.choose_production(seat_, tower.id, card);
    }
}

void HexAi::begin_turn_if_needed(HexMatch& match) {
    if (match.active() != seat_) return;
    if (match.round() == last_round_ && match.active() == last_seat_) return;
    last_round_ = match.round();
    last_seat_ = match.active();
    deployed_ = 0;
    casts_ = 0;
    traps_played_ = 0;
    events_played_ = 0;
    steps_this_turn_ = 0;
    built_ = false;
    researched_ = false;
    discarded_ = false;
    attempted_.clear();
    select_production(match);
}

bool HexAi::try_play_event(HexMatch& match) {
    if (events_played_ >= 2) return false;
    const int supply = hand_slot_of(match, kHexCardSupply);
    if (supply >= 0) {
        if (match.play_card(seat_, supply, match.player(seat_).core) != PlayResult::Ok) {
            return false;
        }
        ++events_played_;
        return true;
    }
    for (const int card : {kHexCardFieldRepair, kHexCardMarch}) {
        const int slot = hand_slot_of(match, card);
        if (slot < 0) continue;
        int best = -1;
        int best_ap = INT_MAX;
        for (std::size_t i = 0; i < match.squads().size(); ++i) {
            const HexSquad& squad = match.squads()[i];
            if (squad.owner != seat_ || squad.hp <= 0) continue;
            if (squad.ap < best_ap ||
                (squad.ap == best_ap &&
                 (best < 0 || squad.id < match.squads()[static_cast<std::size_t>(best)].id))) {
                best = static_cast<int>(i);
                best_ap = squad.ap;
            }
        }
        if (best < 0) continue;
        const Axial cell = match.squads()[static_cast<std::size_t>(best)].pos;
        if (match.play_card(seat_, slot, cell) != PlayResult::Ok) return false;
        ++events_played_;
        return true;
    }
    return false;
}

bool HexAi::try_cast_spell(HexMatch& match) {
    if (casts_ >= 2) return false;
    if (match.player(seat_).wallet < 2) return false;

    const int blast = hand_slot_of(match, kHexCardBlast);
    if (blast >= 0) {
        Axial best{};
        int best_score = 0;
        for (const HexSquad& enemy : match.squads()) {
            if (enemy.hp <= 0 || enemy.owner == seat_) continue;
            const Axial center = enemy.pos;
            int score = 0;
            for (const HexSquad& squad : match.squads()) {
                if (squad.hp <= 0) continue;
                if (hex_distance(squad.pos, center) > 1) continue;
                score += squad.owner == seat_ ? -4 : 4;
                if (squad.owner < 0) score += 1;  // 清守军也算收益
            }
            if (score > best_score ||
                (score == best_score && offset_less(center, best, match.order().front()))) {
                best_score = score;
                best = center;
            }
        }
        if (best_score >= 4 &&
            match.play_card(seat_, blast, best) == PlayResult::Ok) {
            ++casts_;
            return true;
        }
    }

    const int weather = hand_slot_of(match, kHexCardWeather);
    if (weather >= 0 && match.weather_owner() != seat_) {
        bool enemy_ranged = false;
        for (const HexSquad& squad : match.squads()) {
            if (squad.owner != seat_ && squad.hp > 0 && squad.range > 1) enemy_ranged = true;
        }
        if (enemy_ranged &&
            match.play_card(seat_, weather, match.player(seat_).core) == PlayResult::Ok) {
            ++casts_;
            return true;
        }
    }

    const int seal = hand_slot_of(match, kHexCardSeal);
    if (seal >= 0) {
        Axial best{};
        int best_distance = INT_MAX;
        bool found = false;
        for (const HexSquad& enemy : match.squads()) {
            if (enemy.owner == seat_ || enemy.hp <= 0) continue;
            for (const Axial neighbor : hex_neighbors(enemy.pos)) {
                if (match.cell_occupied(neighbor)) continue;
                if (!match.map().passable(neighbor)) continue;
                const int distance = hex_distance(neighbor, match.player(seat_).core);
                if (!found || distance < best_distance ||
                    (distance == best_distance &&
                     offset_less(neighbor, best, match.order().front()))) {
                    found = true;
                    best_distance = distance;
                    best = neighbor;
                }
            }
        }
        if (found && match.play_card(seat_, seal, best) == PlayResult::Ok) {
            ++casts_;
            return true;
        }
    }
    return false;
}

bool HexAi::try_play_trap(HexMatch& match) {
    if (traps_played_ >= 1) return false;
    if (match.player(seat_).wallet < 1) return false;
    const int trap = [&]() {
        for (const int card : {kHexCardTrapGeo, kHexCardTrapBehavior, kHexCardTrapJudgment}) {
            const int slot = hand_slot_of(match, card);
            if (slot >= 0) return slot;
        }
        return -1;
    }();
    if (trap < 0) return false;
    const std::vector<Axial> targets = match.play_targets(seat_, trap);
    if (targets.empty()) return false;
    Axial best = targets.front();
    int best_distance = INT_MAX;
    for (const Axial cell : targets) {
        const int distance = hex_distance(cell, match.player(seat_).core);
        if (distance < best_distance ||
            (distance == best_distance &&
             offset_less(cell, best, match.order().front()))) {
            best_distance = distance;
            best = cell;
        }
    }
    if (match.play_card(seat_, trap, best) != PlayResult::Ok) return false;
    ++traps_played_;
    return true;
}

bool HexAi::try_deploy(HexMatch& match) {
    if (deployed_ >= deploy_limit()) return false;
    const HexPlayer& self = match.player(seat_);
    int own_squads = 0;
    for (const HexSquad& squad : match.squads()) {
        if (squad.owner == seat_ && squad.hp > 0) ++own_squads;
    }
    const int army_cap = std::min(14, 6 + 2 * match.owned_site_count(seat_));
    if (own_squads >= army_cap) return false;
    const std::vector<Axial> cells = match.deploy_cells(seat_);
    if (cells.empty()) return false;

    int slot = -1;
    int best_cost = INT_MAX;
    for (int index = 0; index < kHexHandSize; ++index) {
        const HexCard& card = match.hand_card(seat_, index);
        if (!card.valid()) continue;
        const HexCardInfo* info = hex_card_info(card.id);
        if (info == nullptr) continue;
        if (info->kind != HexCardKind::Unit && info->kind != HexCardKind::Hero) continue;
        if (self.wallet < card.cost) continue;
        if (card.cost < best_cost) {
            best_cost = card.cost;
            slot = index;
        }
    }
    if (slot < 0) return false;

    const Axial objective = self.core;
    const Axial goal = match.owned_site_count(seat_) < 2
                           ? nearest_capture_site(match, objective)
                           : nearest_enemy_core(match, objective);
    Axial best = cells.front();
    int best_distance = hex_distance(best, goal);
    for (const Axial cell : cells) {
        const int distance = hex_distance(cell, goal);
        if (distance < best_distance ||
            (distance == best_distance &&
             offset_less(cell, best, match.order().front()))) {
            best_distance = distance;
            best = cell;
        }
    }
    if (match.play_card(seat_, slot, best) != PlayResult::Ok) return false;
    ++deployed_;
    return true;
}

bool HexAi::try_research(HexMatch& match) {
    if (researched_) return false;
    const HexPlayer& self = match.player(seat_);
    if (self.wallet < kHexEvolutionCost) return false;
    for (const HexTower& tower : match.towers()) {
        if (tower.owner != seat_) continue;
        if (tower.kind != static_cast<int>(HexBuildKind::Evolution)) continue;
        if (!tower.ready || tower.research_branch >= 0) continue;
        const std::vector<int> branches = match.available_evolution_branches(seat_);
        if (branches.empty()) return false;
        int branch = branches.front();
        if (self.spear_form == 0) {
            branch = level_ == AiLevel::Easy ? 0 : 1;
        } else if (self.archer_form == 0) {
            branch = level_ == AiLevel::Easy ? 2 : 3;
        }
        if (std::find(branches.begin(), branches.end(), branch) == branches.end()) {
            branch = branches.front();
        }
        if (match.start_evolution(seat_, tower.id, branch) == PlayResult::Ok) {
            researched_ = true;
            return true;
        }
        return false;
    }
    return false;
}

bool HexAi::try_build(HexMatch& match) {
    if (built_) return false;
    const HexPlayer& self = match.player(seat_);

    // 兵营被拆后优先重建（家园唯一兵营）。
    bool has_barracks = false;
    for (const HexTower& tower : match.towers()) {
        if (tower.owner == seat_ &&
            tower.kind == static_cast<int>(HexBuildKind::Barracks)) {
            has_barracks = true;
        }
    }
    if (!has_barracks) {
        if (self.wallet < kHexBarracksCost) return false;
        const std::vector<Axial> cells =
            match.build_cells(seat_, static_cast<int>(HexBuildKind::Barracks));
        if (cells.empty()) return false;
        if (match.build(seat_, static_cast<int>(HexBuildKind::Barracks), cells.front()) !=
            PlayResult::Ok) {
            return false;
        }
        built_ = true;
        return true;
    }

    if (self.wallet < kHexTowerCost) return false;
    const auto tower_count = [&](HexBuildKind kind) {
        int count = 0;
        for (const HexTower& tower : match.towers()) {
            if (tower.owner == seat_ && tower.kind == static_cast<int>(kind)) ++count;
        }
        return count;
    };
    std::vector<HexBuildKind> order;
    if (tower_count(HexBuildKind::Resource) == 0) order.push_back(HexBuildKind::Resource);
    if (tower_count(HexBuildKind::Defense) == 0) order.push_back(HexBuildKind::Defense);
    if (tower_count(HexBuildKind::Magic) == 0) order.push_back(HexBuildKind::Magic);
    if (tower_count(HexBuildKind::Hero) == 0) order.push_back(HexBuildKind::Hero);
    if (tower_count(HexBuildKind::Evolution) == 0) order.push_back(HexBuildKind::Evolution);
    if (order.empty()) order.push_back(HexBuildKind::Defense);
    for (const HexBuildKind kind : order) {
        const std::vector<Axial> cells =
            match.build_cells(seat_, static_cast<int>(kind));
        if (cells.empty()) continue;
        if (match.build(seat_, static_cast<int>(kind), cells.front()) == PlayResult::Ok) {
            built_ = true;
            return true;
        }
    }
    return false;
}

int HexAi::attack_rank(const HexMatch& match, const HexSquad& squad, Axial target) const {
    (void)squad;
    for (const HexSquad& other : match.squads()) {
        if (other.hp <= 0 || other.pos != target) continue;
        if (other.owner == seat_) return 99;
        if (other.owner == -1) return 1;
        return 0;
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
            const int rank = attack_rank(match, *squad, cell);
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
        if (match.attack(seat_, id, best) == PlayResult::Ok) return true;
    }
    return false;
}

bool HexAi::move_toward(HexMatch& match, const HexSquad& squad, Axial objective) {
    const std::vector<MoveOption> options = match.moves_for(squad);
    if (options.empty() || squad.ap <= 0) return false;

    const int objective_site = match.site_index_at(objective);
    const bool site_goal = objective_site >= 0;
    const bool site_guarded =
        site_goal && match.guards_remaining(objective_site) > 0;
    const auto reaches_goal = [&](Axial cell) {
        if (site_goal) {
            if (ranged_squad(squad) && site_guarded) {
                return hex_distance(cell, objective) <= squad.range;
            }
            return hex_distance(cell, objective) <= kHexSiteRadius;
        }
        const int distance = hex_distance(cell, objective);
        if (ranged_squad(squad)) {
            return distance <= hex_effective_range(match.map(), cell, objective, squad.range) &&
                   hex_has_clear_shot(match.map(), cell, objective);
        }
        return distance <= 1;
    };
    if (reaches_goal(squad.pos)) return false;

    const std::vector<int> costs = cost_to_goal(match.map(), objective);
    const int current_cost = cost_at(costs, match.map(), squad.pos);
    const bool nearby_hostile = hostile_near(match, squad.pos, 5);

    MoveOption best{};
    bool found = false;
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
        if (nearby_hostile && dangerous && remaining < kHexAttackCost) continue;
        const bool better =
            !found ||
            (goal_cost < best_goal_cost ||
             (goal_cost == best_goal_cost && option.cost > best_cost) ||
             (goal_cost == best_goal_cost && option.cost == best_cost &&
              offset_less(option.cell, best.cell, match.order().front())));
        if (!better) continue;
        found = true;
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
        if (std::find(attempted_.begin(), attempted_.end(), id) != attempted_.end()) continue;
        const HexSquad* squad = match.squad_by_id(seat_, id);
        if (squad == nullptr) continue;
        // 已在争夺区域内且没有敌人：守住，避免踩出占领区。
        bool holding = false;
        for (const HexSite& site : match.sites()) {
            if (site.owner == seat_ || site.capturer != seat_) continue;
            if (in_site_region(match, site.id, squad->pos) &&
                match.guards_remaining(site.id) == 0) {
                holding = true;
            }
        }
        if (holding) {
            attempted_.push_back(id);
            continue;
        }
        const Axial objective = objective_for(match, *squad);
        if (move_toward(match, *squad, objective)) return true;
        attempted_.push_back(id);
    }
    return false;
}

bool HexAi::try_discard(HexMatch& match) {
    if (discarded_) return false;
    const HexPlayer& self = match.player(seat_);
    if (self.hand_cards[0].id < 0 || self.hand_cards[1].id < 0 ||
        self.hand_cards[2].id < 0) {
        return false;
    }
    if (!self.deck.empty()) {
        // 还有牌可抽时才值得弃牌；否则弃掉只是减手牌。
    } else {
        return false;
    }
    int all_cost = INT_MAX;
    int slot = -1;
    for (int index = 0; index < kHexHandSize; ++index) {
        const HexCard& card = self.hand_cards[static_cast<std::size_t>(index)];
        if (!card.valid()) continue;
        if (card.cost > self.wallet) continue;
        all_cost = std::min(all_cost, card.cost);
    }
    if (all_cost != INT_MAX) return false;  // 至少有一张打得起，不弃
    (void)slot;
    if (match.discard(seat_, 2) != PlayResult::Ok) return false;
    discarded_ = true;
    return true;
}

bool HexAi::step(HexMatch& match) {
    if (!match.started() || match.finished()) return false;
    if (match.active() != seat_) return false;
    begin_turn_if_needed(match);
    if (++steps_this_turn_ > kStepBudget) return false;
    if (try_play_event(match)) return true;
    if (try_cast_spell(match)) return true;
    if (try_play_trap(match)) return true;
    if (try_deploy(match)) return true;
    if (try_research(match)) return true;
    if (try_build(match)) return true;
    if (try_attack(match)) return true;
    if (try_move(match)) return true;
    return try_discard(match);
}

}  // namespace kingdom_fight::rts::hex
