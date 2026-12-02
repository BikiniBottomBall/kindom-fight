#include "rts/wire.h"

#include <algorithm>
#include <cstddef>

namespace kingdom_fight::rts::wire {
namespace {

[[nodiscard]] std::uint16_t clamp_u16(int value) {
    if (value <= 0) return 0;
    if (value >= 0xFFFF) return 0xFFFF;
    return static_cast<std::uint16_t>(value);
}

}  // namespace

// ---- Writer --------------------------------------------------------------

void Writer::u16(std::uint16_t value) {
    out_.push_back(static_cast<char>((value >> 8) & 0xFF));
    out_.push_back(static_cast<char>(value & 0xFF));
}

void Writer::u32(std::uint32_t value) {
    out_.push_back(static_cast<char>((value >> 24) & 0xFF));
    out_.push_back(static_cast<char>((value >> 16) & 0xFF));
    out_.push_back(static_cast<char>((value >> 8) & 0xFF));
    out_.push_back(static_cast<char>(value & 0xFF));
}

void Writer::text(const std::string& value) {
    const auto length = static_cast<std::uint16_t>(std::min<std::size_t>(value.size(), 0xFFFF));
    u16(length);
    out_.append(value.data(), length);
}

void Writer::raw(const std::uint8_t* data, std::size_t length) {
    out_.append(reinterpret_cast<const char*>(data), length);
}

// ---- Reader --------------------------------------------------------------

bool Reader::need(std::size_t count) {
    if (!ok_) return false;
    if (pos_ + count > data_.size()) {
        ok_ = false;
        return false;
    }
    return true;
}

std::uint8_t Reader::u8() {
    if (!need(1)) return 0;
    return static_cast<std::uint8_t>(data_[pos_++]);
}

std::uint16_t Reader::u16() {
    if (!need(2)) return 0;
    const auto hi = static_cast<std::uint16_t>(static_cast<unsigned char>(data_[pos_]));
    const auto lo = static_cast<std::uint16_t>(static_cast<unsigned char>(data_[pos_ + 1]));
    pos_ += 2;
    return static_cast<std::uint16_t>((hi << 8) | lo);
}

std::uint32_t Reader::u32() {
    if (!need(4)) return 0;
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
        value = (value << 8) |
                static_cast<std::uint32_t>(static_cast<unsigned char>(data_[pos_ + i]));
    }
    pos_ += 4;
    return value;
}

std::string Reader::text() {
    const std::uint16_t length = u16();
    if (!need(length)) return {};
    std::string value = data_.substr(pos_, length);
    pos_ += length;
    return value;
}

std::vector<std::uint8_t> Reader::raw(std::size_t length) {
    if (!need(length)) return {};
    std::vector<std::uint8_t> out(length);
    for (std::size_t i = 0; i < length; ++i) {
        out[i] = static_cast<std::uint8_t>(data_[pos_ + i]);
    }
    pos_ += length;
    return out;
}

// ---- 下行 ----------------------------------------------------------------

std::string encode_welcome(int player, int ai_players, int human_players,
                           const std::string& build_stamp, bool prototype, bool region_battle) {
    Writer writer;
    writer.u8(static_cast<std::uint8_t>(player));
    writer.u8(static_cast<std::uint8_t>(ai_players));
    writer.u8(static_cast<std::uint8_t>(human_players));
    writer.u8(static_cast<std::uint8_t>(kPlayers));
    // 地区战是 12 张牌库 / 5 张起手；主线和旧原型保持原来的 8 / 4。
    writer.u8(static_cast<std::uint8_t>(region_battle ? kRegionDeckSize : kDeckSize));
    writer.u8(static_cast<std::uint8_t>(region_battle ? kRegionHandSize : kHandSize));
    writer.u8(static_cast<std::uint8_t>(region_battle ? 2 : kCardCount));
    writer.text(build_stamp);  // 编译时间戳：一眼看出跑的是不是最新构建
    if (prototype) writer.u8(region_battle ? 2 : 1);
    return writer.take();
}

std::string encode_card_pool(bool prototype, bool region) {
    Writer writer;
    if (region) {
        // 地区争夺只有两种兵团牌：长矛（1 AP）与弓手（2 AP）。
        // 牌库固定 3+3；客户端只展示这两张，不再发旧的 12 张构筑池。
        writer.u16(2);
        for (const int id : {kPrototypeSpearCard, kPrototypeArcherCard}) {
            const CardDef& def = prototype_card_def(id);
            writer.u16(static_cast<std::uint16_t>(def.id));
            writer.u8(static_cast<std::uint8_t>(def.alliance));
            writer.u8(static_cast<std::uint8_t>(def.kind));
            writer.u16(0);
            writer.u16(0);
            writer.u16(static_cast<std::uint16_t>(region_ap_cost(id)));
            writer.u16(0);
            writer.u16(static_cast<std::uint16_t>(def.radius));
            writer.u8(255);
            writer.u8(static_cast<std::uint8_t>(def.spell));
            writer.text(def.name);
        }
        return writer.take();
    }
    const int count = prototype ? kPrototypeCardCount : kCardCount;
    writer.u16(static_cast<std::uint16_t>(count));
    for (int id = 0; id < count; ++id) {
        const CardDef& def = prototype ? prototype_card_def(id) : card_def(id);
        writer.u16(static_cast<std::uint16_t>(def.id));
        writer.u8(static_cast<std::uint8_t>(def.alliance));  // 这张卡属于哪个阵营的池子
        writer.u8(static_cast<std::uint8_t>(def.kind));
        // 四项资源价格：人力 / 物资 / 能源 / 科技
        writer.u16(static_cast<std::uint16_t>(def.cost_manpower));
        writer.u16(static_cast<std::uint16_t>(def.cost_materiel));
        writer.u16(static_cast<std::uint16_t>(prototype ? prototype_card_cost(id) : def.cost_energy));
        writer.u16(static_cast<std::uint16_t>(def.cost_tech));
        // 范围技能的作用半径（0 = 不是范围技能）：客户端画格子预览要用
        writer.u16(static_cast<std::uint16_t>(def.radius));
        // 建筑类型（255 = 不是建筑）和法术类型（0 = 不是法术）：客户端画占地/范围
        writer.u8(def.kind == CardKind::Building ? static_cast<std::uint8_t>(def.building) : 255);
        writer.u8(static_cast<std::uint8_t>(def.spell));
        writer.text(def.name);
    }
    return writer.take();
}

std::string encode_map(const Sim& sim) {
    Writer writer;
    writer.u16(static_cast<std::uint16_t>(kCols));
    writer.u16(static_cast<std::uint16_t>(kRows));
    writer.u16(static_cast<std::uint16_t>(kTileSize));
    // 每家的基地满血（地区战四家完全一致；旧模式先锋 +30%）
    for (int p = 0; p < kPlayers; ++p) {
        writer.u16(clamp_u16(sim.config().region_battle
                                 ? kBaseHp
                                 : (sim.player(p).alliance == Alliance::Vanguard
                                        ? kBaseHp * kVanguardHpPercent / 100
                                        : kBaseHp)));
    }
    for (int p = 0; p < kPlayers; ++p) {
        const Point base = sim.base_position(p);
        writer.i16(static_cast<std::int16_t>(base.x));
        writer.i16(static_cast<std::int16_t>(base.y));
    }
    for (int p = 0; p < kPlayers; ++p) {
        writer.u8(static_cast<std::uint8_t>(sim.player(p).alliance));
    }
    const auto& tiles = sim.terrain().raw();
    writer.raw(tiles.data(), tiles.size());
    return writer.take();
}

std::string encode_match_start(const Sim& sim, int player) {
    Writer writer;
    writer.u8(static_cast<std::uint8_t>(player));
    writer.u16(static_cast<std::uint16_t>(sim.match_ticks() / kTickHz));
    writer.u16(static_cast<std::uint16_t>(sim.hq_unlock_tick() / kTickHz));
    return writer.take();
}

std::string encode_snapshot(const Sim& sim, int viewer) {
    const PlayerState& me = sim.player(viewer);

    Writer writer;
    writer.u32(static_cast<std::uint32_t>(sim.tick()));

    // 四资源 + 人力上限（客户端画资源条用）
    const Resources& mine = me.res;
    writer.u16(clamp_u16(mine.manpower));
    writer.u16(clamp_u16(me.manpower_cap()));
    writer.u16(clamp_u16(mine.materiel));
    writer.u16(clamp_u16(mine.energy));
    writer.u16(clamp_u16(mine.tech));
    writer.u16(clamp_u16(mine.territory));

    const bool region = sim.config().region_battle;
    const int hand_size = region ? kRegionHandSize
        : (sim.config().prototype ? static_cast<int>(kPrototypeCards.size()) : kHandSize);
    writer.u8(static_cast<std::uint8_t>(hand_size));
    for (int slot = 0; slot < hand_size; ++slot) {
        int id = 0;
        if (region) {
            id = sim.region_state(viewer).hand[static_cast<std::size_t>(slot)];
        } else {
            id = sim.config().prototype ? sim.prototype_card_id(viewer, slot) : me.hand(slot);
        }
        // 地区战牌堆抽空时手牌槽可以是空的：用 0xFFFF 表示空槽。
        writer.u16(id < 0 ? static_cast<std::uint16_t>(0xFFFF) : static_cast<std::uint16_t>(id));
    }

    for (int p = 0; p < kPlayers; ++p) {
        writer.u16(clamp_u16(sim.base_hp(p)));
    }

    const auto seen = [&](int owner, int x, int y) {
        return owner == viewer || sim.prototype_visible(viewer, x, y);
    };
    const auto object_seen = [&](const auto& object) { return seen(object.owner, object.x, object.y); };
    int tower_total = 0;
    for (int p = 0; p < kPlayers; ++p) {
        const auto& towers = sim.player(p).towers;
        tower_total += static_cast<int>(std::count_if(towers.begin(), towers.end(), object_seen));
    }
    writer.u8(static_cast<std::uint8_t>(std::min(tower_total, 255)));
    for (int p = 0; p < kPlayers; ++p) {
        for (const Tower& tower : sim.player(p).towers) {
            if (!object_seen(tower)) continue;
            writer.u8(static_cast<std::uint8_t>(p));
            writer.u16(static_cast<std::uint16_t>(std::clamp(tower.id, 0, 65535)));
            writer.u8(static_cast<std::uint8_t>(tower.complete() ? 100
                : std::clamp(tower.build_total > 0 ? tower.build_ticks * 100 / tower.build_total : 100, 0, 100)));
            writer.i16(static_cast<std::int16_t>(tower.x));
            writer.i16(static_cast<std::int16_t>(tower.y));
            writer.u16(clamp_u16(tower.hp));
            writer.u16(clamp_u16(tower.max_hp));
        }
    }

    std::size_t unit_count = 0;
    for (int p = 0; p < kPlayers; ++p) {
        const auto& units = sim.player(p).units;
        unit_count += static_cast<std::size_t>(std::count_if(units.begin(), units.end(), object_seen));
    }
    writer.u16(static_cast<std::uint16_t>(std::min<std::size_t>(unit_count, 0xFFFF)));
    for (int p = 0; p < kPlayers; ++p) {
        for (const Unit& unit : sim.player(p).units) {
            if (!object_seen(unit)) continue;
            writer.u16(static_cast<std::uint16_t>(unit.id & 0xFFFF));
            writer.u8(static_cast<std::uint8_t>(unit.owner));
            writer.u8(static_cast<std::uint8_t>(unit.type));
            writer.i16(static_cast<std::int16_t>(unit.x));
            writer.i16(static_cast<std::int16_t>(unit.y));
            writer.u16(clamp_u16(unit.hp));
            writer.u16(clamp_u16(unit.max_hp));
            std::uint8_t flags = 0;
            if (unit.slow_ticks > 0) flags |= 1u;
            if (unit.buff_ticks > 0) flags |= 2u;
            if (unit.rooted_ticks > 0) flags |= 4u;
            writer.u8(flags);
        }
    }

    std::size_t building_total = 0;
    for (int p = 0; p < kPlayers; ++p) {
        const auto& buildings = sim.player(p).buildings;
        building_total += static_cast<std::size_t>(std::count_if(buildings.begin(), buildings.end(), object_seen));
    }
    writer.u8(static_cast<std::uint8_t>(std::min<std::size_t>(building_total, 255)));
    for (int p = 0; p < kPlayers; ++p) {
        const PlayerState& player = sim.player(p);
        for (const Building& building : player.buildings) {
            if (!object_seen(building)) continue;
            writer.u8(static_cast<std::uint8_t>(p));
            writer.u8(static_cast<std::uint8_t>(building.type));
            writer.i16(static_cast<std::int16_t>(building.x));
            writer.i16(static_cast<std::int16_t>(building.y));
            writer.u16(clamp_u16(building.hp));
            writer.u16(clamp_u16(building.max_hp));
            // 建造进度 0~100（100 = 完工），客户端据此画工地进度条
            const int progress = building.ready || building.build_total <= 0
                                     ? 100
                                     : std::clamp(building.build_ticks * 100 / building.build_total, 0, 100);
            writer.u8(static_cast<std::uint8_t>(progress));
            // 兵营实际训练的兵种（255 = 非兵营）+ 指定攻击区域
            writer.u8(building.type == BuildingType::Barracks
                          ? static_cast<std::uint8_t>(player.barracks_unit(building))
                          : 255);
            writer.i16(static_cast<std::int16_t>(std::clamp(building.rally_x, -1, 65535)));
            writer.i16(static_cast<std::int16_t>(std::clamp(building.rally_y, -1, 65535)));
        }
    }

    const auto effect_count = std::count_if(sim.effects().begin(), sim.effects().end(), object_seen);
    writer.u8(static_cast<std::uint8_t>(std::min<decltype(effect_count)>(effect_count, 255)));
    for (const Effect& effect : sim.effects()) {
        if (!object_seen(effect)) continue;
        writer.u8(effect.kind);
        writer.u8(effect.owner);
        writer.i16(static_cast<std::int16_t>(effect.x));
        writer.i16(static_cast<std::int16_t>(effect.y));
        writer.u16(static_cast<std::uint16_t>(effect.radius));
        writer.u8(static_cast<std::uint8_t>(std::clamp(effect.ttl, 0, 255)));
    }

    writer.u8(static_cast<std::uint8_t>(sim.phase()));
    writer.u16(static_cast<std::uint16_t>(sim.remaining_ticks() / kTickHz));
    writer.u8(static_cast<std::uint8_t>(sim.alive_count()));

    // 昼夜 / 天气 / 总部支援状态
    writer.u8(static_cast<std::uint8_t>(sim.weather()));
    writer.u8(static_cast<std::uint8_t>(sim.day_phase_percent()));
    writer.u8(static_cast<std::uint8_t>(sim.hq_state(viewer)));
    // 随机事件：0 = 无；1 = 补给空投；2 = 矿脉爆发
    writer.u8(static_cast<std::uint8_t>(sim.current_event()));
    writer.u16(static_cast<std::uint16_t>(std::min(sim.event_ticks_left() / kTickHz, 65535)));

    // 地图资源点：位置不变，但归属/进度每帧都可能变，所以放在快照里一起发
    const auto& nodes = sim.nodes();
    writer.u8(static_cast<std::uint8_t>(std::min<std::size_t>(nodes.size(), 255)));
    for (const ResourceNode& node : nodes) {
        writer.u8(static_cast<std::uint8_t>(node.kind));
        writer.i16(static_cast<std::int16_t>(node.x));
        writer.i16(static_cast<std::int16_t>(node.y));
        writer.u8(static_cast<std::uint8_t>(node.owner + 1));  // 0 = 中立
        writer.u8(static_cast<std::uint8_t>(std::clamp(node.progress, 0, 100)));
        writer.u8(static_cast<std::uint8_t>(node.capturer + 1));
        // bit0 = 已激活，bit1 = 矿脉爆发中，bit2 = 中立据点争夺中
        const std::uint8_t flags = static_cast<std::uint8_t>((node.active ? 1 : 0) |
                                                             (node.surge_ticks > 0 ? 2 : 0) |
                                                             (node.contested ? 4 : 0));
        writer.u8(flags);
        // 片区半径 + 城镇核心血量（客户端画范围圈和守军血条）
        writer.u16(static_cast<std::uint16_t>(node.radius));
        writer.u16(static_cast<std::uint16_t>(std::clamp(node.core_hp, 0, 65535)));
        writer.u16(static_cast<std::uint16_t>(std::clamp(node.core_max, 0, 65535)));
    }

    // 局内成长树：只发"看的人自己"的三棵树节点状态（12 个）
    // 每个节点：u8 是否已点亮 + u16 价格
    writer.u8(static_cast<std::uint8_t>(kTreeNodeCount));
    for (int i = 0; i < kTreeNodeCount; ++i) {
        writer.u8(sim.tree_taken(viewer, i) ? 1 : 0);
        writer.u16(static_cast<std::uint16_t>(std::min(sim.upgrade_cost_for(viewer, i), 65535)));
    }
    // 建筑上限（工具栏要显示"建筑 3/6"）
    writer.u8(static_cast<std::uint8_t>(std::clamp(sim.building_cap(viewer), 0, 255)));
    // 塔的数量上限（工具栏/提示要用）
    writer.u8(static_cast<std::uint8_t>(std::clamp(sim.tower_cap(viewer), 0, 255)));
    if (sim.config().prototype) {
        const Point site = sim.prototype_tower_site(viewer);
        const auto seconds_until = [&](int target_tick) {
            return static_cast<std::uint8_t>(
                (std::max(0, target_tick - sim.tick()) + kTickHz - 1) / kTickHz);
        };
        writer.i16(static_cast<std::int16_t>(site.x));
        writer.i16(static_cast<std::int16_t>(site.y));
        writer.u8(static_cast<std::uint8_t>(sim.prototype_capacity(viewer)));
        writer.u8(static_cast<std::uint8_t>(me.prototype_talent));
        writer.u8(seconds_until(sim.opening_ticks()));
        writer.u8(seconds_until(me.build_ready_tick));
        writer.u8(static_cast<std::uint8_t>(sim.prototype_resource(viewer)));
        std::vector<const Unit*> squads;
        if (sim.config().region_battle) {
            // 地区战：兵团句柄和手牌槽位解耦，所有在场的兵团都要发。
            for (int p = 0; p < kPlayers; ++p) {
                for (const Unit& unit : sim.player(p).units) {
                    if (unit.hp > 0 && unit.squad_slot >= 0 && object_seen(unit)) squads.push_back(&unit);
                }
            }
        } else {
            for (int p = 0; p < kPlayers; ++p) {
                for (int slot : {0, 1, kPrototypeHeroSlot}) {
                    const Unit* squad = sim.prototype_squad(p, slot);
                    if (squad && object_seen(*squad)) squads.push_back(squad);
                }
            }
        }
        writer.u8(static_cast<std::uint8_t>(std::min<std::size_t>(squads.size(), 255)));
        for (std::size_t i = 0; i < squads.size(); ++i) {
            const Unit& squad = *squads[i];
            writer.u16(static_cast<std::uint16_t>(squad.id));
            writer.u8(static_cast<std::uint8_t>(squad.owner));
            writer.u8(static_cast<std::uint8_t>(squad.squad_slot));
            writer.u8(static_cast<std::uint8_t>(squad.squad_order));
            writer.u8(static_cast<std::uint8_t>(squad.squad_members));
            const bool friendly = !sim.hostile(viewer, squad.owner);
            writer.i16(static_cast<std::int16_t>(friendly ? squad.order_x : -1));
            writer.i16(static_cast<std::int16_t>(friendly ? squad.order_y : -1));
        }
        writer.u8(static_cast<std::uint8_t>(tower_total));
        for (int p = 0; p < kPlayers; ++p) {
            for (const Tower& tower : sim.player(p).towers) {
                if (!object_seen(tower)) continue;
                writer.u16(static_cast<std::uint16_t>(tower.id));
                writer.u8(static_cast<std::uint8_t>(tower.kind));
                writer.u8(seconds_until(tower.disabled_ticks + sim.tick()));
            }
        }
        const auto& walls = sim.prototype_walls();
        writer.u8(static_cast<std::uint8_t>(std::count_if(walls.begin(), walls.end(), [&](const Barricade& wall) {
            return seen(wall.owner, wall.center.x, wall.center.y);
        })));
        for (const Barricade& wall : walls) {
            if (!seen(wall.owner, wall.center.x, wall.center.y)) continue;
            writer.i16(static_cast<std::int16_t>(wall.center.x));
            writer.i16(static_cast<std::int16_t>(wall.center.y));
            writer.u8(static_cast<std::uint8_t>(wall.owner));
            writer.u8(wall.vertical ? 1 : 0);
            writer.u8(seconds_until(wall.until));
        }
        writer.u8(seconds_until(sim.tick() + sim.prototype_weather_left()));
        writer.u8(static_cast<std::uint8_t>(sim.prototype_regen_ticks(viewer) / kTickHz));
        for (int p = 0; p < kPlayers; ++p) {
            writer.u8(static_cast<std::uint8_t>(sim.prototype_ally(p) + 1));
            writer.u8(seconds_until(sim.tick() + sim.prototype_truce_left(p)));
        }
        for (int y = kPrototypeVisionCell / 2; y < kFieldH; y += kPrototypeVisionCell) {
            for (int x = kPrototypeVisionCell / 2; x < kFieldW; x += kPrototypeVisionCell) {
                writer.u8(sim.prototype_visible(viewer, x, y) ? 1 : 0);
            }
        }
        // 地区战附加：牌堆剩余张数（客户端画「牌堆 N」）。放在最后，旧模式不读这段。
        if (sim.config().region_battle) {
            writer.u8(static_cast<std::uint8_t>(
                std::clamp(sim.region_deck_count(viewer), 0, 255)));
            // 地区战扩展块（版本 1，8 字节）：AP 仍走上面的 prototype.resource/capacity，
            // 这里只发领地、进化资源、粘性解锁与形态。两个 u16 沿用 Writer 的大端。
            const RegionState& region_state = sim.region_state(viewer);
            writer.u8(kRegionSnapshotVersion);
            writer.u8(static_cast<std::uint8_t>(
                std::clamp(region_state.territory, 0, 255)));
            writer.u16(static_cast<std::uint16_t>(
                std::clamp(region_state.evolution, 0, 0xFFFF)));
            writer.u16(static_cast<std::uint16_t>(
                std::clamp(region_state.earned, 0, 0xFFFF)));
            writer.u8(region_unlock_flags(region_state));
            writer.u8(region_forms_byte(region_state));
        }
    }
    return writer.take();
}

std::string encode_unit_table() {
    Writer writer;
    writer.u8(static_cast<std::uint8_t>(kUnitTypeCount));
    for (int i = 0; i < kUnitTypeCount; ++i) {
        const UnitStat& stat = unit_stat(static_cast<UnitType>(i));
        writer.u8(static_cast<std::uint8_t>(i));
        writer.u16(static_cast<std::uint16_t>(std::clamp(stat.train_ticks, 0, 65535)));
        writer.u16(static_cast<std::uint16_t>(std::clamp(stat.cost_manpower, 0, 65535)));
        writer.u16(static_cast<std::uint16_t>(std::clamp(stat.cost_materiel, 0, 65535)));
        writer.text(to_string(static_cast<UnitType>(i)));
    }
    return writer.take();
}

std::string encode_territory(const Sim& sim, int viewer) {
    Writer writer;
    // 60×40 的领地掩码：每格 1 = 自家领地（4×4 地板格一块）。
    // 单独一条消息发：快照只有 ~1KB，把 2.4KB 塞进去会把整包撑爆。
    const auto& mask = sim.territory_mask(viewer);
    writer.u16(static_cast<std::uint16_t>(mask.size()));
    for (const auto cell : mask) writer.u8(cell);
    return writer.take();
}

std::string encode_match_over(const Sim& sim) {
    Writer writer;
    const int winner = sim.winner();
    writer.u8(static_cast<std::uint8_t>(winner < 0 ? 255 : winner));
    writer.u8(static_cast<std::uint8_t>(sim.reason()));
    for (int p = 0; p < kPlayers; ++p) {
        writer.u16(clamp_u16(sim.base_hp(p)));
    }
    return writer.take();
}

std::string encode_play_ack(int slot, PlayResult result) {
    Writer writer;
    writer.u8(static_cast<std::uint8_t>(std::clamp(slot, 0, 255)));
    writer.u8(static_cast<std::uint8_t>(result));
    return writer.take();
}

std::string encode_upgrade_ack(int upgrade_id, int level, PlayResult result) {
    Writer writer;
    writer.u8(static_cast<std::uint8_t>(std::clamp(upgrade_id, 0, 255)));
    writer.u8(static_cast<std::uint8_t>(std::clamp(level, 0, 255)));
    writer.u8(static_cast<std::uint8_t>(result));
    return writer.take();
}

std::string encode_demolish_ack(int kind, int index, PlayResult result) {
    Writer writer;
    writer.u8(static_cast<std::uint8_t>(std::clamp(kind, 0, 255)));
    writer.u16(static_cast<std::uint16_t>(std::clamp(index, 0, 65535)));
    writer.u8(static_cast<std::uint8_t>(result));
    return writer.take();
}

bool decode_demolish(const std::string& payload, int& kind, int& index) {
    if (payload.size() < 3) return false;
    kind = static_cast<std::uint8_t>(payload[0]);
    index = static_cast<int>(static_cast<std::uint16_t>(
        (static_cast<std::uint8_t>(payload[1]) << 8) | static_cast<std::uint8_t>(payload[2])));
    return true;
}

std::string encode_hq_ack(PlayResult result) {
    Writer writer;
    writer.u8(static_cast<std::uint8_t>(result));
    return writer.take();
}

bool decode_hq(const std::string& payload, int& x, int& y) {
    Reader reader(payload);
    const auto raw_x = static_cast<std::int16_t>(reader.u16());
    const auto raw_y = static_cast<std::int16_t>(reader.u16());
    if (!reader.ok()) return false;
    x = raw_x;
    y = raw_y;
    return true;
}

std::string encode_error(const std::string& message) {
    Writer writer;
    writer.text(message);
    return writer.take();
}

// ---- 上行 ----------------------------------------------------------------

bool decode_deck(const std::string& payload, std::vector<int>& cards, Alliance& alliance,
                 int& preferred_unit) {
    Reader reader(payload);
    const std::uint8_t count = reader.u8();
    if (!reader.ok() || count != kDeckSize) return false;

    std::vector<int> parsed;
    for (int i = 0; i < count; ++i) {
        const std::uint16_t id = reader.u16();
        if (!reader.ok()) return false;
        if (id >= static_cast<std::uint16_t>(kCardCount)) return false;
        parsed.push_back(static_cast<int>(id));
    }
    const std::uint8_t raw_alliance = reader.u8();
    if (!reader.ok()) return false;
    if (raw_alliance >= static_cast<std::uint8_t>(Alliance::Count)) return false;

    // 可选的"兵营默认兵种"字节（老客户端不发，默认 -1 = 用阵营默认）
    preferred_unit = -1;
    if (reader.remaining() > 0) {
        const std::uint8_t raw_unit = reader.u8();
        if (reader.ok() && raw_unit < static_cast<std::uint8_t>(kUnitTypeCount)) {
            preferred_unit = static_cast<int>(raw_unit);
        }
    }

    cards = std::move(parsed);
    alliance = static_cast<Alliance>(raw_alliance);
    return true;
}

bool decode_play(const std::string& payload, int& slot, int& x, int& y) {
    Reader reader(payload);
    const std::uint8_t raw_slot = reader.u8();
    const std::int16_t raw_x = reader.i16();
    const std::int16_t raw_y = reader.i16();
    if (!reader.ok()) return false;
    slot = raw_slot;
    x = raw_x;
    y = raw_y;
    return true;
}

}  // namespace kingdom_fight::rts::wire
