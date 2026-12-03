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

[[nodiscard]] const char* site_size_name(SiteSize size) {
    return size == SiteSize::Large ? "large" : "small";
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
    out.push_back(static_cast<char>(2));  // card pool count (spear + archer)
    const auto length = static_cast<std::uint16_t>(
        std::min<std::size_t>(build_stamp.size(), 0xFFFF));
    append_be16(out, length);
    out.append(build_stamp.data(), length);
    out.push_back(static_cast<char>(kWelcomeMode));
    return out;
}

std::string encode_map_json(const HexMatch& match) {
    std::string out;
    out.reserve(8192);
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
    // 定稿规则对象：客户端允许旧地图缺 rules，旧规则只作旧服务器回退。
    out += "],\"rules\":{\"attack_cost\":";
    out += std::to_string(kHexAttackCost);
    out += ",\"capture_checks\":";
    out += std::to_string(kHexCaptureChecks);
    out += ",\"passive_territory\":";
    out += std::to_string(kHexPassiveTerritory);
    out += ",\"passive_earned\":";
    out += std::to_string(kHexPassiveEarned);
    out += ",\"evolution_territory\":";
    out += std::to_string(kHexEvolutionTerritory);
    out += ",\"evolution_earned\":";
    out += std::to_string(kHexEvolutionEarned);
    out += ",\"evolution_cost\":";
    out += std::to_string(kHexEvolutionCost);
    out += ",\"arrow_cost\":";
    out += std::to_string(kHexArrowCost);
    out += ",\"card_costs\":{\"40\":";
    out += std::to_string(hex_card_cost(kHexCardSpear));
    out += ",\"41\":";
    out += std::to_string(hex_card_cost(kHexCardArcher));
    out += "},\"terrain_costs\":[";
    for (std::size_t i = 0; i < kHexTerrainCosts.size(); ++i) {
        if (i != 0) out += ',';
        out += std::to_string(kHexTerrainCosts[i]);
    }
    out += "]},\"bases\":[";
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
        // OMP 契约：size 为 small/large，income 为正整数 1/2。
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
    out.reserve(16384);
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
        out += '}';
    }

    out += "],\"hand\":[";
    const HexPlayer& me = match.player(viewer);
    for (int slot = 0; slot < kHexHandSize; ++slot) {
        if (slot != 0) out += ',';
        out += std::to_string(me.hand[static_cast<std::size_t>(slot)]);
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
        out += '}';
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
        // OMP 契约：存活守军数；>0 时区域受保护、不可开始/完成占领。
        out += ",\"guards_remaining\":";
        out += std::to_string(match.guards_remaining(site.id));
        out += '}';
    }

    out += "],\"deploy\":[";
    if (viewer_turn) {
        const std::vector<Axial> cells = match.deploy_cells(viewer);
        for (std::size_t i = 0; i < cells.size(); ++i) {
            if (i != 0) out += ',';
            append_cell(out, cells[i]);
        }
    }
    out += "],\"build\":[";
    if (viewer_turn) {
        const std::vector<Axial> cells = match.build_cells(viewer);
        for (std::size_t i = 0; i < cells.size(); ++i) {
            if (i != 0) out += ',';
            append_cell(out, cells[i]);
        }
    }
    out += "]}";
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

}  // namespace kingdom_fight::rts::hex::wire
