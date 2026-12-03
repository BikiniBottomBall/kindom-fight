// 权威模拟的通用结果码。
//
// 旧实时 Sim 与新的六角格回合制 HexMatch 共用同一套结果类型和字符串，
// 这样服务端的回执 / 测试断言 / AI 判定不用维护两份语义。
#pragma once

#include <cstdint>

namespace kingdom_fight::rts {

enum class PlayResult : std::uint8_t {
    Ok = 0,
    NotPlaying,
    BadSlot,
    NotEnoughResources,  // 资源 / 钱包不够
    BadPlacement,
    TooManyUnits,
    TooManyBuildings,
    UnknownCard,
    Locked,
    Cooldown,
    SquadDeployed,
    SquadUnavailable,
    NoVision,
    TruceUnavailable,
    // ---- 六角格回合制新增 ----
    NotYourTurn,            // 不是当前行动方
    NoSquad,                // 兵团不存在 / 不属于该玩家
    BadTarget,              // 目标格非法（不存在、不可达、超出射程…）
    TowerLimit,             // 该家园 / 资源点已经有一座塔
    EvolutionUnavailable,   // 未解锁进化 / 该物种已选过分支
    MatchOver,              // 对局已结束
    BadCommand,             // 帧内容无法解码
};

[[nodiscard]] const char* to_string(PlayResult result);

}  // namespace kingdom_fight::rts
