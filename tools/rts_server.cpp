// 六角格回合制 demo 的权威服务端：1 个真人 + 3 个 AI。
//
// 与旧实时模式的区别：没有 tick 定时器。服务端只在客户端指令或 AI 回合推进时
// 改变状态，因此玩法不依赖墙钟；AI 以紧凑批次连续行动（每个成功动作都推快照）。
//
//   kingdom_fight_server [--port 9700] [--timeout 秒] [--no-ai]
//                        [--ai-level easy|normal|hard] [--seed N]
//                        [--rounds 16] [--overtime-rounds 8] [--fast]
//                        [--region] [--region-seconds N]   (旧参数兼容、忽略)
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

#include "net/channel.h"
#include "net/poller.h"
#include "net/socket.h"
#include "rts/ai_level.h"
#include "rts/hex_ai.h"
#include "rts/hex_match.h"
#include "rts/hex_wire.h"
#include "rts/play_result.h"
#include "rts/wire.h"

namespace {

using namespace kingdom_fight;
using namespace kingdom_fight::rts;
using Clock = std::chrono::steady_clock;
using RtsMsg = kingdom_fight::rts::wire::Msg;

const std::string kBuildStamp = std::string(hex::wire::kProtocolId) + " " __DATE__ " " __TIME__;

[[nodiscard]] Cmd to_cmd(RtsMsg msg) { return static_cast<Cmd>(msg); }

struct Client {
    explicit Client(Socket socket) : channel(std::move(socket)) {}
    Channel channel;
    std::uint32_t next_seq = 1;
    bool in_match = false;
};

struct Session {
    hex::HexMatch match;
    std::array<hex::HexAi, hex::kHexPlayers> brains{};
    int color0 = 0;
    bool in_match = false;
    std::uint32_t seed_base = 0x9E3779B9u;
    std::uint32_t match_index = 0;
};

bool use_ai = true;
AiLevel ai_level = AiLevel::Normal;
int normal_rounds = hex::kHexNormalRounds;
int overtime_rounds = hex::kHexOvertimeRounds;
bool fast_mode = false;
bool rounds_explicit = false;
bool seed_explicit = false;
std::uint32_t seed_base = 0;

void print_usage() {
    std::printf(
        "Usage: kingdom_fight_server [--port N] [--timeout SEC] [--no-ai]\n"
        "                            [--ai-level easy|normal|hard] [--seed N]\n"
        "                            [--rounds N] [--overtime-rounds N] [--fast]\n"
        "  default: 16 normal rounds + 8 overtime rounds, 33x25 odd-r hex map,\n"
        "  WELCOME mode byte 3 (build hex-1).\n"
        "  --no-ai auto-passes non-human turns (for TCP smoke tests).\n"
        "  --fast sets 4 normal + 2 overtime rounds (only when --rounds is absent).\n");
}

void send(RtsMsg msg, const std::string& payload, Client& client) {
    client.channel.queue_frame(to_cmd(msg), client.next_seq++, payload);
}

void send_error(Client& client, const std::string& message) {
    send(RtsMsg::S2C_Error, kingdom_fight::rts::wire::encode_error(message), client);
}

void send_snapshot(const Session& session, Client& client) {
    send(RtsMsg::S2C_Snapshot, hex::wire::encode_snapshot_json(session.match, 0), client);
}

void send_map_and_snapshot(const Session& session, Client& client) {
    send(RtsMsg::S2C_Map, hex::wire::encode_map_json(session.match), client);
    send_snapshot(session, client);
}

// AI 连续行动，直到交回真人（seat 0）或对局结束。--no-ai 时每个非真人回合直接结束。
void pump_ai(Session& session, Client& client, bool use_ai_flag) {
    int guard = 0;
    while (session.in_match && !session.match.finished()) {
        const int active = session.match.active();
        if (active <= 0) break;  // -1 = 已结束；0 = 真人行动
        if (++guard > 256) {
            // 单次事件里只跑一批，交回主循环；下一轮继续，避免真人被提前淘汰后
            // 剩余 AI 回合永久停住。--no-ai 的快速自动通过同样受益。
            std::printf("[rts] AI batch paused at %d actions, resuming next turn\n", guard);
            std::fflush(stdout);
            return;
        }
        bool acted = false;
        if (use_ai_flag) {
            acted = session.brains[static_cast<std::size_t>(active)].step(session.match);
        }
        if (!acted) {
            const PlayResult result = session.match.end_turn(active);
            if (result != PlayResult::Ok) {
                std::printf("[rts] AI end_turn failed: %s\n", to_string(result));
                std::fflush(stdout);
                break;
            }
        }
        send_snapshot(session, client);
    }
}

void configure_brains(Session& session) {
    for (int seat = 0; seat < hex::kHexPlayers; ++seat) {
        session.brains[static_cast<std::size_t>(seat)].reset(seat, ai_level);
    }
}

bool start_match(Session& session, Client& client, int color0) {
    hex::HexConfig config;
    config.seed = session.seed_base + session.match_index * 0x9E3779B9u;
    config.normal_rounds = normal_rounds;
    config.overtime_rounds = overtime_rounds;
    session.match_index += 1;
    if (!session.match.start(config, color0)) {
        send_error(client, "start failed");
        return false;
    }
    session.color0 = color0;
    session.in_match = true;
    client.in_match = true;
    configure_brains(session);

    send_map_and_snapshot(session, client);
    std::printf(
        "[rts] match start: color=%d seed=%u rounds=%d+%d order=[%d,%d,%d,%d]\n", color0,
        config.seed, config.normal_rounds, config.overtime_rounds,
        session.match.order()[0], session.match.order()[1], session.match.order()[2],
        session.match.order()[3]);
    std::fflush(stdout);
    pump_ai(session, client, use_ai);
    return true;
}

[[nodiscard]] bool parse_uint32(const char* text, std::uint32_t& out) {
    const char* begin = text;
    const char* end = text + std::char_traits<char>::length(text);
    const auto parsed = std::from_chars(begin, end, out);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

[[nodiscard]] bool parse_int(const char* text, int& out) {
    const char* begin = text;
    const char* end = text + std::char_traits<char>::length(text);
    const auto parsed = std::from_chars(begin, end, out);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

}  // namespace

int main(int argc, char** argv) {
    int port = 9700;
    int timeout_seconds = 0;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            port = std::atoi(argv[++i]);
        } else if (arg == "--timeout" && i + 1 < argc) {
            timeout_seconds = std::atoi(argv[++i]);
        } else if (arg == "--no-ai") {
            use_ai = false;
        } else if (arg == "--ai-level" && i + 1 < argc) {
            const std::string level = argv[++i];
            if (level == "easy") {
                ai_level = AiLevel::Easy;
            } else if (level == "normal") {
                ai_level = AiLevel::Normal;
            } else if (level == "hard") {
                ai_level = AiLevel::Hard;
            } else {
                std::printf("[rts] unknown AI level: %s (easy / normal / hard)\n",
                            level.c_str());
                return 2;
            }
        } else if (arg == "--seed" && i + 1 < argc) {
            if (!parse_uint32(argv[++i], seed_base)) {
                std::printf("[rts] bad --seed value\n");
                return 2;
            }
            seed_explicit = true;
        } else if (arg == "--rounds" && i + 1 < argc) {
            if (!parse_int(argv[++i], normal_rounds) || normal_rounds < 1 ||
                normal_rounds > 100) {
                std::printf("[rts] --rounds must be 1..100\n");
                return 2;
            }
            rounds_explicit = true;
        } else if (arg == "--overtime-rounds" && i + 1 < argc) {
            if (!parse_int(argv[++i], overtime_rounds) || overtime_rounds < 0 ||
                overtime_rounds > 100) {
                std::printf("[rts] --overtime-rounds must be 0..100\n");
                return 2;
            }
        } else if (arg == "--fast") {
            fast_mode = true;
        } else if (arg == "--region") {
            // 旧开关：六角格模式是默认且唯一入口。
        } else if (arg == "--region-seconds" && i + 1 < argc) {
            ++i;  // 旧参数：接受但忽略，避免旧 launcher 直接起不来。
        } else if (arg == "--hex") {
            // 兼容别名。
        } else if (arg == "--help") {
            print_usage();
            return 0;
        } else {
            std::printf("[rts] unknown argument: %s\n", arg.c_str());
            print_usage();
            return 2;
        }
    }

    if (fast_mode && !rounds_explicit) {
        normal_rounds = 4;
        overtime_rounds = 2;
    }
    if (normal_rounds < 1 || overtime_rounds < 0) {
        std::printf("[rts] invalid round configuration\n");
        return 2;
    }
    if (!seed_explicit) {
        seed_base = static_cast<std::uint32_t>(
            Clock::now().time_since_epoch().count() & 0xFFFFFFFFu);
    }
    if (seed_base == 0) seed_base = 0x9E3779B9u;

    if (!net_init()) {
        std::printf("[rts] net_init failed: %s\n", net_last_error().c_str());
        return 1;
    }

    Socket listener = Socket::listen_tcp("0.0.0.0", static_cast<std::uint16_t>(port), 32);
    if (!listener.valid()) {
        std::printf("[rts] listen failed: %s\n", net_last_error().c_str());
        return 1;
    }

    auto poller = Poller::create();
    if (!poller->add(listener.handle(), kPollRead)) {
        std::printf("[rts] failed to register listener\n");
        return 1;
    }

    std::printf("[rts] ========================================================\n");
    std::printf("[rts]  HEX TURN SERVER  mode=3  build=%s\n", kBuildStamp.c_str());
    std::printf("[rts]  map=33x25 odd-r  rounds=%d+%d  ai=%s\n", normal_rounds,
                overtime_rounds, use_ai ? "on" : "off");
    std::printf("[rts]  clients must see WELCOME mode byte 3; other modes = stale build\n");
    std::printf("[rts]  AI turns run as compact batches; gameplay never depends on wall clock\n");
    std::printf("[rts] ========================================================\n");
    std::fflush(stdout);

    std::unordered_map<SocketHandle, Client> clients;
    Session session;
    session.seed_base = seed_base;
    SocketHandle owner_handle = kInvalidSocket;

    const auto started_at = Clock::now();
    bool running = true;

    while (running) {
        std::vector<PollEvent> ready;
        const int ready_count = poller->wait(ready, 100);
        if (ready_count < 0) {
            std::printf("[rts] poller error, exiting\n");
            break;
        }

        for (const PollEvent& event : ready) {
            if (event.handle == listener.handle()) {
                while (true) {
                    Socket connection = listener.accept_connection();
                    if (!connection.valid()) break;
                    if (!connection.set_no_delay(true)) {
                        std::printf("[rts] TCP_NODELAY failed (not fatal)\n");
                    }
                    const SocketHandle handle = connection.handle();
                    poller->add(handle, kPollRead);
                    auto inserted = clients.emplace(handle, Client(std::move(connection)));
                    Client& client = inserted.first->second;
                    send(RtsMsg::S2C_Welcome,
                         hex::wire::encode_welcome(kBuildStamp, use_ai ? 3 : 0, 1), client);
                    std::printf("[rts] client connected (fd=%lld) welcome mode=3 build=%s\n",
                                static_cast<long long>(handle), kBuildStamp.c_str());
                    std::fflush(stdout);
                }
                for (auto& entry : clients) entry.second.channel.flush();
                continue;
            }

            const auto it = clients.find(event.handle);
            if (it == clients.end()) continue;
            Client& client = it->second;

            if ((event.flags & kPollRead) != 0) {
                std::vector<Frame> frames;
                if (!client.channel.read_frames(frames)) {
                    std::printf("[rts] client disconnected (fd=%lld)\n",
                                static_cast<long long>(event.handle));
                    std::fflush(stdout);
                    if (owner_handle == event.handle) {
                        owner_handle = kInvalidSocket;
                        session.in_match = false;
                    }
                    poller->remove(event.handle);
                    clients.erase(it);
                    continue;
                }

                for (const Frame& frame : frames) {
                    const auto msg = static_cast<RtsMsg>(frame.cmd);
                    const bool owner = owner_handle == kInvalidSocket || owner_handle == event.handle;

                    if (msg == RtsMsg::C2S_PrototypeStart) {  // 132 Start
                        if (!owner) {
                            send_error(client, "table busy, try later");
                            break;
                        }
                        if (frame.payload.size() != 1) {
                            send_error(client, "bad start");
                            break;
                        }
                        const int color = static_cast<unsigned char>(frame.payload[0]);
                        if (color < 0 || color >= hex::kHexPlayers) {
                            send_error(client, "bad color");
                            break;
                        }
                        if (session.in_match && !session.match.finished()) {
                            send_error(client, "match in progress");
                            break;
                        }
                        owner_handle = event.handle;
                        client.in_match = true;
                        start_match(session, client, color);
                        break;
                    }

                    if (msg == RtsMsg::C2S_Rematch) {  // 109
                        if (owner_handle != event.handle || !session.in_match) {
                            send_error(client, "no match to rematch");
                            break;
                        }
                        if (!frame.payload.empty()) {
                            send_error(client, "bad rematch");
                            break;
                        }
                        start_match(session, client, session.color0);
                        break;
                    }

                    // 其余指令只认占桌者，并且必须有一局进行中的对局。
                    if (owner_handle != event.handle) {
                        send_error(client, "table busy, try later");
                        break;
                    }
                    if (!session.in_match) {
                        send_error(client, "no match");
                        break;
                    }

                    const auto reject_bad = [&](const char* why) {
                        (void)why;
                        send(RtsMsg::S2C_ActionAck,
                             hex::wire::encode_action_reply(
                                 static_cast<std::uint16_t>(frame.cmd), PlayResult::BadCommand),
                             client);
                    };

                    switch (msg) {
                        case RtsMsg::C2S_Play: {  // 105 Deploy
                            int slot = 0;
                            int col = 0;
                            int row = 0;
                            if (!hex::wire::decode_deploy(frame.payload, slot, col, row)) {
                                reject_bad("bad deploy");
                                break;
                            }
                            const PlayResult result = session.match.deploy(
                                0, slot, hex::offset_to_axial(col, row));
                            send(RtsMsg::S2C_ActionAck,
                                 hex::wire::encode_action_reply(
                                     static_cast<std::uint16_t>(frame.cmd), result),
                                 client);
                            if (result == PlayResult::Ok) send_snapshot(session, client);
                            break;
                        }
                        case RtsMsg::C2S_BuildTower: {  // 123 BuildArrow
                            int col = 0;
                            int row = 0;
                            if (!hex::wire::decode_build_arrow(frame.payload, col, row)) {
                                reject_bad("bad build");
                                break;
                            }
                            const PlayResult result = session.match.build_arrow(
                                0, hex::offset_to_axial(col, row));
                            send(RtsMsg::S2C_ActionAck,
                                 hex::wire::encode_action_reply(
                                     static_cast<std::uint16_t>(frame.cmd), result),
                                 client);
                            if (result == PlayResult::Ok) send_snapshot(session, client);
                            break;
                        }
                        case RtsMsg::C2S_Upgrade: {  // 116 Evolve
                            int branch = 0;
                            if (!hex::wire::decode_evolve(frame.payload, branch)) {
                                reject_bad("bad evolve");
                                break;
                            }
                            const PlayResult result = session.match.evolve(0, branch);
                            send(RtsMsg::S2C_ActionAck,
                                 hex::wire::encode_action_reply(
                                     static_cast<std::uint16_t>(frame.cmd), result),
                                 client);
                            if (result == PlayResult::Ok) send_snapshot(session, client);
                            break;
                        }
                        case RtsMsg::C2S_EndTurn: {  // 141
                            if (!frame.payload.empty()) {
                                reject_bad("bad end turn");
                                break;
                            }
                            const PlayResult result = session.match.end_turn(0);
                            send(RtsMsg::S2C_ActionAck,
                                 hex::wire::encode_action_reply(
                                     static_cast<std::uint16_t>(frame.cmd), result),
                                 client);
                            if (result == PlayResult::Ok) {
                                send_snapshot(session, client);
                                pump_ai(session, client, use_ai);
                            }
                            break;
                        }
                        case RtsMsg::C2S_Move: {  // 142
                            std::uint16_t squad_id = 0;
                            int col = 0;
                            int row = 0;
                            if (!hex::wire::decode_move(frame.payload, squad_id, col, row)) {
                                reject_bad("bad move");
                                break;
                            }
                            const PlayResult result = session.match.move_squad(
                                0, squad_id, hex::offset_to_axial(col, row));
                            send(RtsMsg::S2C_ActionAck,
                                 hex::wire::encode_action_reply(
                                     static_cast<std::uint16_t>(frame.cmd), result),
                                 client);
                            if (result == PlayResult::Ok) send_snapshot(session, client);
                            break;
                        }
                        case RtsMsg::C2S_Attack: {  // 143
                            std::uint16_t squad_id = 0;
                            int col = 0;
                            int row = 0;
                            if (!hex::wire::decode_attack(frame.payload, squad_id, col, row)) {
                                reject_bad("bad attack");
                                break;
                            }
                            const PlayResult result = session.match.attack(
                                0, squad_id, hex::offset_to_axial(col, row));
                            send(RtsMsg::S2C_ActionAck,
                                 hex::wire::encode_action_reply(
                                     static_cast<std::uint16_t>(frame.cmd), result),
                                 client);
                            if (result == PlayResult::Ok) send_snapshot(session, client);
                            break;
                        }
                        case RtsMsg::C2S_Deck:
                            send_error(client, "deck not required in hex match");
                            break;
                        case RtsMsg::C2S_Discard: {  // 120 旧弃牌入口
                            if (frame.payload.size() != 1) {
                                reject_bad("bad discard");
                                break;
                            }
                            const int slot = static_cast<unsigned char>(frame.payload[0]);
                            const PlayResult result = session.match.discard(0, slot);
                            send(RtsMsg::S2C_ActionAck,
                                 hex::wire::encode_action_reply(
                                     static_cast<std::uint16_t>(frame.cmd), result),
                                 client);
                            if (result == PlayResult::Ok) send_snapshot(session, client);
                            break;
                        }
                        case RtsMsg::C2S_HexCommand: {  // 145 固定宽度子命令
                            hex::wire::HexCommand command;
                            if (!hex::wire::decode_hex_command(frame.payload, command)) {
                                reject_bad("bad hex command");
                                break;
                            }
                            PlayResult result = PlayResult::BadCommand;
                            switch (command.subcommand) {
                                case 1:
                                    result = session.match.build(
                                        0, command.kind,
                                        hex::offset_to_axial(command.col, command.row));
                                    break;
                                case 2:
                                    result = session.match.choose_production(
                                        0, command.building_id, command.card);
                                    break;
                                case 3:
                                    result = session.match.demolish(0, command.building_id);
                                    break;
                                case 4:
                                    result = session.match.discard(0, command.slot);
                                    break;
                                case 5:
                                    result = session.match.start_evolution(
                                        0, command.building_id, command.branch);
                                    break;
                                default:
                                    result = PlayResult::BadCommand;
                                    break;
                            }
                            send(RtsMsg::S2C_ActionAck,
                                 hex::wire::encode_action_reply(
                                     static_cast<std::uint16_t>(frame.cmd), result),
                                 client);
                            if (result == PlayResult::Ok) send_snapshot(session, client);
                            break;
                        }
                        default:
                            send_error(client, "unsupported command in hex mode 3");
                            break;
                    }
                }
            }

            if (!client.channel.flush()) {
                if (owner_handle == event.handle) {
                    owner_handle = kInvalidSocket;
                    session.in_match = false;
                }
                poller->remove(event.handle);
                clients.erase(it);
            }
        }

        // 上一批 AI 动作可能因批次上限而暂停；只要还轮到 AI，就在下一轮主循环继续。
        if (session.in_match && !session.match.finished() &&
            owner_handle != kInvalidSocket) {
            const auto owner_it = clients.find(owner_handle);
            if (owner_it != clients.end() && session.match.active() > 0) {
                pump_ai(session, owner_it->second, use_ai);
                if (!owner_it->second.channel.flush()) {
                    session.in_match = false;
                    owner_handle = kInvalidSocket;
                    poller->remove(owner_it->first);
                    clients.erase(owner_it);
                }
            }
        }

        for (auto& entry : clients) {
            const std::uint32_t interests =
                entry.second.channel.has_pending_write() ? (kPollRead | kPollWrite) : kPollRead;
            poller->modify(entry.first, interests);
        }

        if (timeout_seconds > 0) {
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - started_at);
            if (elapsed.count() >= timeout_seconds) running = false;
        }
    }

    std::printf("[rts] exit\n");
    return 0;
}
