// 六角格回合制对局内核（服务端权威）。
//
// 这是 Godot 客户端当前使用的唯一可玩模式：
//   · 33×25 的 odd-r（odd rows shifted right）尖顶六边形地图；
//   · 4 个等色席位，掷 2D20 决定整局固定的行动顺序；
//   · 一个回合 = 每个存活席位按顺序行动一次，行动方显式结束回合；
//   · 兵团部署 / 移动 / 攻击 / 资源点两回合占领 / 箭塔 / 钱包经济 / 进化；
//   · 无墙钟依赖：同样的 seed + 同样的指令序列 = 同样的结局。
//
// 与旧实时 Sim 的关系：两者共用 PlayResult，但 HexMatch 不依赖 Sim。
// 旧库保留给既有单测 / 回放工具；可执行服务端只走这里。
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "rts/play_result.h"
#include "rts/types.h"  // 复用卡牌 id（40 = 长矛，41 = 弓手）

namespace kingdom_fight::rts::hex {

// ---- 地图 -----------------------------------------------------------------
inline constexpr int kHexCols = 33;
inline constexpr int kHexRows = 25;
inline constexpr int kHexPlayers = 4;
inline constexpr int kHexHomeRadius = 2;  // 含核心格
inline constexpr int kHexSiteRadius = 1;  // 资源点区域 = 中心 + 6 邻居

// ---- 地形 -----------------------------------------------------------------
// 协议固定值：0 平地 / 1 岩石 / 2 林地 / 3 高地 / 4 河流 / 5 湖泊 / 6 桥 / 7 浅滩。
// 1 保持旧地图“不可通过”的语义；cost 0 的其他地形同样不可通过。
enum HexTerrain : std::uint8_t {
    kHexTerrainPlain = 0,
    kHexTerrainRock = 1,
    kHexTerrainForest = 2,
    kHexTerrainHighland = 3,
    kHexTerrainRiver = 4,
    kHexTerrainLake = 5,
    kHexTerrainBridge = 6,
    kHexTerrainFord = 7,
};

inline constexpr std::array<int, 8> kHexTerrainCosts{1, 0, 2, 1, 0, 0, 1, 2};

[[nodiscard]] constexpr int hex_terrain_cost(std::uint8_t terrain) {
    return terrain < kHexTerrainCosts.size() ? kHexTerrainCosts[terrain] : 0;
}

// 高地是唯一抬高远程射界的地形；岩石本身不可站，不参与高度。
[[nodiscard]] constexpr int hex_terrain_height(std::uint8_t terrain) {
    return terrain == kHexTerrainHighland ? 1 : 0;
}

// 箭塔可建地形：平地 / 林地 / 高地；桥、浅滩与不可走格不行。
[[nodiscard]] constexpr bool hex_buildable_terrain(std::uint8_t terrain) {
    return terrain == kHexTerrainPlain || terrain == kHexTerrainForest ||
           terrain == kHexTerrainHighland;
}

// ---- 资源点规模 ------------------------------------------------------------
// 四个靠近基地的角位据点是“小点”（+1 资源/回合），其余五个是“大点”（+2）。
// 领地仍按实占据点数；earned 累计据点收入（大点算 2），原进化阈值不变。
enum class SiteSize { Small, Large };
inline constexpr int kHexSmallSiteIncome = 1;
inline constexpr int kHexLargeSiteIncome = 2;
inline constexpr int kHexSmallSiteCount = 4;
inline constexpr int kHexLargeSiteCount = 5;

// ---- 回合 / 时间轴 ---------------------------------------------------------
inline constexpr int kHexNormalRounds = 16;
inline constexpr int kHexOvertimeRounds = 8;
inline constexpr int kHexLastRound = kHexNormalRounds + kHexOvertimeRounds;
inline constexpr int kHexOvertimeRound = kHexNormalRounds + 1;

// ---- 卡牌 / 牌库 -----------------------------------------------------------
inline constexpr int kHexHandSize = 3;
inline constexpr int kHexDeckSize = 6;
inline constexpr int kHexCardSpear = kPrototypeSpearCard;    // 40
inline constexpr int kHexCardArcher = kPrototypeArcherCard;  // 41
inline constexpr int kHexSpearCost = 1;
inline constexpr int kHexArcherCost = 2;

// ---- 开局经济 --------------------------------------------------------------
inline constexpr int kHexStartWallet = 2;
inline constexpr int kHexHomeTerritory = 1;

// ---- 兵团数值（pilot） -----------------------------------------------------
inline constexpr int kHexCoreHp = 1800;
inline constexpr int kHexSpearHp = 600;
inline constexpr int kHexSpearDamage = 160;
inline constexpr int kHexSpearMove = 3;
inline constexpr int kHexSpearRange = 1;
inline constexpr int kHexArcherHp = 480;
inline constexpr int kHexArcherDamage = 120;
inline constexpr int kHexArcherMove = 2;
inline constexpr int kHexArcherRange = 2;

inline constexpr int kHexSpearPassiveHpPercent = 110;  // +10% HP
inline constexpr int kHexSpearGuardHpPercent = 130;     // 在被动之上 +30% HP
inline constexpr int kHexSpearGuardMove = 2;
inline constexpr int kHexSpearAssaultDamagePercent = 120;  // +20% 伤害
inline constexpr int kHexSpearAssaultMove = 4;
inline constexpr int kHexArcherPassiveRange = 1;
inline constexpr int kHexArcherLongRange = 1;  // 在被动之上再 +1

// ---- 箭塔 ------------------------------------------------------------------
inline constexpr int kHexArrowHp = 460;
inline constexpr int kHexArrowDamage = 100;
inline constexpr int kHexArrowRange = 3;
inline constexpr int kHexArrowCost = 2;
inline constexpr int kHexTowerSiteHpPercent = 30;  // 工地按 30% 血出现，完工补满

// ---- 经济 / 门槛 -----------------------------------------------------------
inline constexpr int kHexPassiveTerritory = 2;
inline constexpr int kHexPassiveEarned = 3;
inline constexpr int kHexEvolutionTerritory = 3;
inline constexpr int kHexEvolutionEarned = 7;
inline constexpr int kHexEvolutionCost = 7;

// ---- 行动点 ----------------------------------------------------------------
inline constexpr int kHexAttackCost = 1;  // 手动攻击（速射两发也只算一次）

// ---- 伤害倍率（千分比） ----------------------------------------------------
inline constexpr int kHexStructureDamagePermille = 750;        // 75%
inline constexpr int kHexOvertimeStructureDamagePermille = 1125;  // 75% × 150%

// ---- 占领 ------------------------------------------------------------------
inline constexpr int kHexCaptureChecks = 2;  // 两次“自己回合开始”确认后易主

// ---- 六角格几何 ------------------------------------------------------------

struct Axial {
    int q = 0;
    int r = 0;
};

[[nodiscard]] constexpr bool operator==(Axial a, Axial b) { return a.q == b.q && a.r == b.r; }
[[nodiscard]] constexpr bool operator!=(Axial a, Axial b) { return !(a == b); }

inline constexpr std::array<Axial, 6> kHexDirections{{
    {1, 0}, {1, -1}, {0, -1}, {-1, 0}, {-1, 1}, {0, 1},
}};

// odd-r offset <-> axial：q_axial = q - (r - (r & 1)) / 2，r_axial = r。
[[nodiscard]] Axial offset_to_axial(int col, int row);
[[nodiscard]] std::array<int, 2> axial_to_offset(Axial cell);
[[nodiscard]] int hex_distance(Axial a, Axial b);
[[nodiscard]] bool hex_in_map(Axial cell);
[[nodiscard]] std::vector<Axial> hex_neighbors(Axial cell);
[[nodiscard]] std::vector<Axial> hex_range(Axial center, int radius);

struct HexMap {
    int cols = kHexCols;
    int rows = kHexRows;
    // 逐格地形 id（见 HexTerrain），row-major (col + row * cols)。
    std::vector<std::uint8_t> terrain;
    // 可选并行数组：每格相对资产默认朝向的 60° 旋转步数（0..5）。
    std::vector<std::uint8_t> terrain_rotation;

    [[nodiscard]] bool in_bounds(Axial cell) const;
    [[nodiscard]] bool passable(Axial cell) const;
    [[nodiscard]] std::uint8_t at(Axial cell) const;
    [[nodiscard]] std::uint8_t rotation_at(Axial cell) const;
    void set(Axial cell, std::uint8_t value);
    void set_rotation(Axial cell, std::uint8_t value);
};

// 有界加权最短路：返回起点 + 所有最短代价 <= max_cost 的六角格及代价。
// 每步进入目标格的代价由 kHexTerrainCosts 决定（森林/浅滩 2，其余可通行 1）。
// blocked 与 map.terrain 同尺寸（row-major），非 0 表示单位/建筑占位。
struct HexReach {
    Axial cell{};
    int cost = 0;
};

[[nodiscard]] std::vector<HexReach> hex_bfs(const HexMap& map, Axial start, int max_cost,
                                           const std::vector<std::uint8_t>& blocked);

// 远程射线：从 from 到 to 的直线（不含两端）若穿过岩石格，则被阻断。
// 端点先规范化，因此单/双方向结果一致；cube 取整固定 tie-break 处理夹边。
[[nodiscard]] std::vector<Axial> hex_line_between(Axial from, Axial to);
[[nodiscard]] bool hex_has_clear_shot(const HexMap& map, Axial from, Axial to);
[[nodiscard]] int hex_terrain_height_at(const HexMap& map, Axial cell);
// 远程兵团的有效射程：高打低 +1、低打高 -1，最低 1；同高返回 base_range。
[[nodiscard]] int hex_effective_range(const HexMap& map, Axial from, Axial to,
                                      int base_range);

// 默认地图：33×25，四角基地 + 4 小点 + 5 大点、两行河流与桥/浅滩，
// 实铺河/湖/林/岩/高地（布局逐格固定，便于复现与线协议断言）。
[[nodiscard]] HexMap make_default_map();

// ---- 开局掷骰 --------------------------------------------------------------

struct InitiativeRoll {
    int player = 0;
    int a = 0;
    int b = 0;
    int total = 0;
};

struct InitiativeResult {
    std::array<int, kHexPlayers> order{0, 1, 2, 3};
    std::vector<InitiativeRoll> rolls;  // 可见日志：包含并列重掷
};

// 可复用的种子掷骰：2D20，总数降序；并列组就地递归重掷。
[[nodiscard]] InitiativeResult roll_initiative(std::uint32_t seed);

// ---- 对局数据 --------------------------------------------------------------

struct HexConfig {
    std::uint32_t seed = 0x9E3779B9u;
    int normal_rounds = kHexNormalRounds;
    int overtime_rounds = kHexOvertimeRounds;
    // 仅测试 / 快速模式会覆盖核心血量；正常服务端用 1800。
    std::array<int, kHexPlayers> core_hp{kHexCoreHp, kHexCoreHp, kHexCoreHp, kHexCoreHp};
    // 仅单测使用：长度等于地图格数时替换默认地形（地形 0..7），不进入协议。
    std::vector<std::uint8_t> terrain_override;
    // 仅单测使用：开局即带某个进化形态，便于覆盖速射 / 射程规则。
    std::array<int, kHexPlayers> spear_form_override{0, 0, 0, 0};
    std::array<int, kHexPlayers> archer_form_override{0, 0, 0, 0};
};

struct HexSquad {
    std::uint16_t id = 0;
    int owner = 0;       // -1 = 中立守军；0..3 = 玩家席位
    int card = 0;        // 40 / 41
    int form = 0;        // 0 基础，1 守卫/长射，2 突击/速射
    Axial pos{};
    int hp = 0;
    int max_hp = 0;
    int damage = 0;      // 一次攻击的总伤害（速射 = 两发合计）
    int range = 0;
    int shots = 1;       // 速射 = 2
    int ap = 0;
    int max_ap = 0;
    bool ready = false;
    bool can_attack = false;  // 本回合手动攻击是否还没用过
    // >= 0 表示这是该资源点的中立守军（固定站位、不占玩家席位）；
    // -1 表示普通玩家兵团。AI / 伤害 / 删除路径都必须先处理 -1。
    int guard_site = -1;
};

struct HexTower {
    std::uint16_t id = 0;
    int owner = 0;
    Axial pos{};
    int hp = 0;
    int max_hp = 0;
    bool ready = false;  // 已完工
    int range = kHexArrowRange;
};

struct HexSite {
    int id = 0;
    Axial center{};
    SiteSize size = SiteSize::Small;
    int income = kHexSmallSiteIncome;  // 1 / 2：每次己方收入结算
    int owner = -1;
    int capturer = -1;
    int progress = 0;  // 0..2
    bool contested = false;
};

struct HexPlayer {
    int color = 0;
    Axial core{};
    int hp = 0;
    int max_hp = 0;
    int wallet = 0;
    int earned = 0;
    int territory = kHexHomeTerritory;
    bool passive_unlocked = false;  // 粘性：达成后永久保留
    // 当前领地/累计资格（territory >= 3 且 earned >= 7）；丢点会回退，
    // 不包含钱包余额，也不包含“该分支是否已选”。
    bool evolution_unlocked = false;
    int spear_form = 0;
    int archer_form = 0;
    std::array<int, kHexHandSize> hand{-1, -1, -1};
    std::vector<int> deck;  // front = 下一张
    int turns_taken = 0;
    bool eliminated = false;
};

struct MoveOption {
    Axial cell{};
    int cost = 0;
};

[[nodiscard]] int hex_card_cost(int card);
[[nodiscard]] bool hex_card_valid(int card);

// ---- 权威对局状态机 --------------------------------------------------------

class HexMatch {
public:
    HexMatch();

    // colors 必须恰好是 0..3 的排列；seat 0 是本地真人。
    [[nodiscard]] bool start(const HexConfig& config,
                             const std::array<int, kHexPlayers>& colors);
    // 便捷入口：seat 0 用 color0，其余席位按升序分到剩下的颜色。
    [[nodiscard]] bool start(const HexConfig& config, int color0);

    [[nodiscard]] bool started() const { return started_; }
    [[nodiscard]] bool finished() const { return finished_; }
    // -2 = 进行中，-1 = 平局，0..3 = 胜者席位。
    [[nodiscard]] int winner() const { return winner_; }
    [[nodiscard]] int active() const { return active_; }
    [[nodiscard]] int round() const { return round_; }
    [[nodiscard]] bool overtime() const { return round_ > normal_rounds_; }
    [[nodiscard]] int normal_rounds() const { return normal_rounds_; }
    [[nodiscard]] int last_round() const { return last_round_; }
    [[nodiscard]] std::uint32_t revision() const { return revision_; }
    [[nodiscard]] const std::array<int, kHexPlayers>& order() const { return order_; }
    [[nodiscard]] const std::vector<InitiativeRoll>& rolls() const { return rolls_; }
    [[nodiscard]] const HexMap& map() const { return map_; }
    [[nodiscard]] const std::array<HexPlayer, kHexPlayers>& players() const { return players_; }
    [[nodiscard]] const HexPlayer& player(int seat) const;
    [[nodiscard]] const std::vector<HexSquad>& squads() const { return squads_; }
    [[nodiscard]] const std::vector<HexTower>& towers() const { return towers_; }
    [[nodiscard]] const std::array<HexSite, 9>& sites() const { return sites_; }

    [[nodiscard]] int alive_count() const;
    [[nodiscard]] int owned_site_count(int seat) const;
    [[nodiscard]] int territory(int seat) const;
    [[nodiscard]] int core_hp(int seat) const;
    [[nodiscard]] const HexSquad* squad_by_id(int seat, std::uint16_t id) const;
    [[nodiscard]] bool cell_occupied(Axial cell) const;
    [[nodiscard]] bool in_home_region(int seat, Axial cell) const;
    [[nodiscard]] bool in_site_region(int site_id, Axial cell) const;
    [[nodiscard]] int site_index_at(Axial cell) const;  // 中心格；-1 = 不在中心
    [[nodiscard]] int site_owner(int site_id) const;
    // 该资源点还活着的守军数量（0 = 未设防）。Guarded 区域不能开始/完成占领。
    [[nodiscard]] int guards_remaining(int site_id) const;
    [[nodiscard]] bool site_guarded(int site_id) const {
        return guards_remaining(site_id) > 0;
    }
    [[nodiscard]] std::vector<Axial> home_cells(int seat) const;

    // 客户端 / AI 的精确选项：非行动方返回空（“options empty off-turn”）。
    [[nodiscard]] std::vector<Axial> deploy_cells(int seat) const;
    [[nodiscard]] std::vector<Axial> build_cells(int seat) const;
    [[nodiscard]] std::vector<MoveOption> moves_for(const HexSquad& squad) const;
    [[nodiscard]] std::vector<Axial> targets_for(const HexSquad& squad) const;

    // 客户端指令：内部用 axial；网络层负责 odd-r offset (q=列, r=行) 换算。
    [[nodiscard]] PlayResult deploy(int seat, int slot, Axial cell);
    [[nodiscard]] PlayResult build_arrow(int seat, Axial cell);
    [[nodiscard]] PlayResult evolve(int seat, int branch);
    [[nodiscard]] PlayResult move_squad(int seat, std::uint16_t squad_id, Axial cell);
    [[nodiscard]] PlayResult attack(int seat, std::uint16_t squad_id, Axial cell);
    [[nodiscard]] PlayResult end_turn(int seat);

    // 快照 / 调试用：当前状态的特征串（测试里比较同 seed 的确定性）。
    [[nodiscard]] std::string debug_signature() const;

private:
    struct DeployedStats {
        int hp = 0;
        int damage = 0;
        int range = 0;
        int move = 0;
        int shots = 1;
    };

    void reset();
    [[nodiscard]] PlayResult validate_common(int seat) const;
    [[nodiscard]] int squad_index(int seat, std::uint16_t id) const;
    void begin_turn(int seat);
    void apply_income(int seat);
    void run_capture_checks(int seat);
    void start_capture_attempts(int seat);
    void free_towers_in_site(int site_id, int owner);
    void advance_turn();
    void spawn_site_guards();
    void fire_towers(int seat);
    void fire_guards(int seat);
    void resolve_alive();
    void finish_match(int result);
    void eliminate(int seat);
    void mark_contested();
    void refresh_economy(int seat);
    void refill_hand(int seat);
    void discard_hand_slot(int seat, int slot);
    void remove_squad_at(std::size_t index);
    void remove_tower_at(std::size_t index);
    void damage_squad(std::size_t index, int amount);
    void damage_tower(std::size_t index, int amount);
    void damage_core(int seat, int amount);
    [[nodiscard]] DeployedStats stats_for(int seat, int card, int form) const;
    [[nodiscard]] int structure_damage(int raw) const;
    [[nodiscard]] bool has_tower_in_region(int seat, int site_id) const;  // site_id = -1 -> home
    [[nodiscard]] std::vector<int> presence_factions(int site_id) const;
    [[nodiscard]] bool squad_present(int site_id, int seat) const;
    [[nodiscard]] bool hostile_present(int site_id, int seat) const;
    [[nodiscard]] int tower_index_at(Axial cell) const;
    [[nodiscard]] int squad_index_at(Axial cell) const;
    [[nodiscard]] bool core_at(Axial cell, int& owner) const;
    [[nodiscard]] bool occupied_except(Axial cell, std::uint16_t ignore_squad) const;
    [[nodiscard]] std::vector<MoveOption> compute_moves(const HexSquad& squad) const;
    [[nodiscard]] std::vector<Axial> compute_targets(const HexSquad& squad) const;
    [[nodiscard]] bool squad_in_attack_range(const HexSquad& squad, Axial cell) const;
    [[nodiscard]] bool can_build_on(std::uint8_t terrain) const;

    HexConfig config_{};
    HexMap map_{};
    std::array<HexPlayer, kHexPlayers> players_{};
    std::array<Axial, kHexPlayers> cores_{};
    std::array<HexSite, 9> sites_{};
    std::vector<HexSquad> squads_;
    std::vector<HexTower> towers_;
    std::array<int, kHexPlayers> order_{0, 1, 2, 3};
    std::vector<InitiativeRoll> rolls_;
    int normal_rounds_ = kHexNormalRounds;
    int last_round_ = kHexLastRound;
    int round_ = 1;
    int turn_index_ = 0;
    int active_ = -1;
    int winner_ = -2;
    bool started_ = false;
    bool finished_ = false;
    std::uint32_t revision_ = 0;
    std::uint16_t next_squad_id_ = 1;
    std::uint16_t next_tower_id_ = 1;
};

}  // namespace kingdom_fight::rts::hex
