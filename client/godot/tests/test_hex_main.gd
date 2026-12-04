# Hex 主界面脱网夹具：颜色大厅、快照 HUD、真实点击载荷、独立 AP、手牌替换、
# 版本横幅、掷骰/顺序和结算。所有命令都记录在 sent_actions 里，不需要 socket。
extends SceneTree

const Main = preload("res://scripts/hex_main.gd")
const HexWire = preload("res://scripts/hex_wire.gd")
const HexRules = preload("res://scripts/hex_rules.gd")
const BattleModels = preload("res://scripts/battle_models.gd")
const Fixture = preload("res://tests/hex_fixture.gd")

var _passed := 0
var _failed := 0


func _initialize() -> void:
	print("运行 hex 主界面/点击载荷测试")
	_run.call_deferred()


func _run() -> void:
	await _check_lobby_and_color()
	await _check_flow_clicks_and_hud()
	await _check_server_rules()
	await _check_expanded_deckbuilding()
	await _check_legacy_fallback()
	await _check_version_banners()
	print("\n%d 通过 / %d 失败" % [_passed, _failed])
	quit(1 if _failed > 0 else 0)


func _new_main(auto := true) -> Node:
	var main = Main.new()
	main.auto_start = auto
	main.server_port = 59999
	root.add_child(main)
	await process_frame
	main.audio.enabled = false
	main.reconnect_token += 1
	if main.net != null:
		main.net.queue_free()
		main.net = null
	return main


func _check_lobby_and_color() -> void:
	var main = await _new_main(false)
	main._on_welcome(Fixture.welcome_bytes())
	await process_frame
	_ok(main.welcome_ok, "mode 3 WELCOME 被接受")
	_ok(main.lobby_panel.visible, "交互模式先显示颜色大厅")
	_ok(not main.hud_root.visible, "大厅阶段不显示对局 HUD")
	_ok(not main.start_sent, "未点进入战场前不发送 Start")
	_eq(main.lobby_color_buttons.size(), 4, "大厅有四个颜色")
	_ok(not main.lobby_start.disabled, "WELCOME 后开始按钮可用")
	main._on_lobby_color(2)
	_eq(main.color_choice, 2, "选择绿方颜色 2")
	main._on_start_pressed()
	await process_frame
	_ok(main.start_sent, "点进入战场后发送 Start")
	_ok(not main.lobby_panel.visible, "开始后隐藏大厅")
	_ok(main.hud_root.visible, "开始后显示 HUD")
	var start: Dictionary = main.sent_actions[0]
	_eq(int(start.cmd), HexWire.C2S_START, "首条命令是 Start")
	_eq_hex(start.payload, "02", "Start 携带选择的颜色字节")
	main._on_map(Fixture.map_bytes())
	main._on_snapshot(Fixture.snapshot_bytes())
	await process_frame
	_ok(main.match_active, "Map + Snapshot 后进入对局")
	main.free()
	await process_frame


func _check_flow_clicks_and_hud() -> void:
	var main = await _new_main(true)
	main._on_welcome(Fixture.welcome_bytes())
	await process_frame
	_ok(main.start_sent, "自动模式 WELCOME 后自动 Start")
	_ok(not main.lobby_panel.visible, "自动模式跳过颜色大厅")
	main.sent_actions.clear()
	main._on_map(Fixture.map_bytes())
	main._on_snapshot(Fixture.snapshot_bytes())
	await process_frame

	_ok(main.match_active, "夹具进入对局")
	_ok(main.welcome_ok and main.map_ready, "WELCOME/Map 状态就绪")
	_eq(main.board.map_data.cols, 33, "棋盘拿到 33 列")
	_eq(main.board.map_data.rows, 25, "棋盘拿到 25 行")
	_eq(main.hand_buttons.size(), 3, "固定三张手牌")
	var info: Dictionary = main.hand_buttons[0].card
	_eq(int(info.resource_cost), 1, "长矛卡显示 1 资源部署费")
	_eq(int(info.ap), 0, "资源费不写进旧 AP 字段")
	_eq(int(main.hand_buttons[1].card.resource_cost), 2, "弓手卡 2 资源")
	_ok(str(main.hand_buttons[0].card.name).contains("长矛"), "长矛卡名")
	_ok(str(main.hand_buttons[1].card.name).contains("弓"), "弓手卡名")

	_ok(str(main.rolls_label.text).contains("21"), "HUD 显示第一颗骰子总点")
	_ok(str(main.rolls_label.text).contains("37"), "HUD 显示四家掷骰")
	_ok(str(main.order_label.text).contains("最终顺序"), "HUD 显示最终顺序")
	_ok(str(main.order_label.text).contains("▶"), "顺序里标出当前行动席位")
	_ok(str(main.turn_banner.text).contains("你的回合"), "你的回合横幅")
	_ok(not main.end_turn_button.disabled, "你的回合 End Turn 可用")
	_eq(int(main.snapshot.active), 0, "active 来自快照")

	# 空地坐标：投影 → 点击 → 同一 odd-r。默认全图必须包含四角核心/家园格。
	var all_centers := true
	for r in 25:
		for q in 33:
			var cell := Vector2i(q, r)
			var screen: Vector2 = main.board.world_to_screen(main.board.hex_center(cell))
			if not main.board.VIEW_RECT.has_point(screen):
				all_centers = false
			elif main.board.hex_at_screen(screen) != cell:
				all_centers = false
	_ok(all_centers, "默认全图 825 个中心都在可视区且射线点回 odd-r")
	for base in Fixture.BASES:
		var cell := Vector2i(int(base.q), int(base.r))
		var screen: Vector2 = main.board.world_to_screen(main.board.hex_center(cell))
		_ok(main.board.VIEW_RECT.has_point(screen), "默认视图露出核心 %s" % str(cell))
	var cursor: Vector2 = main.board.VIEW_RECT.get_center()
	var anchor: Vector2 = main.board.screen_to_world(cursor)
	main.board._zoom_at(1.25, cursor)
	_ok(anchor.distance_to(main.board.screen_to_world(cursor)) < 0.5,
		"滚轮缩放锚定光标下的世界点")
	main.board.reset_view()

	# 独立 AP：两支己方兵团各自显示自己的 ap/max。
	main._select_unit(1)
	_ok(str(main.unit_stats.text).contains("行动点 3/3"), "兵团 1 AP 3/3")
	_ok(str(main.unit_stats.text).contains("攻击 -1 AP"), "兵团面板显示攻击 AP 成本")
	var move_costs: Dictionary = main.board._overlays.get("move_costs", {})
	_eq(int(move_costs.get("5:3", 0)), 1, "绿格携带 moves 的移动成本 1")
	_eq(int(move_costs.get("4:4", 0)), 1, "第二绿格成本 1")
	main._select_unit(3)
	_ok(str(main.unit_stats.text).contains("行动点 1/3"), "兵团 3 AP 1/3")
	main._cancel_selection()

	# 中立守军 owner=-1：不能选为己方对象，hover 显示大点收入/守军与中性色。
	main._select_unit(4)
	_eq(main.selected_unit_id, -1, "中立守军不能被选为己方操作对象")
	_ok(str(main.hint_label.text).contains("中立"), "选中中立守军给出不可选提示")
	main.board.hover_hex = Vector2i(12, 9)
	main._refresh_hover()
	_ok(str(main.hover_info.text).contains("大点"), "hover 标出大资源点")
	_ok(str(main.hover_info.text).contains("收入 +2"), "hover 标出大点收入 +2")
	_ok(str(main.hover_info.text).contains("守军 1"), "hover 标出剩余守军 1")
	_ok(str(main.hover_info.text).contains("中立守军"), "hover 标出中立守军")
	# 八地形权威成本：非 0 不等于不可通行；桥/浅滩必须读取得出可过。
	var terrain_expect := [
		[Vector2i(8, 18), "林地", "移动成本 2"],
		[Vector2i(9, 18), "高地", "移动成本 1"],
		[Vector2i(12, 18), "桥", "移动成本 1"],
		[Vector2i(13, 18), "浅滩", "移动成本 2"],
	]
	for item in terrain_expect:
		var cell: Vector2i = item[0]
		main.board.hover_hex = cell
		main._refresh_hover()
		_ok(str(main.hover_info.text).contains(item[1]), "hover 地形名 %s" % item[1])
		_ok(str(main.hover_info.text).contains(item[2]), "hover 权威成本 %s" % item[2])
		_ok(not str(main.hover_info.text).contains("不可通行"),
			"可通行地形不误判：%s" % item[1])
	main.board.hover_hex = Vector2i(7, 18)
	main._refresh_hover()
	_ok(str(main.hover_info.text).contains("岩石 · 不可通行"), "岩石 hover 不可通行")
	main.board.hover_hex = Vector2i(-1, -1)
	main._refresh_hover()

	# 模型层：大点轮廓显著高于/宽于小点；中立色不是四方阵营色。
	var models = BattleModels.new()
	var small_box: AABB = models.get_model("node", 0, 0).get_aabb()
	var large_box: AABB = models.get_model("node", 1, 0).get_aabb()
	_ok(large_box.size.y > small_box.size.y * 1.8,
		"大点模型高度 > 小点 1.8 倍（%.1f vs %.1f）" % [large_box.size.y, small_box.size.y])
	_ok(large_box.size.x > small_box.size.x * 1.25,
		"大点模型明显更宽（%.1f vs %.1f）" % [large_box.size.x, small_box.size.x])
	_eq(BattleModels.faction(-1), HexRules.NEUTRAL_COLOR, "中立据点使用淡紫")
	_eq(BattleModels.faction(BattleModels.GUARD_INDEX), HexRules.GUARD_COLOR,
		"中立守军使用骨色")
	_eq(HexRules.unit_color(main.map_data, -1), HexRules.GUARD_COLOR, "守军标签/血条骨色")
	for faction in HexRules.FACTION_COLORS:
		_ok(BattleModels.faction(BattleModels.GUARD_INDEX) != faction,
			"守军骨色区别于四方阵营色")

	# 同格大点 + 守军：据点标记缩小偏远端，兵团仍在格心（拾取/位置不变）。
	var site_marker: Node3D
	var guard_model: Node3D
	for child in main.board._battle._piece_root.get_children():
		if not child.has_meta("cell") or Vector2i(child.get_meta("cell")) != Vector2i(12, 9):
			continue
		if str(child.get_meta("category")) == "node":
			site_marker = child
		elif str(child.get_meta("category")) == "unit" and int(child.get_meta("owner")) == -1:
			guard_model = child
	_ok(site_marker != null, "大点位置生成据点模型")
	_ok(guard_model != null, "同格中立守军生成单位模型")
	if site_marker != null:
		var center: Vector2 = HexRules.hex_to_world(12, 9, 96.0)
		_ok(site_marker.scale.x < 1.45, "有兵团时据点标记缩小（%.2f）" % site_marker.scale.x)
		_ok(site_marker.position.z < center.y - 20.0, "据点标记偏向镜头远侧")
	if guard_model != null:
		var center: Vector2 = HexRules.hex_to_world(12, 9, 96.0)
		_ok(absf(guard_model.position.x - center.x) < 0.01
			and absf(guard_model.position.z - center.y) < 0.01,
			"守军位置保持在格心")

	# 手牌按槽位替换：同槽从 40 变 41，选中也留在槽位，不做本地洗牌。
	main._on_hand_pressed(0)
	_eq(main.selected_slot, 0, "选中槽 0")
	main._on_snapshot(Fixture.snapshot_bytes({"revision": 2,
		"hand": [41, 40, 41], "deck_count": 2}))
	await process_frame
	_eq(int(main.hand_buttons[0].card.id), HexRules.CARD_ARCHER, "槽 0 被服务端替换成弓手")
	_eq(main.selected_slot, 0, "槽位选择不随卡牌身份漂移")
	_ok(bool(main.hand_buttons[0].selected), "替换后槽 0 仍处于选中视觉")
	main._cancel_selection()

	# 真实鼠标点击部署格 → C2S_Deploy(slot,col,row)。
	main._on_snapshot(Fixture.snapshot_bytes({"revision": 3}))
	await process_frame
	main._on_hand_pressed(0)
	var deploy_cell: Vector2i = main.snapshot.deploy[0]
	main.sent_actions.clear()
	await _click_cell(main, deploy_cell)
	await process_frame
	var deploy := _last(main)
	_eq(int(deploy.get("cmd", -1)), HexWire.C2S_DEPLOY, "点击绿色部署格产生 Deploy")
	if deploy.has("payload"):
		_eq(deploy.payload, HexWire.deploy(0, deploy_cell.x, deploy_cell.y),
			"Deploy 载荷=槽+odd-r 坐标")

	# 真实点击移动格 → C2S_Move(squad_id,col,row)。
	main._on_snapshot(Fixture.snapshot_bytes({"revision": 4}))
	await process_frame
	main._select_unit(1)
	var move: Vector3i = main.snapshot.units[0].moves[0]
	main.sent_actions.clear()
	await _click_cell(main, Vector2i(move.x, move.y))
	await process_frame
	var move_action := _last(main)
	_eq(int(move_action.get("cmd", -1)), HexWire.C2S_MOVE, "点击绿色移动格产生 Move")
	if move_action.has("payload"):
		_eq(move_action.payload, HexWire.move(1, move.x, move.y),
			"Move 载荷=兵团 id + 目标 odd-r 坐标")

	# 真实点击红色目标 → C2S_Attack(squad_id,target col,row)。
	main._on_snapshot(Fixture.snapshot_bytes({"revision": 5}))
	await process_frame
	main._select_unit(1)
	var target: Vector2i = main.snapshot.units[0].targets[0]
	main.sent_actions.clear()
	await _click_cell(main, target)
	await process_frame
	var attack := _last(main)
	_eq(int(attack.get("cmd", -1)), HexWire.C2S_ATTACK, "点击红色目标产生 Attack")
	if attack.has("payload"):
		_eq(attack.payload, HexWire.attack(1, target.x, target.y),
			"Attack 载荷=兵团 id + 目标 odd-r 坐标")

	# 连续攻击：上一条攻击未回快照前再点目标，不得重复发送。
	main._on_hex_clicked(target.x, target.y)
	_eq(main.sent_actions.size(), 1, "pending 中连续点攻击不重复发送")

	# 服务端接受攻击后同团继续行军：选中保持，新快照的绿格仍可点。
	main._on_action_reply(Fixture.action_reply(HexWire.C2S_ATTACK, 0, ""))
	var after_attack := Fixture.base_snapshot()
	after_attack.revision = 6
	after_attack.units[0].ap = 2
	after_attack.units[0].can_attack = false
	after_attack.units[0].targets = []
	after_attack.units[0].moves = [[5, 3, 1]]
	main._on_snapshot(JSON.stringify(after_attack).to_utf8_buffer())
	await process_frame
	_eq(main.selected_unit_id, 1, "攻击被接受后仍选中同一兵团")
	_ok(str(main.hint_label.text).contains("可继续移动"), "攻击后提示剩余 AP 可继续移动")
	var continued_costs: Dictionary = main.board._overlays.get("move_costs", {})
	_eq(int(continued_costs.get("5:3", 0)), 1, "攻击后新绿格仍带成本")
	main.sent_actions.clear()
	await _click_cell(main, Vector2i(5, 3))
	await process_frame
	_eq(int(_last(main).get("cmd", -1)), HexWire.C2S_MOVE,
		"攻击后再移动发送 Move")

	# 0 AP：即使服务端字段仍列出 moves/targets，也不发送非法动作。
	var exhausted := Fixture.base_snapshot()
	exhausted.revision = 7
	exhausted.units[0].ap = 0
	exhausted.units[0].can_attack = true
	exhausted.units[0].targets = [[6, 3]]
	exhausted.units[0].moves = [[5, 3, 1]]
	main._on_snapshot(JSON.stringify(exhausted).to_utf8_buffer())
	await process_frame
	main._select_unit(1)
	main.sent_actions.clear()
	await _click_cell(main, Vector2i(6, 3))
	_eq(main.sent_actions.size(), 0, "0 AP 点红格不发送攻击")
	_ok(str(main.toast_label.text).contains("攻击需要 1 AP"), "0 AP 攻击给出明确提示")
	await _click_cell(main, Vector2i(5, 3))
	_eq(main.sent_actions.size(), 0, "0 AP 点绿格不发送移动")

	# 真实点击绿色建造格 → 145 子命令 1（kind 0 防御塔）。
	main._on_snapshot(Fixture.snapshot_bytes({"revision": 6}))
	await process_frame
	main._on_build_pressed()
	var build_cell: Vector2i = main.snapshot.build[0]
	main.sent_actions.clear()
	await _click_cell(main, build_cell)
	await process_frame
	var build := _last(main)
	_eq(int(build.get("cmd", -1)), HexWire.C2S_STRUCTURE,
		"点击绿色建造格产生 145 建造")
	if build.has("payload"):
		_eq(build.payload, HexWire.structure_build(0, build_cell.x, build_cell.y),
			"145 建造载荷=子命令1+kind0+odd-r 坐标")

	# 非你回合：按钮/HUD 明确禁用，点手牌不产生命令。
	main._cancel_selection()
	main._on_snapshot(Fixture.snapshot_bytes({"revision": 7, "active": 1}))
	await process_frame
	_ok(main.end_turn_button.disabled, "AI 回合 End Turn 禁用")
	_ok(str(main.turn_banner.text).contains("AI 回合"), "AI 回合横幅明确")
	_ok(main.branch_buttons[1].disabled, "AI 回合进化按钮禁用")
	main.sent_actions.clear()
	main._on_hand_pressed(0)
	_eq(main.selected_slot, -1, "AI 回合点手牌不进入选择")
	_eq(main.sent_actions.size(), 0, "AI 回合点手牌不发送命令")

	# 进化树：解锁 + 7 资源后按钮可用，点击发送 116。
	var evolved := Fixture.base_snapshot()
	evolved.players[0].resources = 7
	evolved.players[0].earned = 7
	evolved.players[0].territory = 2
	evolved.players[0].passive_unlocked = true
	evolved.players[0].evolution_unlocked = true
	evolved.players[0].spear_form = 1
	evolved.players[0].archer_form = 2
	main._on_snapshot(JSON.stringify(evolved).to_utf8_buffer())
	await process_frame
	_ok(str(main.passive_label.text).contains("+10%"), "部署被动文案")
	_ok(str(main.evolution_label.text).contains("已解锁"), "进化资格文案")
	_ok(str(main.hand_buttons[0].card.name) == "守卫枪阵", "长矛卡显示守卫形态")
	_ok(str(main.hand_buttons[1].card.name) == "速射弓队", "弓手卡显示速射形态")
	_ok(main.branch_buttons[1].disabled, "已选守卫时另一长矛分支禁用")
	# 弓手未选分支时，长射按钮应可用并发送分支 2。
	evolved.players[0].archer_form = 0
	main._on_snapshot(JSON.stringify(evolved).to_utf8_buffer())
	await process_frame
	_ok(not main.branch_buttons[2].disabled, "弓手未选分支且资源足够时可用")
	main.sent_actions.clear()
	main._on_branch_pressed(2)
	await process_frame
	var evolve := _last(main)
	_eq(int(evolve.get("cmd", -1)), HexWire.C2S_EVOLVE, "进化按钮发送 116")
	_eq_hex(evolve.payload, "02", "进化分支 2 字节")
	_ok(str(main.cap_label.text).contains("塔 1"), "显示己方塔数量 1")
	_ok(str(main.cap_label.text).contains("施工 1"), "显示施工中的塔")
	_ok(str(main.cap_label.text).contains("每座己方资源点 1"), "塔位按资源点说明")

	# 领地降回 2：服务端 evolution_unlocked=false 时，未进化的分支必须禁用，
	# 已有形态仍显示，并说明当前缺的领地/资源。
	var dropped := Fixture.base_snapshot()
	dropped.players[0].resources = 7
	dropped.players[0].earned = 7
	dropped.players[0].territory = 2
	dropped.players[0].evolution_unlocked = false
	dropped.players[0].spear_form = 1
	dropped.players[0].archer_form = 0
	main._on_snapshot(JSON.stringify(dropped).to_utf8_buffer())
	await process_frame
	_ok(str(main.hand_buttons[0].card.name) == "守卫枪阵", "领地降回仍显示已有长矛形态")
	_ok(str(main.hand_buttons[1].card.name).contains("弓"), "领地降回仍显示弓手基础形态")
	_ok(main.branch_buttons[2].disabled, "领地降回 2 时未进化分支禁用")
	_ok(str(main.branch_reasons[2].text).contains("领地2/3"),
		"禁用原因用紧凑格式写出当前缺的领地")
	_ok(str(main.evolution_label.text).contains("领地 2/3"),
		"进化资格行显示当前领地 2/3")
	_ok(str(main.evolution_label.text).contains("累计获得 7/7"),
		"进化资格行显示累计获得 7/7")

	# End Turn 与失败回执：失败不改变快照/选项。
	main._on_snapshot(Fixture.snapshot_bytes({"revision": 8}))
	await process_frame
	main.sent_actions.clear()
	main._on_end_turn_pressed()
	await process_frame
	_eq(int(_last(main).get("cmd", -1)), HexWire.C2S_END_TURN, "End Turn 发送 141")
	main._on_action_reply(Fixture.action_reply(HexWire.C2S_END_TURN, 3, "not your turn"))
	_ok(main.last_ack_result == 3, "失败回执记录 result=3")
	_ok(not main.pending_command, "失败回执解除 pending")
	_ok(str(main.toast_label.text).contains("not your turn"), "失败回执显示服务端原因")
	main._on_snapshot(Fixture.snapshot_bytes({"revision": 9}))
	await process_frame

	# 结算：winner 由快照决定；Rematch 发 109。
	main._on_snapshot(Fixture.snapshot_bytes({"revision": 10, "winner": 1}))
	await process_frame
	_ok(main.result_panel.visible, "winner 非 -2 打开结算")
	_eq(str(main.result_label.text), "失败", "座位 0 输给红方")
	_ok(str(main.result_detail.text).contains("红方"), "结算写明胜者")
	main.sent_actions.clear()
	main.rematch_button.pressed.emit()
	await process_frame
	_eq(int(_last(main).get("cmd", -1)), HexWire.C2S_REMATCH, "Rematch 发送 109")
	_ok(not main.result_panel.visible, "Rematch 后关闭结算")
	_ok(main.snapshot.is_empty(), "Rematch 后等待新快照")

	main.free()
	await process_frame


func _check_server_rules() -> void:
	var custom: Dictionary = (Fixture.RULES as Dictionary).duplicate(true)
	custom.card_costs = {"40": 3, "41": 4}
	custom.arrow_cost = 5
	custom.capture_checks = 3
	custom.passive_territory = 4
	custom.passive_earned = 5
	custom.evolution_territory = 4
	custom.evolution_earned = 9
	custom.evolution_cost = 9
	custom.tower_cost = 3
	custom.barracks_cost = 6
	custom.terrain_costs = [1, 0, 3, 1, 0, 0, 1, 3]
	var main = await _new_main(true)
	main._on_welcome(Fixture.welcome_bytes())
	main._on_map(Fixture.map_bytes({"rules": custom}))
	var snap := Fixture.base_snapshot()
	snap.players[0].resources = 2
	snap.players[0].territory = 2
	snap.players[0].earned = 5
	snap.players[0].evolution_unlocked = false
	main._on_snapshot(JSON.stringify(snap).to_utf8_buffer())
	await process_frame
	_eq(int(main.hand_buttons[0].card.resource_cost), 3, "HUD 卡费来自 rules 40=3")
	_eq(int(main.hand_buttons[1].card.resource_cost), 4, "HUD 卡费来自 rules 41=4")
	_ok(str(main.build_button.text).contains("3资源"), "防御塔费用来自 rules.tower_cost")
	_ok(main.build_button.disabled, "资源 2 < rules.tower_cost 3 时禁用")
	_ok(str(main.cap_label.text).contains("每座己方资源点 1"),
		"塔位说明不依赖旧 arrow_cost rules")
	_ok(str(main.evolution_label.text).contains("领地 2/4"),
		"进化资格行使用 rules 领地 4")
	_ok(str(main.evolution_label.text).contains("累计获得 5/9"),
		"进化资格行使用 rules 累计 9")
	_ok(str(main.passive_label.text).contains("领地 2/4"),
		"被动行使用 rules 领地 4")
	_ok(str(main._site_caption({"capturer": 0, "progress": 2, "owner": -1,
		"contested": false})).contains("2/3"), "占领进度分母来自 rules 3")
	_ok(str(main.hover_info.text) == "", "无 hover 时信息为空")
	main.board.hover_hex = Vector2i(8, 18)
	main._refresh_hover()
	_ok(str(main.hover_info.text).contains("移动成本 3"),
		"地形成本来自 rules（林地 3）")
	main.free()
	await process_frame


func _check_expanded_deckbuilding() -> void:
	var main = await _new_main(true)
	main._on_welcome(Fixture.welcome_bytes())
	main._on_map(Fixture.map_bytes())
	main._on_snapshot(Fixture.expanded_snapshot_bytes())
	await process_frame
	_ok(main._is_expanded(), "hand_details 存在时启用构筑 HUD")
	var spear: Dictionary = main.hand_buttons[0].card
	_eq(str(spear.kind), "unit", "手牌 kind=unit")
	_eq(str(spear.kind_label), "兵团", "手牌中文类别")
	_eq(int(spear.damage), 4, "卡面精确攻击")
	_eq(int(spear.hp), 17, "卡面精确生命（含被动）")
	_eq(int(spear.ap), 4, "卡面精确 AP")
	_eq(str(spear.modifier), "近战生命 +2", "卡面显示阵营被动修饰")
	_eq(int(spear.resource_cost), 1, "卡面资源费")
	_ok(str(spear.description).contains("长矛"), "卡面描述来自服务端")
	var event_card: Dictionary = main.hand_buttons[2].card
	_eq(str(event_card.kind), "event", "事件卡类别")
	_eq(int(event_card.resource_cost), 0, "事件卡免费")
	_ok(not bool(event_card.requires_target), "事件卡标记为直接使用")
	_ok(str(main.alliance_label.text).contains("阵营被动"), "HUD 显示阵营被动")
	_ok(str(main.alliance_label.text).contains("近战生命"), "蓝方被动文案")
	_ok(not main.branch_buttons[0].visible, "构筑模式隐藏旧分支按钮")
	_ok(str(main.evolution_label.text).contains("进化塔"), "进化入口指向进化塔")
	main.sent_actions.clear()
	main.pending_command = false
	main._on_branch_pressed(0)
	_eq(main.sent_actions.size(), 0, "构筑模式不再发送旧 116")

	# 无目标事件卡：点击即按服务端契约打在自己核心格。
	main.pending_command = false
	main.sent_actions.clear()
	main._on_hand_pressed(2)
	var event_play := _last(main)
	_eq(int(event_play.get("cmd", -1)), HexWire.C2S_DEPLOY, "事件卡走 105 打出")
	_eq(event_play.payload, HexWire.deploy(2, 3, 3), "无目标卡落在己方核心")

	# 有目标陷阱：hand_details.targets 驱动绿色格与点击落点。
	main.pending_command = false
	main._on_snapshot(Fixture.expanded_snapshot_bytes({"revision": 2}))
	await process_frame
	main._on_snapshot(JSON.stringify(Fixture.trap_snapshot({"revision": 3})).to_utf8_buffer())
	await process_frame
	main._on_hand_pressed(2)
	_eq(main.selected_slot, 2, "选中陷阱卡槽")
	_eq(main._card_targets(2)[0], Vector2i(4, 4), "陷阱目标来自 hand_details")
	main.pending_command = false
	main.sent_actions.clear()
	await _click_cell(main, Vector2i(4, 4))
	var trap_play := _last(main)
	_eq(int(trap_play.get("cmd", -1)), HexWire.C2S_DEPLOY, "点击服务端目标格打出陷阱")
	_eq(trap_play.payload, HexWire.deploy(2, 4, 4), "陷阱载荷=槽+目标格")

	# 建筑：生产选择、兵团进化、拆除都走 145。
	main.pending_command = false
	main._on_snapshot(Fixture.expanded_snapshot_bytes({"revision": 4}))
	await process_frame
	main._select_building(12)
	_ok(main.building_panel.visible, "选中兵营显示建筑面板")
	_ok(str(main.building_title.text).contains("兵营"), "建筑面板标题")
	_eq(main.production_buttons.size(), 2, "兵营给出两个生产选项")
	main.pending_command = false
	main.sent_actions.clear()
	main.production_buttons[41].pressed.emit()
	var production := _last(main)
	_eq(int(production.get("cmd", -1)), HexWire.C2S_STRUCTURE, "生产选择发送 145")
	_eq(production.payload, HexWire.structure_production(12, 41),
		"生产载荷=建筑 id+卡 id")

	main.pending_command = false
	main._select_building(13)
	_eq(main.evolution_buttons.size(), 2, "进化塔给出两个分支")
	main.sent_actions.clear()
	main.evolution_buttons[0].pressed.emit()
	var evolution := _last(main)
	_eq(evolution.payload, HexWire.structure_evolve(13, 0),
		"进化载荷=建筑 id+分支 id")
	main.pending_command = false
	main.sent_actions.clear()
	main.demolish_button.pressed.emit()
	var demolish := _last(main)
	_eq(demolish.payload, HexWire.structure_demolish(13), "拆除载荷=建筑 id")
	_ok(main.selected_building_id == -1, "拆除后清除建筑选择")

	# 五类塔与家园兵营重建都走 145 子命令 1。
	main.pending_command = false
	main._on_snapshot(Fixture.expanded_snapshot_bytes({"revision": 5,
		"build": [[5, 4]], "barracks_build": [[4, 3]]}))
	await process_frame
	main._on_build_pressed(4)
	main.sent_actions.clear()
	main.pending_command = false
	await _click_cell(main, Vector2i(5, 4))
	var tower_build := _last(main)
	_eq(tower_build.payload, HexWire.structure_build(4, 5, 4),
		"英雄塔建造 kind=4")
	main.pending_command = false
	main._on_build_pressed(5)
	main.sent_actions.clear()
	await _click_cell(main, Vector2i(4, 3))
	var barracks_build := _last(main)
	_eq(barracks_build.payload, HexWire.structure_build(5, 4, 3),
		"家园兵营重建 kind=5 用 barracks_build")

	# 弃牌：配额与槽位。
	main.pending_command = false
	main._on_snapshot(Fixture.expanded_snapshot_bytes({"revision": 6}))
	await process_frame
	main._on_hand_pressed(0)
	main.sent_actions.clear()
	main._on_discard_pressed()
	var discard := _last(main)
	_eq(discard.payload, HexWire.structure_discard(0), "弃牌载荷=槽位")
	main.pending_command = false
	main._on_snapshot(Fixture.expanded_snapshot_bytes({"revision": 7,
		"can_discard": false}))
	await process_frame
	main._on_hand_pressed(0)
	main.sent_actions.clear()
	main._on_discard_pressed()
	_eq(main.sent_actions.size(), 0, "配额用尽不发送弃牌")
	_ok(str(main.toast_label.text).contains("配额"), "配额用尽给出提示")

	# 事件/陷阱/封印/天气/公开日志与塔攻击、单位精确数值。
	main.board.hover_hex = Vector2i(6, 4)
	main._refresh_hover()
	_ok(str(main.hover_info.text).contains("事件格 · 未触发"), "hover 显示未触发事件")
	main.board.hover_hex = Vector2i(7, 4)
	main._refresh_hover()
	_ok(str(main.hover_info.text).contains("已触发"), "hover 显示已触发事件")
	main.board.hover_hex = Vector2i(4, 5)
	main._refresh_hover()
	_ok(str(main.hover_info.text).contains("封印"), "hover 显示被封印格")
	_ok(main._blocked_is_seal(Vector2i(4, 5)), "空地封印格判定")
	_ok(not main._blocked_is_seal(Vector2i(3, 4)), "占位格不误判为封印")
	main.board.hover_hex = Vector2i(3, 4)
	main._refresh_hover()
	_ok(str(main.hover_info.text).contains("己方陷阱"), "hover 只显示己方陷阱")
	main.board.hover_hex = Vector2i(7, 6)
	main._refresh_hover()
	_ok(str(main.hover_info.text).contains("防御塔"), "hover 显示塔类型")
	_ok(str(main.hover_info.text).contains("攻击 2"), "hover 显示塔攻击")
	main.board.hover_hex = Vector2i(-1, -1)
	main._refresh_hover()
	_ok(str(main.turn_banner.text).contains("天气"), "HUD 显示天气")
	_ok(str(main.log_label.text).contains("d20=12"), "战报面板显示公开骰子/结果")
	_ok(str(main.cap_label.text).contains("家园兵营 1"), "家园兵营单独计数")

	main.free()
	await process_frame


func _check_legacy_fallback() -> void:
	var main = await _new_main(true)
	main._on_welcome(Fixture.welcome_bytes())
	main._on_map(Fixture.legacy_map_bytes())
	main._on_snapshot(Fixture.snapshot_bytes())
	await process_frame
	_ok(not bool(main.map_data.has_rules), "旧地图保持 has_rules=false")
	_ok(str(main.evolution_label.text).contains("领地 1/2"),
		"旧服务器回退进化门槛领地 2，不显示 3")
	_ok(str(main.build_button.text).contains("2资源"), "旧地图防御塔仍为 2 资源")
	main._select_unit(1)
	_ok(not str(main.unit_stats.text).contains("可继续行军"),
		"旧服务器不提示攻击后可继续行军")
	main.free()
	await process_frame


func _check_version_banners() -> void:
	var old_mode = await _new_main(false)
	old_mode._on_welcome(Fixture.welcome_bytes(2))
	await process_frame
	_ok(old_mode.server_mismatch, "WELCOME mode 2 判版本不匹配")
	_ok(old_mode.mismatch_panel.visible, "mode 2 显示重建/重启横幅")
	_ok(str(old_mode.mismatch_detail.text).contains("mode=2"), "横幅写明收到的 mode")
	_ok(str(old_mode.mismatch_detail.text).contains("build.ps1"), "横幅要求重新构建")
	_ok(not old_mode.start_sent, "版本不匹配不发送 Start")
	_ok(not old_mode.lobby_panel.visible, "版本不匹配隐藏颜色大厅")
	old_mode.free()
	await process_frame

	var no_mode = await _new_main(false)
	no_mode._on_welcome(Fixture.welcome_without_mode())
	await process_frame
	_ok(no_mode.server_mismatch, "缺 mode 的旧 WELCOME 被拒绝")
	_ok(str(no_mode.mismatch_detail.text).contains("没有 mode"), "横幅说明缺 mode 字节")
	no_mode.free()
	await process_frame

	var bad_map = await _new_main(true)
	bad_map._on_welcome(Fixture.welcome_bytes())
	bad_map._on_map(Fixture.map_bytes({"version": 2}))
	await process_frame
	_ok(bad_map.server_mismatch, "Map version 2 被拒绝")
	_ok(str(bad_map.mismatch_detail.text).contains("Map version 2"), "横幅写明地图版本")
	bad_map.free()
	await process_frame

	var bad_snapshot = await _new_main(true)
	bad_snapshot._on_welcome(Fixture.welcome_bytes())
	bad_snapshot._on_map(Fixture.map_bytes())
	bad_snapshot._on_snapshot(Fixture.snapshot_bytes({"version": 2}))
	await process_frame
	_ok(bad_snapshot.server_mismatch, "Snapshot version 2 被拒绝")
	_ok(str(bad_snapshot.mismatch_detail.text).contains("Snapshot version 2"),
		"横幅写明快照版本")
	bad_snapshot.free()
	await process_frame


# ---------------------------------------------------------------- 工具

func _click_cell(main: Node, cell: Vector2i) -> void:
	main.board.focus_cell(cell.x, cell.y)
	await process_frame
	var screen: Vector2 = main.board.world_to_screen(main.board.hex_center(cell))
	_ok(main.board.VIEW_RECT.has_point(screen), "点击目标在棋盘视口内 %s" % str(cell))
	var press := InputEventMouseButton.new()
	press.button_index = MOUSE_BUTTON_LEFT
	press.pressed = true
	press.position = screen
	press.global_position = screen
	main.get_viewport().push_input(press, true)
	var release := InputEventMouseButton.new()
	release.button_index = MOUSE_BUTTON_LEFT
	release.pressed = false
	release.position = screen
	release.global_position = screen
	main.get_viewport().push_input(release, true)
	await process_frame


func _last(main: Node) -> Dictionary:
	return main.sent_actions.back() if not main.sent_actions.is_empty() else {}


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
