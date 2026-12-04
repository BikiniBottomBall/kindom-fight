// 六角格回合制对局内核（服务端权威）。
//
// 这是 Godot 客户端当前使用的唯一可玩模式：
//   · 33×25 的 odd-r（odd rows shifted right）尖顶六边形地图；
//   · 4 个等色席位，掷 2D20 决定整局固定的行动顺序；
//   · 一个回合 = 每个存活席位按顺序行动一次，行动方显式结束回合；
//   · 牌组构筑 / 手牌 / 生产 / 建筑 / 法术 / 陷阱 / 英雄 / 事件；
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

// 塔/兵营可建地形：平地 / 林地 / 高地；桥、浅滩与不可走格不行。
[[nodiscard]] constexpr bool hex_buildable_terrain(std::uint8_t terrain) {
    return terrain == kHexTerrainPlain || terrain == kHexTerrainForest ||
           terrain == kHexTerrainHighland;
}

// ---- 资源点规模 ------------------------------------------------------------
// 四个靠近基地的角位据点是“小点”（1 名守军），其余五个是“大点”（2 名）。
// 占领后每个据点都只产出 1 点资源（规则 3：大小点同收入）。
enum class SiteSize { Small, Large };
inline constexpr int kHexSiteIncome = 1;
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

// 事件奖励牌（免费打出）。
inline constexpr int kHexCardMarch = 42;        // 行军：一支友军 +1 AP
inline constexpr int kHexCardSupply = 43;       // 补给：+2 资源
inline constexpr int kHexCardFieldRepair = 44;  // 战地维修：一支友军 +3 HP / +1 AP

// 法术。
inline constexpr int kHexCardBlast = 45;    // 区域爆裂
inline constexpr int kHexCardSeal = 46;     // 封锁
inline constexpr int kHexCardWeather = 47;  // 恶劣天气

// 陷阱。
inline constexpr int kHexCardTrapGeo = 48;       // 地理陷阱（踏入本格：2 伤害）
inline constexpr int kHexCardTrapBehavior = 49;  // 行为陷阱（辖区攻击后：2 伤害）
inline constexpr int kHexCardTrapJudgment = 54;  // 判定陷阱（踏入本格：d20 11-20 扣 1 AP）

// 英雄。
inline constexpr int kHexCardHeroGuard = 50;
inline constexpr int kHexCardHeroRanged = 51;
inline constexpr int kHexCardHeroMobile = 52;
inline constexpr int kHexCardHeroSupply = 53;

// 规则未逐条指定时的实现选择（保持服务端权威、低整数、可复现）：
//   · 区域爆裂 / 封锁没有给出施法距离 → 全图目标；封锁只接受可通行且无占位的格子。
//   · 恶劣天气是全图效果，只影响远程射程（最低 1），到期于施放者下个回合开始。
//   · 陷阱只能布置在自家控制区（家园 + 已占据点区域）；行为陷阱按同一区域结算。
//   · 据点的建造 / 研究和塔的拆除都不推进、不阻断该点的占领进度；
//     占领转移只清理前主建筑/陷阱，已完成研究永久保留。

// ---- 开局经济 --------------------------------------------------------------
inline constexpr int kHexStartWallet = 2;
inline constexpr int kHexHomeTerritory = 1;
inline constexpr int kHexIncomeCore = 1;
inline constexpr int kHexIncomeSite = 1;
inline constexpr int kHexIncomeResourceTower = 1;

// ---- 基础数值 --------------------------------------------------------------
// 兵团（攻击 / 生命 / AP / 射程）。普通兵力=牌面值，进化与联盟被动在“生成
// 卡牌”时冻结进 HexCard；部署出的兵团不再读取当前形态。
inline constexpr int kHexCoreHp = 45;
inline constexpr int kHexStructureHp = 12;
inline constexpr int kHexSpearHp = 15;
inline constexpr int kHexSpearDamage = 4;
inline constexpr int kHexSpearMove = 3;
inline constexpr int kHexSpearRange = 1;
inline constexpr int kHexSpearCost = 1;
inline constexpr int kHexArcherHp = 12;
inline constexpr int kHexArcherDamage = 3;
inline constexpr int kHexArcherMove = 2;
inline constexpr int kHexArcherRange = 2;
inline constexpr int kHexArcherCost = 2;

// 防御塔沿用旧箭塔语义：2 伤害 / 12 生命 / 射程 3，每次自己回合结束开火。
inline constexpr int kHexDefenseDamage = 2;
inline constexpr int kHexDefenseRange = 3;
inline constexpr int kHexTowerCost = 2;
inline constexpr int kHexBarracksCost = 4;
inline constexpr int kHexEvolutionCost = 3;  // 选择永久分支的研究费用
// 英雄全局配额：每名玩家整局最多生产 1 名英雄（3 是英雄的生产回合数）。
inline constexpr int kHexHeroQuota = 1;

// ---- 行动 / 战斗常量 -------------------------------------------------------
inline constexpr int kHexAttackCost = 1;      // 手动攻击（速射两发也只算一次）
inline constexpr int kHexCaptureChecks = 2;   // 两次“自己回合开始”确认后易主
inline constexpr int kHexStructureDamagePermille = 750;        // 75%
inline constexpr int kHexOvertimeStructureDamagePermille = 1125;  // 75% × 150%

// 旧名字兼容（旧 AI / 工具仍可能引用）；语义等同于通用据点塔。
inline constexpr int kHexArrowCost = kHexTowerCost;
inline constexpr int kHexArrowHp = kHexStructureHp;
inline constexpr int kHexArrowDamage = kHexDefenseDamage;
inline constexpr int kHexArrowRange = kHexDefenseRange;
inline constexpr int kHexTowerSiteHpPercent = 100;

// ---- 建筑 / 生产 -----------------------------------------------------------
// C2S 145 的 kind 定义，顺序是协议契约。
enum class HexBuildKind : std::uint8_t {
    Defense = 0,
    Resource = 1,
    Evolution = 2,
    Magic = 3,
    Hero = 4,
    Barracks = 5,
};

[[nodiscard]] constexpr bool hex_site_tower_kind(int kind) {
    return kind >= static_cast<int>(HexBuildKind::Defense) &&
           kind <= static_cast<int>(HexBuildKind::Hero);
}

inline constexpr int kHexSpearProductionTurns = 1;
inline constexpr int kHexArcherProductionTurns = 2;
inline constexpr int kHexSpellProductionTurns = 2;
inline constexpr int kHexTrapProductionTurns = 2;
inline constexpr int kHexHeroProductionTurns = 3;

// ---- 卡牌模型 --------------------------------------------------------------

enum class HexCardKind : std::uint8_t {
    Unit = 0,
    Spell = 1,
    Hero = 2,
    Trap = 3,
    Event = 4,
};

[[nodiscard]] const char* hex_card_kind_name(HexCardKind kind);

// 生产 / 手牌“同一族”判定：普通兵按物种，法术/陷阱/英雄各算一族。
enum HexCardFamily : std::uint8_t {
    kHexFamilySpear = 0,
    kHexFamilyArcher = 1,
    kHexFamilyMagic = 2,
    kHexFamilyTrap = 3,
    kHexFamilyHero = 4,
    kHexFamilyEvent = 5,
};

struct HexCardInfo {
    int id = -1;
    const char* name = "";
    const char* description = "";
    HexCardKind kind = HexCardKind::Unit;
    int cost = 0;
    int damage = 0;
    int hp = 0;
    int ap = 0;
    int range = 0;
    int shots = 1;
    int family = kHexFamilySpear;
    bool requires_target = false;
};

[[nodiscard]] const HexCardInfo* hex_card_info(int card);
[[nodiscard]] int hex_card_family(int card);
[[nodiscard]] int hex_card_cost(int card);
[[nodiscard]] bool hex_card_valid(int card);
// 联盟被动按 color（0 先锋 / 1 商会 / 2 教团 / 3 蜂群）与兵种族映射；
// 返回位掩码，便于 UI/测试断言；“+2 HP / +1 攻 / +1 AP / -1 费”分别对应 1/2/4/8。
[[nodiscard]] int hex_alliance_passive_mask(int color, int family);
[[nodiscard]] const char* hex_alliance_passive_text(int color);
// 每色只能生产与自己联盟对应的那一名英雄。
[[nodiscard]] int hex_hero_for_color(int color);

// 生成后冻结的卡牌实例：id + 当前进化形态 + 加入联盟被动的精确数值。
struct HexCard {
    int id = -1;
    int form = 0;
    int damage = 0;
    int hp = 0;
    int ap = 0;
    int range = 0;
    int shots = 1;
    int cost = 0;

    [[nodiscard]] bool valid() const { return id >= 0; }
};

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
// blocked 与 map.terrain 同尺寸（row-major），非 0 表示单位/建筑/封锁占位。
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
    // 仅测试 / 快速模式会覆盖核心血量；正常服务端用 45。
    std::array<int, kHexPlayers> core_hp{kHexCoreHp, kHexCoreHp, kHexCoreHp, kHexCoreHp};
    // 仅单测使用：长度等于地图格数时替换默认地形（地形 0..7），不进入协议。
    std::vector<std::uint8_t> terrain_override;
    // 仅单测使用：开局即带某个进化形态（0=基础，1/2=两种分支）。
    std::array<int, kHexPlayers> spear_form_override{0, 0, 0, 0};
    std::array<int, kHexPlayers> archer_form_override{0, 0, 0, 0};
    // 以下均为测试夹具，不进协议、不影响正式服务端：
    int start_wallet = kHexStartWallet;
    std::array<std::vector<int>, kHexPlayers> hand_override{};          // 前三张手牌
    std::array<std::vector<int>, kHexPlayers> deck_override{};          // 剩余牌库
    std::array<std::vector<int>, kHexPlayers> owned_sites_override{};   // 预占据点
    std::vector<int> guard_sites_override{};  // 空 = 全部；{-1} = 无守军；否则仅这些点
    int guard_damage_override = -1;  // >=0 时覆盖中立守军伤害（仅测试用）
    int event_roll_override = 0;  // 1..20：固定事件/判定 d20
};

struct HexSquad {
    std::uint16_t id = 0;
    int owner = 0;       // -1 = 中立守军；0..3 = 玩家席位
    int card = 0;        // 40 / 41 / 50..53
    int form = 0;        // 0 基础，1 守卫/长射，2 突击/速射（英雄为分支 id）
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
    // -1 表示普通兵团。AI / 伤害 / 删除路径都必须先处理 -1。
    int guard_site = -1;
};

// 所有可拆除建筑（含家园兵营）共用一份带稳定 id 的表；site_id = -1 表示家园。
struct HexTower {
    std::uint16_t id = 0;
    int owner = 0;
    Axial pos{};
    int hp = 0;
    int max_hp = 0;
    bool ready = false;  // 已完工
    int range = 0;
    int kind = static_cast<int>(HexBuildKind::Defense);
    int damage = 0;
    int site_id = -1;
    int production = -1;  // 玩家选定的循环生产卡 id，-1 = 未选
    int training = -1;    // 正在生产/研究的卡 id（研究时为 -1）
    int remaining = 0;    // 还需多少个“自己回合开始”
    int research_branch = -1;  // 进化塔正在研究的永久分支
};

struct HexSite {
    int id = 0;
    Axial center{};
    SiteSize size = SiteSize::Small;
    int income = kHexSiteIncome;  // 规则 3：大小点同收入 = 1
    int owner = -1;
    int capturer = -1;
    int progress = 0;  // 0..2
    bool contested = false;
};

struct HexTrap {
    std::uint16_t id = 0;
    int owner = 0;
    int card = kHexCardTrapGeo;
    Axial pos{};
    int scope_site = -1;  // -1 = 布置者家园；>=0 = 该资源点区域
    bool revealed = false;
};

struct HexSeal {
    int owner = 0;
    Axial cell{};
};

struct HexEventCell {
    Axial cell{};
    bool used = false;
};

struct HexPlayer {
    int color = 0;
    Axial core{};
    int hp = 0;
    int max_hp = 0;
    int wallet = 0;
    int earned = 0;
    int territory = kHexHomeTerritory;
    bool passive_unlocked = false;    // 旧字段保留给 JSON v1，规则里恒 false
    bool evolution_unlocked = false;  // 旧字段保留给 JSON v1，规则里恒 false
    int spear_form = 0;
    int archer_form = 0;
    std::array<int, kHexHandSize> hand{-1, -1, -1};
    std::array<HexCard, kHexHandSize> hand_cards{};
    // 一条未抽牌 FIFO：开局六张里剩下的三张在这里，之后生产/事件奖励从队尾
    // 入队；抽牌永远从队首取。deck_count 直接等于它的长度。
    std::vector<HexCard> deck;
    int turns_taken = 0;
    bool eliminated = false;
    int hero_quota = kHexHeroQuota;
    bool discarded_this_turn = false;
};

struct MoveOption {
    Axial cell{};
    int cost = 0;
};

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
    [[nodiscard]] const std::vector<HexTrap>& traps() const { return traps_; }
    [[nodiscard]] const std::vector<HexSeal>& seals() const { return seals_; }
    [[nodiscard]] const std::array<HexEventCell, 4>& event_cells() const { return events_; }
    [[nodiscard]] int weather_owner() const { return weather_owner_; }
    [[nodiscard]] bool weather() const { return weather_owner_ >= 0; }
    [[nodiscard]] const std::vector<std::string>& log() const { return log_; }
    [[nodiscard]] const HexCard& hand_card(int seat, int slot) const;

    [[nodiscard]] int alive_count() const;
    [[nodiscard]] int owned_site_count(int seat) const;
    [[nodiscard]] int territory(int seat) const;
    [[nodiscard]] int core_hp(int seat) const;
    [[nodiscard]] const HexSquad* squad_by_id(int seat, std::uint16_t id) const;
    [[nodiscard]] const HexTower* tower_by_id(std::uint16_t id) const;
    [[nodiscard]] bool cell_occupied(Axial cell) const;
    [[nodiscard]] bool in_home_region(int seat, Axial cell) const;
    [[nodiscard]] bool in_site_region(int site_id, Axial cell) const;
    [[nodiscard]] bool in_controlled_region(int seat, Axial cell) const;
    [[nodiscard]] int site_index_at(Axial cell) const;  // 中心格；-1 = 不在中心
    [[nodiscard]] int site_owner(int site_id) const;
    // 该资源点还活着的守军数量（0 = 未设防）。Guarded 区域不能开始/完成占领。
    [[nodiscard]] int guards_remaining(int site_id) const;
    [[nodiscard]] bool site_guarded(int site_id) const {
        return guards_remaining(site_id) > 0;
    }
    [[nodiscard]] std::vector<Axial> home_cells(int seat) const;
    [[nodiscard]] bool cell_blocked(Axial cell) const;
    [[nodiscard]] std::vector<Axial> blocked_cells() const;

    // 客户端 / AI 的精确选项：非行动方返回空（“options empty off-turn”）。
    [[nodiscard]] std::vector<Axial> deploy_cells(int seat) const;
    // 现有 build 入口 = 所有可放的据点塔格（防御塔只是其中一种）。
    [[nodiscard]] std::vector<Axial> build_cells(int seat) const;
    [[nodiscard]] std::vector<Axial> build_cells(int seat, int kind) const;
    [[nodiscard]] std::vector<Axial> barracks_build_cells(int seat) const;
    [[nodiscard]] std::vector<MoveOption> moves_for(const HexSquad& squad) const;
    [[nodiscard]] std::vector<Axial> targets_for(const HexSquad& squad) const;

    // 卡牌目标列表（hand_details.targets）：无目标牌返回空。
    [[nodiscard]] std::vector<Axial> play_targets(int seat, int slot) const;
    [[nodiscard]] bool can_discard(int seat) const;
    [[nodiscard]] std::vector<int> production_choices_for(int kind, int seat) const;
    [[nodiscard]] std::vector<int> available_evolution_branches(int seat) const;
    [[nodiscard]] bool evolution_branch_available(int seat, int branch) const;

    // 客户端指令：内部用 axial；网络层负责 odd-r offset (q=列, r=行) 换算。
    // 105 Deploy：所有卡牌统一从这一入口打出（无目标牌传自家核心格）。
    [[nodiscard]] PlayResult play_card(int seat, int slot, Axial cell);
    // 旧名字保留给已有调用方 / 测试；语义等同 play_card。
    [[nodiscard]] PlayResult deploy(int seat, int slot, Axial cell);
    [[nodiscard]] PlayResult build(int seat, int kind, Axial cell);
    // 旧 123 BuildTower 入口：等价于 kind=0 的防御塔。
    [[nodiscard]] PlayResult build_arrow(int seat, Axial cell);
    [[nodiscard]] PlayResult build_barracks(int seat, Axial cell);
    [[nodiscard]] PlayResult choose_production(int seat, std::uint16_t building_id, int card);
    [[nodiscard]] PlayResult demolish(int seat, std::uint16_t building_id);
    [[nodiscard]] PlayResult discard(int seat, int slot);
    [[nodiscard]] PlayResult start_evolution(int seat, std::uint16_t building_id, int branch);
    // 旧 116 Upgrade 兼容：在任意可研究的分支中选择（仍需要一座进化塔）。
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

    struct HexSearch {
        int cols = kHexCols;
        std::vector<int> cost;  // row-major，INT_MAX = 不可达
        std::vector<int> pred;  // 确定性最短路前驱（row-major index）
    };

    void reset();
    [[nodiscard]] PlayResult validate_common(int seat) const;
    [[nodiscard]] int squad_index(int seat, std::uint16_t id) const;
    [[nodiscard]] std::vector<std::uint8_t> occupancy_mask(std::uint16_t ignore_squad) const;
    [[nodiscard]] HexSearch search_from(Axial start, int max_cost,
                                        std::uint16_t ignore_squad) const;
    [[nodiscard]] std::vector<Axial> backtrack(const HexSearch& search, Axial start,
                                               Axial goal) const;
    void begin_turn(int seat);
    void apply_income(int seat);
    void run_capture_checks(int seat);
    void start_capture_attempts(int seat);
    void free_towers_in_site(int site_id, int owner);
    void free_traps_in_site(int site_id, int owner);
    void advance_turn();
    void spawn_site_guards();
    void fire_towers(int seat);
    void fire_guards(int seat);
    void resolve_alive();
    void finish_match(int result);
    void eliminate(int seat);
    void mark_contested();
    void refresh_economy(int seat);
    void refill_hand_slot(int seat, int slot);
    void fill_empty_hand_slots(int seat);
    void remove_squad_at(std::size_t index);
    void remove_tower_at(std::size_t index);
    void damage_squad(std::size_t index, int amount);
    void damage_tower(std::size_t index, int amount);
    void damage_core(int seat, int amount);
    [[nodiscard]] HexCard make_card(int seat, int card) const;
    [[nodiscard]] DeployedStats stats_for_card(const HexCard& card) const;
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
    [[nodiscard]] int effective_ranged_range(int base_range) const;
    [[nodiscard]] bool trap_at(Axial cell) const;
    [[nodiscard]] int trap_index_at(Axial cell) const;
    [[nodiscard]] bool controlled_empty_for_trap(int seat, Axial cell) const;
    void expire_effects(int seat);
    void resolve_production_and_research(int seat);
    [[nodiscard]] bool start_job(HexTower& tower, int card);
    [[nodiscard]] bool start_next_job(HexTower& tower);
    void start_pending_jobs(int seat);
    void finish_job(std::size_t tower_index);
    void apply_deploy_effects(HexSquad& squad);
    void trigger_ground_trap(HexSquad& squad);
    void trigger_behavior_traps(int attacker_seat, const HexSquad& attacker, Axial attack_cell);
    void trigger_event(HexSquad& squad);
    void roll_event(HexSquad& squad);
    void grant_card(int seat, int card);
    void add_log(std::string line);
    [[nodiscard]] int roll_event_d20();

    HexConfig config_{};
    HexMap map_{};
    std::array<HexPlayer, kHexPlayers> players_{};
    std::array<Axial, kHexPlayers> cores_{};
    std::array<HexSite, 9> sites_{};
    std::vector<HexSquad> squads_;
    std::vector<HexTower> towers_;
    std::vector<HexTrap> traps_;
    std::vector<HexSeal> seals_;
    std::array<HexEventCell, 4> events_{};
    std::vector<std::string> log_;
    std::array<int, kHexPlayers> order_{0, 1, 2, 3};
    std::vector<InitiativeRoll> rolls_;
    int normal_rounds_ = kHexNormalRounds;
    int last_round_ = kHexLastRound;
    int round_ = 1;
    int turn_index_ = 0;
    int active_ = -1;
    int winner_ = -2;
    int weather_owner_ = -1;
    bool started_ = false;
    bool finished_ = false;
    std::uint32_t revision_ = 0;
    std::uint32_t event_rng_ = 0x9E3779B9u;
    std::uint16_t next_squad_id_ = 1;
    std::uint16_t next_tower_id_ = 1;
    std::uint16_t next_trap_id_ = 1;
};

}  // namespace kingdom_fight::rts::hex
