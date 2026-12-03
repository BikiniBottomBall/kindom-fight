// 六角格回合制的服务端 AI。
//
// 只通过 HexMatch 的公开合法指令行动（deploy / build_arrow / evolve / move_squad /
// attack），所以和真人走同一套校验与经济，不存在“AI 特供”路径。
// 决策是确定性的：同一局面 + 同一难度 = 同一手。
#pragma once

#include <cstdint>
#include <vector>

#include "rts/ai_level.h"
#include "rts/hex_match.h"

namespace kingdom_fight::rts::hex {

class HexAi {
public:
    void reset(int seat, AiLevel level);

    // 行动一步（最多一个成功指令）。返回 false 表示这一步没有更多可做的事，
    // 调用方应替它结束回合。
    [[nodiscard]] bool step(HexMatch& match);

    [[nodiscard]] int seat() const { return seat_; }

private:
    void begin_turn_if_needed(const HexMatch& match);
    [[nodiscard]] bool try_evolve(HexMatch& match);
    [[nodiscard]] bool try_attack(HexMatch& match);
    [[nodiscard]] bool finish_post_attack_move(HexMatch& match);
    [[nodiscard]] bool try_deploy(HexMatch& match);
    [[nodiscard]] bool try_build(HexMatch& match);
    [[nodiscard]] bool try_move(HexMatch& match);

    [[nodiscard]] Axial objective_for(const HexMatch& match, const HexSquad& squad) const;
    [[nodiscard]] Axial nearest_enemy_core(const HexMatch& match, Axial from) const;
    [[nodiscard]] Axial nearest_capture_site(const HexMatch& match, Axial from) const;
    [[nodiscard]] bool should_hold_capture(const HexMatch& match, const HexSquad& squad) const;
    [[nodiscard]] bool attempted(std::uint16_t id) const;
    void mark_attempted(std::uint16_t id);
    [[nodiscard]] int deploy_limit() const;
    [[nodiscard]] int attack_priority(const HexMatch& match, const HexSquad& squad,
                                      Axial target) const;
    [[nodiscard]] bool move_toward_objective(HexMatch& match, const HexSquad& squad,
                                             Axial objective, bool reserve_for_attack);
    [[nodiscard]] bool hostile_near(const HexMatch& match, Axial cell, int radius) const;

    int seat_ = 1;
    AiLevel level_ = AiLevel::Normal;
    int last_round_ = -1;
    int last_seat_ = -1;
    int deployed_ = 0;
    int steps_this_turn_ = 0;
    bool built_ = false;
    bool evolved_ = false;
    std::uint16_t pending_move_squad_ = 0;
    std::vector<std::uint16_t> attempted_;
};

}  // namespace kingdom_fight::rts::hex
