# 脱网 mode-3 夹具：WELCOME 二进制 + Map/Snapshot JSON + ActionReply。
# C++ 服务端没起时，测试靠它验证解析、点击载荷和 HUD 状态机。
extends RefCounted

const HexRules = preload("res://scripts/hex_rules.gd")

const COLS := 33
const ROWS := 25
const BASES := [
	{"owner": 0, "q": 3, "r": 3, "max_hp": 1800},
	{"owner": 1, "q": 29, "r": 3, "max_hp": 1800},
	{"owner": 2, "q": 3, "r": 21, "max_hp": 1800},
	{"owner": 3, "q": 29, "r": 21, "max_hp": 1800},
]
const SITES := [
	{"id": 0, "q": 7, "r": 6, "size": "small", "income": 1},
	{"id": 1, "q": 25, "r": 6, "size": "small", "income": 1},
	{"id": 2, "q": 7, "r": 16, "size": "small", "income": 1},
	{"id": 3, "q": 25, "r": 16, "size": "small", "income": 1},
	{"id": 4, "q": 16, "r": 3, "size": "large", "income": 2},
	{"id": 5, "q": 16, "r": 21, "size": "small", "income": 1},
	{"id": 6, "q": 3, "r": 12, "size": "small", "income": 1},
	{"id": 7, "q": 29, "r": 12, "size": "small", "income": 1},
	{"id": 8, "q": 12, "r": 9, "size": "large", "income": 2},
]

# 统一版数值：新地图必须带 rules。旧 0/1 地图缺 rules 时由 LEAGCY 回退。
const RULES := {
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


static func _u8(out: PackedByteArray, value: int) -> void:
	out.append(value & 0xFF)


static func _u16(out: PackedByteArray, value: int) -> void:
	out.append((value >> 8) & 0xFF)
	out.append(value & 0xFF)


static func _text(out: PackedByteArray, value: String) -> void:
	var data := value.to_utf8_buffer()
	_u16(out, data.size())
	out.append_array(data)


static func welcome_bytes(mode := 3, deck := 6, hand := 3, cards := 2,
		player := 0) -> PackedByteArray:
	var out := PackedByteArray()
	_u8(out, player)
	_u8(out, 3)
	_u8(out, 1)
	_u8(out, 4)
	_u8(out, deck)
	_u8(out, hand)
	_u8(out, cards)
	_text(out, "hex-fixture-v1")
	if mode >= 0:
		_u8(out, mode)
	return out


static func welcome_without_mode() -> PackedByteArray:
	return welcome_bytes(-1)


static func map_data(overrides := {}) -> Dictionary:
	var terrain := []
	var rotation := []
	for i in COLS * ROWS:
		terrain.append(0)
		rotation.append(0)
	# 全部八种地形都进入夹具；第 18 行第 6..13 列是验收展示带。
	var showcase := [0, 1, 2, 3, 4, 5, 6, 7]
	for index in showcase.size():
		terrain[18 * COLS + 6 + index] = showcase[index]
		rotation[18 * COLS + 6 + index] = [0, 1, 2, 3, 4, 5, 0, 3][index]
	var patches := {
		1: [[14, 6], [15, 6], [16, 6], [24, 19]],
		2: [[5, 7], [6, 8], [24, 7], [25, 8], [8, 21], [9, 21]],
		3: [[10, 6], [11, 6], [10, 7], [22, 16], [23, 16]],
		4: [[4, 10], [5, 10], [6, 10], [7, 10], [8, 10], [9, 10],
			[11, 10], [12, 10], [13, 10]],
		5: [[19, 10], [20, 10], [19, 11], [20, 11]],
		6: [[10, 10]],
		7: [[12, 10]],
	}
	for kind in patches:
		for cell in patches[kind]:
			terrain[int(cell[1]) * COLS + int(cell[0])] = int(kind)
	rotation[10 * COLS + 10] = 0
	rotation[10 * COLS + 12] = 2
	var data := {
		"version": 1,
		"cols": COLS,
		"rows": ROWS,
		"layout": "odd-r",
		"terrain": terrain,
		"terrain_rotation": rotation,
		"rules": (RULES as Dictionary).duplicate(true),
		"bases": BASES.duplicate(true),
		"sites": SITES.duplicate(true),
		"alliances": [0, 1, 2, 3],
		"home_radius": 2,
		"site_radius": 1,
	}
	for key in overrides:
		data[key] = overrides[key]
	return data


static func map_bytes(overrides := {}) -> PackedByteArray:
	return JSON.stringify(map_data(overrides)).to_utf8_buffer()


## 旧 25×19 / 0-1 地形地图：没有 rules、terrain_rotation，也没有 site size/income。
static func legacy_map_data() -> Dictionary:
	var terrain := []
	for i in 25 * 19:
		terrain.append(0)
	for cell in [[14, 6], [16, 6], [18, 8], [12, 9]]:
		terrain[int(cell[1]) * 25 + int(cell[0])] = 1
	return {
		"version": 1,
		"cols": 25,
		"rows": 19,
		"layout": "odd-r",
		"terrain": terrain,
		"bases": [
			{"owner": 0, "q": 3, "r": 3, "max_hp": 1800},
			{"owner": 1, "q": 21, "r": 3, "max_hp": 1800},
			{"owner": 2, "q": 3, "r": 15, "max_hp": 1800},
			{"owner": 3, "q": 21, "r": 15, "max_hp": 1800},
		],
		"sites": [
			{"id": 0, "q": 7, "r": 6}, {"id": 1, "q": 17, "r": 6},
			{"id": 2, "q": 7, "r": 12}, {"id": 3, "q": 17, "r": 12},
			{"id": 4, "q": 12, "r": 3}, {"id": 5, "q": 12, "r": 15},
			{"id": 6, "q": 3, "r": 9}, {"id": 7, "q": 21, "r": 9},
			{"id": 8, "q": 12, "r": 9},
		],
		"alliances": [0, 1, 2, 3],
		"home_radius": 2,
		"site_radius": 1,
	}


static func legacy_map_bytes() -> PackedByteArray:
	return JSON.stringify(legacy_map_data()).to_utf8_buffer()


static func _cells(center_q: int, center_r: int, radius: int,
		blocked: Array = []) -> Array:
	var out := []
	for cell in HexRules.cells_within(center_q, center_r, radius):
		if blocked.has(cell):
			continue
		out.append([cell.x, cell.y])
	return out


static func base_snapshot(overrides := {}) -> Dictionary:
	var base := BASES[0]
	var blocked := [Vector2i(int(base.q), int(base.r)), Vector2i(4, 3),
		Vector2i(3, 4)]
	var deploy: Array = _cells(int(base.q), int(base.r), 2, blocked)
	var build: Array = deploy.slice(0, 4)
	var players := []
	for seat in 4:
		players.append({
			"owner": seat,
			"hp": 1800,
			"max_hp": 1800,
			"resources": 2 if seat == 0 else 2,
			"earned": 0,
			"territory": 1,
			"spear_form": 0,
			"archer_form": 0,
			"passive_unlocked": false,
			"evolution_unlocked": false,
		})
	var sites := []
	for index in 9:
		sites.append({"id": index, "owner": -1, "capturer": -1,
			"progress": 0, "contested": false, "guards_remaining": 0})
	sites[0] = {"id": 0, "owner": 0, "capturer": -1, "progress": 0,
		"contested": false, "guards_remaining": 0}
	sites[1] = {"id": 1, "owner": -1, "capturer": 1, "progress": 1,
		"contested": false, "guards_remaining": 0}
	sites[2] = {"id": 2, "owner": -1, "capturer": 1, "progress": 1,
		"contested": true, "guards_remaining": 0}
	sites[8] = {"id": 8, "owner": -1, "capturer": -1, "progress": 0,
		"contested": false, "guards_remaining": 1}
	var units := [
		{"id": 1, "owner": 0, "card": 40, "form": 0, "q": 4, "r": 3,
			"hp": 600, "max_hp": 600, "ap": 3, "max_ap": 3, "ready": true,
			"can_attack": true, "range": 1, "damage": 160,
			"moves": [[5, 3, 1], [4, 4, 1]], "targets": [[6, 3]]},
		{"id": 2, "owner": 1, "card": 41, "form": 0, "q": 6, "r": 3,
			"hp": 480, "max_hp": 480, "ap": 2, "max_ap": 2, "ready": true,
			"can_attack": true, "range": 2, "damage": 120,
			"moves": [], "targets": [[4, 3]]},
		{"id": 3, "owner": 0, "card": 41, "form": 0, "q": 3, "r": 4,
			"hp": 480, "max_hp": 480, "ap": 1, "max_ap": 3, "ready": true,
			"can_attack": false, "range": 2, "damage": 120,
			"moves": [[4, 4, 1]], "targets": []},
		{"id": 4, "owner": -1, "card": 40, "form": 0, "q": 12, "r": 9,
			"hp": 320, "max_hp": 320, "ap": 0, "max_ap": 0, "ready": true,
			"can_attack": false, "range": 1, "damage": 80,
			"moves": [], "targets": []},
	]
	var towers := [
		{"id": 10, "owner": 0, "q": 7, "r": 6, "hp": 460, "max_hp": 460,
			"ready": false, "range": 3},
		{"id": 11, "owner": 1, "q": 17, "r": 6, "hp": 460, "max_hp": 460,
			"ready": true, "range": 3},
	]
	var data := {
		"version": 1,
		"viewer": 0,
		"revision": 1,
		"round": 1,
		"active": 0,
		"order": [0, 1, 2, 3],
		"rolls": [
			{"player": 0, "a": 14, "b": 7, "total": 21},
			{"player": 1, "a": 19, "b": 18, "total": 37},
			{"player": 2, "a": 3, "b": 12, "total": 15},
			{"player": 3, "a": 11, "b": 9, "total": 20},
		],
		"normal_rounds": 16,
		"last_round": 24,
		"overtime": false,
		"winner": -2,
		"players": players,
		"hand": [40, 41, 40],
		"deck_count": 3,
		"units": units,
		"towers": towers,
		"sites": sites,
		"deploy": deploy,
		"build": build,
	}
	for key in overrides:
		data[key] = overrides[key]
	return data


static func snapshot_bytes(overrides := {}) -> PackedByteArray:
	return JSON.stringify(base_snapshot(overrides)).to_utf8_buffer()


## 新构筑快照：hand_details + 塔建筑字段 + effects + barracks_build/can_discard。
static func expanded_snapshot(overrides := {}) -> Dictionary:
	var data := base_snapshot()
	data["players"][0]["resources"] = 5
	data["hand"] = [40, 41, 300]
	data["hand_details"] = [
		{"id": 40, "name": "长矛兵团", "kind": "unit", "cost": 1,
			"description": "部署一支长矛兵团", "damage": 4, "hp": 17, "ap": 4,
			"range": 1, "form": 0, "requires_target": true,
			"modifier": "近战生命 +2", "targets": [[5, 4], [4, 4]]},
		{"id": 41, "name": "弓手兵团", "kind": "unit", "cost": 2,
			"description": "部署一支弓手兵团", "damage": 4, "hp": 12, "ap": 4,
			"range": 2, "form": 0, "requires_target": true,
			"targets": [[5, 4]]},
		{"id": 300, "name": "路边补给", "kind": "event", "cost": 0,
			"description": "立即获得 2 资源，不进入牌堆", "damage": 0, "hp": 0,
			"ap": 0, "range": 0, "form": 0, "requires_target": false,
			"targets": []},
	]
	data["barracks_build"] = [[3, 3], [4, 3]]
	data["can_discard"] = true
	data["towers"] = [
		{"id": 10, "owner": 0, "q": 7, "r": 6, "hp": 12, "max_hp": 12,
			"ready": true, "range": 3, "kind": 0, "damage": 2,
			"production": 500, "training": -1, "remaining": 0,
			"production_choices": [{"id": 500, "name": "基础陷阱"}],
			"evolution_choices": []},
		{"id": 11, "owner": 1, "q": 17, "r": 6, "hp": 12, "max_hp": 12,
			"ready": true, "range": 3, "kind": 0, "damage": 2,
			"production": -1, "training": -1, "remaining": 0,
			"production_choices": [], "evolution_choices": []},
		{"id": 12, "owner": 0, "q": 3, "r": 3, "hp": 12, "max_hp": 12,
			"ready": true, "range": 0, "kind": 5, "damage": 0,
			"production": 40, "training": 41, "remaining": 0,
			"production_choices": [{"id": 40, "name": "长矛兵团"},
				{"id": 41, "name": "弓手兵团"}], "evolution_choices": []},
		{"id": 13, "owner": 0, "q": 3, "r": 4, "hp": 12, "max_hp": 12,
			"ready": true, "range": 0, "kind": 2, "damage": 0,
			"production": -1, "training": -1, "remaining": 0,
			"production_choices": [],
			"evolution_choices": [{"id": 0, "name": "守卫枪阵", "cost": 3},
				{"id": 1, "name": "突击枪阵", "cost": 3}]},
		{"id": 14, "owner": 0, "q": 4, "r": 4, "hp": 12, "max_hp": 12,
			"ready": false, "range": 0, "kind": 1, "damage": 0,
			"production": -1, "training": -1, "remaining": 1,
			"production_choices": [], "evolution_choices": []},
	]
	data["effects"] = {
		"event_cells": [{"q": 6, "r": 4, "used": false},
			{"q": 7, "r": 4, "used": true}],
		"traps": [{"id": 1, "card": 500, "q": 3, "r": 4}],
		"blocked": [[4, 5]],
		"weather": true,
		"log": ["P0 抵达事件格：d20=12 → 路边补给 +2 资源",
			"P1 触发陷阱：d20=3 未损失行动点"],
	}
	for key in overrides:
		data[key] = overrides[key]
	return data


static func expanded_snapshot_bytes(overrides := {}) -> PackedByteArray:
	return JSON.stringify(expanded_snapshot(overrides)).to_utf8_buffer()


## 有目标陷阱卡：用于验证 hand_details.targets 驱动点击落点。
static func trap_snapshot(overrides := {}) -> Dictionary:
	var data := expanded_snapshot()
	data["hand"] = [40, 41, 510]
	data["hand_details"][2] = {"id": 510, "name": "行为陷阱", "kind": "trap",
		"cost": 1, "description": "敌方踏入时造成 2 伤害",
		"damage": 2, "hp": 0, "ap": 0, "range": 0, "form": 0,
		"requires_target": true, "targets": [[4, 4]]}
	for key in overrides:
		data[key] = overrides[key]
	return data


static func action_reply(command: int, result := 0, message := "") -> PackedByteArray:
	return JSON.stringify({"command": command, "result": result,
		"message": message}).to_utf8_buffer()


static func error_bytes(message: String) -> PackedByteArray:
	var out := PackedByteArray()
	_text(out, message)
	return out
