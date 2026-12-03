// mode 3 线协议回归：WELCOME 尾部 mode byte、Map/Snapshot JSON 字段、
// ActionAck JSON、命令解码与 64 KiB 帧上限。
#include <array>
#include <cstdint>
#include <string>

#include "rts/hex_match.h"
#include "rts/hex_wire.h"
#include "test_framework.h"

namespace {

using kingdom_fight::rts::PlayResult;
using namespace kingdom_fight::rts::hex;

HexMatch make_match() {
    HexMatch match;
    HexConfig config;
    config.seed = 20261203u;
    const std::array<int, kHexPlayers> colors{0, 1, 2, 3};
    CHECK(match.start(config, colors));
    return match;
}

void advance_to(HexMatch& match, int seat) {
    for (int guard = 0; guard < 16; ++guard) {
        if (match.finished() || match.active() == seat) return;
        CHECK(match.end_turn(match.active()) == PlayResult::Ok);
    }
}

bool deploy_first(HexMatch& match, int seat) {
    const std::vector<Axial> cells = match.deploy_cells(seat);
    if (cells.empty()) return false;
    const HexPlayer& player = match.player(seat);
    for (int slot = 0; slot < kHexHandSize; ++slot) {
        const int card = player.hand[static_cast<std::size_t>(slot)];
        if (!hex_card_valid(card)) continue;
        if (player.wallet < hex_card_cost(card)) continue;
        return match.deploy(seat, slot, cells.front()) == PlayResult::Ok;
    }
    return false;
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
    CHECK(static_cast<unsigned char>(payload[0]) == 0);  // viewer seat
    CHECK(static_cast<unsigned char>(payload[1]) == 3);  // ai players
    CHECK(static_cast<unsigned char>(payload[2]) == 1);  // human players
    CHECK(static_cast<unsigned char>(payload[3]) == 4);  // players
    CHECK(static_cast<unsigned char>(payload[4]) == 6);  // deck
    CHECK(static_cast<unsigned char>(payload[5]) == 3);  // hand
    CHECK(static_cast<unsigned char>(payload[6]) == 2);  // card pool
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

    // 地形 0..7 实发，旋转数组同长。
    CHECK(count_numbers_between(payload, "\"terrain\":[", "]") == kHexCols * kHexRows);
    CHECK(count_numbers_between(payload, "\"terrain_rotation\":[", "]") ==
          kHexCols * kHexRows);
    CHECK(contains(payload, "\"terrain\":["));
    CHECK(contains(payload, ",7,"));  // 浅滩
    CHECK(contains(payload, ",6,"));  // 桥
    CHECK(contains(payload, ",5,"));  // 湖
    CHECK(contains(payload, ",4,"));  // 河
    CHECK(contains(payload, ",3,"));  // 高地
    CHECK(contains(payload, ",2,"));  // 林
    CHECK(contains(payload, ",1,"));  // 岩

    // 定稿 rules 对象。
    CHECK(contains(payload,
                   "\"rules\":{\"attack_cost\":1,\"capture_checks\":2,"
                   "\"passive_territory\":2,\"passive_earned\":3,"
                   "\"evolution_territory\":3,\"evolution_earned\":7,"
                   "\"evolution_cost\":7,\"arrow_cost\":2,"
                   "\"card_costs\":{\"40\":1,\"41\":2},"
                   "\"terrain_costs\":[1,0,2,1,0,0,1,2]}"));

    CHECK(count_occurrences(payload, "\"max_hp\":1800") == 4);
    CHECK(count_occurrences(payload, "\"id\":") == 9);
    CHECK(count_occurrences(payload, "\"size\":\"small\"") == kHexSmallSiteCount);
    CHECK(count_occurrences(payload, "\"size\":\"large\"") == kHexLargeSiteCount);
    CHECK(count_occurrences(payload, "\"income\":1") == kHexSmallSiteCount);
    CHECK(count_occurrences(payload, "\"income\":2") == kHexLargeSiteCount);
    CHECK(contains(payload, "\"id\":0,\"q\":9,\"r\":5,\"size\":\"small\",\"income\":1"));
    CHECK(contains(payload, "\"id\":1,\"q\":23,\"r\":5,\"size\":\"small\",\"income\":1"));
    CHECK(contains(payload, "\"id\":4,\"q\":16,\"r\":9,\"size\":\"large\",\"income\":2"));
    CHECK(contains(payload, "\"id\":8,\"q\":16,\"r\":12,\"size\":\"large\",\"income\":2"));
    CHECK(contains(payload, "\"bases\":[{\"owner\":0,\"q\":3,\"r\":3"));
    CHECK(contains(payload, "\"owner\":1,\"q\":29,\"r\":3"));
    CHECK(contains(payload, "\"owner\":3,\"q\":29,\"r\":21"));
    CHECK(count_occurrences(payload, "{") == count_occurrences(payload, "}"));
}

TEST(HexSnapshotJsonInitialAndOffTurn) {
    HexMatch match = make_match();
    const std::string initial = wire::encode_snapshot_json(match, 0);
    CHECK(initial.size() < 64 * 1024);
    CHECK(contains(initial, "\"version\":1"));
    CHECK(contains(initial, "\"viewer\":0"));
    CHECK(contains(initial, "\"round\":1"));
    CHECK(contains(initial, "\"normal_rounds\":16"));
    CHECK(contains(initial, "\"last_round\":24"));
    CHECK(contains(initial, "\"overtime\":false"));
    CHECK(contains(initial, "\"winner\":-2"));
    CHECK(contains(initial, "\"hand\":[40,41,40]"));
    CHECK(contains(initial, "\"deck_count\":3"));
    CHECK(contains(initial, "\"resources\":2"));
    CHECK(contains(initial, "\"territory\":1"));
    CHECK(contains(initial, "\"passive_unlocked\":false"));
    CHECK(contains(initial, "\"evolution_unlocked\":false"));
    CHECK(contains(initial, "\"towers\":[]"));
    // 初始快照包含 4 个小点 ×1 + 5 个大点 ×2 队中立守军，owner=-1。
    const int guard_count = kHexSmallSiteCount + 2 * kHexLargeSiteCount;
    const std::size_t units_begin = initial.find("\"units\":[");
    const std::size_t units_end = initial.find("],\"towers\":");
    CHECK(units_begin != std::string::npos && units_end != std::string::npos);
    if (units_begin != std::string::npos && units_end != std::string::npos) {
        const std::string units = initial.substr(units_begin, units_end - units_begin);
        CHECK(count_occurrences(units, "\"owner\":-1") == guard_count);
    }
    CHECK(contains(initial, "\"units\":[{\"id\":1,\"owner\":-1,\"card\":40"));
    CHECK(count_occurrences(initial, "\"guards_remaining\":1") == kHexSmallSiteCount);
    CHECK(count_occurrences(initial, "\"guards_remaining\":2") == kHexLargeSiteCount);
    CHECK(count_occurrences(initial, "{") == count_occurrences(initial, "}"));

    advance_to(match, 0);
    CHECK(deploy_first(match, 0));
    const std::string after_deploy = wire::encode_snapshot_json(match, 0);
    CHECK(contains(after_deploy, "\"units\":[{\"id\":"));
    CHECK(contains(after_deploy, "\"owner\":0"));
    CHECK(contains(after_deploy, "\"card\":40"));
    CHECK(contains(after_deploy, "\"ready\":false"));
    CHECK(contains(after_deploy, "\"ap\":0"));
    CHECK(contains(after_deploy, "\"moves\":[]"));
    CHECK(contains(after_deploy, "\"targets\":[]"));
    CHECK(!contains(after_deploy, "\"deploy\":[]"));
    CHECK(contains(after_deploy, "\"build\":["));

    CHECK(match.end_turn(0) == PlayResult::Ok);
    // 行动权交给 AI 时，viewer 的 options 必须清空。
    if (!match.finished() && match.active() != 0) {
        const std::string off_turn = wire::encode_snapshot_json(match, 0);
        CHECK(contains(off_turn, "\"deploy\":[]"));
        CHECK(contains(off_turn, "\"build\":[]"));
        CHECK(contains(off_turn, "\"moves\":[]"));
        CHECK(contains(off_turn, "\"targets\":[]"));
    }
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
        static_cast<char>(0x01), static_cast<char>(0x02),   // id 258
        static_cast<char>(0x00), static_cast<char>(0x0C),   // col 12
        static_cast<char>(0xFF), static_cast<char>(0xFE)};  // row -2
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
