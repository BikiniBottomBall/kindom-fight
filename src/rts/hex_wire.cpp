#include "rts/hex_wire.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace kingdom_fight::rts::hex::wire {
namespace {

void append_cell(std::string& out, Axial cell) {
    const auto offset = axial_to_offset(cell);
    out += '[';
    out += std::to_string(offset[0]);
    out += ',';
    out += std::to_string(offset[1]);
    out += ']';
}

void append_move(std::string& out, Axial cell, int cost) {
    const auto offset = axial_to_offset(cell);
    out += '[';
    out += std::to_string(offset[0]);
    out += ',';
    out += std::to_string(offset[1]);
    out += ',';
    out += std::to_string(cost);
    out += ']';
}

void append_bool(std::string& out, bool value) { out += value ? "true" : "false"; }

void append_cells(std::string& out, const std::vector<Axial>& cells) {
    for (std::size_t i = 0; i < cells.size(); ++i) {
        if (i != 0) out += ',';
        append_cell(out, cells[i]);
    }
}

[[nodiscard]] const char* site_size_name(SiteSize size) {
    return size == SiteSize::Large ? "large" : "small";
}

[[nodiscard]] const char* tower_kind_name(int kind) {
    switch (static_cast<HexBuildKind>(kind)) {
        case HexBuildKind::Defense: return "defense";
        case HexBuildKind::Resource: return "resource";
        case HexBuildKind::Evolution: return "evolution";
        case HexBuildKind::Magic: return "magic";
        case HexBuildKind::Hero: return "hero";
        case HexBuildKind::Barracks: return "barracks";
    }
    return "unknown";
}

[[nodiscard]] const char* evolution_branch_name(int branch) {
    switch (branch) {
        case 0: return "守卫形态（长矛）";
        case 1: return "突击形态（长矛）";
        case 2: return "长射形态（弓手）";
        case 3: return "速射形态（弓手）";
        default: return "未知形态";
    }
}

[[nodiscard]] const char* alliance_name(int color) {
    switch (color) {
        case 0: return "先锋军团";
        case 1: return "联合商会";
        case 2: return "灵能教团";
        case 3: return "蜂群";
        default: return "";
    }
}

std::string json_escape(std::string_view input) {
    std::string out;
    out.reserve(input.size() + 2);
    for (const char raw : input) {
        const auto ch = static_cast<unsigned char>(raw);
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out += kHex[(ch >> 4) & 0xF];
                    out += kHex[ch & 0xF];
                } else {
                    out += raw;
                }
                break;
        }
    }
    return out;
}

void append_be16(std::string& out, std::uint16_t value) {
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
    out.push_back(static_cast<char>(value & 0xFF));
}

[[nodiscard]] std::uint16_t read_be16(const std::string& payload, std::size_t offset) {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(static_cast<unsigned char>(payload[offset])) << 8) |
        static_cast<std::uint16_t>(static_cast<unsigned char>(payload[offset + 1])));
}

[[nodiscard]] int read_i16(const std::string& payload, std::size_t offset) {
    return static_cast<int>(static_cast<std::int16_t>(read_be16(payload, offset)));
}

void append_hand_detail(std::string& out, const HexMatch& match, int viewer, int slot) {
    const HexCard& card = match.hand_card(viewer, slot);
    if (!card.valid()) {
        out += "null";
        return;
    }
    const HexCardInfo* info = hex_card_info(card.id);
    if (info == nullptr) {
        out += "null";
        return;
    }
    out += "{\"id\":";
    out += std::to_string(card.id);
    out += ",\"name\":\"";
    out += json_escape(info->name);
    out += "\",\"kind\":\"";
    out += hex_card_kind_name(info->kind);
    out += "\",\"cost\":";
    out += std::to_string(card.cost);
    out += ",\"description\":\"";
    out += json_escape(info->description);
    out += "\",\"damage\":";
    out += std::to_string(card.damage);
    out += ",\"hp\":";
    out += std::to_string(card.hp);
    out += ",\"ap\":";
    out += std::to_string(card.ap);
    out += ",\"range\":";
    out += std::to_string(card.range);
    out += ",\"shots\":";
    out += std::to_string(card.shots);
    out += ",\"form\":";
    out += std::to_string(card.form);
    out += ",\"requires_target\":";
    append_bool(out, info->requires_target);
    out += ",\"targets\":[";
    const std::vector<Axial> targets = match.play_targets(viewer, slot);
    append_cells(out, targets);
    out += "],\"modifier\":\"";
    if (info->kind == HexCardKind::Unit) {
        const int mask = hex_alliance_passive_mask(match.player(viewer).color, info->family);
        bool applies = mask != 0;
        // 费用被动只在这张牌确实被减费时才算“改变此牌”（最低 1）。
        if (mask == 8) applies = card.cost < info->cost;
        if (applies) out += json_escape(hex_alliance_passive_text(match.player(viewer).color));
    }
    out += "\"}";
}

}  // namespace

std::string encode_welcome(const std::string& build_stamp, int ai_players, int human_players) {
    std::string out;
    out.reserve(build_stamp.size() + 12);
    out.push_back(static_cast<char>(0));  // viewer / local player seat
    out.push_back(static_cast<char>(ai_players & 0xFF));
    out.push_back(static_cast<char>(human_players & 0xFF));
    out.push_back(static_cast<char>(kHexPlayers));
    out.push_back(static_cast<char>(kHexDeckSize));
    out.push_back(static_cast<char>(kHexHandSize));
    out.push_back(static_cast<char>(2));  // ordinary troop pool: spear + archer
    const auto length = static_cast<std::uint16_t>(
        std::min<std::size_t>(build_stamp.size(), 0xFFFF));
    append_be16(out, length);
    out.append(build_stamp.data(), length);
    out.push_back(static_cast<char>(kWelcomeMode));
    return out;
}

std::string encode_map_json(const HexMatch& match) {
    std::string out;
    out.reserve(16384);
    out += "{\"version\":1,\"cols\":";
    out += std::to_string(match.map().cols);
    out += ",\"rows\":";
    out += std::to_string(match.map().rows);
    out += ",\"layout\":\"odd-r\",\"terrain\":[";
    const std::vector<std::uint8_t>& terrain = match.map().terrain;
    for (std::size_t i = 0; i < terrain.size(); ++i) {
        if (i != 0) out += ',';
        out += std::to_string(terrain[i]);
    }
    out += "],\"terrain_rotation\":[";
    const std::vector<std::uint8_t>& rotations = match.map().terrain_rotation;
    for (std::size_t i = 0; i < terrain.size(); ++i) {
        if (i != 0) out += ',';
        out += std::to_string(i < rotations.size() ? rotations[i] % 6 : 0);
    }
    // 规则对象：旧键保留（值已随新规则更新），新键只做增量。
    out += "],\"rules\":{\"attack_cost\":";
    out += std::to_string(kHexAttackCost);
    out += ",\"capture_checks\":";
    out += std::to_string(kHexCaptureChecks);
    out += ",\"passive_territory\":0,\"passive_earned\":0,\"evolution_territory\":0,"
           "\"evolution_earned\":0,\"evolution_cost\":";
    out += std::to_string(kHexEvolutionCost);
    out += ",\"arrow_cost\":";
    out += std::to_string(kHexTowerCost);
    out += ",\"tower_cost\":";
    out += std::to_string(kHexTowerCost);
    out += ",\"barracks_cost\":";
    out += std::to_string(kHexBarracksCost);
    out += ",\"core_hp\":";
    out += std::to_string(kHexCoreHp);
    out += ",\"structure_hp\":";
    out += std::to_string(kHexStructureHp);
    out += ",\"defense_damage\":";
    out += std::to_string(kHexDefenseDamage);
    out += ",\"defense_range\":";
    out += std::to_string(kHexDefenseRange);
    out += ",\"hero_quota\":";
    out += std::to_string(kHexHeroQuota);
    out += ",\"card_costs\":{";
    bool first = true;
    for (int card = kHexCardSpear; card <= kHexCardTrapJudgment; ++card) {
        if (!hex_card_valid(card)) continue;
        if (!first) out += ',';
        first = false;
        out += '"' + std::to_string(card) + "\":" + std::to_string(hex_card_cost(card));
    }
    out += "},\"production_turns\":{";
    const std::array<std::array<int, 2>, 6> durations{{
        {kHexCardSpear, kHexSpearProductionTurns},
        {kHexCardArcher, kHexArcherProductionTurns},
        {kHexCardBlast, kHexSpellProductionTurns},
        {kHexCardTrapGeo, kHexTrapProductionTurns},
        {kHexCardHeroGuard, kHexHeroProductionTurns},
        {kHexCardHeroSupply, kHexHeroProductionTurns},
    }};
    for (std::size_t i = 0; i < durations.size(); ++i) {
        if (i != 0) out += ',';
        out += '"' + std::to_string(durations[i][0]) + "\":" +
               std::to_string(durations[i][1]);
    }
    out += "},\"terrain_costs\":[";
    for (std::size_t i = 0; i < kHexTerrainCosts.size(); ++i) {
        if (i != 0) out += ',';
        out += std::to_string(kHexTerrainCosts[i]);
    }
    out += "]},\"cards\":[";
    bool first_card = true;
    for (int card = kHexCardSpear; card <= kHexCardTrapJudgment; ++card) {
        const HexCardInfo* info = hex_card_info(card);
        if (info == nullptr) continue;
        if (!first_card) out += ',';
        first_card = false;
        out += "{\"id\":";
        out += std::to_string(info->id);
        out += ",\"name\":\"";
        out += json_escape(info->name);
        out += "\",\"kind\":\"";
        out += hex_card_kind_name(info->kind);
        out += "\",\"cost\":";
        out += std::to_string(info->cost);
        out += ",\"description\":\"";
        out += json_escape(info->description);
        out += "\",\"damage\":";
        out += std::to_string(info->damage);
        out += ",\"hp\":";
        out += std::to_string(info->hp);
        out += ",\"ap\":";
        out += std::to_string(info->ap);
        out += ",\"range\":";
        out += std::to_string(info->range);
        out += ",\"requires_target\":";
        append_bool(out, info->requires_target);
        out += '}';
    }
    out += "],\"alliance_passives\":[";
    for (int color = 0; color < kHexPlayers; ++color) {
        if (color != 0) out += ',';
        out += "{\"color\":";
        out += std::to_string(color);
        out += ",\"name\":\"";
        out += alliance_name(color);
        out += "\",\"passive\":\"";
        out += json_escape(hex_alliance_passive_text(color));
        out += "\"}";
    }
    out += "],\"event_cells\":[";
    for (std::size_t i = 0; i < match.event_cells().size(); ++i) {
        if (i != 0) out += ',';
        const auto offset = axial_to_offset(match.event_cells()[i].cell);
        out += "{\"q\":";
        out += std::to_string(offset[0]);
        out += ",\"r\":";
        out += std::to_string(offset[1]);
        out += '}';
    }
    out += "],\"bases\":[";
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        if (seat != 0) out += ',';
        const HexPlayer& player = match.player(seat);
        const auto offset = axial_to_offset(player.core);
        out += "{\"owner\":";
        out += std::to_string(seat);
        out += ",\"q\":";
        out += std::to_string(offset[0]);
        out += ",\"r\":";
        out += std::to_string(offset[1]);
        out += ",\"max_hp\":";
        out += std::to_string(player.max_hp);
        out += '}';
    }
    out += "],\"sites\":[";
    for (std::size_t i = 0; i < match.sites().size(); ++i) {
        if (i != 0) out += ',';
        const HexSite& site = match.sites()[i];
        const auto offset = axial_to_offset(site.center);
        out += "{\"id\":";
        out += std::to_string(site.id);
        out += ",\"q\":";
        out += std::to_string(offset[0]);
        out += ",\"r\":";
        out += std::to_string(offset[1]);
        out += ",\"size\":\"";
        out += site_size_name(site.size);
        out += "\",\"income\":";
        out += std::to_string(site.income);
        out += '}';
    }
    out += "],\"alliances\":[";
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        if (seat != 0) out += ',';
        out += std::to_string(match.player(seat).color);
    }
    out += "],\"home_radius\":";
    out += std::to_string(kHexHomeRadius);
    out += ",\"site_radius\":";
    out += std::to_string(kHexSiteRadius);
    out += '}';
    return out;
}

std::string encode_snapshot_json(const HexMatch& match, int viewer) {
    if (viewer < 0 || viewer >= kHexPlayers) viewer = 0;
    const bool viewer_turn = match.started() && !match.finished() && match.active() == viewer;

    std::string out;
    out.reserve(32768);
    out += "{\"version\":1,\"viewer\":";
    out += std::to_string(viewer);
    out += ",\"revision\":";
    out += std::to_string(match.revision());
    out += ",\"round\":";
    out += std::to_string(match.round());
    out += ",\"active\":";
    out += std::to_string(match.active());
    out += ",\"order\":[";
    for (int i = 0; i < kHexPlayers; ++i) {
        if (i != 0) out += ',';
        out += std::to_string(match.order()[static_cast<std::size_t>(i)]);
    }
    out += "],\"rolls\":[";
    for (std::size_t i = 0; i < match.rolls().size(); ++i) {
        if (i != 0) out += ',';
        const InitiativeRoll& roll = match.rolls()[i];
        out += "{\"player\":";
        out += std::to_string(roll.player);
        out += ",\"a\":";
        out += std::to_string(roll.a);
        out += ",\"b\":";
        out += std::to_string(roll.b);
        out += ",\"total\":";
        out += std::to_string(roll.total);
        out += '}';
    }
    out += "],\"normal_rounds\":";
    out += std::to_string(match.normal_rounds());
    out += ",\"last_round\":";
    out += std::to_string(match.last_round());
    out += ",\"overtime\":";
    append_bool(out, match.overtime());
    out += ",\"winner\":";
    out += std::to_string(match.winner());

    out += ",\"players\":[";
    for (int seat = 0; seat < kHexPlayers; ++seat) {
        if (seat != 0) out += ',';
        const HexPlayer& player = match.player(seat);
        out += "{\"owner\":";
        out += std::to_string(seat);
        out += ",\"color\":";
        out += std::to_string(player.color);
        out += ",\"hp\":";
        out += std::to_string(player.hp);
        out += ",\"max_hp\":";
        out += std::to_string(player.max_hp);
        out += ",\"resources\":";
        out += std::to_string(player.wallet);
        out += ",\"earned\":";
        out += std::to_string(player.earned);
        out += ",\"territory\":";
        out += std::to_string(match.territory(seat));
        out += ",\"spear_form\":";
        out += std::to_string(player.spear_form);
        out += ",\"archer_form\":";
        out += std::to_string(player.archer_form);
        out += ",\"passive_unlocked\":";
        append_bool(out, player.passive_unlocked);
        out += ",\"evolution_unlocked\":";
        append_bool(out, player.evolution_unlocked);
        out += ",\"discarded\":";
        append_bool(out, player.discarded_this_turn);
        out += ",\"hero_quota\":";
        out += std::to_string(player.hero_quota);
        out += '}';
    }

    out += "],\"hand\":[";
    const HexPlayer& me = match.player(viewer);
    for (int slot = 0; slot < kHexHandSize; ++slot) {
        if (slot != 0) out += ',';
        out += std::to_string(me.hand[static_cast<std::size_t>(slot)]);
    }
    out += "],\"hand_details\":[";
    for (int slot = 0; slot < kHexHandSize; ++slot) {
        if (slot != 0) out += ',';
        append_hand_detail(out, match, viewer, slot);
    }
    out += "],\"deck_count\":";
    out += std::to_string(me.deck.size());

    std::vector<const HexSquad*> units;
    units.reserve(match.squads().size());
    for (const HexSquad& squad : match.squads()) units.push_back(&squad);
    std::sort(units.begin(), units.end(),
              [](const HexSquad* a, const HexSquad* b) { return a->id < b->id; });

    out += ",\"units\":[";
    for (std::size_t i = 0; i < units.size(); ++i) {
        if (i != 0) out += ',';
        const HexSquad& squad = *units[i];
        const auto offset = axial_to_offset(squad.pos);
        out += "{\"id\":";
        out += std::to_string(squad.id);
        out += ",\"owner\":";
        out += std::to_string(squad.owner);
        out += ",\"card\":";
        out += std::to_string(squad.card);
        out += ",\"form\":";
        out += std::to_string(squad.form);
        out += ",\"q\":";
        out += std::to_string(offset[0]);
        out += ",\"r\":";
        out += std::to_string(offset[1]);
        out += ",\"hp\":";
        out += std::to_string(squad.hp);
        out += ",\"max_hp\":";
        out += std::to_string(squad.max_hp);
        out += ",\"ap\":";
        out += std::to_string(squad.ap);
        out += ",\"max_ap\":";
        out += std::to_string(squad.max_ap);
        out += ",\"ready\":";
        append_bool(out, squad.ready);
        out += ",\"can_attack\":";
        append_bool(out, squad.can_attack);
        out += ",\"range\":";
        out += std::to_string(squad.range);
        out += ",\"damage\":";
        out += std::to_string(squad.damage);
        out += ",\"shots\":";
        out += std::to_string(squad.shots);
        out += ",\"moves\":[";
        if (viewer_turn && squad.owner == viewer) {
            const std::vector<MoveOption> moves = match.moves_for(squad);
            for (std::size_t m = 0; m < moves.size(); ++m) {
                if (m != 0) out += ',';
                append_move(out, moves[m].cell, moves[m].cost);
            }
        }
        out += "],\"targets\":[";
        if (viewer_turn && squad.owner == viewer) {
            const std::vector<Axial> targets = match.targets_for(squad);
            for (std::size_t t = 0; t < targets.size(); ++t) {
                if (t != 0) out += ',';
                append_cell(out, targets[t]);
            }
        }
        out += "]}";
    }

    std::vector<const HexTower*> towers_list;
    towers_list.reserve(match.towers().size());
    for (const HexTower& tower : match.towers()) towers_list.push_back(&tower);
    std::sort(towers_list.begin(), towers_list.end(),
              [](const HexTower* a, const HexTower* b) { return a->id < b->id; });

    out += "],\"towers\":[";
    for (std::size_t i = 0; i < towers_list.size(); ++i) {
        if (i != 0) out += ',';
        const HexTower& tower = *towers_list[i];
        const auto offset = axial_to_offset(tower.pos);
        const bool owned = tower.owner == viewer;
        out += "{\"id\":";
        out += std::to_string(tower.id);
        out += ",\"owner\":";
        out += std::to_string(tower.owner);
        out += ",\"q\":";
        out += std::to_string(offset[0]);
        out += ",\"r\":";
        out += std::to_string(offset[1]);
        out += ",\"hp\":";
        out += std::to_string(tower.hp);
        out += ",\"max_hp\":";
        out += std::to_string(tower.max_hp);
        out += ",\"ready\":";
        append_bool(out, tower.ready);
        out += ",\"range\":";
        out += std::to_string(tower.range);
        out += ",\"kind\":";
        out += std::to_string(tower.kind);
        out += ",\"kind_name\":\"";
        out += tower_kind_name(tower.kind);
        out += "\",\"damage\":";
        out += std::to_string(tower.damage);
        out += ",\"site_id\":";
        out += std::to_string(tower.site_id);
        out += ",\"production\":";
        out += std::to_string(tower.production);
        out += ",\"training\":";
        out += std::to_string(tower.training);
        out += ",\"remaining\":";
        out += std::to_string(tower.remaining);
        out += ",\"research\":";
        out += std::to_string(tower.research_branch);
        out += ",\"production_choices\":[";
        if (owned) {
            const std::vector<int> choices =
                match.production_choices_for(tower.kind, tower.owner);
            for (std::size_t c = 0; c < choices.size(); ++c) {
                if (c != 0) out += ',';
                const HexCardInfo* info = hex_card_info(choices[c]);
                out += "{\"id\":";
                out += std::to_string(choices[c]);
                out += ",\"name\":\"";
                out += json_escape(info != nullptr ? info->name : "");
                out += "\"}";
            }
        }
        out += "],\"evolution_choices\":[";
        if (owned && tower.kind == static_cast<int>(HexBuildKind::Evolution) &&
            tower.research_branch < 0) {
            const std::vector<int> branches = match.available_evolution_branches(viewer);
            for (std::size_t b = 0; b < branches.size(); ++b) {
                if (b != 0) out += ',';
                out += "{\"id\":";
                out += std::to_string(branches[b]);
                out += ",\"name\":\"";
                out += evolution_branch_name(branches[b]);
                out += "\",\"cost\":";
                out += std::to_string(kHexEvolutionCost);
                out += '}';
            }
        }
        out += "]}";
    }

    out += "],\"sites\":[";
    for (std::size_t i = 0; i < match.sites().size(); ++i) {
        if (i != 0) out += ',';
        const HexSite& site = match.sites()[i];
        out += "{\"id\":";
        out += std::to_string(site.id);
        out += ",\"owner\":";
        out += std::to_string(site.owner);
        out += ",\"capturer\":";
        out += std::to_string(site.capturer);
        out += ",\"progress\":";
        out += std::to_string(site.progress);
        out += ",\"contested\":";
        append_bool(out, site.contested);
        out += ",\"guards_remaining\":";
        out += std::to_string(match.guards_remaining(site.id));
        out += '}';
    }

    out += "],\"deploy\":[";
    if (viewer_turn) append_cells(out, match.deploy_cells(viewer));
    out += "],\"build\":[";
    if (viewer_turn) append_cells(out, match.build_cells(viewer));
    out += "],\"barracks_build\":[";
    if (viewer_turn) append_cells(out, match.barracks_build_cells(viewer));
    out += "],\"can_discard\":";
    append_bool(out, match.can_discard(viewer));

    // OMP 约定：效果统一放在顶层 effects 对象里。
    out += ",\"effects\":{\"event_cells\":[";
    for (std::size_t i = 0; i < match.event_cells().size(); ++i) {
        if (i != 0) out += ',';
        const HexEventCell& event = match.event_cells()[i];
        const auto offset = axial_to_offset(event.cell);
        out += "{\"q\":";
        out += std::to_string(offset[0]);
        out += ",\"r\":";
        out += std::to_string(offset[1]);
        out += ",\"used\":";
        append_bool(out, event.used);
        out += '}';
    }
    out += "],\"traps\":[";
    bool first_trap = true;
    for (const HexTrap& trap : match.traps()) {
        if (trap.owner != viewer) continue;  // 只下发观察者自己的暗置陷阱
        if (!first_trap) out += ',';
        first_trap = false;
        const auto offset = axial_to_offset(trap.pos);
        out += "{\"id\":";
        out += std::to_string(trap.id);
        out += ",\"card\":";
        out += std::to_string(trap.card);
        out += ",\"q\":";
        out += std::to_string(offset[0]);
        out += ",\"r\":";
        out += std::to_string(offset[1]);
        out += ",\"scope_site\":";
        out += std::to_string(trap.scope_site);
        out += '}';
    }
    out += "],\"blocked\":[";
    // 仅下发 HexSeal 格子；单位/建筑占位由 units/towers/cores 表达。
    for (std::size_t i = 0; i < match.seals().size(); ++i) {
        if (i != 0) out += ',';
        append_cell(out, match.seals()[i].cell);
    }
    out += "],\"weather\":";
    append_bool(out, match.weather());
    out += ",\"log\":[";
    const std::vector<std::string>& log = match.log();
    for (std::size_t i = 0; i < log.size(); ++i) {
        if (i != 0) out += ',';
        out += '"';
        out += json_escape(log[i]);
        out += '"';
    }
    out += "]}";
    out += '}';
    return out;
}

std::string encode_action_reply(std::uint16_t command, PlayResult result) {
    std::string out;
    out.reserve(64);
    out += "{\"command\":";
    out += std::to_string(command);
    out += ",\"result\":";
    out += std::to_string(static_cast<int>(result));
    out += ",\"message\":\"";
    if (result != PlayResult::Ok) out += json_escape(to_string(result));
    out += "\"}";
    return out;
}

bool decode_deploy(const std::string& payload, int& slot, int& col, int& row) {
    if (payload.size() != 5) return false;
    slot = static_cast<unsigned char>(payload[0]);
    col = read_i16(payload, 1);
    row = read_i16(payload, 3);
    return true;
}

bool decode_build_arrow(const std::string& payload, int& col, int& row) {
    if (payload.size() != 4) return false;
    col = read_i16(payload, 0);
    row = read_i16(payload, 2);
    return true;
}

bool decode_evolve(const std::string& payload, int& branch) {
    if (payload.size() != 1) return false;
    branch = static_cast<unsigned char>(payload[0]);
    return true;
}

bool decode_move(const std::string& payload, std::uint16_t& squad_id, int& col, int& row) {
    if (payload.size() != 6) return false;
    squad_id = read_be16(payload, 0);
    col = read_i16(payload, 2);
    row = read_i16(payload, 4);
    return true;
}

bool decode_attack(const std::string& payload, std::uint16_t& squad_id, int& col, int& row) {
    return decode_move(payload, squad_id, col, row);
}

bool decode_hex_command(const std::string& payload, HexCommand& out) {
    if (payload.empty()) return false;
    const int subcommand = static_cast<unsigned char>(payload[0]);
    switch (subcommand) {
        case 1:
            if (payload.size() != 6) return false;
            out.subcommand = 1;
            out.kind = static_cast<unsigned char>(payload[1]);
            out.col = read_i16(payload, 2);
            out.row = read_i16(payload, 4);
            return true;
        case 2:
            if (payload.size() != 4) return false;
            out.subcommand = 2;
            out.building_id = read_be16(payload, 1);
            out.card = static_cast<unsigned char>(payload[3]);
            return true;
        case 3:
            if (payload.size() != 3) return false;
            out.subcommand = 3;
            out.building_id = read_be16(payload, 1);
            return true;
        case 4:
            if (payload.size() != 2) return false;
            out.subcommand = 4;
            out.slot = static_cast<unsigned char>(payload[1]);
            return true;
        case 5:
            if (payload.size() != 4) return false;
            out.subcommand = 5;
            out.building_id = read_be16(payload, 1);
            out.branch = static_cast<unsigned char>(payload[3]);
            return true;
        default:
            return false;
    }
}

}  // namespace kingdom_fight::rts::hex::wire
