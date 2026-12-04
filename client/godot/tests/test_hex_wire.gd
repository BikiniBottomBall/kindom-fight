# mode-3 线格式：WELCOME、Map/Snapshot JSON、命令载荷与版本拒绝。
extends SceneTree

const HexWire = preload("res://scripts/hex_wire.gd")
const HexRules = preload("res://scripts/hex_rules.gd")
const Fixture = preload("res://tests/hex_fixture.gd")

var _passed := 0
var _failed := 0


func _initialize() -> void:
	print("运行 hex 线格式/版本测试")
	_run()
	print("\n%d 通过 / %d 失败" % [_passed, _failed])
	quit(1 if _failed > 0 else 0)


func _run() -> void:
	_check_welcome()
	_check_map()
	_check_legacy_map()
	_check_snapshot()
	_check_expanded_snapshot()
	_check_action_reply()
	_check_commands()
	_check_version_mismatches()
	_check_welcome_short()
	_check_terrain_rules()


func _check_welcome() -> void:
	var info := HexWire.parse_welcome(Fixture.welcome_bytes())
	_ok(bool(info.ok), "mode 3 WELCOME 应解析成功")
	_eq(int(info.player), 0, "viewer seat 0")
	_eq(int(info.ai), 3, "3 个 AI")
	_eq(int(info.human), 1, "1 个人类")
	_eq(int(info.deck), 6, "牌组 6")
	_eq(int(info.hand), 3, "手牌 3")
	_eq(int(info.cards), 2, "卡数 2")
	_eq(int(info.mode), 3, "mode 3")
	_ok(bool(info.has_mode), "mode 字节存在")
	_ok(str(info.build).begins_with("hex-fixture"), "build stamp 文本")
	var no_mode := HexWire.parse_welcome(Fixture.welcome_without_mode())
	_ok(bool(no_mode.ok), "缺 mode 的旧 WELCOME 仍能读出字段")
	_ok(not bool(no_mode.has_mode), "缺 mode 必须标记 has_mode=false")
	_eq(int(no_mode.mode), 0, "缺 mode 时 mode=0，不能猜成 3")


func _check_welcome_short() -> void:
	var short := PackedByteArray([0, 3, 1, 4, 6, 3, 2, 0])
	var result := HexWire.parse_welcome(short)
	_ok(not bool(result.ok), "不足 7×u8+u16 的 WELCOME 必须失败")
	_ok(str(result.error).contains("至少"), "短 WELCOME 的错误说明最低字段长度")


func _check_map() -> void:
	var parsed := HexWire.parse_map(Fixture.map_bytes())
	_ok(bool(parsed.ok), "Map JSON 应解析成功")
	_eq(int(parsed.cols), 33, "cols 33")
	_eq(int(parsed.rows), 25, "rows 25")
	_eq(str(parsed.layout), "odd-r", "layout odd-r")
	_eq((parsed.terrain as Array).size(), 33 * 25, "terrain 825 格")
	_eq((parsed.bases as Array).size(), 4, "4 个核心")
	_eq((parsed.sites as Array).size(), 9, "9 个资源点")
	_eq(int(parsed.home_radius), 2, "home_radius 2")
	_eq(int(parsed.site_radius), 1, "site_radius 1")
	_eq(int(parsed.bases[0].q), 3, "核心 (3,3)")
	_eq(int(parsed.bases[3].r), 21, "核心 (29,21)")
	_eq(int(parsed.alliances[1]), 1, "座次颜色映射")
	_eq(str(parsed.sites[8].size), "large", "大资源点 size=large")
	_eq(int(parsed.sites[8].income), 2, "大资源点收入 2")
	_eq(str(parsed.sites[0].size), "small", "小资源点 size=small")
	_eq(int(parsed.sites[0].income), 1, "小资源点收入 1")
	_ok(bool(parsed.has_rules), "统一地图带 rules")
	_eq((parsed.rules.terrain_costs as Array), [1, 0, 2, 1, 0, 0, 1, 2],
		"rules.terrain_costs 原样保留")
	_eq(int(parsed.rules.evolution_territory), 3, "新进化门槛领地 3")
	_eq(int(parsed.rules.card_costs["41"]), 2, "card_costs 41=2")
	_eq(int(parsed.rules.tower_cost), 2, "rules.tower_cost 透传")
	_eq(int(parsed.rules.barracks_cost), 4, "rules.barracks_cost 透传")
	_eq(int(parsed.rules.core_hp), 45, "rules.core_hp 透传")
	_eq(int(parsed.rules.production_turns["41"]), 2, "rules.production_turns 透传")
	var passives := HexWire.parse_map(Fixture.map_bytes({"alliance_passives": [
		{"color": 0, "name": "蓝方", "passive": "近战生命 +2"},
		{"color": 1, "name": "红方", "passive": "远程攻击 +1"},
		{"color": 2, "name": "绿方", "passive": "行动 +1"},
		{"color": 3, "name": "金方", "passive": "部署 -1"},
	]}))
	_ok(bool(passives.ok), "可选 alliance_passives 不破坏 Map 解析")
	_eq(str(passives.alliance_passives[0].passive), "近战生命 +2",
		"Map.alliance_passives 原文保留")
	_eq((parsed.terrain_rotation as Array).size(), 33 * 25, "terrain_rotation 补齐 825 项")
	_eq(int(parsed.terrain_rotation[18 * 33 + 6 + 3]), 3, "展示带高地旋转 3")
	_eq(int(parsed.terrain_rotation[0]), 0, "无旋转格默认 0")
	# 八种地形都在夹具里，并且 0..7 全部被接受。
	var seen := {}
	for value in parsed.terrain:
		seen[int(value)] = true
	for kind in range(8):
		_ok(seen.has(kind), "夹具包含地形 %d" % kind)


func _check_legacy_map() -> void:
	var parsed := HexWire.parse_map(Fixture.legacy_map_bytes())
	_ok(bool(parsed.ok), "旧 25×19 Map 无 rules 仍可解析")
	_eq((parsed.terrain as Array).size(), 25 * 19, "旧地图 475 格")
	_ok(not bool(parsed.has_rules), "旧地图标记 has_rules=false")
	_eq(int(parsed.rules.evolution_territory), 2, "旧回退进化门槛仍是领地 2")
	_eq((parsed.rules.terrain_costs as Array).slice(0, 2), [1, 0],
		"旧回退地形成本保持 0/1 口径")
	_eq(str(parsed.sites[8].size), "small", "旧协议缺省按小点")
	_eq(int(parsed.sites[8].income), 1, "旧协议缺省收入 1")
	_eq((parsed.terrain_rotation as Array).size(), 25 * 19, "旧地图旋转全 0")
	_ok(not HexRules.terrain_passable(parsed, 14, 6), "旧地形 1 仍是不可通行")
	_ok(HexRules.terrain_passable(parsed, 3, 3), "旧地形 0 可通行")


func _check_snapshot() -> void:
	var parsed := HexWire.parse_snapshot(Fixture.snapshot_bytes())
	_ok(bool(parsed.ok), "Snapshot JSON 应解析成功")
	var snap: Dictionary = parsed.snap
	_eq(int(snap.viewer), 0, "viewer 0")
	_eq(int(snap.version), 1, "version 1")
	_eq((snap.hand as Array).size(), 3, "固定手牌 3")
	_eq(int(snap.hand[0]), HexRules.CARD_SPEAR, "手牌槽 0 长矛")
	_eq((snap.players as Array).size(), 4, "四家玩家")
	_eq((snap.order as Array).size(), 4, "最终顺序 4 席")
	_eq((snap.rolls as Array).size(), 4, "四颗骰子记录")
	_eq((snap.units as Array).size(), 4, "4 支兵团（含 1 支中立守军）")
	_eq((snap.deploy as Array).size() > 0, true, "有合法部署格")
	_eq((snap.build as Array).size() > 0, true, "有合法建造格")
	var unit: Dictionary = snap.units[0]
	_eq(int(unit.ap), 3, "兵团独立 AP")
	_eq(unit.moves[0], Vector3i(5, 3, 1), "moves 保留 q,r,cost")
	_eq(unit.targets[0], Vector2i(6, 3), "targets 转成 Vector2i")
	var guard: Dictionary = snap.units[3]
	_eq(int(guard.owner), -1, "中立守军 owner=-1")
	_eq(int(guard.card), HexRules.CARD_SPEAR, "中立守军沿用 card 字段")
	_eq(int(guard.hp), 320, "中立守军沿用 hp 字段")
	_eq((snap.sites as Array).size(), 9, "9 个资源点状态")
	_ok(bool(snap.sites[2].contested), "争夺状态保留")
	_eq(int(snap.sites[8].guards_remaining), 1, "大点剩余守军 1")
	_eq(int(snap.sites[0].guards_remaining), 0, "无守军点为 0")
	var old_sites := []
	for site in Fixture.base_snapshot().sites:
		old_sites.append({"id": int(site.id), "owner": int(site.owner),
			"capturer": int(site.capturer), "progress": int(site.progress),
			"contested": bool(site.contested)})
	var legacy := HexWire.parse_snapshot(Fixture.snapshot_bytes({"sites": old_sites}))
	_ok(bool(legacy.ok), "旧 Snapshot.sites 没有 guards_remaining 仍可解析")
	_eq(int(legacy.snap.sites[8].guards_remaining), 0, "旧协议守军缺省 0")


func _check_expanded_snapshot() -> void:
	var parsed := HexWire.parse_snapshot(Fixture.expanded_snapshot_bytes())
	_ok(bool(parsed.ok), "构筑快照应解析成功")
	var snap: Dictionary = parsed.snap
	_eq((snap.hand_details as Array).size(), 3, "hand_details 与手牌对齐 3 张")
	var spear: Dictionary = snap.hand_details[0]
	_eq(str(spear.kind), "unit", "hand_details kind=unit")
	_eq(int(spear.damage), 4, "hand_details 精确攻击")
	_eq(int(spear.hp), 17, "hand_details 精确生命")
	_eq(int(spear.ap), 4, "hand_details 精确 AP")
	_eq(str(spear.modifier), "近战生命 +2", "hand_details 被动修饰文本")
	_eq(spear.targets[0], Vector2i(5, 4), "hand_details targets 转 Vector2i")
	_ok(bool(spear.requires_target), "兵团卡需目标")
	var event: Dictionary = snap.hand_details[2]
	_eq(str(event.kind), "event", "事件卡 kind")
	_ok(not bool(event.requires_target), "无目标事件卡")
	_eq((snap.barracks_build as Array).size(), 2, "barracks_build 合法格")
	_ok(bool(snap.can_discard), "can_discard 透传")
	var defense: Dictionary = snap.towers[0]
	_eq(int(defense.kind), 0, "塔 kind=0 防御")
	_eq(int(defense.damage), 2, "塔攻击")
	_eq(int(defense.production), 500, "塔循环生产卡 id")
	_eq(str(defense.production_choices[0].name), "基础陷阱", "塔生产选项名称")
	var evolve_tower: Dictionary = snap.towers[3]
	_eq(int(evolve_tower.kind), 2, "进化塔 kind=2")
	_eq(int(evolve_tower.evolution_choices[0].cost), 3, "进化选项费用")
	var effects: Dictionary = snap.effects
	_eq((effects.event_cells as Array).size(), 2, "事件格 2 个")
	_ok(not bool(effects.event_cells[0].used), "未触发事件格")
	_ok(bool(effects.event_cells[1].used), "已触发事件格")
	_eq((effects.traps as Array).size(), 1, "只含 viewer 己方陷阱")
	_eq(int(effects.traps[0].q), 3, "陷阱坐标")
	_eq(effects.blocked[0], Vector2i(4, 5), "封印格转 Vector2i")
	_ok(bool(effects.weather), "天气 bool")
	_ok(str(effects.log[0]).contains("d20=12"), "公开日志原文")
	# 缺失 hand_details 的旧帧仍回退，不因新字段拒绝。
	var legacy := HexWire.parse_snapshot(Fixture.snapshot_bytes())
	_eq((legacy.snap.hand_details as Array).size(), 0, "旧快照 hand_details 为空表")
	_eq((legacy.snap.effects.event_cells as Array).size(), 0, "旧快照 effects 默认空")


func _check_action_reply() -> void:
	var reply := HexWire.parse_action_reply(
		Fixture.action_reply(HexWire.C2S_MOVE, 4, "not your turn"))
	_ok(bool(reply.ok), "ActionReply JSON 解析")
	_eq(int(reply.command), HexWire.C2S_MOVE, "回复 command")
	_eq(int(reply.result), 4, "非零 result")
	_eq(str(reply.message), "not your turn", "回复 message")
	var bad := HexWire.parse_action_reply("not json".to_utf8_buffer())
	_ok(not bool(bad.ok), "坏 JSON 必须拒绝")


func _check_commands() -> void:
	_eq_hex(HexWire.start(2), "02", "Start 一字节颜色")
	_eq_hex(HexWire.deploy(2, 3, 4), "0200030004", "Deploy u8 slot + i16 col,row")
	_eq_hex(HexWire.build_arrow(7, 6), "00070006", "BuildArrow i16 col,row")
	_eq_hex(HexWire.evolve(3), "03", "Evolve 一字节分支")
	_eq(HexWire.end_turn(), PackedByteArray(), "EndTurn 空载荷")
	_eq(HexWire.rematch(), PackedByteArray(), "Rematch 空载荷")
	_eq_hex(HexWire.move(300, 3, 4), "012c00030004", "Move u16 squad + i16 col,row")
	_eq_hex(HexWire.attack(65535, -1, 18), "ffffffff0012", "Attack 无符号 u16 + 有符号 i16")
	_eq_hex(HexWire.structure_build(2, -1, 18), "0102ffff0012",
		"145 建造 u8 子命令+kind + i16 col,row")
	_eq_hex(HexWire.structure_production(300, 41), "02012c29",
		"145 选择生产 u16 建筑 + u8 卡 id")
	_eq_hex(HexWire.structure_demolish(13), "03000d", "145 拆除 u16 建筑")
	_eq_hex(HexWire.structure_discard(2), "0402", "145 弃牌 u8 槽位")
	_eq_hex(HexWire.structure_evolve(13, 1), "05000d01",
		"145 兵团进化 u16 建筑 + u8 分支")
	_eq(HexWire.command_name(142), "移动", "命令文案")
	_eq(HexWire.command_name(145), "建造/生产", "145 命令文案")


func _check_version_mismatches() -> void:
	var map_version := HexWire.parse_map(Fixture.map_bytes({"version": 2}))
	_ok(not bool(map_version.ok), "Map version 2 必须拒绝")
	_ok(str(map_version.error).contains("version"), "Map 版本错误说明")
	var layout := HexWire.parse_map(Fixture.map_bytes({"layout": "even-r"}))
	_ok(not bool(layout.ok), "非 odd-r layout 必须拒绝")
	var bad_size := Fixture.SITES.duplicate(true)
	bad_size[0]["size"] = "medium"
	var site_size := HexWire.parse_map(Fixture.map_bytes({"sites": bad_size}))
	_ok(not bool(site_size.ok), "非法 site.size 必须拒绝")
	var bad_income := Fixture.SITES.duplicate(true)
	bad_income[1]["income"] = 3
	var site_income := HexWire.parse_map(Fixture.map_bytes({"sites": bad_income}))
	_ok(not bool(site_income.ok), "非法 site.income 必须拒绝")
	var terrain := HexWire.parse_map(Fixture.map_bytes({"terrain": [0, 1]}))
	_ok(not bool(terrain.ok), "terrain 数量不匹配必须拒绝")
	var terrain_range := Fixture.map_data()
	terrain_range.terrain[0] = 8
	_ok(not bool(HexWire.parse_map(JSON.stringify(terrain_range).to_utf8_buffer()).ok),
		"terrain 8 必须拒绝")
	var rotation_range := Fixture.map_data()
	rotation_range.terrain_rotation[0] = 6
	_ok(not bool(HexWire.parse_map(JSON.stringify(rotation_range).to_utf8_buffer()).ok),
		"terrain_rotation 6 必须拒绝")
	var rotation_size := Fixture.map_data()
	rotation_size.terrain_rotation = [0, 1]
	_ok(not bool(HexWire.parse_map(JSON.stringify(rotation_size).to_utf8_buffer()).ok),
		"terrain_rotation 数量不匹配必须拒绝")
	var bad_costs := Fixture.RULES.duplicate(true)
	bad_costs.terrain_costs = [1, 0]
	_ok(not bool(HexWire.parse_map(Fixture.map_bytes({"rules": bad_costs})).ok),
		"terrain_costs 不是 8 项必须拒绝")
	var bad_card_costs := Fixture.RULES.duplicate(true)
	bad_card_costs.card_costs = {"40": -1}
	_ok(not bool(HexWire.parse_map(Fixture.map_bytes({"rules": bad_card_costs})).ok),
		"负 card_costs 必须拒绝")
	var snap_version := HexWire.parse_snapshot(Fixture.snapshot_bytes({"version": 2}))
	_ok(not bool(snap_version.ok), "Snapshot version 2 必须拒绝")
	var hand := HexWire.parse_snapshot(Fixture.snapshot_bytes({"hand": [40, 41]}))
	_ok(not bool(hand.ok), "手牌不是 3 张必须拒绝")
	var players := HexWire.parse_snapshot(Fixture.snapshot_bytes({"players": []}))
	_ok(not bool(players.ok), "玩家不是 4 家必须拒绝")
	var error := HexWire.parse_error_text(Fixture.error_bytes("old server"))
	_eq(error, "old server", "108 仍是二进制长度前缀文本")


func _check_terrain_rules() -> void:
	var parsed := HexWire.parse_map(Fixture.map_bytes())
	var cost_expect := {0: 1, 1: 0, 2: 2, 3: 1, 4: 0, 5: 0, 6: 1, 7: 2}
	var showcase := {0: 6, 1: 7, 2: 8, 3: 9, 4: 10, 5: 11, 6: 12, 7: 13}
	for kind in range(8):
		var cell := Vector2i(showcase[kind], 18)
		_eq(HexRules.terrain_at(parsed, cell.x, cell.y), kind,
			"展示带地形 %d" % kind)
		_eq(HexRules.terrain_cost(parsed, cell.x, cell.y), cost_expect[kind],
			"地形 %d 权威成本" % kind)
		_eq(HexRules.terrain_passable(parsed, cell.x, cell.y),
			cost_expect[kind] > 0, "地形 %d 可通行判定" % kind)
	_ok(HexRules.terrain_label(parsed, 8, 18).contains("林地 · 移动成本 2"),
		"林地 hover 显示成本 2，不误判不可通行")
	_ok(HexRules.terrain_label(parsed, 12, 18).contains("桥 · 移动成本 1"),
		"桥 hover 显示可通行")
	_ok(HexRules.terrain_label(parsed, 13, 18).contains("浅滩 · 移动成本 2"),
		"浅滩 hover 显示成本 2")
	_ok(HexRules.terrain_label(parsed, 7, 18).contains("岩石 · 不可通行"),
		"岩石 hover 显示不可通行")
	_ok(not HexRules.terrain_label(parsed, 8, 18).contains("旋转"),
		"旋转不进入用户文案")
	_eq(HexRules.card_cost(parsed, HexRules.CARD_SPEAR), 1, "rules 卡费 40=1")
	_eq(HexRules.card_cost(parsed, HexRules.CARD_ARCHER), 2, "rules 卡费 41=2")
	_eq(HexRules.arrow_cost(parsed), 2, "rules 箭塔 2")
	_eq(HexRules.build_cost(parsed, 0), 2, "防御塔费来自 rules")
	_eq(HexRules.build_cost(parsed, 5), 4, "兵营费来自 rules")
	_eq(HexRules.capture_checks(parsed), 2, "rules 占领检查 2")
	_eq(HexRules.attack_cost(parsed), 1, "rules 攻击 1 AP")


func _eq_hex(actual: PackedByteArray, expected_hex: String, what: String) -> void:
	var text := ""
	for byte in actual:
		text += "%02x" % byte
	if text == expected_hex:
		_passed += 1
	else:
		_failed += 1
		printerr("  [FAIL] %s：实际 %s，期望 %s" % [what, text, expected_hex])


func _ok(condition: bool, what: String) -> void:
	if condition:
		_passed += 1
	else:
		_failed += 1
		printerr("  [FAIL] ", what)


func _eq(actual: Variant, expected: Variant, what: String) -> void:
	if actual == expected:
		_passed += 1
	else:
		_failed += 1
		printerr("  [FAIL] %s：实际 %s，期望 %s" % [what, str(actual), str(expected)])
