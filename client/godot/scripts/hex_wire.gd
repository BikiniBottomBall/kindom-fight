# Hex 模式的线格式：WELCOME 二进制 + Map/Snapshot 的 mode-3 JSON + 命令载荷。
#
# 帧壳仍是 kf_protocol.gd / kf_net.gd（13 字节大端头，未改动）。
# 这个文件只负责"帧里装什么"，并把服务端 JSON 归一化成客户端好用的整数结构。
extends RefCounted

const Protocol = preload("res://scripts/kf_protocol.gd")
const HexRules = preload("res://scripts/hex_rules.gd")

const C2S_HELLO := 100
const S2C_WELCOME := 101
const S2C_CARD_POOL := 102
const S2C_SNAPSHOT := 106
const S2C_ERROR := 108
const C2S_REMATCH := 109
const S2C_MAP := 111
const C2S_DEPLOY := 105
const C2S_EVOLVE := 116
const C2S_BUILD_ARROW := 123
const C2S_START := 132
const C2S_END_TURN := 141
const C2S_MOVE := 142
const C2S_ATTACK := 143
const S2C_ACTION_REPLY := 144

const MODE_HEX := 3
const MAP_VERSION := 1
const SNAPSHOT_VERSION := 1


## WELCOME：seat/ai/human/players/deck/hand/card_pool/text(build)/mode。
## mode 缺失或不是 3 → 调用方必须显示重建/重启横幅，不能猜旧玩法。
static func parse_welcome(payload: PackedByteArray) -> Dictionary:
	var buffer := StreamPeerBuffer.new()
	buffer.big_endian = true
	buffer.data_array = payload

	if payload.size() < 9:
		return {"ok": false, "error": "WELCOME 太短：%d 字节（至少需要 7×u8 + u16）" % payload.size()}
	var info := {
		"player": buffer.get_u8(),
		"ai": buffer.get_u8(),
		"human": buffer.get_u8(),
		"players": buffer.get_u8(),
		"deck": buffer.get_u8(),
		"hand": buffer.get_u8(),
		"cards": buffer.get_u8(),
		"build": "",
		"mode": 0,
		"has_mode": false,
	}
	var text_length := buffer.get_u16()
	if buffer.get_available_bytes() < text_length:
		return {"ok": false, "error": "WELCOME build stamp 截断：需要 %d 字节，只剩 %d" % [
			text_length, buffer.get_available_bytes()]}
	if text_length > 0:
		info["build"] = buffer.get_data(text_length)[1].get_string_from_utf8()
	if buffer.get_available_bytes() >= 1:
		info["mode"] = buffer.get_u8()
		info["has_mode"] = true
	info["ok"] = true
	info["error"] = ""
	return info


static func parse_map(payload: PackedByteArray) -> Dictionary:
	var parsed := _parse_json(payload)
	if not bool(parsed.ok):
		return {"ok": false, "error": "Map " + str(parsed.error)}
	var data: Dictionary = parsed.data
	var version := int(data.get("version", -1))
	if version != MAP_VERSION:
		return {"ok": false, "error": "Map version %d，客户端需要 %d" % [
			version, MAP_VERSION]}
	if str(data.get("layout", "")) != "odd-r":
		return {"ok": false, "error": "Map layout '%s'，客户端只支持 odd-r" % str(
			data.get("layout", ""))}
	var cols := int(data.get("cols", 0))
	var rows := int(data.get("rows", 0))
	if cols <= 0 or rows <= 0:
		return {"ok": false, "error": "Map 尺寸无效：%dx%d" % [cols, rows]}
	var terrain: Array = data.get("terrain", [])
	if terrain.size() != cols * rows:
		return {"ok": false, "error": "Map terrain %d 格，应为 %d" % [
			terrain.size(), cols * rows]}
	for value in terrain:
		var terrain_id := int(value)
		if terrain_id < 0 or terrain_id > 7:
			return {"ok": false, "error": "Map terrain 只能是 0..7，收到 %s" % str(value)}
	var terrain_rotation := []
	var raw_rotation = data.get("terrain_rotation", [])
	if raw_rotation != null and not (raw_rotation is Array):
		return {"ok": false, "error": "Map terrain_rotation 必须是数组"}
	if raw_rotation is Array and not (raw_rotation as Array).is_empty() \
			and (raw_rotation as Array).size() != cols * rows:
		return {"ok": false, "error": "Map terrain_rotation %d 格，应为 %d" % [
			(raw_rotation as Array).size(), cols * rows]}
	for index in cols * rows:
		if raw_rotation is Array and index < (raw_rotation as Array).size():
			var rotation := int(raw_rotation[index])
			if rotation < 0 or rotation > 5:
				return {"ok": false, "error": "Map terrain_rotation[%d] 只能是 0..5，收到 %s" % [
					index, str(raw_rotation[index])]}
			terrain_rotation.append(rotation)
		else:
			terrain_rotation.append(0)
	var rules := _parse_rules(data.get("rules", null))
	if not bool(rules.ok):
		return {"ok": false, "error": "Map rules " + str(rules.error)}
	if not bool(rules.has_rules):
		for value in terrain:
			if int(value) > 1:
				# 新 0..7 地形但缺少 rules：按新协议默认值解释，仍标记旧兼容来源。
				rules.data = (HexRules.DEFAULT_RULES as Dictionary).duplicate(true)
				break
	var alliances: Array = data.get("alliances", [])
	if alliances.size() != 4:
		return {"ok": false, "error": "Map alliances 应为 4 个颜色，实际 %d" % alliances.size()}
	for value in alliances:
		if int(value) < 0 or int(value) > 3:
			return {"ok": false, "error": "Map alliance 颜色越界：%s" % str(value)}
	var bases: Array = data.get("bases", [])
	if bases.is_empty():
		return {"ok": false, "error": "Map 没有 bases"}
	var normalized_bases := []
	for index in bases.size():
		var base: Dictionary = bases[index]
		var q := int(base.get("q", -1))
		var r := int(base.get("r", -1))
		var owner := int(base.get("owner", -1))
		var maximum := int(base.get("max_hp", 0))
		if q < 0 or r < 0 or q >= cols or r >= rows:
			return {"ok": false, "error": "base[%d] 位置越界：%d,%d" % [index, q, r]}
		if owner < 0 or owner > 3:
			return {"ok": false, "error": "base[%d] owner 越界：%d" % [index, owner]}
		if maximum <= 0:
			return {"ok": false, "error": "base[%d] max_hp 无效：%d" % [index, maximum]}
		normalized_bases.append({"owner": owner, "q": q, "r": r, "max_hp": maximum})
	var sites: Array = data.get("sites", [])
	var normalized_sites := []
	for index in sites.size():
		var site: Dictionary = sites[index]
		var q := int(site.get("q", -1))
		var r := int(site.get("r", -1))
		if q < 0 or r < 0 or q >= cols or r >= rows:
			return {"ok": false, "error": "site[%d] 位置越界：%d,%d" % [index, q, r]}
		var size := str(site.get("size", "small"))
		if size != "small" and size != "large":
			return {"ok": false, "error": "site[%d] size 只能是 small/large，收到 %s" % [
				index, size]}
		var default_income := 2 if size == "large" else 1
		var income := int(site.get("income", default_income))
		if income != 1 and income != 2:
			return {"ok": false, "error": "site[%d] income 只能是 1/2，收到 %d" % [
				index, income]}
		normalized_sites.append({"id": int(site.get("id", index)), "q": q, "r": r,
			"size": size, "income": income})
	var home_radius := int(data.get("home_radius", 0))
	var site_radius := int(data.get("site_radius", 0))
	if home_radius <= 0 or site_radius <= 0:
		return {"ok": false,
			"error": "Map 半径无效：home_radius=%d site_radius=%d" % [home_radius, site_radius]}
	return {
		"ok": true,
		"error": "",
		"version": version,
		"cols": cols,
		"rows": rows,
		"layout": "odd-r",
		"terrain": terrain,
		"terrain_rotation": terrain_rotation,
		"rules": rules.data,
		"has_rules": bool(rules.has_rules),
		"bases": normalized_bases,
		"sites": normalized_sites,
		"alliances": alliances,
		"home_radius": home_radius,
		"site_radius": site_radius,
	}


static func parse_snapshot(payload: PackedByteArray) -> Dictionary:
	var parsed := _parse_json(payload)
	if not bool(parsed.ok):
		return {"ok": false, "error": "Snapshot " + str(parsed.error)}
	var data: Dictionary = parsed.data
	var version := int(data.get("version", -1))
	if version != SNAPSHOT_VERSION:
		return {"ok": false, "error": "Snapshot version %d，客户端需要 %d" % [
			version, SNAPSHOT_VERSION]}
	var required := ["viewer", "revision", "round", "active", "order", "rolls",
		"players", "hand", "deck_count", "units", "towers", "sites", "deploy", "build",
		"winner"]
	for field in required:
		if not data.has(field):
			return {"ok": false, "error": "Snapshot 缺字段 %s" % field}
	var hand: Array = data.get("hand", [])
	if hand.size() != 3:
		return {"ok": false, "error": "Snapshot hand %d 张，客户端需要 3 张" % hand.size()}
	var players: Array = data.get("players", [])
	if players.size() != 4:
		return {"ok": false, "error": "Snapshot players %d 个，应为 4" % players.size()}
	var normalized_players := []
	for index in players.size():
		var player: Dictionary = players[index]
		var owner := int(player.get("owner", index))
		if owner != index:
			return {"ok": false, "error": "player[%d].owner=%d 顺序不一致" % [index, owner]}
		normalized_players.append({
			"owner": owner,
			"hp": int(player.get("hp", 0)),
			"max_hp": int(player.get("max_hp", 0)),
			"resources": int(player.get("resources", 0)),
			"earned": int(player.get("earned", 0)),
			"territory": int(player.get("territory", 0)),
			"spear_form": int(player.get("spear_form", 0)),
			"archer_form": int(player.get("archer_form", 0)),
			"passive_unlocked": bool(player.get("passive_unlocked", false)),
			"evolution_unlocked": bool(player.get("evolution_unlocked", false)),
		})
	var normalized_units := []
	for unit in data.get("units", []):
		var normalized := {
			"id": int(unit.get("id", 0)),
			"owner": int(unit.get("owner", -1)),
			"card": int(unit.get("card", 0)),
			"form": int(unit.get("form", 0)),
			"q": int(unit.get("q", -1)),
			"r": int(unit.get("r", -1)),
			"hp": int(unit.get("hp", 0)),
			"max_hp": int(unit.get("max_hp", 0)),
			"ap": int(unit.get("ap", 0)),
			"max_ap": int(unit.get("max_ap", 0)),
			"ready": bool(unit.get("ready", false)),
			"can_attack": bool(unit.get("can_attack", false)),
			"range": int(unit.get("range", 0)),
			"damage": int(unit.get("damage", 0)),
			"moves": [],
			"targets": [],
		}
		for move in unit.get("moves", []):
			normalized.moves.append(Vector3i(int(move[0]), int(move[1]), int(move[2])))
		for target in unit.get("targets", []):
			normalized.targets.append(Vector2i(int(target[0]), int(target[1])))
		normalized_units.append(normalized)
	var normalized_towers := []
	for tower in data.get("towers", []):
		normalized_towers.append({
			"id": int(tower.get("id", 0)),
			"owner": int(tower.get("owner", -1)),
			"q": int(tower.get("q", -1)),
			"r": int(tower.get("r", -1)),
			"hp": int(tower.get("hp", 0)),
			"max_hp": int(tower.get("max_hp", 0)),
			"ready": bool(tower.get("ready", false)),
			"range": int(tower.get("range", 0)),
		})
	var normalized_sites := []
	for site in data.get("sites", []):
		var guards := int(site.get("guards_remaining", 0))
		if guards < 0:
			return {"ok": false, "error": "site[%d] guards_remaining 不能为负：%d" % [
				int(site.get("id", 0)), guards]}
		normalized_sites.append({
			"id": int(site.get("id", 0)),
			"owner": int(site.get("owner", -1)),
			"capturer": int(site.get("capturer", -1)),
			"progress": int(site.get("progress", 0)),
			"contested": bool(site.get("contested", false)),
			"guards_remaining": guards,
		})
	var normalized_rolls := []
	for roll in data.get("rolls", []):
		normalized_rolls.append({
			"player": int(roll.get("player", -1)),
			"a": int(roll.get("a", 0)),
			"b": int(roll.get("b", 0)),
			"total": int(roll.get("total", 0)),
		})
	var order := []
	for seat in data.get("order", []):
		order.append(int(seat))
	var deploy := _cells(data.get("deploy", []))
	var build := _cells(data.get("build", []))
	var normalized_hand := []
	for card in hand:
		normalized_hand.append(int(card))
	return {
		"ok": true,
		"error": "",
		"snap": {
			"version": version,
			"viewer": int(data.get("viewer", 0)),
			"revision": int(data.get("revision", 0)),
			"round": int(data.get("round", 1)),
			"active": int(data.get("active", -1)),
			"order": order,
			"rolls": normalized_rolls,
			"normal_rounds": int(data.get("normal_rounds", 16)),
			"last_round": int(data.get("last_round", 24)),
			"overtime": bool(data.get("overtime", false)),
			"winner": int(data.get("winner", -2)),
			"players": normalized_players,
			"hand": normalized_hand,
			"deck_count": int(data.get("deck_count", 0)),
			"units": normalized_units,
			"towers": normalized_towers,
			"sites": normalized_sites,
			"deploy": deploy,
			"build": build,
		},
	}


static func parse_action_reply(payload: PackedByteArray) -> Dictionary:
	var parsed := _parse_json(payload)
	if not bool(parsed.ok):
		return {"ok": false, "error": "ActionReply " + str(parsed.error)}
	var data: Dictionary = parsed.data
	if not data.has("command") or not data.has("result"):
		return {"ok": false, "error": "ActionReply 缺 command/result"}
	return {
		"ok": true,
		"command": int(data.get("command", 0)),
		"result": int(data.get("result", 0)),
		"message": str(data.get("message", "")),
	}


## S2C_Error 108 仍是二进制 u16 长度 + UTF-8，不是 JSON。
static func parse_error_text(payload: PackedByteArray) -> String:
	if payload.size() < 2:
		return "服务端错误（空负载）"
	var length := (payload[0] << 8) | payload[1]
	if length <= 0 or payload.size() < 2 + length:
		return "服务端错误（文本截断）"
	return payload.slice(2, 2 + length).get_string_from_utf8()


# ---------------------------------------------------------------- 上行载荷

static func start(color: int) -> PackedByteArray:
	return PackedByteArray([color & 0xFF])


static func rematch() -> PackedByteArray:
	return PackedByteArray()


static func deploy(hand_slot: int, q: int, r: int) -> PackedByteArray:
	var out := PackedByteArray([hand_slot & 0xFF])
	_append_i16(out, q)
	_append_i16(out, r)
	return out


static func build_arrow(q: int, r: int) -> PackedByteArray:
	var out := PackedByteArray()
	_append_i16(out, q)
	_append_i16(out, r)
	return out


static func evolve(branch: int) -> PackedByteArray:
	return PackedByteArray([branch & 0xFF])


static func end_turn() -> PackedByteArray:
	return PackedByteArray()


static func move(squad_id: int, q: int, r: int) -> PackedByteArray:
	var out := PackedByteArray()
	_append_u16(out, squad_id)
	_append_i16(out, q)
	_append_i16(out, r)
	return out


static func attack(squad_id: int, q: int, r: int) -> PackedByteArray:
	var out := PackedByteArray()
	_append_u16(out, squad_id)
	_append_i16(out, q)
	_append_i16(out, r)
	return out


static func command_name(command: int) -> String:
	match command:
		105: return "部署"
		109: return "再来一局"
		116: return "进化"
		123: return "建造箭塔"
		132: return "开始对局"
		141: return "结束回合"
		142: return "移动"
		143: return "攻击"
		_: return "命令 %d" % command


# ---------------------------------------------------------------- 内部

static func _parse_json(payload: PackedByteArray) -> Dictionary:
	var text := payload.get_string_from_utf8()
	var parser := JSON.new()
	var error := parser.parse(text)
	if error != OK:
		return {"ok": false, "error": "JSON 解析失败（第 %d 行）：%s" % [
			parser.get_error_line(), parser.get_error_message()]}
	if typeof(parser.data) != TYPE_DICTIONARY:
		return {"ok": false, "error": "JSON 顶层不是对象"}
	return {"ok": true, "error": "", "data": parser.data}


static func _is_number(value: Variant) -> bool:
	return typeof(value) == TYPE_INT or typeof(value) == TYPE_FLOAT


## Map.rules 是可选对象。缺省表示旧地图；存在时固定键按服务端口径校验，
## 缺失的键用 DEFAULT_RULES 补齐，不影响旧 0/1 地图。
static func _parse_rules(raw: Variant) -> Dictionary:
	if raw == null:
		return {"ok": true, "error": "",
			"data": (HexRules.LEGACY_RULES as Dictionary).duplicate(true),
			"has_rules": false}
	var data: Dictionary = (HexRules.DEFAULT_RULES as Dictionary).duplicate(true)
	if typeof(raw) != TYPE_DICTIONARY:
		return {"ok": false, "error": "必须是对象", "data": data, "has_rules": false}
	var source: Dictionary = raw
	for key in ["attack_cost", "capture_checks", "passive_territory", "passive_earned",
			"evolution_territory", "evolution_earned", "evolution_cost", "arrow_cost"]:
		if not source.has(key):
			continue
		if not _is_number(source[key]):
			return {"ok": false, "error": "%s 必须是数字" % key, "data": data,
				"has_rules": false}
		var value := int(source[key])
		var minimum := 1 if key == "attack_cost" or key == "capture_checks" else 0
		if value < minimum:
			return {"ok": false, "error": "%s 不能小于 %d" % [key, minimum], "data": data,
				"has_rules": false}
		data[key] = value
	if source.has("card_costs"):
		if typeof(source.card_costs) != TYPE_DICTIONARY:
			return {"ok": false, "error": "card_costs 必须是对象", "data": data,
				"has_rules": false}
		var merged: Dictionary = (data.card_costs as Dictionary).duplicate(true)
		for card_id in source.card_costs:
			var value = source.card_costs[card_id]
			if not _is_number(value):
				return {"ok": false, "error": "card_costs[%s] 必须是数字" % str(card_id),
					"data": data, "has_rules": false}
			if int(value) < 0:
				return {"ok": false, "error": "card_costs[%s] 不能为负" % str(card_id),
					"data": data, "has_rules": false}
			merged[str(card_id)] = int(value)
		data["card_costs"] = merged
	if source.has("terrain_costs"):
		if typeof(source.terrain_costs) != TYPE_ARRAY:
			return {"ok": false, "error": "terrain_costs 必须是数组", "data": data,
				"has_rules": false}
		var costs: Array = source.terrain_costs
		if costs.size() != 8:
			return {"ok": false, "error": "terrain_costs 应有 8 项，收到 %d" % costs.size(),
				"data": data, "has_rules": false}
		var normalized := []
		for value in costs:
			if not _is_number(value) or int(value) < 0:
				return {"ok": false, "error": "terrain_costs 只能是非负整数", "data": data,
					"has_rules": false}
			normalized.append(int(value))
		data["terrain_costs"] = normalized
	return {"ok": true, "error": "", "data": data, "has_rules": true}


static func _cells(values: Array) -> Array:
	var out := []
	for value in values:
		var pair: Array = value
		out.append(Vector2i(int(pair[0]), int(pair[1])))
	return out


static func _append_u16(out: PackedByteArray, value: int) -> void:
	out.append((value >> 8) & 0xFF)
	out.append(value & 0xFF)


static func _append_i16(out: PackedByteArray, value: int) -> void:
	_append_u16(out, value & 0xFFFF)
