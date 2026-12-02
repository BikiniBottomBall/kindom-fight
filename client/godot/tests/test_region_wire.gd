# 新地区战线格式的脱网回归：快照扩展 v1、9+4 节点、固定手牌 3、
# 以及 HUD 依赖的进化/放置规则。旧服务端缺扩展时必须被识别出来。
#
#   godot --headless --path client/godot --script res://tests/test_region_wire.gd
extends SceneTree

const Parser = preload("res://scripts/snapshot_parser.gd")
const Rules = preload("res://scripts/region_rules.gd")

var _passed := 0
var _failed := 0


func _initialize() -> void:
	print("运行地区战线格式 + HUD 规则测试")
	_run()
	print("\n%d 通过 / %d 失败" % [_passed, _failed])
	quit(1 if _failed > 0 else 0)


func _run() -> void:
	_check_region_extension()
	_check_missing_extension()
	_check_unsupported_extension()
	_check_region_rules()
	_check_card_variants()
	_check_tower_placement()
	_check_seat_color_mapping()


# ---------------------------------------------------------------- 快照字节

func _u8(out: PackedByteArray, value: int) -> void:
	out.append(value & 0xFF)


func _u16(out: PackedByteArray, value: int) -> void:
	out.append((value >> 8) & 0xFF)
	out.append(value & 0xFF)


func _i16(out: PackedByteArray, value: int) -> void:
	_u16(out, value & 0xFFFF)


func _u32(out: PackedByteArray, value: int) -> void:
	out.append((value >> 24) & 0xFF)
	out.append((value >> 16) & 0xFF)
	out.append((value >> 8) & 0xFF)
	out.append(value & 0xFF)


func _node(out: PackedByteArray, kind: int, x: int, y: int, owner: int, progress: int,
		capturer: int, flags: int, radius: int) -> void:
	_u8(out, kind)
	_i16(out, x)
	_i16(out, y)
	_u8(out, owner + 1)
	_u8(out, progress)
	_u8(out, capturer + 1)
	_u8(out, flags)
	_u16(out, radius)
	_u16(out, 0)
	_u16(out, 0)


func _build_region_snapshot(with_extension := true, version := 1) -> PackedByteArray:
	var out := PackedByteArray()
	_u32(out, 400)                 # tick
	_u16(out, 2)                   # manpower
	_u16(out, 3)                   # cap
	_u16(out, 4)                   # materiel
	_u16(out, 5)                   # energy
	_u16(out, 6)                   # tech
	_u16(out, 2)                   # territory（旧字段，HUD 用 region）
	_u8(out, 3)                    # 手牌 3
	for id in [Rules.SPEAR_ID, Rules.ARCHER_ID, Rules.SPEAR_ID]:
		_u16(out, id)
	for hp in [5200, 5200, 5200, 5200]:
		_u16(out, hp)
	_u8(out, 0)                    # towers
	_u16(out, 0)                   # units
	_u8(out, 0)                    # buildings
	_u8(out, 0)                    # effects
	_u8(out, 1)                    # phase
	_u16(out, 360)                 # remaining
	_u8(out, 4)                    # alive
	_u8(out, 0)
	_u8(out, 50)
	_u8(out, 0)
	_u8(out, 0)
	_u16(out, 0)
	_u8(out, 13)                   # 1 中央 + 8 资源 + 4 家园
	_node(out, Rules.KIND_CENTER, 2400, 1600, -1, 0, -1, 0, 240)
	for i in 8:
		_node(out, Rules.KIND_RESOURCE, 400 + i * 500, 500 + (i % 2) * 900, -1, 0, -1, 0, 180)
	for p in 4:
		_node(out, Rules.KIND_HOME, 300 + p * 1400, 300, p, 0, -1, 1, 320)
	_u8(out, 0)                    # upgrades
	_u8(out, 0)                    # building cap
	_u8(out, 0)                    # tower cap
	# prototype：位置/资源/兵团/塔详情/墙/风暴/停战/视野/牌堆
	_i16(out, 0)
	_i16(out, 0)
	_u8(out, 0)                    # capacity
	_u8(out, 0)                    # talent
	_u8(out, 0)                    # opening
	_u8(out, 0)                    # build_left
	_u8(out, 7)                    # AP resource
	_u8(out, 0)                    # squads
	_u8(out, 0)                    # tower details
	_u8(out, 0)                    # walls
	_u8(out, 0)                    # storm
	_u8(out, 4)                    # regen
	for p in 4:
		_u8(out, 0)
		_u8(out, 0)
	out.append_array(PackedByteArray())
	out.resize(out.size() + 600)   # vision
	_u8(out, 3)                    # deck count
	if with_extension:
		_u8(out, version)
		_u8(out, 2)                # territory
		_u16(out, 300)             # resource（大端 0x012C）
		_u16(out, 500)             # earned（大端 0x01F4）
		_u8(out, 3)                # passive + evolution flags
		_u8(out, Rules.FORM_SECOND | (Rules.FORM_FIRST << 2))
	return out


func _check_region_extension() -> void:
	var snap: Dictionary = Parser.parse(_build_region_snapshot(), true)
	_ok(bool(snap.get("ok", false)), "地区战完整快照应解析成功")
	_ok(bool(snap.get("region_extension", false)), "region_extension 应为 true")
	_ok(not bool(snap.get("region_missing_extension", true)), "不应误报缺少扩展")
	_eq(int(snap.get("bytes_left", -1)), 0, "扩展解析后不该有剩余字节")
	_eq(int(snap.get("hand", []).size()), 3, "手牌 3")
	var region: Dictionary = snap.region
	_eq(int(region.territory), 2, "扩展 territory")
	_eq(int(region.resource), 300, "扩展 resource 必须按大端 u16 解析")
	_eq(int(region.earned), 500, "扩展 earned 必须按大端 u16 解析")
	_ok(bool(region.passive_unlocked), "unlock bit0 = 部署被动")
	_ok(bool(region.evolution_unlocked), "unlock bit1 = 分支资格")
	_eq(int(region.spear_form), 2, "长矛 form 在 bits0..1")
	_eq(int(region.archer_form), 1, "弓手 form 在 bits2..3")
	_eq(Rules.resource_points(snap).size(), 9, "资源点 = 1 中央 + 8 普通")
	_eq(Rules.home_markers(snap).size(), 4, "家园标记 4 个")
	_eq(Rules.territory_count(snap, 0), 1, "开局家园算 1 块领地")
	_eq(Rules.arrow_tower_count(snap, 0), 0, "没有箭塔")


func _check_missing_extension() -> void:
	var snap: Dictionary = Parser.parse(_build_region_snapshot(false), true)
	_ok(bool(snap.get("ok", false)), "缺扩展时基础快照仍可解析")
	_ok(bool(snap.get("region_missing_extension", false)), "旧服务端必须标记 region_missing_extension")
	_ok(not bool(snap.get("region_extension", true)), "缺扩展不能当新版")
	_ok((snap.get("region", {}) as Dictionary).is_empty(), "缺扩展时 region 为空")


func _check_unsupported_extension() -> void:
	var snap: Dictionary = Parser.parse(_build_region_snapshot(true, 2), true)
	_eq(int(snap.get("region_version", -1)), 2, "版本号原样读出")
	_ok(not bool(snap.get("region_extension", true)), "非 v1 扩展必须拒绝")
	_eq(int(snap.region.resource), 300, "非 v1 仍按同布局读出，便于诊断")


func _check_region_rules() -> void:
	var snap: Dictionary = Parser.parse(_build_region_snapshot(), true)
	var passive := Rules.passive_state(snap)
	_ok(bool(passive.unlocked), "flags bit0 时部署被动显示已解锁")
	var evo := Rules.evolution_state(snap)
	_ok(bool(evo.unlocked), "flags bit1 时分支显示已解锁")
	var guard := Rules.branch_state(snap, 0)
	_ok(not bool(guard.enabled), "长矛已选第二形态时守卫不可再选")
	_ok(not bool(guard.selected), "守卫不是当前选择")
	_ok(str(guard.reason).contains("已选"), "已选另一分支要给出明确原因")
	var assault := Rules.branch_state(snap, 1)
	_ok(bool(assault.selected), "长矛第二形态被标成已选")
	var archer_first := Rules.branch_state(snap, 2)
	_ok(not bool(archer_first.enabled), "弓手第一形态已选")
	_ok(bool(archer_first.selected), "弓手第一形态选中状态")

	var locked: Dictionary = snap.duplicate(true)
	locked.region.resource = 0
	locked.region.evolution_unlocked = false
	locked.region.territory = 1
	locked.region.earned = 2
	locked.region.spear_form = 0
	locked.region.archer_form = 0
	var state := Rules.branch_state(locked, 0)
	_ok(not bool(state.enabled), "未达门槛不可进化")
	_ok(str(state.reason).contains("领地 1/2"), "锁定原因要含领地进度")
	_ok(str(state.reason).contains("累计进化 2/7"), "锁定原因要含累计进化进度")
	locked.region.evolution_unlocked = true
	state = Rules.branch_state(locked, 0)
	_ok(not bool(state.enabled), "已解锁但资源不足不可进化")
	_ok(str(state.reason).contains("需 7 进化资源"), "资源不足原因要含花费")
	locked.region.resource = 7
	state = Rules.branch_state(locked, 0)
	_ok(bool(state.enabled), "满足门槛和资源后按钮可用")


func _check_card_variants() -> void:
	var snap: Dictionary = Parser.parse(_build_region_snapshot(), true)
	var spear := Rules.card_info(Rules.SPEAR_ID, snap)
	_eq(int(spear.id), Rules.SPEAR_ID, "进化不改变卡牌 ID")
	_eq(int(spear.ap), 1, "长矛费用仍是 1 AP")
	_eq(int(spear.form), Rules.FORM_SECOND, "卡面读长矛第二形态")
	_ok(str(spear.name) == "突击枪阵", "长矛变体名")
	_eq(int(spear.costs.size()), 0, "地区战卡面不再显示旧四项资源")
	var archer := Rules.card_info(Rules.ARCHER_ID, snap)
	_eq(int(archer.ap), 2, "弓手费用仍是 2 AP")
	_ok(str(archer.name) == "长射弓队", "弓手变体名")
	_eq(int(archer.branch), 2, "弓手变体索引")


func _check_tower_placement() -> void:
	var snap := {
		"region_battle": true,
		"prototype": {"resource": 2, "opacity": 0},
		"nodes": [
			{"kind": Rules.KIND_HOME, "x": 0, "y": 0, "owner": 0, "radius": 300},
			{"kind": Rules.KIND_HOME, "x": 600, "y": 0, "owner": 0, "radius": 300},
			{"kind": Rules.KIND_RESOURCE, "x": -600, "y": 0, "owner": 1, "radius": 300},
		],
		"towers": [],
	}
	var ok := Rules.can_build_arrow(snap, 0, Vector2(100, 0), [])
	_ok(bool(ok.ok), "己方家园内可建箭塔")
	snap.towers = [{"owner": 0, "kind": 1, "x": 10, "y": 0}]
	ok = Rules.can_build_arrow(snap, 0, Vector2(100, 0), [])
	_ok(not bool(ok.ok), "同一块领地已有塔时拒绝")
	_ok(str(ok.reason).contains("已经有一座塔"), "已有塔要说明每块领地一座")
	ok = Rules.can_build_arrow(snap, 0, Vector2(700, 0), [])
	_ok(bool(ok.ok), "另一块己方领地仍可同时建塔（12s 是施工时间不是全局冷却）")
	snap.towers = []
	ok = Rules.can_build_arrow(snap, 0, Vector2(100, 0), [Vector2(80, 0)])
	_ok(not bool(ok.ok), "待确认的塔也占用该领地")
	snap.prototype.resource = 1
	ok = Rules.can_build_arrow(snap, 0, Vector2(700, 0), [])
	_ok(not bool(ok.ok), "行动点不足拒绝")
	_ok(str(ok.reason).contains("行动点不足"), "行动点不足原因")
	snap.prototype.resource = 2
	ok = Rules.can_build_arrow(snap, 0, Vector2(2500, 2500), [])
	_ok(not bool(ok.ok), "不在己方领地拒绝")


func _check_seat_color_mapping() -> void:
	var node := {"kind": Rules.KIND_RESOURCE, "owner": 1, "progress": 0, "capturer": -1,
		"flags": 0}
	var text := Rules.node_state_text(node, 0, [2, 0, 1, 3])
	_ok(text.contains(Rules.faction_name(0)), "座位 1 的联盟是 0，应显示蓝方")
	_ok(not text.contains(Rules.faction_name(1)), "不能把座位号当颜色")


# ---------------------------------------------------------------- 断言

func _ok(condition: bool, what: String) -> void:
	if condition:
		_passed += 1
	else:
		_failed += 1
		printerr("  [FAIL] ", what)


func _eq(actual: int, expected: int, what: String) -> void:
	if actual == expected:
		_passed += 1
	else:
		_failed += 1
		printerr("  [FAIL] %s：实际 %d，期望 %d" % [what, actual, expected])
