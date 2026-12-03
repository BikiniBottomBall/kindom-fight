// AI 难度（实时旧模式与新六角格回合制共用）。
#pragma once

#include <cstdint>

namespace kingdom_fight::rts {

enum class AiLevel : std::uint8_t { Easy = 0, Normal, Hard };

}  // namespace kingdom_fight::rts
