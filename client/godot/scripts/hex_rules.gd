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
const EVOLUTION_COST := 7
const PASSIVE_TERRITORY := 2
const PASSIVE_EARNED := 3
const EVOLUTION_TERRITORY := 2
const EVOLUTION_EARNED := 7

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


static func card_cost(card_id: int) -> int:
	if card_id == CARD_ARCHER:
		return 2
	if card_id == CARD_SPEAR:
		return 1
	return 0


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


static func card_info(card_id: int, snap: Dictionary, owner: int) -> Dictionary:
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
		"costs": [],
		"ap": 0,
		"resource_cost": card_cost(card_id),
		"species": species,
		"form": form,
		"slot_bound": true,
		"name": basic_name(card_id),
		"desc": "部署一支兵团；兵团的移动与攻击独立结算。",
		"variant": "",
		"variant_desc": "",
		"tint": "",
		"branch": -1,
	}
	if not branch.is_empty():
		info["name"] = str(branch.name)
		info["desc"] = str(branch.detail)
		info["variant"] = str(branch.name)
		info["variant_desc"] = str(branch.desc)
		info["tint"] = str(branch.tint)
		info["branch"] = int(branch.id)
	return info


## 被动：领地 >=2 且累计获得 >=3，永久生效（快照字段为准）。
static func passive_state(snap: Dictionary, owner: int) -> Dictionary:
	var player := player_of(snap, owner)
	var territory := int(player.get("territory", 0))
	var earned := int(player.get("earned", 0))
	var unlocked := bool(player.get("passive_unlocked", false))
	var reason := ""
	if not unlocked:
		if territory < PASSIVE_TERRITORY or earned < PASSIVE_EARNED:
			reason = "领地 %d/%d · 累计获得 %d/%d" % [
				territory, PASSIVE_TERRITORY, earned, PASSIVE_EARNED]
		else:
			reason = "服务端尚未同步部署加成"
	return {
		"unlocked": unlocked,
		"reason": reason,
		"label": "部署被动 · 长矛 +10% 生命 / 弓手 +1 射程" if unlocked else "部署被动未解锁",
	}


static func evolution_state(snap: Dictionary, owner: int) -> Dictionary:
	var player := player_of(snap, owner)
	var territory := int(player.get("territory", 0))
	var earned := int(player.get("earned", 0))
	var unlocked := bool(player.get("evolution_unlocked", false))
	var reason := ""
	if not unlocked:
		if territory < EVOLUTION_TERRITORY or earned < EVOLUTION_EARNED:
			reason = "领地 %d/%d · 累计获得 %d/%d" % [
				territory, EVOLUTION_TERRITORY, earned, EVOLUTION_EARNED]
		else:
			reason = "服务端尚未同步进化资格"
	return {
		"unlocked": unlocked,
		"reason": reason,
		"label": "分支进化已解锁 · 每物种 7 资源" if unlocked else "分支进化未解锁",
	}


## 单个分支按钮状态。enabled 只看经济/资格；AI/inactive 由 HUD 另外禁用。
static func branch_state(snap: Dictionary, owner: int, branch_id: int) -> Dictionary:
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
		reason = "需领地 %d/%d · 累计获得 %d/%d" % [
			territory, EVOLUTION_TERRITORY, earned, EVOLUTION_EARNED]
	elif resources < EVOLUTION_COST:
		reason = "需 %d 资源（当前 %d）" % [EVOLUTION_COST, resources]
	else:
		enabled = true
		reason = "花费 %d 资源" % EVOLUTION_COST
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
