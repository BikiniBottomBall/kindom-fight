# Hex 模式的纯客户端规则/坐标。
#
# 权威地图与快照全部来自服务端；这里只做三类事：
#   1. odd-r（尖顶六边形，奇数行右移半格）与 axial 的互换；
#   2. 世界坐标 ↔ 六边形格子的换算 —— 3D 投影和点击必须用同一套；
#   3. 固定手牌 / 两物种进化树 / 座次颜色的展示文案。
#
# 任何"能不能部署/移动/攻击"的判定都不在这里：服务端在快照的
# deploy / build / moves / targets 里给出精确选项，客户端只负责把它们画绿/画红。
extends RefCounted

const CARD_SPEAR := 40
const CARD_ARCHER := 41
const DECK_SIZE := 6
const HAND_SIZE := 3
const CARD_COUNT := 2
const DECK := [CARD_SPEAR, CARD_ARCHER, CARD_SPEAR, CARD_ARCHER,
	CARD_SPEAR, CARD_ARCHER]

# 新地图 Map.rules 缺失时的保守默认值；旧服务器没有 rules 时另用 LEGACY_RULES。
const DEFAULT_RULES := {
	"attack_cost": 1,
	"capture_checks": 2,
	"passive_territory": 2,
	"passive_earned": 3,
	"evolution_territory": 3,
	"evolution_earned": 7,
	"evolution_cost": 7,
	"arrow_cost": 2,
	"tower_cost": 2,
	"barracks_cost": 4,
	"core_hp": 45,
	"structure_hp": 12,
	"defense_damage": 2,
	"defense_range": 3,
	"hero_quota": 1,
	"card_costs": {"40": 1, "41": 2},
	"production_turns": {"40": 1, "41": 2, "45": 2, "48": 2, "50": 3, "53": 3},
	"terrain_costs": [1, 0, 2, 1, 0, 0, 1, 2],
}

# 旧 25×19 / 0-1 地形服务器的回退口径：进化门槛仍是领地 2。
const LEGACY_RULES := {
	"attack_cost": 1,
	"capture_checks": 2,
	"passive_territory": 2,
	"passive_earned": 3,
	"evolution_territory": 2,
	"evolution_earned": 7,
	"evolution_cost": 7,
	"arrow_cost": 2,
	"tower_cost": 2,
	"barracks_cost": 4,
	"core_hp": 45,
	"structure_hp": 12,
	"defense_damage": 2,
	"defense_range": 3,
	"hero_quota": 1,
	"card_costs": {"40": 1, "41": 2},
	"production_turns": {"40": 1, "41": 2, "45": 2, "48": 2, "50": 3, "53": 3},
	"terrain_costs": [1, 0, 2, 1, 0, 0, 1, 2],
}

const TERRAIN_PLAIN := 0
const TERRAIN_ROCK := 1
const TERRAIN_FOREST := 2
const TERRAIN_HIGHLAND := 3
const TERRAIN_RIVER := 4
const TERRAIN_LAKE := 5
const TERRAIN_BRIDGE := 6
const TERRAIN_FORD := 7
const TERRAIN_NAMES := ["平地", "岩石", "林地", "高地", "河流", "湖泊", "桥", "浅滩"]

const FORM_BASIC := 0
const FORM_FIRST := 1
const FORM_SECOND := 2

const FACTION_NAMES := ["蓝方", "红方", "绿方", "金方"]
const FACTION_CAPS := ["守望者", "赤矛团", "青林军", "金穗盟"]
const FACTION_COLORS := [
	Color("#489dff"), Color("#ff665d"), Color("#5ee29a"), Color("#ffbe52")
]

# 顺序必须和命令 116 的字节一致：0 守卫 / 1 突击 / 2 长射 / 3 速射。
const BRANCHES := [
	{
		"id": 0, "species": "spear", "species_name": "长矛", "form": FORM_FIRST,
		"name": "守卫枪阵", "short": "守卫", "tint": "#7fc2ff",
		"desc": "+30% 生命 · 移速 2", "detail": "长矛兵团转为重装守卫：更耐打，推进更慢。",
	},
	{
		"id": 1, "species": "spear", "species_name": "长矛", "form": FORM_SECOND,
		"name": "突击枪阵", "short": "突击", "tint": "#ffb36b",
		"desc": "+20% 伤害 · 移速 4", "detail": "长矛兵团转为突击枪阵：输出更高，推进更快。",
	},
	{
		"id": 2, "species": "archer", "species_name": "弓手", "form": FORM_FIRST,
		"name": "长射弓队", "short": "长射", "tint": "#8ce3c4",
		"desc": "射程 +1（叠加被动）", "detail": "弓兵团转为长射弓队：站得更远，更安全地持续输出。",
	},
	{
		"id": 3, "species": "archer", "species_name": "弓手", "form": FORM_SECOND,
		"name": "速射弓队", "short": "速射", "tint": "#f0c05a",
		"desc": "一次攻击两箭 · 总伤害 4/3", "detail": "弓兵团转为速射弓队：单次攻击连射两箭，集中打一个目标。",
	},
]

const NEIGHBORS := [Vector2i(1, 0), Vector2i(1, -1), Vector2i(0, -1),
	Vector2i(-1, 0), Vector2i(-1, 1), Vector2i(0, 1)]

const NEUTRAL_COLOR := Color("#c1a1ee")
const GUARD_COLOR := Color("#d8d2c4")
const SITE_RADIUS_PX := 0.92

# 四方阵营被动：按既有 alliances 颜色下标（0 蓝 / 1 红 / 2 绿 / 3 金）映射，
# 与座次无关。客户端只展示服务端已结算后的卡面数值与这段静态说明。
const PASSIVES := [
	{"color": 0, "label": "近战生命 +2", "desc": "长矛兵团生命 +2"},
	{"color": 1, "label": "远程攻击 +1", "desc": "弓手兵团攻击 +1"},
	{"color": 2, "label": "全军行动 +1", "desc": "普通兵团行动点 +1"},
	{"color": 3, "label": "部署费用 -1", "desc": "普通兵团部署费 -1（最低 1）"},
]

# 塔/建筑类型必须与命令 145 的 u8 kind 一致。
const TOWER_KINDS := [
	{"id": 0, "name": "防御塔", "cost": 2, "desc": "自动射击并生成陷阱"},
	{"id": 1, "name": "资源塔", "cost": 2, "desc": "每个己方回合增加收入"},
	{"id": 2, "name": "进化塔", "cost": 2, "desc": "选择一条兵团永久进化分支"},
	{"id": 3, "name": "法师塔", "cost": 2, "desc": "产出法术" },
	{"id": 4, "name": "英雄塔", "cost": 2, "desc": "产出英雄"},
	{"id": 5, "name": "兵营", "cost": 4, "desc": "生产普通兵团；家园兵营可重建"},
]

const CARD_KIND_LABELS := {
	"unit": "兵团",
	"spell": "法术",
	"hero": "英雄",
	"trap": "陷阱",
	"event": "事件",
}


# ---------------------------------------------------------------- 座次/卡牌

static func faction_name(owner: int) -> String:
	return FACTION_NAMES[owner] if owner >= 0 and owner < FACTION_NAMES.size() else "中立"


static func faction_cap(owner: int) -> String:
	return FACTION_CAPS[owner] if owner >= 0 and owner < FACTION_CAPS.size() else "中立"


static func is_neutral_owner(owner: int) -> bool:
	return owner < 0


## 中立守军使用骨质中性色；中立据点仍用淡紫，两者不会混在一起。
static func unit_color(map_data: Dictionary, owner: int) -> Color:
	return GUARD_COLOR if is_neutral_owner(owner) else seat_color(map_data, owner)


## Map.sites 旧协议没有 size/income：缺省按小点 +1 解释。
static func site_size(map_site: Dictionary) -> String:
	return "large" if str(map_site.get("size", "small")) == "large" else "small"


static func site_size_label(map_site: Dictionary) -> String:
	return "大点" if site_size(map_site) == "large" else "小点"


static func site_income(map_site: Dictionary) -> int:
	var fallback := 2 if site_size(map_site) == "large" else 1
	return clampi(int(map_site.get("income", fallback)), 1, 2)


## 棋盘标签：小/大、收入、剩余守军。旧快照没有 guards_remaining 时按 0。
static func site_badge(map_site: Dictionary, state: Dictionary) -> String:
	return "S%d %s +%d · 守 %d" % [
		int(map_site.get("id", 0)), "大" if site_size(map_site) == "large" else "小",
		site_income(map_site), int(state.get("guards_remaining", 0))]


static func site_guards(state: Dictionary) -> int:
	return maxi(0, int(state.get("guards_remaining", 0)))


## Snapshot.sites 里按 id 找状态；旧快照缺该点/整段时返回空字典。
static func site_state(snap: Dictionary, site_id: int) -> Dictionary:
	for site in snap.get("sites", []):
		if int(site.id) == site_id:
			return site
	return {}


static func faction_color(color_id: int) -> Color:
	return FACTION_COLORS[color_id] if color_id >= 0 and color_id < FACTION_COLORS.size() \
		else Color("#c1a1ee")


static func seat_color(map_data: Dictionary, seat: int) -> Color:
	var alliances: Array = map_data.get("alliances", [])
	if seat >= 0 and seat < alliances.size():
		return faction_color(int(alliances[seat]))
	return faction_color(seat)


static func seat_name(map_data: Dictionary, seat: int) -> String:
	var alliances: Array = map_data.get("alliances", [])
	if seat >= 0 and seat < alliances.size():
		var color_id := int(alliances[seat])
		return "%s·%s" % [faction_name(color_id), faction_cap(color_id)]
	return faction_name(seat)


static func species_for_card(card_id: int) -> String:
	if card_id == CARD_ARCHER:
		return "archer"
	if card_id == CARD_SPEAR:
		return "spear"
	return ""


## 服务端 Map.rules 为准；旧地图没有 rules 时用旧 0/1 口径。
## 这里不复制字典：wire 已归一，渲染循环每格查询也只读。
static func map_rules(map_data: Dictionary) -> Dictionary:
	var rules = map_data.get("rules", null)
	if rules is Dictionary:
		return rules
	return LEGACY_RULES


static func rule_int(map_data: Dictionary, key: String, fallback: int) -> int:
	var rules := map_rules(map_data)
	return int(rules.get(key, fallback))


static func card_cost(map_data: Dictionary, card_id: int) -> int:
	var costs = map_rules(map_data).get("card_costs", {})
	var key := str(card_id)
	if costs is Dictionary and costs.has(key):
		return maxi(0, int(costs[key]))
	return 0


static func arrow_cost(map_data: Dictionary) -> int:
	return rule_int(map_data, "arrow_cost", 2)


static func attack_cost(map_data: Dictionary) -> int:
	return rule_int(map_data, "attack_cost", 1)


static func capture_checks(map_data: Dictionary) -> int:
	return maxi(1, rule_int(map_data, "capture_checks", 2))


static func basic_name(card_id: int) -> String:
	if card_id == CARD_ARCHER:
		return "弓兵团"
	if card_id == CARD_SPEAR:
		return "长矛兵团"
	return "兵团"


static func branch_by_id(branch_id: int) -> Dictionary:
	for branch in BRANCHES:
		if int(branch.id) == branch_id:
			return branch
	return {}


static func branches_for(species: String) -> Array:
	var out := []
	for branch in BRANCHES:
		if str(branch.species) == species:
			out.append(branch)
	return out


static func form_name(branch_id: int) -> String:
	var branch := branch_by_id(branch_id)
	return str(branch.name) if not branch.is_empty() else "基础形态"


static func player_of(snap: Dictionary, owner: int) -> Dictionary:
	var players: Array = snap.get("players", [])
	if owner >= 0 and owner < players.size():
		return players[owner]
	return {}


static func form_for(player: Dictionary, species: String) -> int:
	return int(player.get("archer_form", 0) if species == "archer" else player.get("spear_form", 0))


static func form_name_for(player: Dictionary, species: String) -> String:
	var form := form_for(player, species)
	for branch in BRANCHES:
		if str(branch.species) == species and int(branch.form) == form:
			return str(branch.name)
	return "基础"


## 兵团快照只带 card+form；按兵种映射回 0..3 分支，避免弓手 form 2 误显示长射。
static func branch_for_card_form(card_id: int, form: int) -> Dictionary:
	if form <= 0:
		return {}
	var base := 0 if species_for_card(card_id) == "spear" else 2
	return branch_by_id(base + form - 1)


static func unit_name(card_id: int, form: int) -> String:
	var branch := branch_for_card_form(card_id, form)
	return str(branch.name) if not branch.is_empty() else basic_name(card_id)


## 座位 → 阵营被动。alliances 缺省时按座位颜色，保持旧地图可用。
static func seat_passive(map_data: Dictionary, seat: int) -> Dictionary:
	var alliances: Array = map_data.get("alliances", [])
	var color_id := int(alliances[seat]) if seat >= 0 and seat < alliances.size() else seat
	return passive_for_color(color_id)


static func passive_for_color(color_id: int) -> Dictionary:
	for passive in PASSIVES:
		if int(passive.color) == color_id:
			return passive
	return {"color": -1, "label": "", "desc": ""}


## 服务端 Map.alliance_passives 是权威展示文本；旧地图回退到静态说明。
static func map_passive_text(map_data: Dictionary, seat: int) -> String:
	var alliances: Array = map_data.get("alliances", [])
	var color_id := int(alliances[seat]) if seat >= 0 and seat < alliances.size() else seat
	for item in map_data.get("alliance_passives", []):
		if int(item.get("color", -1)) == color_id and str(item.get("passive", "")) != "":
			return str(item.passive)
	var passive := passive_for_color(color_id)
	return "%s（%s）" % [str(passive.label), str(passive.desc)]


static func tower_kind(kind: int) -> Dictionary:
	for item in TOWER_KINDS:
		if int(item.id) == kind:
			return item
	return {"id": kind, "name": "建筑", "cost": 0, "desc": ""}


static func tower_kind_name(kind: int) -> String:
	return str(tower_kind(kind).name)


static func tower_cost(kind: int) -> int:
	return int(tower_kind(kind).cost)


## 建造费以服务端 Map.rules 为准；旧地图按塔 2 / 兵营 4 回退。
static func build_cost(map_data: Dictionary, kind: int) -> int:
	if kind == 5:
		return rule_int(map_data, "barracks_cost", 4)
	return rule_int(map_data, "tower_cost", 2)


## 己方核心格：无目标卡直接打在自己核心上（服务端契约）。
static func core_cell(map_data: Dictionary, owner: int) -> Vector2i:
	for base in map_data.get("bases", []):
		if int(base.owner) == owner:
			return Vector2i(int(base.q), int(base.r))
	return Vector2i(-1, -1)


## 手牌展示信息：hand_details 服务端权威；旧快照回退到本地卡表。
## 返回字段同时保留 resource_cost/name/id，兼容现有卡面与测试。
static func hand_card(snap: Dictionary, slot: int, map_data: Dictionary = {}) -> Dictionary:
	var hand: Array = snap.get("hand", [])
	if slot < 0 or slot >= hand.size() or int(hand[slot]) < 0:
		return {}
	var card_id := int(hand[slot])
	var details: Array = snap.get("hand_details", [])
	if slot < details.size() and typeof(details[slot]) == TYPE_DICTIONARY:
		var detail: Dictionary = details[slot]
		var kind := str(detail.get("kind", ""))
		var info := {
			"id": int(detail.get("id", card_id)),
			"kind": kind,
			"kind_label": str(CARD_KIND_LABELS.get(kind, "卡牌")),
			"costs": [],
			"ap": int(detail.get("ap", 0)),
			"resource_cost": int(detail.get("cost", 0)),
			"species": species_for_card(card_id),
			"form": int(detail.get("form", 0)),
			"slot_bound": true,
			"name": str(detail.get("name", basic_name(card_id))),
			"desc": str(detail.get("description", "")),
			"description": str(detail.get("description", "")),
			"variant": "",
			"variant_desc": "",
			"tint": "",
			"branch": -1,
			"damage": int(detail.get("damage", 0)),
			"hp": int(detail.get("hp", 0)),
			"range": int(detail.get("range", 0)),
			"shots": int(detail.get("shots", 1)),
			"modifier": str(detail.get("modifier", "")),
			"requires_target": bool(detail.get("requires_target", false)),
			"targets": (detail.get("targets", []) as Array).duplicate(),
		}
		return info
	var info := card_info(card_id, snap, int(snap.get("viewer", 0)), map_data)
	info["kind_label"] = str(CARD_KIND_LABELS.get("unit", "兵团"))
	return info


static func card_info(card_id: int, snap: Dictionary, owner: int,
		map_data: Dictionary = {}) -> Dictionary:
	var player := player_of(snap, owner)
	var species := species_for_card(card_id)
	var form := form_for(player, species)
	var branch := {}
	for item in BRANCHES:
		if str(item.species) == species and int(item.form) == form:
			branch = item
			break
	var info := {
		"id": card_id,
		"kind": 0,
		"kind_label": "兵团",
		"costs": [],
		"ap": 0,
		"resource_cost": card_cost(map_data, card_id),
		"species": species,
		"form": form,
		"slot_bound": true,
		"name": basic_name(card_id),
		"desc": "部署一支兵团；兵团的移动与攻击独立结算。",
		"variant": "",
		"variant_desc": "",
		"tint": "",
		"branch": -1,
		"requires_target": true,
		"targets": [],
	}
	if not branch.is_empty():
		info["name"] = str(branch.name)
		info["desc"] = str(branch.detail)
		info["variant"] = str(branch.name)
		info["variant_desc"] = str(branch.desc)
		info["tint"] = str(branch.tint)
		info["branch"] = int(branch.id)
	return info


## 被动：领地/累计获得阈值来自服务端 rules；passive_unlocked 是粘性快照字段。
static func passive_state(snap: Dictionary, owner: int,
		map_data: Dictionary = {}) -> Dictionary:
	var player := player_of(snap, owner)
	var territory := int(player.get("territory", 0))
	var earned := int(player.get("earned", 0))
	var unlocked := bool(player.get("passive_unlocked", false))
	var need_territory := rule_int(map_data, "passive_territory", 2)
	var need_earned := rule_int(map_data, "passive_earned", 3)
	var reason := ""
	if not unlocked:
		if territory < need_territory or earned < need_earned:
			reason = "领地 %d/%d · 累计获得 %d/%d" % [
				territory, need_territory, earned, need_earned]
		else:
			reason = "服务端尚未同步部署加成"
	return {
		"unlocked": unlocked,
		"reason": reason,
		"label": "部署被动 · 长矛 +10% 生命 / 弓手 +1 射程" if unlocked else "部署被动未解锁",
	}


## evolution_unlocked 是服务端当前资格（只按领地/累计获得，不看资源与已选分支）。
## 领地降回阈值以下时它会变 false，客户端必须据此禁止尚未发生的进化。
static func evolution_state(snap: Dictionary, owner: int,
		map_data: Dictionary = {}) -> Dictionary:
	var player := player_of(snap, owner)
	var territory := int(player.get("territory", 0))
	var earned := int(player.get("earned", 0))
	var unlocked := bool(player.get("evolution_unlocked", false))
	var need_territory := rule_int(map_data, "evolution_territory", 3)
	var need_earned := rule_int(map_data, "evolution_earned", 7)
	var cost := rule_int(map_data, "evolution_cost", 7)
	var reason := ""
	if not unlocked:
		if territory < need_territory or earned < need_earned:
			reason = "领地 %d/%d · 累计获得 %d/%d" % [
				territory, need_territory, earned, need_earned]
		else:
			reason = "服务端尚未同步进化资格"
	return {
		"unlocked": unlocked,
		"reason": reason,
		"need_territory": need_territory,
		"need_earned": need_earned,
		"cost": cost,
		"label": "分支进化已解锁 · 每物种 %d 资源" % cost if unlocked else "分支进化未解锁",
	}


## 单个分支按钮状态。enabled 只看经济/资格；AI/inactive 由 HUD 另外禁用。
static func branch_state(snap: Dictionary, owner: int, branch_id: int,
		map_data: Dictionary = {}) -> Dictionary:
	var branch := branch_by_id(branch_id)
	if branch.is_empty():
		return {"visible": false, "enabled": false, "selected": false,
			"reason": "未知分支", "branch": {}}
	var player := player_of(snap, owner)
	var species := str(branch.species)
	var form := form_for(player, species)
	var selected := form == int(branch.form)
	var other_selected := form != FORM_BASIC and not selected
	var unlocked := bool(player.get("evolution_unlocked", false))
	var resources := int(player.get("resources", 0))
	var territory := int(player.get("territory", 0))
	var earned := int(player.get("earned", 0))
	var need_territory := rule_int(map_data, "evolution_territory", 3)
	var need_earned := rule_int(map_data, "evolution_earned", 7)
	var cost := rule_int(map_data, "evolution_cost", 7)
	var enabled := false
	var reason := ""
	if selected:
		reason = "已选择"
	elif other_selected:
		var other := ""
		for item in BRANCHES:
			if str(item.species) == species and int(item.form) == form:
				other = str(item.name)
				break
		reason = "已选 %s，每个物种只能选一个分支" % other
	elif not unlocked:
		reason = "领地%d/%d · 累计%d/%d" % [
			territory, need_territory, earned, need_earned]
	elif resources < cost:
		reason = "需 %d 资源（当前 %d）" % [cost, resources]
	else:
		enabled = true
		reason = "花费 %d 资源" % cost
	return {"visible": true, "enabled": enabled, "selected": selected,
		"reason": reason, "branch": branch}


# ---------------------------------------------------------------- odd-r / axial

## q 是列/odd-r 偏移坐标，r 是行；奇数行向右偏移半格。
static func axial_of(q: int, r: int) -> Vector2i:
	return Vector2i(q - floori((r - (r & 1)) / 2.0), r)


static func odd_r_of(q_axial: int, r_axial: int) -> Vector2i:
	return Vector2i(q_axial + floori((r_axial - (r_axial & 1)) / 2.0), r_axial)


static func key(q: int, r: int) -> String:
	return "%d:%d" % [q, r]


static func in_bounds(map_data: Dictionary, q: int, r: int) -> bool:
	return q >= 0 and r >= 0 and q < int(map_data.get("cols", 0)) \
		and r < int(map_data.get("rows", 0))


static func terrain_at(map_data: Dictionary, q: int, r: int) -> int:
	if not in_bounds(map_data, q, r):
		return 1
	var terrain: Array = map_data.get("terrain", [])
	var index := r * int(map_data.get("cols", 0)) + q
	return int(terrain[index]) if index >= 0 and index < terrain.size() else 1


## 服务端 rules.terrain_costs 为准，0 表示不可通过。
static func terrain_cost(map_data: Dictionary, q: int, r: int) -> int:
	var terrain := terrain_at(map_data, q, r)
	var costs: Array = map_rules(map_data).get("terrain_costs",
		DEFAULT_RULES.terrain_costs)
	return int(costs[terrain]) if terrain >= 0 and terrain < costs.size() else 0


static func terrain_passable(map_data: Dictionary, q: int, r: int) -> bool:
	return terrain_cost(map_data, q, r) > 0


static func terrain_name(terrain: int) -> String:
	return TERRAIN_NAMES[terrain] if terrain >= 0 and terrain < TERRAIN_NAMES.size() else "未知"


## 地形旋转：每步 60°，绕 Godot +Y；数组与 terrain 同行优先，缺省 0。
static func terrain_rotation(map_data: Dictionary, q: int, r: int) -> int:
	var rotations: Array = map_data.get("terrain_rotation", [])
	if rotations.is_empty():
		return 0
	var index := r * int(map_data.get("cols", 0)) + q
	if index < 0 or index >= rotations.size():
		return 0
	return int(rotations[index]) % 6


## hover/格标统一文案：名字 + 权威移动成本，绝不把非 0 地形一律说成不可通行。
## 旋转只影响渲染朝向，不进入用户文案。
static func terrain_label(map_data: Dictionary, q: int, r: int) -> String:
	var terrain := terrain_at(map_data, q, r)
	var cost := terrain_cost(map_data, q, r)
	var suffix := ("移动成本 %d" % cost) if cost > 0 else "不可通行"
	return "%s · %s" % [terrain_name(terrain), suffix]


static func hex_distance(a: Vector2i, b: Vector2i) -> int:
	var aa := axial_of(a.x, a.y)
	var bb := axial_of(b.x, b.y)
	var dq := aa.x - bb.x
	var dr := aa.y - bb.y
	return maxi(absi(dq), maxi(absi(dr), absi(dq + dr)))


static func neighbors(q: int, r: int) -> Array:
	var axial := axial_of(q, r)
	var out := []
	for direction in NEIGHBORS:
		var other: Vector2i = axial + direction
		out.append(odd_r_of(other.x, other.y))
	return out


static func cells_within(q: int, r: int, radius: int) -> Array:
	var center := axial_of(q, r)
	var out := []
	for dq in range(-radius, radius + 1):
		for dr in range(maxi(-radius, -dq - radius), mini(radius, -dq + radius) + 1):
			var axial := center + Vector2i(dq, dr)
			out.append(odd_r_of(axial.x, axial.y))
	return out


# ---------------------------------------------------------------- 世界坐标

## 尖顶六边形：行距 1.5*size，列距 sqrt(3)*size；奇数行右移半格。
## 世界平面的 X = 屏幕右，Z = 屏幕下（相机俯视 45°）。
static func hex_to_world(q: int, r: int, size: float) -> Vector2:
	return Vector2(size * sqrt(3.0) * (q + 0.5 * float(r & 1)),
		size * 1.5 * float(r))


static func world_to_hex(point: Vector2, size: float) -> Vector2i:
	var qf := (sqrt(3.0) / 3.0 * point.x - point.y / 3.0) / size
	var rf := (2.0 / 3.0 * point.y) / size
	var sf := -qf - rf
	var q := roundi(qf)
	var r := roundi(rf)
	var s := roundi(sf)
	var dq := absf(float(q) - qf)
	var dr := absf(float(r) - rf)
	var ds := absf(float(s) - sf)
	if dq > dr and dq > ds:
		q = -r - s
	elif dr > ds:
		r = -q - s
	return odd_r_of(q, r)


static func hex_corners(q: int, r: int, size: float) -> PackedVector2Array:
	var center := hex_to_world(q, r, size)
	var out := PackedVector2Array()
	for i in 6:
		var angle := PI / 6.0 + PI / 3.0 * float(i)
		out.append(center + Vector2(cos(angle), sin(angle)) * size)
	return out
