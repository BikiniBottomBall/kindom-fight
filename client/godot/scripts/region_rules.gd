# 地区争夺战的纯客户端规则/文案。
#
# 这里不做权威判定：真正能不能出牌、进化、建塔仍由 C++ 服务端裁决。
# 它只负责把快照里的数字翻译成 HUD 上明确的进度、锁定原因和卡面变体，
# 并给放置预览一个"看起来就该红/绿"的本地预检。
extends RefCounted

const SPEAR_ID := 40
const ARCHER_ID := 41
const DECK_SIZE := 6
const HAND_SIZE := 3
const DECK := [SPEAR_ID, ARCHER_ID, SPEAR_ID, ARCHER_ID, SPEAR_ID, ARCHER_ID]

const KIND_CENTER := 5
const KIND_HOME := 6
const KIND_RESOURCE := 7

const FORM_BASIC := 0
const FORM_FIRST := 1
const FORM_SECOND := 2

const PASSIVE_TERRITORY := 2
const PASSIVE_EARNED := 3
const EVOLUTION_TERRITORY := 2
const EVOLUTION_EARNED := 7
const EVOLUTION_COST := 7

const SPEAR_BASIC_NAME := "长矛兵团"
const ARCHER_BASIC_NAME := "弓兵团"

# 顺序必须和协议字节一致：0 长矛守卫，1 长矛突击，2 弓手长射，3 弓手速射。
const BRANCHES := [
	{
		"id": 0, "species": "spear", "species_name": "长矛", "form": FORM_FIRST,
		"name": "守卫枪阵", "short": "守卫", "tint": "#7fc2ff",
		"desc": "+30% 生命 · -15% 移速",
		"detail": "长矛兵团转为重装守卫：更耐打，推进更慢。",
	},
	{
		"id": 1, "species": "spear", "species_name": "长矛", "form": FORM_SECOND,
		"name": "突击枪阵", "short": "突击", "tint": "#ffb36b",
		"desc": "+20% 伤害 · +15% 移速",
		"detail": "长矛兵团转为突击枪阵：输出更高，推进更快。",
	},
	{
		"id": 2, "species": "archer", "species_name": "弓手", "form": FORM_FIRST,
		"name": "长射弓队", "short": "长射", "tint": "#8ce3c4",
		"desc": "+25% 射程",
		"detail": "弓兵团转为长射弓队：站得更远，更安全地持续输出。",
	},
	{
		"id": 3, "species": "archer", "species_name": "弓手", "form": FORM_SECOND,
		"name": "速射弓队", "short": "速射", "tint": "#f0c05a",
		"desc": "-25% 攻击间隔",
		"detail": "弓兵团转为速射弓队：攻击更频繁，近距离压制更强。",
	},
]

const FACTION_NAMES := ["蓝方", "红方", "绿方", "金方"]
const FACTION_COLORS := [
	Color("#489dff"), Color("#ff665d"), Color("#5ee29a"), Color("#ffbe52")
]
const FACTION_CAPS := [
	"守望者", "赤矛团", "青林军", "金穗盟",
]


static func faction_name(owner: int) -> String:
	return FACTION_NAMES[owner] if owner >= 0 and owner < FACTION_NAMES.size() else "中立"


static func faction_cap(owner: int) -> String:
	return FACTION_CAPS[owner] if owner >= 0 and owner < FACTION_CAPS.size() else "中立"


static func region_of(snap: Dictionary) -> Dictionary:
	var region: Dictionary = snap.get("region", {})
	return region if not region.is_empty() else {
		"territory": 0, "resource": 0, "earned": 0,
		"passive_unlocked": false, "evolution_unlocked": false,
		"spear_form": FORM_BASIC, "archer_form": FORM_BASIC,
	}


static func species_id(species: String) -> int:
	return ARCHER_ID if species == "archer" else SPEAR_ID


static func species_key_for_card(card_id: int) -> String:
	if card_id == ARCHER_ID:
		return "archer"
	if card_id == SPEAR_ID:
		return "spear"
	return ""


static func species_basic_name(card_id: int) -> String:
	if card_id == ARCHER_ID:
		return ARCHER_BASIC_NAME
	if card_id == SPEAR_ID:
		return SPEAR_BASIC_NAME
	return "兵团"


static func species_form(region: Dictionary, species: String) -> int:
	return int(region.get("archer_form", 0) if species == "archer" else region.get("spear_form", 0))


static func form_branch(species: String, form: int) -> Dictionary:
	for branch in BRANCHES:
		if branch.species == species and int(branch.form) == form:
			return branch
	return {}


static func branch_by_id(branch_id: int) -> Dictionary:
	for branch in BRANCHES:
		if int(branch.id) == branch_id:
			return branch
	return {}


static func branches_for(species: String) -> Array:
	var out := []
	for branch in BRANCHES:
		if branch.species == species:
			out.append(branch)
	return out


static func card_ap_cost(card_id: int) -> int:
	return 2 if card_id == ARCHER_ID else (1 if card_id == SPEAR_ID else 0)


## 把服务端卡表/固定牌组 + 当前形态合成一张卡面。槽位、身份和费用不变，
## 只替换显示名、说明和视觉标记。
static func card_info(card_id: int, snap: Dictionary, base: Dictionary = {}) -> Dictionary:
	var region := region_of(snap)
	var species := species_key_for_card(card_id)
	var form := species_form(region, species)
	var branch := form_branch(species, form)
	var info: Dictionary = base.duplicate(true) if not base.is_empty() else {}
	info["id"] = card_id
	info["kind"] = 0
	info["costs"] = []
	info["ap"] = card_ap_cost(card_id)
	info["species"] = species
	info["form"] = form
	info["slot_bound"] = true
	if branch.is_empty():
		info["name"] = species_basic_name(card_id)
		info["desc"] = "部署一支兵团；战斗指令绑定兵团自身。"
		info["variant"] = ""
		info["variant_desc"] = ""
		info["tint"] = ""
		info["branch"] = -1
	else:
		info["name"] = str(branch.name)
		info["desc"] = str(branch.detail)
		info["variant"] = str(branch.name)
		info["variant_desc"] = str(branch.desc)
		info["tint"] = str(branch.tint)
		info["branch"] = int(branch.id)
	return info


static func passive_state(snap: Dictionary) -> Dictionary:
	var region := region_of(snap)
	var territory := int(region.get("territory", 0))
	var earned := int(region.get("earned", 0))
	var unlocked := bool(region.get("passive_unlocked", false))
	var reason := ""
	if not unlocked:
		if territory < PASSIVE_TERRITORY or earned < PASSIVE_EARNED:
			reason = "领地 %d/%d · 累计进化 %d/%d" % [
				territory, PASSIVE_TERRITORY, earned, PASSIVE_EARNED]
		else:
			reason = "服务端尚未同步部署加成"
	return {
		"unlocked": unlocked,
		"reason": reason,
		"label": "部署加成 · 长矛 +10% 生命 / 弓手 +10% 射程" if unlocked else "部署加成未解锁",
	}


static func evolution_state(snap: Dictionary) -> Dictionary:
	var region := region_of(snap)
	var territory := int(region.get("territory", 0))
	var earned := int(region.get("earned", 0))
	var unlocked := bool(region.get("evolution_unlocked", false))
	var reason := ""
	if not unlocked:
		if territory < EVOLUTION_TERRITORY or earned < EVOLUTION_EARNED:
			reason = "领地 %d/%d · 累计进化 %d/%d" % [
				territory, EVOLUTION_TERRITORY, earned, EVOLUTION_EARNED]
		else:
			reason = "服务端尚未同步进化资格"
	return {
		"unlocked": unlocked,
		"reason": reason,
		"label": "分支进化已解锁 · 每个物种 7 进化资源" if unlocked else "分支进化未解锁",
	}


## 单个分支按钮的全部状态：可用/已选/被另一分支占用/等级或资源不足。
static func branch_state(snap: Dictionary, branch_id: int) -> Dictionary:
	var branch := branch_by_id(branch_id)
	if branch.is_empty():
		return {"visible": false, "enabled": false, "selected": false, "reason": "未知分支"}
	var region := region_of(snap)
	var species := str(branch.species)
	var form := species_form(region, species)
	var selected := form == int(branch.form)
	var other_selected := form != FORM_BASIC and not selected
	var unlocked := bool(region.get("evolution_unlocked", false))
	var resource := int(region.get("resource", 0))
	var territory := int(region.get("territory", 0))
	var earned := int(region.get("earned", 0))
	var reason := ""
	var enabled := false
	if selected:
		reason = "已选择"
	elif other_selected:
		var other := form_branch(species, form)
		reason = "已选 %s，每个物种只能选一个分支" % str(other.get("name", "另一分支"))
	elif not unlocked:
		reason = "需领地 %d/%d · 累计进化 %d/%d" % [
			territory, EVOLUTION_TERRITORY, earned, EVOLUTION_EARNED]
	elif resource < EVOLUTION_COST:
		reason = "需 %d 进化资源（当前 %d）" % [EVOLUTION_COST, resource]
	else:
		enabled = true
		reason = "花费 %d 进化资源" % EVOLUTION_COST
	return {
		"visible": true,
		"enabled": enabled,
		"selected": selected,
		"reason": reason,
		"branch": branch,
	}


static func resource_points(snap: Dictionary) -> Array:
	var out := []
	for node in snap.get("nodes", []):
		var kind := int(node.get("kind", -1))
		if kind == KIND_CENTER or kind == KIND_RESOURCE:
			out.append(node)
	return out


static func home_markers(snap: Dictionary) -> Array:
	var out := []
	for node in snap.get("nodes", []):
		if int(node.get("kind", -1)) == KIND_HOME:
			out.append(node)
	return out


static func owned_regions(snap: Dictionary, player: int) -> Array:
	var out := []
	for node in snap.get("nodes", []):
		var kind := int(node.get("kind", -1))
		if kind != KIND_CENTER and kind != KIND_RESOURCE and kind != KIND_HOME:
			continue
		if int(node.get("owner", -1)) != player:
			continue
		out.append({
			"node": node,
			"key": region_key(node),
			"home": kind == KIND_HOME,
			"center": Vector2(float(node.x), float(node.y)),
			"radius": float(node.get("radius", 180)),
			"label": "家园" if kind == KIND_HOME else ("中央资源点" if kind == KIND_CENTER else "资源点"),
		})
	return out


static func region_key(node: Dictionary) -> String:
	return "%d:%d:%d" % [int(node.get("kind", -1)), int(node.get("x", 0)), int(node.get("y", 0))]


## 点落在哪个己方领地。没有则返回空字典。
static func owned_region_at(snap: Dictionary, player: int, point: Vector2) -> Dictionary:
	var best := {}
	var best_distance := INF
	for region in owned_regions(snap, player):
		var distance: float = (region.center as Vector2).distance_to(point)
		if distance > float(region.radius):
			continue
		if distance < best_distance:
			best = region
			best_distance = distance
	return best


static func towers_in_region(snap: Dictionary, player: int, region: Dictionary) -> Array:
	var out := []
	if region.is_empty():
		return out
	var center: Vector2 = region.center
	var radius := float(region.radius)
	for tower in snap.get("towers", []):
		if int(tower.get("owner", -1)) != player:
			continue
		if (Vector2(float(tower.x), float(tower.y)) as Vector2).distance_to(center) <= radius:
			out.append(tower)
	return out


static func pending_in_region(pending: Array, region: Dictionary) -> bool:
	if region.is_empty():
		return false
	var center: Vector2 = region.center
	for item in pending:
		var point: Vector2 = item.get("point", item) if item is Dictionary else item
		if (point as Vector2).distance_to(center) <= float(region.radius):
			return true
	return false


## 箭塔放置预检：己方领地（家园/资源点）+ 每块领地一座 + 行动点 + 12 秒建造窗。
static func can_build_arrow(snap: Dictionary, player: int, point: Vector2,
		pending: Array = []) -> Dictionary:
	var region := owned_region_at(snap, player, point)
	if region.is_empty():
		return {"ok": false, "reason": "只能建在己方领地：家园或已占领资源点圈内", "region": {}}
	var protection: Dictionary = snap.get("prototype", {})
	# 12 秒是每座塔自己的施工时间（快照里 tower.progress），不是全局限制冷却：
	# 另一块己方领地只要有 2 AP，仍可同时开工。
	var ap := int(protection.get("resource", 0))
	if ap < 2:
		return {"ok": false, "reason": "行动点不足：需要 2，当前 %d" % ap, "region": region}
	var towers := towers_in_region(snap, player, region)
	if not towers.is_empty():
		return {"ok": false, "reason": "这块领地已经有一座塔（含建造中）", "region": region}
	if pending_in_region(pending, region):
		return {"ok": false, "reason": "这块领地已有一座塔在等待服务端确认", "region": region}
	return {"ok": true, "reason": "", "region": region}


static func territory_count(snap: Dictionary, player: int) -> int:
	var count := 0
	for node in snap.get("nodes", []):
		var kind := int(node.get("kind", -1))
		if kind != KIND_CENTER and kind != KIND_RESOURCE and kind != KIND_HOME:
			continue
		if int(node.get("owner", -1)) == player:
			count += 1
	return count


static func arrow_tower_count(snap: Dictionary, player: int) -> int:
	var count := 0
	for tower in snap.get("towers", []):
		if int(tower.get("owner", -1)) == player and int(tower.get("kind", 0)) == 1:
			count += 1
	return count


static func faction_name_of_seat(alliances: Array, seat: int) -> String:
	if seat >= 0 and seat < alliances.size():
		return faction_name(int(alliances[seat]))
	return faction_name(seat)


static func node_state_text(node: Dictionary, player: int, alliances: Array = []) -> String:
	var kind := int(node.get("kind", -1))
	var owner := int(node.get("owner", -1))
	var progress := int(node.get("progress", 0))
	var contested := (int(node.get("flags", 0)) & 4) != 0
	if kind == KIND_HOME:
		return "%s家园 · 不可占领" % faction_name_of_seat(alliances, owner)
	var head := "中央资源点" if kind == KIND_CENTER else "资源点"
	if contested:
		return head + " · 争夺中"
	if progress > 0:
		var capturer := int(node.get("capturer", -1))
		return "%s · %s占领中 %d%%" % [head,
			faction_name_of_seat(alliances, capturer) if capturer >= 0 else "?", progress]
	if owner < 0:
		return head + " · 中立"
	var suffix := "（你）" if owner == player else ""
	return "%s · %s%s" % [head, faction_name_of_seat(alliances, owner), suffix]
