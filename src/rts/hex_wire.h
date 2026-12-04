// mode 3（六角格回合制）的线协议编码。
//
// 帧壳仍是 net/protocol 的 13 字节大端头；这里只决定 payload：
//   101 WELCOME：二进制字段与旧版一致到 build stamp，末尾追加 mode byte 3；
//   111 S2C_Map / 106 S2C_Snapshot：UTF-8 JSON；
//   144 ActionAck：UTF-8 JSON {"command":..,"result":..,"message":".."}。
// 命令 payload 仍是大端整数。
#pragma once

#include <cstdint>
#include <string>

#include "rts/hex_match.h"

namespace kingdom_fight::rts::hex::wire {

inline constexpr std::uint8_t kWelcomeMode = 3;
inline constexpr const char* kProtocolId = "hex-1";

[[nodiscard]] std::string encode_welcome(const std::string& build_stamp, int ai_players,
                                         int human_players);
[[nodiscard]] std::string encode_map_json(const HexMatch& match);
[[nodiscard]] std::string encode_snapshot_json(const HexMatch& match, int viewer);
[[nodiscard]] std::string encode_action_reply(std::uint16_t command, PlayResult result);

// 客户端命令解码（大端）。失败时返回 false，且不改动输出参数。
[[nodiscard]] bool decode_deploy(const std::string& payload, int& slot, int& col, int& row);
[[nodiscard]] bool decode_build_arrow(const std::string& payload, int& col, int& row);
[[nodiscard]] bool decode_evolve(const std::string& payload, int& branch);
[[nodiscard]] bool decode_move(const std::string& payload, std::uint16_t& squad_id, int& col,
                               int& row);
[[nodiscard]] bool decode_attack(const std::string& payload, std::uint16_t& squad_id, int& col,
                                 int& row);

// ---- C2S 145：固定宽度子命令 ----------------------------------------------
// 子命令字节后紧跟字段，总长度固定；多一字节 / 少一字节都算坏包。
//   1 build            u8 kind, i16 col, i16 row
//   2 choose production u16 building id, u8 card id
//   3 demolish         u16 building id
//   4 discard          u8 slot
//   5 start evolution  u16 building id, u8 branch id
struct HexCommand {
    int subcommand = 0;
    int kind = 0;
    int col = 0;
    int row = 0;
    std::uint16_t building_id = 0;
    int card = -1;
    int slot = -1;
    int branch = 0;
};

[[nodiscard]] bool decode_hex_command(const std::string& payload, HexCommand& out);

}  // namespace kingdom_fight::rts::hex::wire
