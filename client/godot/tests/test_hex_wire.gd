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
	_check_legacy_map_sites()
	_check_snapshot()
	_check_action_reply()
	_check_commands()
	_check_version_mismatches()
	_check_welcome_short()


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
	_eq(int(parsed.cols), 25, "cols 25")
	_eq(int(parsed.rows), 19, "rows 19")
	_eq(str(parsed.layout), "odd-r", "layout odd-r")
	_eq((parsed.terrain as Array).size(), 25 * 19, "terrain 475 格")
	_eq((parsed.bases as Array).size(), 4, "4 个核心")
	_eq((parsed.sites as Array).size(), 9, "9 个资源点")
	_eq(int(parsed.home_radius), 2, "home_radius 2")
	_eq(int(parsed.site_radius), 1, "site_radius 1")
	_eq(int(parsed.bases[0].q), 3, "核心 (3,3)")
	_eq(int(parsed.bases[3].r), 15, "核心 (21,15)")
	_eq(int(parsed.alliances[1]), 1, "座次颜色映射")
	_eq(str(parsed.sites[8].size), "large", "大资源点 size=large")
	_eq(int(parsed.sites[8].income), 2, "大资源点收入 2")
	_eq(str(parsed.sites[0].size), "small", "小资源点 size=small")
	_eq(int(parsed.sites[0].income), 1, "小资源点收入 1")


func _check_legacy_map_sites() -> void:
	var legacy := []
	for site in Fixture.SITES:
		legacy.append({"id": int(site.id), "q": int(site.q), "r": int(site.r)})
	var parsed := HexWire.parse_map(Fixture.map_bytes({"sites": legacy}))
	_ok(bool(parsed.ok), "旧 Map.sites 没有 size/income 仍可解析")
	_eq(str(parsed.sites[8].size), "small", "旧协议缺省按小点")
	_eq(int(parsed.sites[8].income), 1, "旧协议缺省收入 1")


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
	_eq(HexWire.command_name(142), "移动", "命令文案")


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
	var snap_version := HexWire.parse_snapshot(Fixture.snapshot_bytes({"version": 2}))
	_ok(not bool(snap_version.ok), "Snapshot version 2 必须拒绝")
	var hand := HexWire.parse_snapshot(Fixture.snapshot_bytes({"hand": [40, 41]}))
	_ok(not bool(hand.ok), "手牌不是 3 张必须拒绝")
	var players := HexWire.parse_snapshot(Fixture.snapshot_bytes({"players": []}))
	_ok(not bool(players.ok), "玩家不是 4 家必须拒绝")
	var error := HexWire.parse_error_text(Fixture.error_bytes("old server"))
	_eq(error, "old server", "108 仍是二进制长度前缀文本")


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
