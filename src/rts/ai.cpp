// 服务端内置 AI 对手。
//
// 单位已经不由卡牌召唤了：兵营自己按时间训练。所以 AI 只需要做三件事：
//   1. 把经济建筑补齐（物资站 / 能源站 / 兵营 / 研究所）
//   2. 有敌人靠近时丢范围法术
//   3. 总部支援解锁了就去砸对面基地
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

// 经济建筑的目标数量：2 物资站 + 1 能源站 + 2 兵营 + 1 研究所（≤ 6 座）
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

void play_prototype_turn(Sim& sim, int player) {
    const auto& self = sim.player(player);
    const Point base = sim.base_position(player);
    Point site = sim.prototype_tower_site(player);
    const bool region = sim.config().region_battle;
    if (region) site = {base.x + (site.x - base.x) * 3 / 5, base.y + (site.y - base.y) * 3 / 5};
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
    // 地区战目标分配：中央只留必要的争抢兵力，其余去推进敌方基地；
    // 守家也只回离基地最近的一支，避免"看到一支近家部队就把全军拉回"。
    // 非地区战保持原来的固定 2 支中推。
    Point squad_target = kCenter;
    if (region) {
        const auto squads = sim.prototype_squad_slots(player);
        const bool holds_center = sim.nodes().front().owner == player;
        const bool overtime = sim.in_overtime();

        // 开局就有大联盟占着中央时，其余三家先集火中央持有者（它多 1 点行动点上限）；
        // 中央本来是中立守军（--region-owner minor）时保持原来的"打最近基地"，避免三家挤同一条路。
        Point push_target = kCenter;
        bool has_push = false;
        int victim = -1;
        const int center_owner = sim.nodes().front().owner;
        const bool focus_center_holder = sim.config().region_owner >= 0;
        if (focus_center_holder && center_owner >= 0 && center_owner != player &&
            !sim.eliminated(center_owner) && sim.hostile(player, center_owner)) {
            victim = center_owner;
        } else {
            int best = 0x7FFFFFFF;
            for (int opponent = 0; opponent < kPlayers; ++opponent) {
                if (!sim.hostile(player, opponent) || sim.eliminated(opponent)) continue;
                const Point enemy_base = sim.base_position(opponent);
                const int dx = enemy_base.x - base.x;
                const int dy = enemy_base.y - base.y;
                const int distance = dx * dx + dy * dy;
                if (distance < best) {
                    best = distance;
                    victim = opponent;
                }
            }
        }
        if (victim >= 0) {
            push_target = sim.base_position(victim);
            has_push = true;
        }

        // 只把离基地最近的一支兵团叫回家；单独一支绕后单位不触发全军回防。
        int defender = -1;
        if (!squads.empty() && sim.enemy_units_within(player, base.x, base.y, 350) > 0) {
            int closest = 0x7FFFFFFF;
            for (const int handle : squads) {
                const Unit* squad = sim.prototype_squad(player, handle);
                if (!squad) continue;
                const int dx = squad->x - base.x;
                const int dy = squad->y - base.y;
                const int distance = dx * dx + dy * dy;
                if (distance < closest) {
                    closest = distance;
                    defender = handle;
                }
            }
        }

        // 正常阶段先把兵力攥成拳头抢中央；拿到中央（或进入加时）后整队压最近的敌方基地。
        // 开局就由大联盟占着中央时，其余三家直接集火它，别让中央持有者白拿经济优势。
        // 只有一支最近兵团被叫回家防守，其余不因单个绕后单位全体回撤。
        const bool push_now = overtime || holds_center || focus_center_holder;
        const Point group_target =
            push_now ? (has_push ? push_target : kCenter) : kCenter;
        for (const int handle : squads) {
            const Unit* squad = sim.prototype_squad(player, handle);
            if (!squad) continue;
            const Point target = handle == defender ? base : group_target;
            if (squad->order_x != target.x || squad->order_y != target.y) {
                sim.order_prototype_squad(player, handle, SquadOrder::Attack, target.x, target.y);
            }
        }
        // 地区战兵团便宜、中央/前线塔会抬行动点上限：允许同时维持 3 支，
        // 比只留 2 支更容易在加时里持续拆核心。
        if (squads.size() < 3) {
            bool played = false;
            for (int pass = 0; pass < 2 && !played; ++pass) {
                for (int slot = 0; slot < static_cast<int>(self.region_hand.size()) && !played; ++slot) {
                    const int card_id = self.region_hand[static_cast<std::size_t>(slot)];
                    if (card_id < 0) continue;
                    const bool unit = prototype_card_def(card_id).kind == CardKind::Unit;
                    if ((pass == 0) != unit) continue;
                    played = sim.play_card(player, slot, base.x, base.y) == PlayResult::Ok;
                }
            }
        }
    } else {
        for (int slot = 0; slot < 2; ++slot) {
            const Unit* squad = sim.prototype_squad(player, slot);
            if (squad) {
                continue;
            } else if (sim.play_card(player, slot, base.x, base.y) == PlayResult::Ok) {
                sim.order_prototype_squad(player, slot, SquadOrder::Attack, squad_target.x, squad_target.y);
            }
        }
    }
    if (sim.tick() < sim.opening_ticks()) return;

    const Unit* front = sim.prototype_squad(player, 0);
    if (!region && front && !sim.prototype_squad(player, kPrototypeHeroSlot)) {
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
    if (!region && front && has_tactics && sim.prototype_capacity(player) >= 2) {
        for (const auto& wall : sim.prototype_walls()) {
            const int dx = wall.center.x - front->x;
            const int dy = wall.center.y - front->y;
            if (!sim.hostile(player, wall.owner) || dx * dx + dy * dy > 340 * 340) continue;
            if (sim.prototype_resource(player) < 2 ||
                sim.play_card(player, kPrototypeStormSlot, wall.center.x, wall.center.y) == PlayResult::Ok) return;
        }
    }

    if (!region && sim.nodes().front().owner == player && !sim.nodes().front().contested &&
        sim.prototype_squad(player, 1)) {
        const Unit* spear = sim.prototype_squad(player, 0);
        if (spear) {
            int target_player = -1;
            int nearest = kFieldW * kFieldW + kFieldH * kFieldH;
            for (int opponent = 0; opponent < kPlayers; ++opponent) {
                if (!sim.hostile(player, opponent) || sim.eliminated(opponent)) continue;
                const Point target = sim.base_position(opponent);
                const int dx = target.x - spear->x;
                const int dy = target.y - spear->y;
                const int distance = dx * dx + dy * dy;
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
    // 地区战的墙只做家门口的防守工事；不要把墙修在"中央→敌方基地"的推进线上，
    // 那会先把自己的攻城部队挡在墙后。原型模式的封路逻辑保持原样。
    if (!region && hold_point && has_tactics && !own_wall && sim.prototype_capacity(player) >= 2) {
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
            const int dx = enemy.x - base.x;
            const int dy = enemy.y - base.y;
            const bool near_base = dx * dx + dy * dy <= kDefendRadius * kDefendRadius;
            const bool near_squad = std::any_of(self.units.begin(), self.units.end(), [&](const Unit& unit) {
                const int sx = enemy.x - unit.x;
                const int sy = enemy.y - unit.y;
                return sx * sx + sy * sy <= 420 * 420;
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
                const int dx = unit.x - node.x;
                const int dy = unit.y - node.y;
                if (dx * dx + dy * dy < 2200 * 2200) {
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
            const int dx = unit.x - base.x;
            const int dy = unit.y - base.y;
            if (dx * dx + dy * dy > kDefendRadius * kDefendRadius) continue;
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
