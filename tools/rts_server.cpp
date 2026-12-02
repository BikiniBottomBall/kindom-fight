// RTS demo 的权威服务端：1 个真人 + 3 个 AI 的 4 人混战。
//
// 结构就是「一个 reactor + 一个 20Hz 定时器」：
//   · poller 等 IO 事件（最长等到下一个 tick）
//   · 有输入就解码、交给 Sim 校验
//   · 到点就让 3 个 AI 决策 + sim.advance()，然后把快照推给客户端
//
// 权威性：客户端只能发「我要出第几张牌、放在哪」，合法性、伤害、胜负全在这里算。
//
//   kingdom_fight_server [--port 9700] [--timeout 秒] [--no-ai]
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

#include "net/channel.h"
#include "net/poller.h"
#include "net/socket.h"
#include "rts/ai.h"
#include "rts/sim.h"
#include "rts/types.h"
#include "rts/wire.h"

namespace {

using namespace kingdom_fight;
using namespace kingdom_fight::rts;

using Clock = std::chrono::steady_clock;

constexpr auto kTickInterval = std::chrono::milliseconds(1000 / kTickHz);
// 版本戳：客户端用它确认"服务端是不是带地区扩展的新构建"。
const std::string kBuildStamp =
    std::string(kRegionProtocolId) + " " __DATE__ " " __TIME__;

[[nodiscard]] Cmd to_cmd(wire::Msg msg) { return static_cast<Cmd>(msg); }

struct Client {
    explicit Client(Socket socket) : channel(std::move(socket)) {}

    Channel channel;
    std::uint32_t next_seq = 1;
    bool in_match = false;
    int territory_version = -1;   // 上次发给这个客户端的领地掩码版本
};

struct Session {
    Sim sim;
    AiLevel ai_level = AiLevel::Normal;
    std::array<AiBrain, kPlayers> brains{};
    Alliance player_alliance = Alliance::Vanguard;
    bool in_match = false;
    bool paused = false;
    bool over_sent = false;
};

// 快速模式只是验收用的时长旋钮；默认仍是 6 分钟正常阶段 + 最多 6 分钟加时。
bool fast_mode = false;
int region_seconds = kRegionNormalSeconds;

void print_usage() {
    std::printf(
        "用法：kingdom_fight_server [--port N] [--timeout 秒] [--no-ai] [--fast]\n"
        "                            [--region] [--region-seconds 30..3600]\n"
        "                            [--ai-level easy|normal|hard]\n"
        "地区争夺是唯一可玩模式；默认即启动。--region 保留为兼容别名。\n");
}

void send(wire::Msg msg, const std::string& payload, Client& client) {
    client.channel.queue_frame(to_cmd(msg), client.next_seq++, payload);
}

void start_match(Session& session, Client& client, bool use_ai, Clock::time_point& next_tick) {
    (void)use_ai;
    static std::uint32_t match_counter = 0x1234567u;
    match_counter = match_counter * 1664525u + 1013904223u;

    MatchConfig config;
    config.prototype = true;        // 共用现有兵团/运输/快照壳
    config.region_battle = true;    // 唯一可玩模式
    config.match_seconds = fast_mode ? 180 : region_seconds;
    config.terrain_variant = static_cast<int>(match_counter % kTerrainVariants);
    config.spawn_seed = match_counter * 2654435761u + 0x9E3779B9u;

    // 玩家选一家联盟，三个 AI 分掉剩下的三家；四家数值完全一致，只有颜色不同。
    std::array<Alliance, kPlayers> factions{};
    factions[0] = session.player_alliance;
    int next = 0;
    for (int p = 1; p < kPlayers; ++p) {
        while (next == static_cast<int>(session.player_alliance)) ++next;
        factions[static_cast<std::size_t>(p)] = static_cast<Alliance>(next++);
    }

    // 固定 6 张牌库由 Sim/Region 初始化，不接受 C2S_Deck。
    const std::array<std::vector<int>, kPlayers> decks{};
    if (!session.sim.start(decks, config, factions)) {
        send(wire::Msg::S2C_Error, wire::encode_error("start failed"), client);
        return;
    }
    for (int p = 1; p < kPlayers; ++p) {
        session.brains[static_cast<std::size_t>(p)].reset(p, 0x5EEDu + static_cast<std::uint32_t>(p) * 977u);
        session.brains[static_cast<std::size_t>(p)].set_level(session.ai_level);
    }
    session.in_match = true;
    session.paused = false;
    session.over_sent = false;
    next_tick = Clock::now() + kTickInterval;

    send(wire::Msg::S2C_Map, wire::encode_map(session.sim), client);
    send(wire::Msg::S2C_MatchStart, wire::encode_match_start(session.sim, 0), client);
    send(wire::Msg::S2C_Snapshot, wire::encode_snapshot(session.sim, 0), client);
    std::printf("[rts] 地区争夺：variant=%d seed=%u nodes=%d normal=%ds build=%s\n",
                config.terrain_variant, config.spawn_seed,
                static_cast<int>(session.sim.nodes().size()), config.match_seconds,
                kBuildStamp.c_str());
    std::fflush(stdout);
}

}  // namespace

int main(int argc, char** argv) {
    int port = 9700;
    int timeout_seconds = 0;
    bool use_ai = true;
    AiLevel ai_level = AiLevel::Normal;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            port = std::atoi(argv[++i]);
        } else if (arg == "--timeout" && i + 1 < argc) {
            timeout_seconds = std::atoi(argv[++i]);
        } else if (arg == "--no-ai") {
            use_ai = false;
        } else if (arg == "--fast") {
            fast_mode = true;
        } else if (arg == "--region") {
            // 兼容别名：地区争夺本来就是唯一可玩模式。
        } else if (arg == "--region-seconds" && i + 1 < argc) {
            const std::string duration = argv[++i];
            const char* end = duration.data() + duration.size();
            const auto parsed = std::from_chars(duration.data(), end, region_seconds);
            if (parsed.ec != std::errc{} || parsed.ptr != end || region_seconds < 30 || region_seconds > 3600) {
                std::fprintf(stderr, "[rts] 地区战时限必须为 30..3600 秒\n");
                return 2;
            }
        } else if (arg == "--ai-level" && i + 1 < argc) {
            // 以前这个参数没实现，未知参数又被静默忽略 —— demo.ps1 -AiLevel hard 其实是空转，
            // 一直在跑 Normal。现在真接上，并且写错值直接报错。
            const std::string level = argv[++i];
            if (level == "easy") {
                ai_level = AiLevel::Easy;
            } else if (level == "normal") {
                ai_level = AiLevel::Normal;
            } else if (level == "hard") {
                ai_level = AiLevel::Hard;
            } else {
                std::printf("[rts] 未知 AI 难度：%s（easy / normal / hard）\n", level.c_str());
                return 2;
            }
        } else if (arg == "--help") {
            print_usage();
            return 0;
        } else {
            // 别静默吞掉拼错的参数：宁可起不来，也别让人以为参数生效了
            std::printf("[rts] 未知参数：%s\n", arg.c_str());
            print_usage();
            return 2;
        }
    }

    if (!net_init()) {
        std::printf("[rts] net_init 失败：%s\n", net_last_error().c_str());
        return 1;
    }

    Socket listener = Socket::listen_tcp("0.0.0.0", static_cast<std::uint16_t>(port), 32);
    if (!listener.valid()) {
        std::printf("[rts] 监听失败：%s\n", net_last_error().c_str());
        return 1;
    }

    auto poller = Poller::create();
    if (!poller->add(listener.handle(), kPollRead)) {
        std::printf("[rts] 注册监听 socket 失败\n");
        return 1;
    }

    std::printf("[rts] 监听 0.0.0.0:%d  poller=%s  players=%d  ai=%s\n", port, poller->name(),
                kPlayers, use_ai ? "on" : "off");
    std::fflush(stdout);

    std::unordered_map<SocketHandle, Client> clients;
    Session session;
    // 谁占了这张桌子。只有"提交卡组"的连接才会占位；端口探活/多开客户端不会。
    SocketHandle owner_handle = kInvalidSocket;

    const auto started_at = Clock::now();
    auto next_tick = Clock::now();
    session.ai_level = ai_level;
    bool running = true;

    while (running) {
        int wait_ms = 100;
        if (session.in_match && !session.paused) {
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       next_tick - Clock::now())
                                       .count();
            wait_ms = static_cast<int>(std::clamp<long long>(remaining, 0, 50));
        }

        std::vector<PollEvent> ready;
        const int ready_count = poller->wait(ready, wait_ms);
        if (ready_count < 0) {
            std::printf("[rts] poller 出错，退出\n");
            break;
        }

        for (const PollEvent& event : ready) {
            if (event.handle == listener.handle()) {
                while (true) {
                    Socket connection = listener.accept_connection();
                    if (!connection.valid()) break;

                    if (!connection.set_no_delay(true)) {
                        std::printf("[rts] 设置 TCP_NODELAY 失败（不影响功能）\n");
                    }
                    const SocketHandle handle = connection.handle();
                    poller->add(handle, kPollRead);
                    auto inserted = clients.emplace(handle, Client(std::move(connection)));
                    Client& client = inserted.first->second;

                    send(wire::Msg::S2C_Welcome,
                         wire::encode_welcome(0, use_ai ? kPlayers - 1 : 0, 1, kBuildStamp, true,
                                              true),
                         client);
                    std::printf("[rts] build=%s\n", kBuildStamp.c_str());
                    send(wire::Msg::S2C_CardPool, wire::encode_card_pool(true, true), client);
                    send(wire::Msg::S2C_UnitTable, wire::encode_unit_table(), client);
                    std::printf("[rts] 客户端接入 (fd=%lld)\n", static_cast<long long>(handle));
                    std::fflush(stdout);
                }
                // 新连接刚排进去的 Welcome / CardPool 必须立刻刷出去，
                // 否则客户端在等服务端、服务端在等客户端。
                for (auto& entry : clients) entry.second.channel.flush();
                continue;
            }

            const auto it = clients.find(event.handle);
            if (it == clients.end()) continue;
            Client& client = it->second;

            if ((event.flags & kPollRead) != 0) {
                std::vector<Frame> frames;
                if (!client.channel.read_frames(frames)) {
                    std::printf("[rts] 连接断开 (fd=%lld)\n",
                                static_cast<long long>(event.handle));
                    std::fflush(stdout);
                    if (client.in_match) session.in_match = false;
                    if (owner_handle == event.handle) owner_handle = kInvalidSocket;
                    poller->remove(event.handle);
                    clients.erase(it);
                    continue;
                }

                for (const Frame& frame : frames) {
                    const auto msg = static_cast<wire::Msg>(frame.cmd);
                    // 一张桌子只认占位的那个连接：别的客户端不能改共享 Session。
                    if (owner_handle != kInvalidSocket && owner_handle != event.handle &&
                        msg != wire::Msg::C2S_PrototypeStart) {
                        send(wire::Msg::S2C_Error, wire::encode_error("table busy, try later"),
                             client);
                        continue;
                    }
                    if (session.in_match && session.paused && msg != wire::Msg::C2S_SetPause &&
                        msg != wire::Msg::C2S_Rematch) {
                        send(wire::Msg::S2C_Error, wire::encode_error("match paused"), client);
                        continue;
                    }
                    switch (msg) {
                        case wire::Msg::C2S_Deck: {
                            // 地区争夺使用固定 6 张牌库；旧构筑命令不得开启新对局。
                            send(wire::Msg::S2C_Error,
                                 wire::encode_error("deck not required in region match"), client);
                            break;
                        }
                        case wire::Msg::C2S_PrototypeStart: {
                            // C2S_Start：u8 alliance。旧客户端可能仍附带有序牌库
                            // (u8 count + u16×count)；可以容忍但完全忽略，服务端固定发 6 张。
                            if (frame.payload.empty()) {
                                send(wire::Msg::S2C_Error, wire::encode_error("bad start"), client);
                                break;
                            }
                            const auto alliance = static_cast<std::uint8_t>(frame.payload[0]);
                            if (alliance >= static_cast<std::uint8_t>(Alliance::Count)) {
                                send(wire::Msg::S2C_Error, wire::encode_error("bad alliance"), client);
                                break;
                            }
                            if (owner_handle != kInvalidSocket) {
                                send(wire::Msg::S2C_Error, wire::encode_error("table busy, try later"), client);
                                break;
                            }
                            session.player_alliance = static_cast<Alliance>(alliance);
                            client.in_match = true;
                            owner_handle = event.handle;
                            start_match(session, client, use_ai, next_tick);
                            break;
                        }
                        case wire::Msg::C2S_SetPause: {
                            if (owner_handle != event.handle || !session.in_match) {
                                send(wire::Msg::S2C_Error, wire::encode_error("pause unavailable"), client);
                                break;
                            }
                            if (frame.payload.size() != 1 ||
                                (frame.payload[0] != '\0' && frame.payload[0] != '\1')) {
                                send(wire::Msg::S2C_Error, wire::encode_error("bad pause"), client);
                                break;
                            }
                            const bool paused = frame.payload[0] == '\1';
                            if (session.paused && !paused) {
                                // 从下一帧继续，暂停期间流逝的时间不补算。
                                next_tick = Clock::now() + kTickInterval;
                            }
                            session.paused = paused;
                            send(wire::Msg::S2C_PauseState, frame.payload, client);
                            break;
                        }
                        case wire::Msg::C2S_Play: {
                            int slot = 0;
                            int x = 0;
                            int y = 0;
                            if (!wire::decode_play(frame.payload, slot, x, y)) {
                                send(wire::Msg::S2C_Error, wire::encode_error("bad play"), client);
                                break;
                            }
                            const PlayResult result = session.sim.play_card(0, slot, x, y);
                            send(wire::Msg::S2C_PlayAck, wire::encode_play_ack(slot, result),
                                 client);
                            break;
                        }
                        case wire::Msg::C2S_Rematch: {
                            if (!client.in_match) break;
                            start_match(session, client, use_ai, next_tick);
                            std::printf("[rts] 再来一局\n");
                            std::fflush(stdout);
                            break;
                        }
                        // ---- 旧工具栏 / 原型命令：地区战一律拒绝，不改变新对局 ----
                        case wire::Msg::C2S_SetUnit:
                            send(wire::Msg::S2C_SetUnitAck,
                                 wire::encode_hq_ack(PlayResult::Locked), client);
                            break;
                        case wire::Msg::C2S_SetRally:
                            send(wire::Msg::S2C_SetRallyAck,
                                 wire::encode_hq_ack(PlayResult::Locked), client);
                            break;
                        case wire::Msg::C2S_BuildTower:
                            send(wire::Msg::S2C_BuildTowerAck,
                                 wire::encode_hq_ack(PlayResult::Locked), client);
                            break;
                        case wire::Msg::C2S_BuildBarracks:
                            send(wire::Msg::S2C_BuildBarracksAck,
                                 wire::encode_hq_ack(PlayResult::Locked), client);
                            break;
                        case wire::Msg::C2S_PrototypeTruce:
                            send(wire::Msg::S2C_PrototypeTruceAck,
                                 wire::encode_hq_ack(PlayResult::Locked), client);
                            break;
                        case wire::Msg::C2S_Discard:
                            send(wire::Msg::S2C_DiscardAck,
                                 wire::encode_play_ack(0, PlayResult::Locked), client);
                            break;
                        case wire::Msg::C2S_Hq:
                            send(wire::Msg::S2C_HqAck,
                                 wire::encode_hq_ack(PlayResult::Locked), client);
                            break;
                        case wire::Msg::C2S_SquadOrder: {
                            int x = 0;
                            int y = 0;
                            if (frame.payload.size() != 6 ||
                                !wire::decode_hq(frame.payload.substr(2), x, y)) {
                                send(wire::Msg::S2C_Error, wire::encode_error("bad squad order"), client);
                                break;
                            }
                            const int slot = static_cast<std::uint8_t>(frame.payload[0]);
                            const auto order = static_cast<SquadOrder>(static_cast<std::uint8_t>(frame.payload[1]));
                            const PlayResult result =
                                session.sim.order_prototype_squad(0, slot, order, x, y);
                            send(wire::Msg::S2C_SquadOrderAck, wire::encode_hq_ack(result), client);
                            break;
                        }
                        case wire::Msg::C2S_PrototypeBuild: {
                            int x = 0;
                            int y = 0;
                            if (frame.payload.size() != 5 ||
                                !wire::decode_hq(frame.payload.substr(1), x, y)) {
                                send(wire::Msg::S2C_Error, wire::encode_error("bad support build"), client);
                                break;
                            }
                            const auto build = static_cast<PrototypeBuild>(
                                static_cast<std::uint8_t>(frame.payload[0]));
                            const PlayResult result =
                                session.sim.build_prototype_support(0, build, x, y);
                            send(wire::Msg::S2C_PrototypeBuildAck, wire::encode_hq_ack(result),
                                 client);
                            break;
                        }
                        case wire::Msg::C2S_Repair: {
                            int kind = 0;
                            int index = 0;
                            if (!wire::decode_demolish(frame.payload, kind, index)) {
                                send(wire::Msg::S2C_Error, wire::encode_error("bad repair"), client);
                                break;
                            }
                            send(wire::Msg::S2C_RepairAck,
                                 wire::encode_demolish_ack(kind, index, PlayResult::Locked),
                                 client);
                            break;
                        }
                        case wire::Msg::C2S_Upgrade: {
                            if (frame.payload.size() < 1) {
                                send(wire::Msg::S2C_Error, wire::encode_error("bad upgrade"), client);
                                break;
                            }
                            // 地区战：一个字节 = 进化分支 0..3。
                            const int branch = static_cast<std::uint8_t>(frame.payload[0]);
                            const PlayResult result = session.sim.upgrade(0, branch);
                            const int taken =
                                session.sim.region().branch_selected(0, branch) ? 1 : 0;
                            send(wire::Msg::S2C_UpgradeAck,
                                 wire::encode_upgrade_ack(branch, taken, result), client);
                            break;
                        }
                        case wire::Msg::C2S_Demolish: {
                            int kind = 0;
                            int index = 0;
                            if (!wire::decode_demolish(frame.payload, kind, index)) {
                                send(wire::Msg::S2C_Error, wire::encode_error("bad demolish"), client);
                                break;
                            }
                            send(wire::Msg::S2C_DemolishAck,
                                 wire::encode_demolish_ack(kind, index, PlayResult::Locked),
                                 client);
                            break;
                        }
                        default:
                            break;
                    }
                }
            }

            if (!client.channel.flush()) {
                if (client.in_match) session.in_match = false;
                if (owner_handle == event.handle) owner_handle = kInvalidSocket;
                poller->remove(event.handle);
                clients.erase(it);
            }
        }

        // ---- 定时推进模拟 ---------------------------------------------------
        if (session.in_match && !session.paused) {
            const auto now = Clock::now();
            int steps = 0;
            while (now >= next_tick && steps < 3) {
                if (use_ai) {
                    for (int p = 1; p < kPlayers; ++p) {
                        session.brains[static_cast<std::size_t>(p)].update(session.sim);
                    }
                }
                session.sim.advance();
                next_tick += kTickInterval;
                ++steps;
            }
            if (now > next_tick + std::chrono::milliseconds(250)) {
                next_tick = now + kTickInterval;
            }

            if (steps > 0) {
                for (auto& entry : clients) {
                    if (!entry.second.in_match) continue;
                    send(wire::Msg::S2C_Snapshot, wire::encode_snapshot(session.sim, 0),
                         entry.second);
                    // 领地掩码：版本变了才发（开局 / 每次抢到片区都会变）
                    const int mask_version = session.sim.territory_version(0);
                    if (entry.second.territory_version != mask_version) {
                        entry.second.territory_version = mask_version;
                        send(wire::Msg::S2C_Territory, wire::encode_territory(session.sim, 0),
                             entry.second);
                    }
                    entry.second.channel.flush();
                }
            }

            if (session.sim.phase() == MatchPhase::Finished && !session.over_sent) {
                session.over_sent = true;
                session.in_match = false;
                for (auto& entry : clients) {
                    if (!entry.second.in_match) continue;
                    send(wire::Msg::S2C_MatchOver, wire::encode_match_over(session.sim),
                         entry.second);
                    entry.second.channel.flush();
                }
                std::printf("[rts] 对局结束：胜者 %d（%s），用了 %.1f 秒\n", session.sim.winner(),
                            to_string(session.sim.reason()), session.sim.tick() / 20.0);
                std::fflush(stdout);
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

    std::printf("[rts] 退出\n");
    return 0;
}
