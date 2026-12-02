#include "rts/region.h"

#include <algorithm>

#include "rts/sim.h"

namespace kingdom_fight::rts {

namespace {

[[nodiscard]] int dist2(int ax, int ay, int bx, int by) {
    const int dx = ax - bx;
    const int dy = ay - by;
    return dx * dx + dy * dy;
}

[[nodiscard]] bool is_resource_point(const ResourceNode& node) {
    return node.kind == NodeKind::RegionObjective || node.kind == NodeKind::RegionResource;
}

}  // namespace

int region_species_of_card(int card_id) {
    if (card_id == kPrototypeSpearCard) return 0;
    if (card_id == kPrototypeArcherCard) return 1;
    return -1;
}

bool region_is_region_card(int card_id) {
    return card_id == kPrototypeSpearCard || card_id == kPrototypeArcherCard;
}

int region_ap_cost(int card_id) {
    if (card_id == kPrototypeSpearCard) return 1;
    if (card_id == kPrototypeArcherCard) return 2;
    return 0;
}

int region_species_of_branch(int branch) {
    if (branch < 0 || branch >= static_cast<int>(RegionUpgrade::Count)) return -1;
    return branch <= 1 ? 0 : 1;
}

int region_form_of_branch(int branch) {
    if (branch < 0 || branch >= static_cast<int>(RegionUpgrade::Count)) return 0;
    return (branch == 0 || branch == 2) ? 1 : 2;
}

int region_ap_cap(const RegionState& state) {
    return kRegionBaseApCap + state.territory;
}

std::uint8_t region_unlock_flags(const RegionState& state) {
    std::uint8_t flags = 0;
    if (state.passive_unlocked) flags |= 1u;
    if (state.evolution_unlocked) flags |= 2u;
    return flags;
}

std::uint8_t region_forms_byte(const RegionState& state) {
    return static_cast<std::uint8_t>((state.spear_form & 3u) | ((state.archer_form & 3u) << 2));
}

int region_species_form(const RegionState& state, int species) {
    return species == 1 ? state.archer_form : state.spear_form;
}

RegionDeployedStats region_deployed_stats(const RegionState& state, UnitType type) {
    const UnitStat& base = unit_stat(type);
    RegionDeployedStats stats{base.hp, base.dmg, base.atk_ticks, base.range, base.speed};

    if (type == UnitType::Spear) {
        if (state.passive_unlocked) stats.hp = stats.hp * 110 / 100;
        if (state.spear_form == 1) {
            stats.hp = stats.hp * 130 / 100;
            stats.speed = stats.speed * 85 / 100;
        } else if (state.spear_form == 2) {
            stats.dmg = stats.dmg * 120 / 100;
            stats.speed = stats.speed * 115 / 100;
        }
    } else if (type == UnitType::Archer) {
        if (state.passive_unlocked) stats.range = stats.range * 110 / 100;
        if (state.archer_form == 1) {
            stats.range = stats.range * 125 / 100;
        } else if (state.archer_form == 2) {
            stats.atk_ticks = stats.atk_ticks * 75 / 100;
        }
    }
    stats.atk_ticks = std::max(1, stats.atk_ticks);
    stats.hp = std::max(1, stats.hp);
    stats.dmg = std::max(1, stats.dmg);
    stats.range = std::max(1, stats.range);
    stats.speed = std::max(1, stats.speed);
    return stats;
}

void Region::reset() {
    states_.fill(RegionState{});
    for (auto& state : states_) {
        state.territory = kRegionHomeTerritory;
        state.ap = kRegionStartAp;
        state.evolution = 0;
        state.earned = 0;
        state.deck.clear();
        state.hand.fill(-1);
    }
}

void Region::begin(Sim& sim) {
    reset();
    for (int p = 0; p < kPlayers; ++p) {
        RegionState& state = states_[static_cast<std::size_t>(p)];
        state.deck.assign(kRegionFixedDeck.begin(), kRegionFixedDeck.end());
        for (int slot = 0; slot < kRegionHandSize; ++slot) {
            draw_into(state, slot);
        }
        sim.players_[static_cast<std::size_t>(p)].res.territory = state.territory;
    }
    for (ResourceNode& node : sim.nodes_) {
        node.owner = node.kind == NodeKind::HomeOutpost ? node.owner : -1;
        node.progress = 0;
        node.capturer = -1;
        node.contested = false;
        node.ap_ticks = 0;
        node.evo_ticks = 0;
    }
    sync_territory_counts(sim);
    rebuild_territory(sim);
}

void Region::tick(Sim& sim) {
    // 先给"本 tick 开始时仍持有"的玩家结算时钟，再处理占领：
    // 新占下的点在易主当 tick 只把时钟归零，第一次 +1 从下一 tick 开始，
    // 这样 10 s / 12 s 的节奏严格从"拿下的那一刻"开始算。
    tick_economy(sim);
    tick_capture(sim);
    for (int p = 0; p < kPlayers; ++p) {
        clamp_ap(p);
        update_gates(p);
    }
}

void Region::tick_capture(Sim& sim) {
    for (std::size_t index = 0; index < sim.nodes_.size(); ++index) {
        ResourceNode& node = sim.nodes_[index];
        if (!is_resource_point(node)) continue;
        if (node.owner >= 0 && sim.players_[static_cast<std::size_t>(node.owner)].eliminated) {
            node.owner = -1;
            node.progress = 0;
            node.capturer = -1;
            node.contested = false;
            node.ap_ticks = 0;
            node.evo_ticks = 0;
        }

        std::array<bool, kPlayers> present{};
        int factions = 0;
        int sole = -1;
        for (int p = 0; p < kPlayers; ++p) {
            if (sim.players_[static_cast<std::size_t>(p)].eliminated) continue;
            for (const Unit& unit : sim.players_[static_cast<std::size_t>(p)].units) {
                if (unit.hp <= 0) continue;
                if (dist2(unit.x, unit.y, node.x, node.y) <= node.radius * node.radius) {
                    present[static_cast<std::size_t>(p)] = true;
                    ++factions;
                    sole = p;
                    break;
                }
            }
        }

        if (factions == 1) {
            node.contested = false;
            if (sole == node.owner) {
                node.capturer = -1;
                node.progress = 0;
            } else {
                if (node.capturer != sole) {
                    node.capturer = sole;
                    node.progress = 0;
                }
                if (++node.progress >= kRegionCaptureTicks) {
                    apply_capture(sim, static_cast<int>(index), sole);
                }
            }
        } else if (factions > 1) {
            // 多家同时在场：进度暂停（不清零、不换主），塔不参与 presence。
            node.contested = true;
        } else {
            node.contested = false;
            node.capturer = -1;
            node.progress = 0;
        }
    }
}

void Region::tick_economy(Sim& sim) {
    for (int p = 0; p < kPlayers; ++p) {
        if (sim.players_[static_cast<std::size_t>(p)].eliminated) continue;
        RegionState& state = states_[static_cast<std::size_t>(p)];
        ++state.ap_ticks;
        while (state.ap_ticks >= kRegionApBaselineTicks) {
            state.ap_ticks -= kRegionApBaselineTicks;
            if (state.ap < region_ap_cap(state)) ++state.ap;
        }
    }
    for (ResourceNode& node : sim.nodes_) {
        if (!is_resource_point(node) || node.owner < 0) continue;
        if (sim.players_[static_cast<std::size_t>(node.owner)].eliminated) continue;
        RegionState& state = states_[static_cast<std::size_t>(node.owner)];
        ++node.ap_ticks;
        if (node.ap_ticks >= kRegionApPointTicks) {
            node.ap_ticks -= kRegionApPointTicks;
            if (state.ap < region_ap_cap(state)) ++state.ap;
        }
        ++node.evo_ticks;
        if (node.evo_ticks >= kRegionEvoPointTicks) {
            node.evo_ticks -= kRegionEvoPointTicks;
            ++state.evolution;
            ++state.earned;
        }
    }
}

void Region::apply_capture(Sim& sim, int node_index, int new_owner) {
    if (node_index < 0 || node_index >= static_cast<int>(sim.nodes_.size())) return;
    ResourceNode& node = sim.nodes_[static_cast<std::size_t>(node_index)];
    if (!is_resource_point(node) || new_owner < 0 || new_owner >= kPlayers) return;
    const int old_owner = node.owner;
    if (old_owner == new_owner) return;

    if (old_owner >= 0) {
        destroy_structures_in(sim, old_owner, node);
    }
    node.owner = new_owner;
    node.progress = 0;
    node.capturer = -1;
    node.contested = false;
    node.ap_ticks = 0;
    node.evo_ticks = 0;

    sync_territory_counts(sim);
    rebuild_territory(sim);
    if (old_owner >= 0) {
        clamp_ap(old_owner);
        update_gates(old_owner);
    }
    clamp_ap(new_owner);
    update_gates(new_owner);
}

void Region::destroy_structures_in(Sim& sim, int owner, const ResourceNode& region) {
    if (owner < 0 || owner >= kPlayers) return;
    PlayerState& state = sim.players_[static_cast<std::size_t>(owner)];
    const int radius2 = region.radius * region.radius;
    std::erase_if(state.buildings, [&](const Building& building) {
        return dist2(building.x, building.y, region.x, region.y) <= radius2;
    });
    std::erase_if(state.towers, [&](const Tower& tower) {
        return dist2(tower.x, tower.y, region.x, region.y) <= radius2;
    });
}

void Region::rebuild_territory(Sim& sim) {
    sim.tile_owner_.assign(static_cast<std::size_t>(kCols * kRows), static_cast<std::int8_t>(-1));

    const auto paint = [&](int owner, int center_x, int center_y, int radius) {
        const int col = center_x / kTileSize;
        const int row = center_y / kTileSize;
        const int span = radius / kTileSize + 1;
        const int radius2 = radius * radius;
        for (int r = row - span; r <= row + span; ++r) {
            if (r < 0 || r >= kRows) continue;
            for (int c = col - span; c <= col + span; ++c) {
                if (c < 0 || c >= kCols) continue;
                const int px = c * kTileSize + kTileSize / 2;
                const int py = r * kTileSize + kTileSize / 2;
                if (dist2(px, py, center_x, center_y) > radius2) continue;
                auto& tile = sim.tile_owner_[static_cast<std::size_t>(r * kCols + c)];
                if (tile < 0) tile = static_cast<std::int8_t>(owner);
            }
        }
    };

    // 家园区域固定：只归属当前存活的家园标记主人。
    for (int p = 0; p < kPlayers; ++p) {
        if (sim.players_[static_cast<std::size_t>(p)].eliminated) continue;
        for (const ResourceNode& node : sim.nodes_) {
            if (node.kind != NodeKind::HomeOutpost || node.owner != p) continue;
            paint(p, node.x, node.y, kRegionHomeRadius);
        }
    }
    // 资源点：用快照里同一个 radius 画圈，掩码 / 建造权威 / 3D 预览同源。
    for (int p = 0; p < kPlayers; ++p) {
        if (sim.players_[static_cast<std::size_t>(p)].eliminated) continue;
        for (const ResourceNode& node : sim.nodes_) {
            if (!is_resource_point(node) || node.owner != p) continue;
            paint(p, node.x, node.y, node.radius);
        }
    }
    for (int p = 0; p < kPlayers; ++p) sim.refresh_territory_mask(p);
}

void Region::sync_territory_counts(Sim& sim) {
    for (int p = 0; p < kPlayers; ++p) {
        int held = 0;
        for (const ResourceNode& node : sim.nodes_) {
            if (node.owner == p && is_resource_point(node)) ++held;
        }
        RegionState& state = states_[static_cast<std::size_t>(p)];
        state.territory = sim.players_[static_cast<std::size_t>(p)].eliminated
                              ? 0
                              : kRegionHomeTerritory + held;
        sim.players_[static_cast<std::size_t>(p)].res.territory = state.territory;
    }
}

void Region::update_gates(int player) {
    if (player < 0 || player >= kPlayers) return;
    RegionState& state = states_[static_cast<std::size_t>(player)];
    if (!state.passive_unlocked && state.territory >= kRegionPassiveTerritory &&
        state.earned >= kRegionPassiveEarned) {
        state.passive_unlocked = true;
    }
    if (!state.evolution_unlocked && state.territory >= kRegionEvolutionTerritory &&
        state.earned >= kRegionEvolutionEarned) {
        state.evolution_unlocked = true;
    }
}

void Region::clamp_ap(int player) {
    if (player < 0 || player >= kPlayers) return;
    RegionState& state = states_[static_cast<std::size_t>(player)];
    state.ap = std::clamp(state.ap, 0, region_ap_cap(state));
}

void Region::draw_into(RegionState& state, int slot) {
    if (slot < 0 || slot >= kRegionHandSize) return;
    if (state.hand[static_cast<std::size_t>(slot)] >= 0) return;
    if (state.deck.empty()) return;
    state.hand[static_cast<std::size_t>(slot)] = state.deck.front();
    state.deck.erase(state.deck.begin());
}

void Region::refill_hand(RegionState& state) {
    for (int slot = 0; slot < kRegionHandSize; ++slot) draw_into(state, slot);
}

void Region::on_unit_death(Sim& sim, int player, int card_id) {
    (void)sim;
    if (player < 0 || player >= kPlayers) return;
    if (!region_is_region_card(card_id)) return;
    RegionState& state = states_[static_cast<std::size_t>(player)];
    state.deck.push_back(card_id);
    refill_hand(state);
}

void Region::on_eliminated(Sim& sim, int player) {
    if (player < 0 || player >= kPlayers) return;
    RegionState& state = states_[static_cast<std::size_t>(player)];
    state.territory = 0;
    state.ap = 0;
    state.evolution = 0;
    state.ap_ticks = 0;
    state.hand.fill(-1);
    state.deck.clear();
    for (ResourceNode& node : sim.nodes_) {
        if (node.owner != player) continue;
        node.owner = -1;
        node.progress = 0;
        node.capturer = -1;
        node.contested = false;
        node.ap_ticks = 0;
        node.evo_ticks = 0;
    }
    sync_territory_counts(sim);
    rebuild_territory(sim);
}

const RegionState& Region::state(int player) const {
    static const RegionState empty{};
    if (player < 0 || player >= kPlayers) return empty;
    return states_[static_cast<std::size_t>(player)];
}

RegionState& Region::state_mut(int player) {
    static RegionState fallback{};
    if (player < 0 || player >= kPlayers) return fallback;
    return states_[static_cast<std::size_t>(player)];
}

int Region::hand_card(int player, int slot) const {
    if (player < 0 || player >= kPlayers) return -1;
    if (slot < 0 || slot >= kRegionHandSize) return -1;
    return states_[static_cast<std::size_t>(player)].hand[static_cast<std::size_t>(slot)];
}

int Region::deck_count(int player) const {
    if (player < 0 || player >= kPlayers) return 0;
    return static_cast<int>(states_[static_cast<std::size_t>(player)].deck.size());
}

int Region::ap(int player) const {
    return player >= 0 && player < kPlayers
               ? states_[static_cast<std::size_t>(player)].ap
               : 0;
}

int Region::ap_cap(int player) const {
    return player >= 0 && player < kPlayers
               ? region_ap_cap(states_[static_cast<std::size_t>(player)])
               : 0;
}

bool Region::can_spend_ap(int player, int amount) const {
    return amount >= 0 && ap(player) >= amount;
}

void Region::spend_ap(int player, int amount) {
    if (!can_spend_ap(player, amount)) return;
    states_[static_cast<std::size_t>(player)].ap -= amount;
}

void Region::consume_hand(Sim& sim, int player, int slot) {
    (void)sim;
    if (player < 0 || player >= kPlayers) return;
    RegionState& state = states_[static_cast<std::size_t>(player)];
    if (slot < 0 || slot >= kRegionHandSize) return;
    state.hand[static_cast<std::size_t>(slot)] = -1;
    draw_into(state, slot);
}

PlayResult Region::evolve(Sim& sim, int player, int branch) {
    if (player < 0 || player >= kPlayers) return PlayResult::NotPlaying;
    if (sim.players_[static_cast<std::size_t>(player)].eliminated) return PlayResult::NotPlaying;
    if (branch < 0 || branch >= static_cast<int>(RegionUpgrade::Count)) return PlayResult::BadSlot;

    const int species = region_species_of_branch(branch);
    const int form = region_form_of_branch(branch);
    if (species < 0 || form == 0) return PlayResult::BadSlot;
    RegionState& state = states_[static_cast<std::size_t>(player)];
    std::uint8_t& current = species == 0 ? state.spear_form : state.archer_form;
    if (current == form) return PlayResult::Ok;  // 幂等：已选中，不重复扣费
    if (current != 0) return PlayResult::Locked;
    if (!state.evolution_unlocked) return PlayResult::Locked;
    if (state.evolution < kRegionEvolutionCost) return PlayResult::NotEnoughResources;
    state.evolution -= kRegionEvolutionCost;
    current = static_cast<std::uint8_t>(form);
    return PlayResult::Ok;
}

bool Region::branch_selected(int player, int branch) const {
    if (player < 0 || player >= kPlayers) return false;
    const int species = region_species_of_branch(branch);
    const int form = region_form_of_branch(branch);
    if (species < 0 || form == 0) return false;
    return region_species_form(states_[static_cast<std::size_t>(player)], species) == form;
}

const ResourceNode* Region::owned_region_at(const Sim& sim, int player, int x, int y) const {
    if (player < 0 || player >= kPlayers) return nullptr;
    if (sim.players_[static_cast<std::size_t>(player)].eliminated) return nullptr;
    const ResourceNode* best = nullptr;
    int best_distance = 0x7FFFFFFF;
    for (const ResourceNode& node : sim.nodes_) {
        if (node.kind != NodeKind::HomeOutpost && !is_resource_point(node)) continue;
        if (node.owner != player) continue;
        const int distance = dist2(x, y, node.x, node.y);
        const int radius = node.kind == NodeKind::HomeOutpost ? kRegionHomeRadius : node.radius;
        if (distance > radius * radius) continue;
        if (distance < best_distance) {
            best_distance = distance;
            best = &node;
        }
    }
    return best;
}

int Region::towers_in_region(const Sim& sim, int player, const ResourceNode& region) const {
    if (player < 0 || player >= kPlayers) return 0;
    const int radius = region.kind == NodeKind::HomeOutpost ? kRegionHomeRadius : region.radius;
    const int radius2 = radius * radius;
    int count = 0;
    for (const Tower& tower : sim.players_[static_cast<std::size_t>(player)].towers) {
        if (tower.hp <= 0) continue;
        if (dist2(tower.x, tower.y, region.x, region.y) <= radius2) ++count;
    }
    return count;
}

}  // namespace kingdom_fight::rts
