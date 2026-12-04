// mode 3 线协议回归：WELCOME 尾部 mode byte、Map/Snapshot JSON 字段、
// ActionAck JSON、145 固定宽度子命令解码、私有陷阱与效果对象。
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "rts/hex_match.h"
#include "rts/hex_wire.h"
#include "test_framework.h"

namespace {

using kingdom_fight::rts::PlayResult;
using namespace kingdom_fight::rts::hex;

HexConfig base_config() {
    HexConfig config;
    config.seed = 20261203u;
    config.normal_rounds = 60;
    config.overtime_rounds = 8;
    return config;
}

HexMatch make_match(HexConfig config = base_config()) {
    HexMatch match;
    const std::array<int, kHexPlayers> colors{0, 1, 2, 3};
    CHECK(match.start(config, colors));
    return match;
}

void advance_to(HexMatch& match, int seat) {
    for (int guard = 0; guard < 32; ++guard) {
        if (match.finished() || match.active() == seat) return;
        CHECK(match.end_turn(match.active()) == PlayResult::Ok);
    }
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

int count_occurrences(const std::string& text, const std::string& needle) {
    int count = 0;
    std::size_t pos = 0;
    while ((pos = text.find(needle, pos)) != std::string::npos) {
        ++count;
        pos += needle.size();
    }
    return count;
}

int count_numbers_between(const std::string& text, const std::string& open,
                          const std::string& close) {
    const std::size_t begin = text.find(open);
    if (begin == std::string::npos) return -1;
    const std::size_t content = begin + open.size();
    const std::size_t end = text.find(close, content);
    if (end == std::string::npos) return -1;
    int count = 0;
    bool in_number = false;
    for (std::size_t i = content; i < end; ++i) {
        const char ch = text[i];
        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            if (!in_number) {
                ++count;
                in_number = true;
            }
        } else {
            in_number = false;
        }
    }
    return count;
}

}  // namespace

TEST(HexWelcomeModeByteAndFields) {
    const std::string stamp = "hex-1 test-build";
    const std::string payload = wire::encode_welcome(stamp, 3, 1);
    CHECK(payload.size() == 7 + 2 + stamp.size() + 1);
    CHECK(static_cast<unsigned char>(payload[0]) == 0);
    CHECK(static_cast<unsigned char>(payload[1]) == 3);
    CHECK(static_cast<unsigned char>(payload[2]) == 1);
    CHECK(static_cast<unsigned char>(payload[3]) == 4);
    CHECK(static_cast<unsigned char>(payload[4]) == 6);
    CHECK(static_cast<unsigned char>(payload[5]) == 3);
    CHECK(static_cast<unsigned char>(payload[6]) == 2);
    const auto length = static_cast<std::uint16_t>(
        (static_cast<unsigned char>(payload[7]) << 8) |
        static_cast<unsigned char>(payload[8]));
    CHECK(length == stamp.size());
    CHECK(payload.substr(9, stamp.size()) == stamp);
    CHECK(static_cast<unsigned char>(payload.back()) == 3);
}

TEST(HexMapJsonContract) {
    const HexMatch match = make_match();
    const std::string payload = wire::encode_map_json(match);
    CHECK(payload.size() < 64 * 1024);
    CHECK(contains(payload, "\"version\":1"));
    CHECK(contains(payload, "\"cols\":33"));
    CHECK(contains(payload, "\"rows\":25"));
    CHECK(contains(payload, "\"layout\":\"odd-r\""));
    CHECK(contains(payload, "\"alliances\":[0,1,2,3]"));
    CHECK(contains(payload, "\"home_radius\":2"));
    CHECK(contains(payload, "\"site_radius\":1"));
    CHECK(count_numbers_between(payload, "\"terrain\":[", "]") == kHexCols * kHexRows);
    CHECK(count_numbers_between(payload, "\"terrain_rotation\":[", "]") ==
          kHexCols * kHexRows);

    // 新规则对象（旧键保留、值随规则更新）。
    CHECK(contains(payload, "\"attack_cost\":1"));
    CHECK(contains(payload, "\"capture_checks\":2"));
    CHECK(contains(payload, "\"tower_cost\":2"));
    CHECK(contains(payload, "\"barracks_cost\":4"));
    CHECK(contains(payload, "\"core_hp\":45"));
    CHECK(contains(payload, "\"structure_hp\":12"));
    CHECK(contains(payload, "\"defense_damage\":2"));
    CHECK(contains(payload, "\"hero_quota\":1"));
    CHECK(contains(payload, "\"card_costs\":{\"40\":1,\"41\":2"));
    CHECK(contains(payload, "\"54\":1"));
    CHECK(contains(payload, "\"production_turns\":{\"40\":1,\"41\":2"));

    // 卡牌目录：15 张，UTF-8 名称 / 描述。
    CHECK(contains(payload, "\"cards\":[{\"id\":40,\"name\":\"长矛兵\""));
    CHECK(contains(payload, "\"id\":54,\"name\":\"判定陷阱\""));
    CHECK(contains(payload, "\"alliance_passives\":[{\"color\":0,\"name\":\"先锋军团\""));
    CHECK(contains(payload, "\"color\":3,\"name\":\"蜂群\""));
    CHECK(count_occurrences(payload, "\"requires_target\":") == 15);
    CHECK(contains(payload, "\"event_cells\":[{\"q\":8,\"r\":4}"));

    CHECK(count_occurrences(payload, "\"max_hp\":45") == 4);
    CHECK(count_occurrences(payload, "\"id\":") == 9 + 15);  // sites + cards
    CHECK(count_occurrences(payload, "\"size\":\"small\"") == kHexSmallSiteCount);
    CHECK(count_occurrences(payload, "\"size\":\"large\"") == kHexLargeSiteCount);
    CHECK(count_occurrences(payload, "\"income\":1") == 9);
    CHECK(contains(payload, "\"bases\":[{\"owner\":0,\"q\":3,\"r\":3"));
    CHECK(contains(payload, "\"owner\":1,\"q\":29,\"r\":3"));
    CHECK(contains(payload, "\"owner\":3,\"q\":29,\"r\":21"));
    CHECK(count_occurrences(payload, "\"name\":\"") >= 15);
    CHECK(count_occurrences(payload, "{") == count_occurrences(payload, "}"));
}

TEST(HexSnapshotJsonInitialContract) {
    HexMatch match = make_match();
    const std::string initial = wire::encode_snapshot_json(match, 0);
    CHECK(initial.size() < 64 * 1024);
    CHECK(contains(initial, "\"version\":1"));
    CHECK(contains(initial, "\"viewer\":0"));
    CHECK(contains(initial, "\"round\":1"));
    CHECK(contains(initial, "\"normal_rounds\":60"));
    CHECK(contains(initial, "\"last_round\":68"));
    CHECK(contains(initial, "\"winner\":-2"));
    CHECK(contains(initial, "\"hand\":[40,41,40]"));
    CHECK(contains(initial, "\"deck_count\":3"));
    CHECK(contains(initial, "\"hand_details\":[{\"id\":40,\"name\":\"长矛兵\","
                           "\"kind\":\"unit\",\"cost\":1"));
    CHECK(contains(initial, "\"damage\":4,\"hp\":17,\"ap\":3,\"range\":1"));
    CHECK(contains(initial, "\"requires_target\":true"));
    CHECK(contains(initial, "\"modifier\":\"近战兵团生命 +2\""));
    // 蜂群费用被动只在真的减费时出现：长矛基础 1 已到下限，不应显示。
    const std::string viewer3 = wire::encode_snapshot_json(match, 3);
    CHECK(contains(viewer3, "\"modifier\":\"普通兵团部署费用 -1（最低 1）\""));
    CHECK(count_occurrences(viewer3, "\"modifier\":\"\"") == 2);  // 两张长矛不显示
    CHECK(contains(initial, "\"color\":0"));
    CHECK(contains(initial, "\"hero_quota\":1"));
    CHECK(contains(initial, "\"resources\":2"));
    CHECK(contains(initial, "\"territory\":1"));
    CHECK(contains(initial, "\"passive_unlocked\":false"));
    CHECK(contains(initial, "\"evolution_unlocked\":false"));
    CHECK(contains(initial, "\"can_discard\":"));
    if (match.active() == 0) {
        CHECK(contains(initial, "\"can_discard\":true"));
    } else {
        CHECK(contains(initial, "\"can_discard\":false"));
    }

    // 初始兵营 + 4 家各自一座。
    CHECK(contains(initial, "\"kind\":5,\"kind_name\":\"barracks\""));
    CHECK(count_occurrences(initial, "\"kind_name\":\"barracks\"") == 4);
    CHECK(contains(initial, "\"production_choices\":[{\"id\":40,\"name\":\"长矛兵\"},"
                           "{\"id\":41,\"name\":\"弓箭手\"}]"));
    CHECK(contains(initial, "\"barracks_build\":[]"));
    CHECK(contains(initial, "\"build\":[]"));

    // effects 是顶层单一对象。
    CHECK(contains(initial, "\"effects\":{\"event_cells\":[{\"q\":8,\"r\":4,\"used\":false}"));
    CHECK(count_occurrences(initial, "\"used\":false") == 4);
    CHECK(contains(initial, "\"traps\":[]"));
    CHECK(contains(initial, "\"blocked\":[]"));
    CHECK(contains(initial, "\"weather\":false"));
    CHECK(contains(initial, "\"log\":[]"));
    CHECK(!contains(initial, "\"pending_count\""));

    CHECK(contains(initial, "\"units\":[{\"id\":1,\"owner\":-1,\"card\":40"));
    CHECK(count_occurrences(initial, "\"guards_remaining\":1") == kHexSmallSiteCount);
    CHECK(count_occurrences(initial, "\"guards_remaining\":2") == kHexLargeSiteCount);
    CHECK(count_occurrences(initial, "{") == count_occurrences(initial, "}"));

    // 非行动方：所有可操作列表清空。
    const std::string off_turn = wire::encode_snapshot_json(match, 1);
    if (match.active() != 1) {
        CHECK(contains(off_turn, "\"hand_details\":[{\"id\":40"));
        CHECK(contains(off_turn, "\"targets\":[]"));
    }
}

TEST(HexSnapshotTowerAndTrapFields) {
    HexConfig config = base_config();
    config.start_wallet = 20;
    config.owned_sites_override[0] = {0};
    HexMatch match = make_match(config);
    advance_to(match, 0);
    const std::vector<Axial> cells =
        match.build_cells(0, static_cast<int>(HexBuildKind::Magic));
    CHECK(!cells.empty());
    if (cells.empty()) return;
    CHECK(match.build(0, static_cast<int>(HexBuildKind::Magic), cells.front()) ==
          PlayResult::Ok);
    const std::string after_build = wire::encode_snapshot_json(match, 0);
    CHECK(contains(after_build, "\"kind\":3,\"kind_name\":\"magic\""));
    CHECK(contains(after_build, "\"damage\":0"));
    CHECK(contains(after_build, "\"production\":-1,\"training\":-1,\"remaining\":0"));
    CHECK(contains(after_build,
                   "\"production_choices\":[{\"id\":45,\"name\":\"区域爆裂\"},"
                   "{\"id\":46,\"name\":\"封锁\"},{\"id\":47,\"name\":\"恶劣天气\"}]"));
    // 非所有者看不到生产/进化选择。
    const std::string other_view = wire::encode_snapshot_json(match, 1);
    const std::size_t magic = other_view.find("\"kind\":3");
    CHECK(magic != std::string::npos);
    if (magic != std::string::npos) {
        const std::string tail = other_view.substr(magic, 400);
        CHECK(contains(tail, "\"production_choices\":[]"));
    }

    // 私有陷阱：自己可见，对手不可见。
    HexConfig trap_config = base_config();
    trap_config.start_wallet = 20;
    trap_config.hand_override[0] = {kHexCardTrapGeo, kHexCardArcher, kHexCardArcher};
    HexMatch trap_match = make_match(trap_config);
    advance_to(trap_match, 0);
    CHECK(trap_match.play_card(0, 0, offset_to_axial(4, 2)) == PlayResult::Ok);
    const std::string own = wire::encode_snapshot_json(trap_match, 0);
    const std::string enemy = wire::encode_snapshot_json(trap_match, 1);
    CHECK(contains(own, "\"traps\":[{\"id\":1,\"card\":48,\"q\":4,\"r\":2"));
    CHECK(contains(enemy, "\"traps\":[]"));
    CHECK(!contains(enemy, "\"card\":48"));

    // effects.blocked 只包含封锁格，不夹带单位/建筑占位。
    HexConfig seal_config = base_config();
    seal_config.start_wallet = 20;
    seal_config.hand_override[0] = {kHexCardSeal, kHexCardArcher, kHexCardArcher};
    HexMatch seal_match = make_match(seal_config);
    advance_to(seal_match, 0);
    CHECK(seal_match.play_card(0, 0, offset_to_axial(4, 4)) == PlayResult::Ok);
    const std::string sealed = wire::encode_snapshot_json(seal_match, 0);
    CHECK(contains(sealed, "\"blocked\":[[4,4]]"));
    CHECK(count_occurrences(sealed, "\"blocked\":[[") == 1);
}

TEST(HexActionReplyJson) {
    CHECK(wire::encode_action_reply(142, PlayResult::Ok) ==
          "{\"command\":142,\"result\":0,\"message\":\"\"}");
    const std::string rejected = wire::encode_action_reply(143, PlayResult::BadTarget);
    CHECK(contains(rejected, "\"command\":143"));
    CHECK(contains(rejected, "\"message\":\"bad_target\""));
    CHECK(contains(rejected, "\"result\":16"));
    CHECK(contains(rejected, "{"));
    CHECK(contains(rejected, "}"));
    CHECK(contains(wire::encode_action_reply(145, PlayResult::BadTarget),
                   "\"message\":\"bad_target\""));
}

TEST(HexCommandDecoding) {
    const std::string deploy_payload =
        std::string(1, static_cast<char>(2)) + std::string{static_cast<char>(0xFF),
                                                           static_cast<char>(0xFE),
                                                           static_cast<char>(0x00),
                                                           static_cast<char>(0x01)};
    int slot = -1;
    int col = 0;
    int row = 0;
    CHECK(wire::decode_deploy(deploy_payload, slot, col, row));
    CHECK(slot == 2);
    CHECK(col == -2);
    CHECK(row == 1);
    CHECK(!wire::decode_deploy(std::string(4, '\0'), slot, col, row));

    const std::string build_payload = std::string{
        static_cast<char>(0x00), static_cast<char>(0x07),
        static_cast<char>(0x00), static_cast<char>(0x00)};
    CHECK(wire::decode_build_arrow(build_payload, col, row));
    CHECK(col == 7);
    CHECK(row == 0);
    CHECK(!wire::decode_build_arrow(std::string(3, '\0'), col, row));

    int branch = -1;
    CHECK(wire::decode_evolve(std::string(1, static_cast<char>(3)), branch));
    CHECK(branch == 3);
    CHECK(!wire::decode_evolve("", branch));
    CHECK(!wire::decode_evolve(std::string(2, '\0'), branch));

    const std::string move_payload = std::string{
        static_cast<char>(0x01), static_cast<char>(0x02),
        static_cast<char>(0x00), static_cast<char>(0x0C),
        static_cast<char>(0xFF), static_cast<char>(0xFE)};
    std::uint16_t squad_id = 0;
    CHECK(wire::decode_move(move_payload, squad_id, col, row));
    CHECK(squad_id == 258);
    CHECK(col == 12);
    CHECK(row == -2);
    std::uint16_t attack_id = 0;
    CHECK(wire::decode_attack(move_payload, attack_id, col, row));
    CHECK(attack_id == 258);
    CHECK(!wire::decode_attack(std::string(5, '\0'), attack_id, col, row));
}

TEST(HexCommand145Decoding) {
    // 1 build [u8 kind][i16 col][i16 row]
    const std::string build = std::string{
        static_cast<char>(1), static_cast<char>(2),
        static_cast<char>(0xFF), static_cast<char>(0xFE),
        static_cast<char>(0x00), static_cast<char>(0x01)};
    wire::HexCommand command;
    CHECK(wire::decode_hex_command(build, command));
    CHECK(command.subcommand == 1);
    CHECK(command.kind == 2);
    CHECK(command.col == -2);
    CHECK(command.row == 1);
    CHECK(!wire::decode_hex_command(build + std::string(1, '\0'), command));
    CHECK(!wire::decode_hex_command(build.substr(0, 5), command));
    CHECK(!wire::decode_hex_command("", command));

    // 2 production [u16 id][u8 card]
    const std::string production = std::string{
        static_cast<char>(2), static_cast<char>(0x01), static_cast<char>(0x02),
        static_cast<char>(45)};
    CHECK(wire::decode_hex_command(production, command));
    CHECK(command.subcommand == 2);
    CHECK(command.building_id == 258);
    CHECK(command.card == 45);
    CHECK(!wire::decode_hex_command(production + std::string(1, '\0'), command));

    // 3 demolish [u16 id]
    const std::string demolish = std::string{
        static_cast<char>(3), static_cast<char>(0x00), static_cast<char>(0x07)};
    CHECK(wire::decode_hex_command(demolish, command));
    CHECK(command.subcommand == 3);
    CHECK(command.building_id == 7);
    CHECK(!wire::decode_hex_command(std::string(2, '\0'), command));

    // 4 discard [u8 slot]
    const std::string discard = std::string{static_cast<char>(4), static_cast<char>(2)};
    CHECK(wire::decode_hex_command(discard, command));
    CHECK(command.subcommand == 4);
    CHECK(command.slot == 2);
    CHECK(!wire::decode_hex_command(std::string(1, static_cast<char>(4)), command));

    // 5 evolution [u16 id][u8 branch]
    const std::string evolution = std::string{
        static_cast<char>(5), static_cast<char>(0x01), static_cast<char>(0x02),
        static_cast<char>(3)};
    CHECK(wire::decode_hex_command(evolution, command));
    CHECK(command.subcommand == 5);
    CHECK(command.building_id == 258);
    CHECK(command.branch == 3);
    CHECK(!wire::decode_hex_command(
        std::string{static_cast<char>(9), static_cast<char>(0)}, command));
    CHECK(!wire::decode_hex_command(
        std::string{static_cast<char>(1), static_cast<char>(0), static_cast<char>(0),
                    static_cast<char>(0), static_cast<char>(0),
                    static_cast<char>(0), static_cast<char>(0)},
        command));
}
