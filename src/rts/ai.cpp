// 服务端内置 AI 对手。
//
// 地区争夺（唯一可玩模式）的 AI 只走公开 API：部署固定牌库里的兵团、下整队指令、
// 用行动点建箭塔、按同一套规则花 7 进化资源选分支 —— 不作弊、不改数值。
// 旧的标准 / 原型库路径仍保留，供单测与 bench 使用。
#include "rts/ai.h"

#include <algorithm>
#include <array>
#include <functional>
#include <vector>

namespace kingdom_fight::rts {
namespace {

constexpr int kThinkIntervalNormal = 20;  // 1.0 秒一次决策
constexpr int kDefendRadius = 700;

struct BuildWant {
    BuildingType type;
    int target_count;
};

// 旧标准模式的经济建筑目标数量：2 物资站 + 1 能源站 + 2 兵营 + 1 研究所（≤ 6 座）
constexpr std::array<BuildWant, 5> kBuildOrder{{
    {BuildingType::Depot, 2},
    {BuildingType::Reactor, 1},
    {BuildingType::Barracks, 2},
    {BuildingType::Workshop, 1},
    {BuildingType::Lab, 1},
}};

[[nodiscard]] int isqrt(int value) {
    if (value <= 0) return 0;
    int x = value;
    int y = (x + 1) / 2;
    while (y < x) {
        x = y;
        y = (x + value / x) / 2;
    }
    return x;
}

constexpr std::array<Point, 12> kRingDirs{{
    {1000, 0},   {866, 500},   {500, 866},   {0, 1000},   {-500, 866},  {-866, 500},
    {-1000, 0},  {-866, -500}, {-500, -866}, {0, -1000},  {500, -866},  {866, -500},
}};

[[nodiscard]] int dist2(int ax, int ay, int bx, int by) {
    const int dx = ax - bx;
    const int dy = ay - by;
    return dx * dx + dy * dy;
}

[[nodiscard]] bool is_region_point(const ResourceNode& node) {
    return node.kind == NodeKind::RegionObjective || node.kind == NodeKind::RegionResource;
}

// ---- 旧原型库路径的 AI（不再由服务端可选，仅库调用/回放保留） -------------
void play_prototype_turn(Sim& sim, int player) {
    const auto& self = sim.player(player);
    const Point base = sim.base_position(player);
    const Point site = sim.prototype_tower_site(player);
    if (sim.tick() >= self.build_ready_tick) {
        const bool has_frontline = std::any_of(self.towers.begin(), self.towers.end(), [](const Tower& tower) {
            return tower.kind == TowerKind::Frontline && tower.hp > 0;
        });
        if ((player % 2 == 0 || !self.buildings.empty()) && !has_frontline) {
            if (sim.build_tower(player, site.x, site.y) == PlayResult::Ok) return;
        }
        if (!std::any_of(self.buildings.begin(), self.buildings.end(), [](const Building& building) {
            return building.type == BuildingType::Barracks && building.hp > 0;
        })) {
            for (const Point dir : kRingDirs) {
                if (sim.build_prototype_barracks(player, base.x + dir.x / 5,
                                                 base.y + dir.y / 5) == PlayResult::Ok) return;
            }
        }
        if (!sim.prototype_building_online(player, BuildingType::Lab)) {
            for (const Point dir : kRingDirs) {
                if (sim.build_prototype_support(player, PrototypeBuild::Tactics, base.x + dir.x / 5,
                                                base.y + dir.y / 5) == PlayResult::Ok) return;
            }
        }
        if (sim.tick() >= 36 * kTickHz) {
            const auto defense = player % 2 == 0 ? PrototypeBuild::Arrow : PrototypeBuild::Frost;
            for (const Point dir : kRingDirs) {
                if (sim.build_prototype_support(player, defense, base.x + dir.x / 5,
                                                base.y + dir.y / 5) == PlayResult::Ok) return;
            }
        }
    }
    if (self.prototype_talent == 0 && sim.prototype_tower_online(player)) {
        sim.upgrade(player, player % 2);
    }
    for (int slot = 0; slot < 2; ++slot) {
        const Unit* squad = sim.prototype_squad(player, slot);
        if (squad) {
            continue;
        } else if (sim.play_card(player, slot, base.x, base.y) == PlayResult::Ok) {
            sim.order_prototype_squad(player, slot, SquadOrder::Attack, kCenter.x, kCenter.y);
        }
    }
    if (sim.tick() < sim.opening_ticks()) return;

    const Unit* front = sim.prototype_squad(player, 0);
    if (front && !sim.prototype_squad(player, kPrototypeHeroSlot)) {
        const int x = front->x;
        const int y = front->y;
        const int target_x = front->order_x;
        const int target_y = front->order_y;
        if (sim.enemy_units_within(player, x, y, 380) > 0 &&
            sim.play_card(player, kPrototypeHeroSlot, x, y) == PlayResult::Ok) {
            sim.order_prototype_squad(player, kPrototypeHeroSlot, SquadOrder::Attack, target_x, target_y);
            return;
        }
    }
    const bool has_tactics = sim.prototype_building_online(player, BuildingType::Lab);
    if (front && has_tactics && sim.prototype_capacity(player) >= 2) {
        for (const auto& wall : sim.prototype_walls()) {
            const int dx = wall.center.x - front->x;
            const int dy = wall.center.y - front->y;
            if (!sim.hostile(player, wall.owner) || dx * dx + dy * dy > 340 * 340) continue;
            if (sim.prototype_resource(player) < 2 ||
                sim.play_card(player, kPrototypeStormSlot, wall.center.x, wall.center.y) == PlayResult::Ok) return;
        }
    }

    if (sim.nodes().front().owner == player && !sim.nodes().front().contested &&
        sim.prototype_squad(player, 1)) {
        const Unit* spear = sim.prototype_squad(player, 0);
        if (spear) {
            int target_player = -1;
            int nearest = kFieldW * kFieldW + kFieldH * kFieldH;
            for (int opponent = 0; opponent < kPlayers; ++opponent) {
                if (!sim.hostile(player, opponent) || sim.eliminated(opponent)) continue;
                const Point target = sim.base_position(opponent);
                const int distance = dist2(spear->x, spear->y, target.x, target.y);
                if (distance < nearest) {
                    nearest = distance;
                    target_player = opponent;
                }
            }
            if (target_player >= 0) {
                const Point target = sim.base_exposed(target_player) ? sim.base_position(target_player)
                    : sim.prototype_tower_site(target_player);
                if (spear->order_x != target.x || spear->order_y != target.y) {
                    sim.order_prototype_squad(player, 0, SquadOrder::Attack, target.x, target.y);
                }
            }
        }
    }
    const bool own_wall = std::any_of(sim.prototype_walls().begin(), sim.prototype_walls().end(),
        [player](const Barricade& wall) { return wall.owner == player; });
    const bool hold_point = sim.nodes().front().owner == player;
    if (hold_point && has_tactics && !own_wall && sim.prototype_capacity(player) >= 2) {
        if (sim.prototype_resource(player) < 2) return;
        for (int opponent = 0; opponent < kPlayers; ++opponent) {
            if (!sim.hostile(player, opponent) || sim.eliminated(opponent)) continue;
            const Point enemy_base = sim.base_position(opponent);
            const int dx = enemy_base.x - kCenter.x;
            const int dy = enemy_base.y - kCenter.y;
            const int distance = std::max(1, isqrt(dx * dx + dy * dy));
            for (const int offset : {220, 270, 170}) {
                const Point approach{kCenter.x + dx * offset / distance, kCenter.y + dy * offset / distance};
                if (sim.play_card(player, kPrototypeWallSlot, approach.x, approach.y) == PlayResult::Ok) return;
            }
        }
    }
    for (int opponent = 0; opponent < kPlayers; ++opponent) {
        if (!sim.hostile(player, opponent) || sim.eliminated(opponent)) continue;
        for (const Unit& enemy : sim.player(opponent).units) {
            const bool near_base = dist2(enemy.x, enemy.y, base.x, base.y) <= kDefendRadius * kDefendRadius;
            const bool near_squad = std::any_of(self.units.begin(), self.units.end(), [&](const Unit& unit) {
                return dist2(enemy.x, enemy.y, unit.x, unit.y) <= 420 * 420;
            });
            if (!near_base && !near_squad) continue;
            const bool plan_wall = (near_base || hold_point) && !own_wall &&
                sim.prototype_capacity(player) >= 2 && has_tactics;
            const bool plan_frost = near_squad && sim.prototype_capacity(player) >= 2 &&
                sim.enemy_units_within(player, enemy.x, enemy.y, 180) >= 2;
            if ((plan_wall || plan_frost) && sim.prototype_resource(player) < 2) return;
            if (plan_wall) {
                const Point anchor = near_base ? base : kCenter;
                const int toward_x = anchor.x - enemy.x;
                const int toward_y = anchor.y - enemy.y;
                const int distance = isqrt(toward_x * toward_x + toward_y * toward_y);
                if (distance >= 120) {
                    const int ahead = std::min(155, distance / 2);
                    const Point wall{enemy.x + toward_x * ahead / distance, enemy.y + toward_y * ahead / distance};
                    if (sim.play_card(player, kPrototypeWallSlot, wall.x, wall.y) == PlayResult::Ok) return;
                }
            }
            if (plan_frost &&
                sim.play_card(player, 3, enemy.x, enemy.y) == PlayResult::Ok) return;
            if (sim.play_card(player, 2, enemy.x, enemy.y) == PlayResult::Ok) return;
        }
    }
}

// ---- 地区争夺 AI ----------------------------------------------------------
void issue_order(Sim& sim, int player, int handle, SquadOrder order, const Point& target) {
    const Unit* squad = sim.prototype_squad(player, handle);
    if (squad == nullptr) return;
    if (squad->squad_order == order && squad->order_x == target.x &&
        squad->order_y == target.y) {
        return;
    }
    sim.order_prototype_squad(player, handle, order, target.x, target.y);
}

[[nodiscard]] int nearest_enemy_base(const Sim& sim, int player) {
    const Point base = sim.base_position(player);
    int victim = -1;
    int best = 0x7FFFFFFF;
    for (int opponent = 0; opponent < kPlayers; ++opponent) {
        if (!sim.hostile(player, opponent) || sim.eliminated(opponent)) continue;
        const Point enemy_base = sim.base_position(opponent);
        const int distance = dist2(base.x, base.y, enemy_base.x, enemy_base.y);
        if (distance < best) {
            best = distance;
            victim = opponent;
        }
    }
    return victim;
}

void play_region_turn(Sim& sim, int player, AiLevel level) {
    const auto& self = sim.player(player);
    const Point base = sim.base_position(player);
    const RegionState& region = sim.region_state(player);

    // 1) 进化：解锁后按同一套 7 资源/物种规则选分支。偶数位走守卫/长射，奇数位走突击/速射。
    if (region.evolution_unlocked) {
        const int spear_branch = (player % 2 == 0) ? 0 : 1;
        const int archer_branch = (player % 2 == 0) ? 2 : 3;
        if (region.spear_form == 0 && region.evolution >= kRegionEvolutionCost) {
            sim.upgrade(player, spear_branch);
        }
        if (region.archer_form == 0 && region.evolution >= kRegionEvolutionCost) {
            sim.upgrade(player, archer_branch);
        }
    }

    std::vector<int> squads = sim.prototype_squad_slots(player);
    const int desired_squads =
        level == AiLevel::Easy ? 2 : (level == AiLevel::Hard ? 5 : 4);

    // 2) 防守：基地附近有敌人时，只把离基地最近的一支兵团叫回来。
    int defender = -1;
    if (sim.enemy_units_within(player, base.x, base.y, 460) > 0) {
        int closest = 0x7FFFFFFF;
        for (const int handle : squads) {
            const Unit* squad = sim.prototype_squad(player, handle);
            if (squad == nullptr) continue;
            const int distance = dist2(squad->x, squad->y, base.x, base.y);
            if (distance < closest) {
                closest = distance;
                defender = handle;
            }
        }
        if (defender >= 0) {
            issue_order(sim, player, defender, SquadOrder::Attack, base);
        }
    }

    // 3) 占领：把附近没有我方兵团的资源点分配给空闲兵团（一支一个点）。
    std::vector<const ResourceNode*> targets;
    for (const ResourceNode& node : sim.nodes()) {
        if (!is_region_point(node)) continue;
        if (node.owner == player) continue;
        targets.push_back(&node);
    }
    std::sort(targets.begin(), targets.end(), [&](const ResourceNode* a, const ResourceNode* b) {
        return dist2(base.x, base.y, a->x, a->y) < dist2(base.x, base.y, b->x, b->y);
    });

    std::vector<bool> target_used(targets.size(), false);
    for (std::size_t handle_index = 0; handle_index < squads.size(); ++handle_index) {
        const int handle = squads[handle_index];
        const bool is_defender = handle == defender;
        const Unit* squad = sim.prototype_squad(player, handle);
        if (squad == nullptr) continue;

        // 已经站在某个未占领点圈内：让它继续站住（tick_units 的 Attack 到达后会停）。
        bool already_holding = false;
        for (std::size_t i = 0; i < targets.size(); ++i) {
            const ResourceNode& node = *targets[i];
            if (dist2(squad->x, squad->y, node.x, node.y) <= node.radius * node.radius) {
                target_used[i] = true;
                already_holding = true;
                break;
            }
        }
        if (is_defender || already_holding) continue;

        int chosen = -1;
        int best = 0x7FFFFFFF;
        for (std::size_t i = 0; i < targets.size(); ++i) {
            if (target_used[i]) continue;
            const int distance = dist2(squad->x, squad->y, targets[i]->x, targets[i]->y);
            if (distance < best) {
                best = distance;
                chosen = static_cast<int>(i);
            }
        }
        if (chosen >= 0) {
            const ResourceNode& node = *targets[static_cast<std::size_t>(chosen)];
            issue_order(sim, player, handle, SquadOrder::Attack, Point{node.x, node.y});
            target_used[static_cast<std::size_t>(chosen)] = true;
        }
    }

    // 4) 施压：加时、领地足够大或所有点都拿下后，把非防守兵力推向最近敌方核心。
    const bool all_held = targets.empty();
    const bool pressure = sim.in_overtime() || region.territory >= 4 || all_held;
    if (pressure) {
        const int victim = nearest_enemy_base(sim, player);
        if (victim >= 0) {
            const Point enemy_base = sim.base_position(victim);
            for (const int handle : squads) {
                if (handle == defender) continue;
                const Unit* squad = sim.prototype_squad(player, handle);
                if (squad == nullptr) continue;
                // 正在圈内争夺的我方点优先守住，不抽走。
                bool guarding = false;
                for (const ResourceNode& node : sim.nodes()) {
                    if (node.owner != player || !is_region_point(node)) continue;
                    if (!node.contested) continue;
                    if (dist2(squad->x, squad->y, node.x, node.y) <= node.radius * node.radius) {
                        guarding = true;
                        break;
                    }
                }
                if (guarding) continue;
                issue_order(sim, player, handle, SquadOrder::Attack, enemy_base);
            }
        }
    }

    // 5) 建箭塔：只在有领地、AP 够 2、且该区域还没有塔时建一座；每区域最多一座。
    if (sim.region_ap(player) >= kRegionArrowCost && region.territory >= 2) {
        for (const ResourceNode& node : sim.nodes()) {
            if (node.owner != player) continue;
            if (node.kind != NodeKind::HomeOutpost && !is_region_point(node)) continue;
            if (sim.region().towers_in_region(sim, player, node) > 0) continue;
            const int radius = node.kind == NodeKind::HomeOutpost ? kRegionHomeRadius : node.radius;
            int placed = -1;
            for (const Point dir : kRingDirs) {
                for (const int distance : {radius / 2, radius * 3 / 4}) {
                    const int x = node.x + dir.x * distance / 1000;
                    const int y = node.y + dir.y * distance / 1000;
                    if (sim.build_prototype_support(player, PrototypeBuild::Arrow, x, y) ==
                        PlayResult::Ok) {
                        placed = 1;
                        break;
                    }
                }
                if (placed > 0) break;
            }
            if (placed > 0) break;
        }
    }

    // 6) 部署：手牌槽是固定的，补牌由服务端；AI 只看当前三张。
    if (static_cast<int>(squads.size()) < desired_squads) {
        int slot = -1;
        bool archer = false;
        for (int i = 0; i < kRegionHandSize; ++i) {
            const int card = sim.region_state(player).hand[static_cast<std::size_t>(i)];
            if (!region_is_region_card(card)) continue;
            const int cost = region_ap_cost(card);
            if (sim.region_ap(player) < cost) continue;
            // 2 AP 以上时优先弓手（射程能在点圈外输出），否则长矛更便宜。
            const bool is_archer = card == kPrototypeArcherCard;
            if (slot < 0 || (is_archer && !archer) ||
                (is_archer == archer && sim.region_ap(player) >= 2 && is_archer)) {
                slot = i;
                archer = is_archer;
            }
            if (is_archer && sim.region_ap(player) >= 2) break;
        }
        if (slot >= 0) {
            for (const Point dir : kRingDirs) {
                for (const int distance : {130, 190, 250, 310}) {
                    const int x = base.x + dir.x * distance / 1000;
                    const int y = base.y + dir.y * distance / 1000;
                    if (sim.play_card(player, slot, x, y) != PlayResult::Ok) continue;
                    // 新兵团立刻接到最近的目标（抢占点或压核心）。
                    const auto slots_now = sim.prototype_squad_slots(player);
                    int new_handle = -1;
                    for (const int handle : slots_now) {
                        bool known = false;
                        for (const int old_handle : squads) {
                            if (old_handle == handle) known = true;
                        }
                        if (!known) new_handle = handle;
                    }
                    if (new_handle >= 0) {
                        Point target = base;
                        if (!targets.empty()) {
                            const ResourceNode& node = *targets.front();
                            target = Point{node.x, node.y};
                        } else {
                            const int victim = nearest_enemy_base(sim, player);
                            if (victim >= 0) target = sim.base_position(victim);
                        }
                        issue_order(sim, player, new_handle, SquadOrder::Attack, target);
                    }
                    return;
                }
            }
        }
    }
    (void)self;
}

}  // namespace

void AiBrain::reset(int player, std::uint32_t seed) {
    player_ = player;
    rng_ = seed == 0 ? 0x9E3779B9u : seed;
    next_think_tick_ = 0;
}

std::uint32_t AiBrain::next_random() {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return rng_;
}

void AiBrain::update(Sim& sim) {
    if (sim.phase() != MatchPhase::Playing) return;
    if (player_ < 0 || player_ >= kPlayers) return;
    if (sim.eliminated(player_)) return;
    if (sim.tick() < next_think_tick_) return;
    // 难度只改"决策频率"和"激进度"，不改规则（AI 不作弊）
    int think = kThinkIntervalNormal;
    switch (level_) {
        case AiLevel::Easy:   think = 32; break;   // 1.6 秒
        case AiLevel::Normal: think = 20; break;   // 1.0 秒
        case AiLevel::Hard:   think = 11; break;   // 0.55 秒
    }
    next_think_tick_ = sim.tick() + think;

    if (sim.config().region_battle) {
        play_region_turn(sim, player_, level_);
        return;
    }
    if (sim.config().prototype) {
        play_prototype_turn(sim, player_);
        return;
    }
    const int me = player_;
    const Point base = sim.base_position(me);
    const PlayerState& self = sim.player(me);

    // 附近有城镇据点要打时，兵营改出攻城兵：
    // 普通兵对核心只有 35% 伤害，光靠步兵几乎拆不掉 2400 血的据点。
    if (self.preferred_unit < 0) {
        bool town_near = false;
        for (const auto& node : sim.nodes()) {
            if (node.kind != NodeKind::Town || node.core_hp <= 0) continue;
            for (const auto& unit : self.units) {
                if (dist2(unit.x, unit.y, node.x, node.y) < 2200 * 2200) {
                    town_near = true;
                    break;
                }
            }
            if (town_near) break;
        }
        if (town_near) {
            UnitType siege = UnitType::Ram;
            switch (self.alliance) {
                case Alliance::Combine: siege = UnitType::Catapult; break;
                case Alliance::Order:   siege = UnitType::Ballista; break;
                case Alliance::Swarm:   siege = UnitType::Cannon; break;
                default: break;
            }
            sim.set_preferred_unit(me, static_cast<int>(siege));
        }
    }
    const auto try_play = [&](int slot, int x, int y) {
        return sim.play_card(me, slot, x, y) == PlayResult::Ok;
    };

    // 在手里找第一张满足条件的牌
    const auto find_card = [&](const std::function<bool(const CardDef&)>& want) {
        for (int slot = 0; slot < kHandSize; ++slot) {
            const int id = self.hand(slot);
            if (id < 0) continue;
            if (!sim.can_afford(me, id)) continue;
            if (want(card_def(id))) return slot;
        }
        return -1;
    };

    // ---- 1. 经济：按目标数量补齐建筑 -------------------------------------
    if (self.building_count() < kMaxBuildings) {
        for (const auto& want : kBuildOrder) {
            if (self.count_of(want.type) >= want.target_count) continue;
            const int slot = find_card([&](const CardDef& def) {
                return def.kind == CardKind::Building && def.building == want.type;
            });
            if (slot < 0) continue;
            bool placed = false;
            for (int attempt = 0; attempt < 6 && !placed; ++attempt) {
                const Point dir =
                    kRingDirs[static_cast<std::size_t>(next_random() % kRingDirs.size())];
                const int distance = 190 + static_cast<int>(next_random() % 240);
                placed = try_play(slot, base.x + dir.x * distance / 1000,
                                  base.y + dir.y * distance / 1000);
            }
            if (placed) return;
        }
    }

    // ---- 1.2 局内成长树：按固定偏好顺序，买得起且前置满足就点亮 ----
    {
        const int order[kTreeNodeCount] = {0, 4, 8, 1, 5, 9, 6, 10, 2, 3, 7, 11};
        for (int i = 0; i < kTreeNodeCount; ++i) {
            const int id = order[i];
            if (!sim.tree_available(me, id)) continue;
            if (self.res.tech < sim.upgrade_cost_for(me, id)) continue;
            if (sim.upgrade(me, id) == PlayResult::Ok) return;
        }
    }

    // ---- 1.5 防御塔：自家领地上补两座（塔只能盖在领地+空地上，服务器会校验）----
    if (level_ != AiLevel::Easy && static_cast<int>(self.towers.size()) <
        kTowersPerPlayer + (level_ == AiLevel::Hard ? 3 : 2)) {
        const int tower_slot = find_card([](const CardDef& def) {
            return def.kind == CardKind::Building && def.building == BuildingType::Tower;
        });
        if (tower_slot >= 0) {
            for (int attempt = 0; attempt < 10; ++attempt) {
                const Point dir =
                    kRingDirs[static_cast<std::size_t>(next_random() % kRingDirs.size())];
                const int distance = 100 + static_cast<int>(next_random() % 120);
                if (try_play(tower_slot, base.x + dir.x * distance / 1000,
                             base.y + dir.y * distance / 1000)) {
                    return;
                }
            }
        }
    }

    // ---- 2. 防守：敌人靠近就丢范围法术 -----------------------------------
    std::vector<std::array<int, 2>> threats;
    for (int e = 0; e < kPlayers; ++e) {
        if (e == me) continue;
        for (const auto& unit : sim.player(e).units) {
            if (unit.hp <= 0) continue;
            if (dist2(unit.x, unit.y, base.x, base.y) > kDefendRadius * kDefendRadius) continue;
            threats.push_back({unit.x, unit.y});
        }
    }

    if (threats.size() >= 2) {
        int sum_x = 0;
        int sum_y = 0;
        for (const auto& threat : threats) {
            sum_x += threat[0];
            sum_y += threat[1];
        }
        const int avg_x = sum_x / static_cast<int>(threats.size());
        const int avg_y = sum_y / static_cast<int>(threats.size());
        const int spell_slot = find_card([](const CardDef& def) {
            return def.kind == CardKind::Spell &&
                   (def.spell == SpellKind::Fire || def.spell == SpellKind::Frost);
        });
        if (spell_slot >= 0 && try_play(spell_slot, avg_x, avg_y)) return;
    }

    // ---- 3. 总部支援：解锁了就砸对面基地 ---------------------------------
    if (sim.hq_state(me) == 1) {
        int victim = -1;
        int best = 0x7FFFFFFF;
        for (int e = 0; e < kPlayers; ++e) {
            if (e == me || sim.eliminated(e)) continue;
            const Point enemy_base = sim.base_position(e);
            const int d = isqrt((enemy_base.x - base.x) * (enemy_base.x - base.x) +
                                (enemy_base.y - base.y) * (enemy_base.y - base.y));
            if (d < best) {
                best = d;
                victim = e;
            }
        }
        if (victim >= 0) {
            const Point enemy_base = sim.base_position(victim);
            if (sim.call_hq(me, enemy_base.x, enemy_base.y) == PlayResult::Ok) return;
        }
    }

    // ---- 4. 给自己的部队加个 buff ----------------------------------------
    const int buff_slot = find_card([](const CardDef& def) {
        return def.kind == CardKind::Spell && def.spell == SpellKind::Rally;
    });
    if (buff_slot >= 0 && !self.units.empty() && (next_random() % 100) < 35) {
        const Unit& unit = self.units[next_random() % self.units.size()];
        if (try_play(buff_slot, unit.x, unit.y)) return;
    }
}

}  // namespace kingdom_fight::rts
