# 快照解析器 —— 和 C++ `wire::encode_snapshot` 逐字段对应。
#
# 为什么单独成文件：
#   1. main.gd 只管"拿到数据后怎么显示"，字段顺序改错不会静默错位；
#   2. 它能脱网单测 —— tests/test_snapshot.gd 用手写黄金字节逐字段断言。
#
# 规矩：读之前先检查剩余字节，不够就返回 ok=false（不要返回半截垃圾数据）。
extends RefCounted

const OUTPOST_KIND := 4
const REGION_OBJECTIVE_KIND := 5
const HOME_OUTPOST_KIND := 6
const REGION_RESOURCE_KIND := 7
const REGION_SNAPSHOT_VERSION := 1
const VISION_CELL := 160
const VISION_COLS := 30
const VISION_ROWS := 20


class Cursor:
	var buf: StreamPeerBuffer
	var ok := true
	var error := ""

	func _init(payload: PackedByteArray) -> void:
		buf = StreamPeerBuffer.new()
		buf.big_endian = true
		buf.data_array = payload

	func left() -> int:
		return buf.get_size() - buf.get_position()

	func _need(count: int) -> bool:
		if not ok:
			return false
		if left() < count:
			ok = false
			error = "快照截断：需要 %d 字节，只剩 %d（位置 %d / 总长 %d）" % [
				count, left(), buf.get_position(), buf.get_size()]
			return false
		return true

	func u8() -> int:
		return buf.get_u8() if _need(1) else 0

	func u16() -> int:
		return buf.get_u16() if _need(2) else 0

	func i16() -> int:
		return buf.get_16() if _need(2) else 0

	func u32() -> int:
		return buf.get_u32() if _need(4) else 0

	func bytes(count: int) -> PackedByteArray:
		return buf.get_data(count)[1] if _need(count) else PackedByteArray()


static func parse(payload: PackedByteArray, prototype := false) -> Dictionary:
	var c := Cursor.new(payload)
	var snap := {}

	snap["tick"] = c.u32()
	# 线上顺序：人力、人力上限、物资、能源、科技、领地
	var manpower := c.u16()
	var manpower_cap := c.u16()
	var materiel := c.u16()
	var energy := c.u16()
	var tech := c.u16()
	var territory := c.u16()
	snap["manpower_cap"] = manpower_cap
	snap["res"] = [manpower, materiel, energy, tech, territory]

	var hand := []
	for i in c.u8():
		var card_id := c.u16()
		# 地区战牌堆抽空后手牌槽是空的：0xFFFF 表示空槽。
		hand.append(-1 if card_id == 0xFFFF else card_id)
	snap["hand"] = hand

	var bases := []
	for i in 4:
		bases.append(c.u16())
	snap["bases"] = bases

	var towers := []
	for i in c.u8():
		towers.append({
			"owner": c.u8(), "id": c.u16(), "progress": c.u8(),
			"x": c.i16(), "y": c.i16(),
			"hp": c.u16(), "max_hp": c.u16(),
		})
	snap["towers"] = towers

	var units := []
	for i in c.u16():
		units.append({
			"id": c.u16(), "owner": c.u8(), "type": c.u8(),
			"x": c.i16(), "y": c.i16(),
			"hp": c.u16(), "max": c.u16(), "flags": c.u8(),
		})
	snap["units"] = units

	var buildings := []
	for i in c.u8():
		buildings.append({
			"owner": c.u8(), "type": c.u8(),
			"x": c.i16(), "y": c.i16(),
			"hp": c.u16(), "max": c.u16(), "progress": c.u8(),
			"train_unit": c.u8(), "rally_x": c.i16(), "rally_y": c.i16(),
		})
	snap["buildings"] = buildings

	var effects := []
	for i in c.u8():
		effects.append({
			"kind": c.u8(), "owner": c.u8(),
			"x": c.i16(), "y": c.i16(),
			"radius": c.u16(), "ttl": c.u8(),
		})
	snap["effects"] = effects

	snap["phase"] = c.u8()
	snap["remaining"] = c.u16()
	snap["alive"] = c.u8()
	snap["weather"] = c.u8()
	snap["day_phase"] = c.u8()
	snap["hq_state"] = c.u8()
	snap["event"] = c.u8()
	snap["event_left"] = c.u16()

	# 地图片区：位置 + 半径 + 归属 + 占点进度 + 城镇核心
	var nodes := []
	for i in c.u8():
		var kind := c.u8()
		var x := c.i16()
		var y := c.i16()
		var owner := c.u8() - 1
		var progress := c.u8()
		var capturer := c.u8() - 1
		var flags := c.u8()
		if kind > (REGION_RESOURCE_KIND if prototype else 3):
			push_warning("节点 kind 异常=%d（快照解析可能错位）" % kind)
			kind = 0
		nodes.append({
			"kind": kind, "x": x, "y": y,
			"owner": owner, "progress": progress, "capturer": capturer, "flags": flags,
			"radius": c.u16(), "core_hp": c.u16(), "core_max": c.u16(),
		})
	snap["nodes"] = nodes
	if not nodes.is_empty() and int(nodes[0].kind) == REGION_OBJECTIVE_KIND:
		snap["region_battle"] = true

	# 局内成长树：12 个节点（是否点亮 + 价格）
	var upgrades := []
	for i in c.u8():
		upgrades.append({"taken": c.u8() != 0, "cost": c.u16()})
	snap["upgrades"] = upgrades
	snap["building_cap"] = c.u8()
	snap["tower_cap"] = c.u8()
	if prototype:
		snap["prototype"] = {
			"site": Vector2(c.i16(), c.i16()),
			"capacity": c.u8(), "talent": c.u8(),
			"opening_left": c.u8(), "build_left": c.u8(),
			"resource": c.u8(),
			"squads": {},
		}
		for i in c.u8():
			var id := c.u16()
			snap.prototype.squads[id] = {
				"owner": c.u8(), "slot": c.u8(), "order": c.u8(),
				"members": c.u8(),
				"target": Vector2(c.i16(), c.i16()),
			}
		var tower_details := {}
		for i in c.u8():
			var tower_id := c.u16()
			tower_details[tower_id] = {"kind": c.u8(), "disabled": c.u8()}
		for tower in towers:
			tower.merge(tower_details.get(int(tower.id), {}))
		snap.prototype.walls = []
		for i in c.u8():
			snap.prototype.walls.append({
				"center": Vector2(c.i16(), c.i16()), "owner": c.u8(),
				"vertical": c.u8() != 0, "left": c.u8(),
			})
		snap.prototype.storm_left = c.u8()
		snap.prototype.regen_seconds = c.u8()
		snap.prototype.truces = []
		for i in 4:
			snap.prototype.truces.append({"partner": c.u8() - 1, "left": c.u8()})
		snap.prototype.vision = c.bytes(VISION_COLS * VISION_ROWS)
		# 地区战附加字段（旧模式没有）：牌堆剩余张数
		if snap.get("region_battle", false):
			snap.prototype.deck_count = c.u8()

	# 地区战扩展块（版本 1，8 字节）。旧服务端没有这一段：
	# 不要退回旧玩法，main 会用它明确提示重新构建/重启服务端。
	snap["region"] = {}
	snap["region_extension"] = false
	snap["region_missing_extension"] = false
	snap["region_version"] = -1
	if prototype and snap.get("region_battle", false):
		if c.left() < 8:
			snap["region_missing_extension"] = true
		else:
			var version := c.u8()
			var region_territory := c.u8()
			# 两个 u16 走现有游标：大端。设计稿正文的 little-endian 是笔误。
			var region_resource := c.u16()
			var region_earned := c.u16()
			var region_unlock_flags := c.u8()
			var region_forms := c.u8()
			snap["region_version"] = version
			snap["region"] = {
				"territory": region_territory,
				"resource": region_resource,
				"earned": region_earned,
				"passive_unlocked": (region_unlock_flags & 1) != 0,
				"evolution_unlocked": (region_unlock_flags & 2) != 0,
				"spear_form": region_forms & 3,
				"archer_form": (region_forms >> 2) & 3,
				"unlock_flags": region_unlock_flags,
				"forms": region_forms,
			}
			snap["region_extension"] = version == REGION_SNAPSHOT_VERSION
			if version != REGION_SNAPSHOT_VERSION:
				push_warning("地区战快照扩展版本 %d，客户端只认 %d" % [
					version, REGION_SNAPSHOT_VERSION])

	snap["ok"] = c.ok
	snap["error"] = c.error
	snap["bytes_left"] = c.left()
	if c.ok and c.left() != 0:
		# 不是致命错误，但说明编码/解析顺序已经不一致，必须立刻看到
		push_warning("快照还有 %d 字节没读（编码/解析顺序不一致）" % c.left())
	return snap
