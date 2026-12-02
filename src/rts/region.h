// 地区争夺战（唯一可玩模式）的权威模块。
//
// 这个文件负责三类东西，Sim 只做"战斗/运输/寻路"的既有接线：
//   1. 占领：9 个资源点的 5 秒单方占领、争夺暂停、易主毁建筑；
//   2. 经济：家园 1 领地，每点 +1 领地 / +1 AP 上限，基础与逐点时钟；
//   3. 牌库 / 进化：固定 6 张（长矛×3、弓手×3）、3 张手牌、每物种一条分支。
//
// 常量只在这里定义一次；types.h 不再保留旧的 12 张地区牌库和旧的中央增益。
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "rts/types.h"

namespace kingdom_fight::rts {

class Sim;
struct ResourceNode;
enum class PlayResult : std::uint8_t;

// ---- 固定牌库与手牌 ------------------------------------------------------
inline constexpr int kRegionDeckSize = 6;
inline constexpr int kRegionHandSize = 3;
inline constexpr int kRegionMaxSquads = kRegionDeckSize;  // 每张牌最多一支在编兵团
inline constexpr std::array<int, kRegionDeckSize> kRegionFixedDeck{
    kPrototypeSpearCard, kPrototypeArcherCard,
    kPrototypeSpearCard, kPrototypeArcherCard,
    kPrototypeSpearCard, kPrototypeArcherCard};

// ---- 时间轴 --------------------------------------------------------------
inline constexpr int kRegionNormalSeconds = 6 * 60;
inline constexpr int kRegionOvertimeSeconds = 6 * 60;
inline constexpr int kRegionOvertimeTicks = kRegionOvertimeSeconds * kTickHz;
// 地区战只有长矛与弓兵，拆建筑由这两种常规兵团完成。
inline constexpr int kRegionBuildingDamagePercent = 75;
inline constexpr int kRegionOvertimeSiegePercent = 150;
inline constexpr int kRegionCoreOrderRadius = 120;

// ---- 占领 -----------------------------------------------------------------
inline constexpr int kRegionPointRadius = 220;   // 9 个资源点（含中央）的半径
inline constexpr int kRegionHomeRadius = 320;    // 四个固定家园建造区半径
inline constexpr int kRegionCaptureTicks = 5 * kTickHz;  // 单方连续驻留 5 秒

// ---- 经济 -----------------------------------------------------------------
inline constexpr int kRegionHomeTerritory = 1;
inline constexpr int kRegionBaseApCap = 2;      // 实际上限 = 2 + 领地
inline constexpr int kRegionStartAp = 2;
inline constexpr int kRegionApBaselineTicks = 4 * kTickHz;   // 基础 +1 AP / 4 s
inline constexpr int kRegionApPointTicks = 12 * kTickHz;     // 每个点 +1 AP / 12 s
inline constexpr int kRegionEvoPointTicks = 10 * kTickHz;    // 每个点 +1 进化 / 10 s

// ---- 进化 -----------------------------------------------------------------
inline constexpr int kRegionPassiveTerritory = 2;
inline constexpr int kRegionPassiveEarned = 3;
inline constexpr int kRegionEvolutionTerritory = 2;
inline constexpr int kRegionEvolutionEarned = 7;
inline constexpr int kRegionEvolutionCost = 7;

// ---- 箭塔 -----------------------------------------------------------------
inline constexpr int kRegionArrowCost = 2;
inline constexpr int kRegionArrowTowerBuildTicks = 12 * kTickHz;

// ---- 协议版本 -------------------------------------------------------------
inline constexpr std::uint8_t kRegionSnapshotVersion = 1;
inline constexpr const char* kRegionProtocolId = "region-1";

enum class RegionUpgrade : std::uint8_t {
    SpearGuard = 0,       // 长矛守卫：+30% HP，-15% 速度
    SpearAssault = 1,     // 长矛突击：+20% 伤害，+15% 速度
    ArcherLongRange = 2,  // 弓手长射：+25% 射程
    ArcherRapidFire = 3,  // 弓手速射：-25% 攻击间隔
    Count,
};

// 0 = 长矛，1 = 弓手；-1 = 不是地区战兵团卡。
[[nodiscard]] int region_species_of_card(int card_id);
[[nodiscard]] bool region_is_region_card(int card_id);
[[nodiscard]] int region_ap_cost(int card_id);
[[nodiscard]] int region_species_of_branch(int branch);
[[nodiscard]] int region_form_of_branch(int branch);

struct RegionState {
    int territory = kRegionHomeTerritory;
    int ap = kRegionStartAp;        // 行动点：与进化资源完全独立，受 AP 上限约束
    int evolution = 0;              // 未花费进化资源：不封顶，只被进化消耗
    int earned = 0;                 // 累计获得的进化资源（决定解锁，只增不减）
    bool passive_unlocked = false;
    bool evolution_unlocked = false;
    std::uint8_t spear_form = 0;    // 0 基础 / 1 第一分支 / 2 第二分支
    std::uint8_t archer_form = 0;
    int ap_ticks = 0;               // 基础时钟累加器
    std::array<int, kRegionHandSize> hand{-1, -1, -1};
    std::vector<int> deck;          // front = 下一张
};

[[nodiscard]] int region_ap_cap(const RegionState& state);
[[nodiscard]] std::uint8_t region_unlock_flags(const RegionState& state);
[[nodiscard]] std::uint8_t region_forms_byte(const RegionState& state);
[[nodiscard]] int region_species_form(const RegionState& state, int species);

// 部署瞬间锁定的最终属性（地区战）。非地区战单位不使用这个结构。
struct RegionDeployedStats {
    int hp = 0;
    int dmg = 0;
    int atk_ticks = 0;
    int range = 0;
    int speed = 0;
};

[[nodiscard]] RegionDeployedStats region_deployed_stats(const RegionState& state, UnitType type);

// 权威地区状态机。Sim 持有一个；Region 通过 friend 访问 Sim 的战场数据。
class Region {
public:
    void reset();
    // Sim 已铺好节点 / 基地 / 玩家状态之后调用：写家园归属、固定牌库、起手、领地掩码。
    void begin(Sim& sim);
    // 每 tick：占领结算 + 经济时钟 + 粘性解锁。
    void tick(Sim& sim);

    // 兵团全灭：卡回牌堆队尾，并用牌堆补满空手牌槽。
    void on_unit_death(Sim& sim, int player, int card_id);
    // 淘汰：清空领地与经济，重建全图掩码（节点归属由 Sim 先清）。
    void on_eliminated(Sim& sim, int player);

    [[nodiscard]] const RegionState& state(int player) const;
    [[nodiscard]] RegionState& state_mut(int player);
    [[nodiscard]] int hand_card(int player, int slot) const;
    [[nodiscard]] int deck_count(int player) const;
    [[nodiscard]] int ap(int player) const;
    [[nodiscard]] int ap_cap(int player) const;

    [[nodiscard]] bool can_spend_ap(int player, int amount) const;
    void spend_ap(int player, int amount);
    // 出牌后：清空手牌槽并立刻从牌堆顶补一张（牌堆空则留 -1）。
    void consume_hand(Sim& sim, int player, int slot);

    // 进化分支：0..3。已选择同一分支返回 Ok（不重复扣费）。
    PlayResult evolve(Sim& sim, int player, int branch);
    [[nodiscard]] bool branch_selected(int player, int branch) const;

    // 资源点几何：返回包含点的己方区域（owner = player），没有则 nullptr。
    [[nodiscard]] const ResourceNode* owned_region_at(const Sim& sim, int player, int x,
                                                      int y) const;
    // 某个区域里已有的箭塔数量（含工地）。
    [[nodiscard]] int towers_in_region(const Sim& sim, int player,
                                       const ResourceNode& region) const;

private:
    void tick_capture(Sim& sim);
    void tick_economy(Sim& sim);
    void apply_capture(Sim& sim, int node_index, int new_owner);
    void destroy_structures_in(Sim& sim, int owner, const ResourceNode& region);
    void rebuild_territory(Sim& sim);
    void sync_territory_counts(Sim& sim);
    void update_gates(int player);
    void clamp_ap(int player);
    void draw_into(RegionState& state, int slot);
    void refill_hand(RegionState& state);

    std::array<RegionState, kPlayers> states_{};
};

}  // namespace kingdom_fight::rts
