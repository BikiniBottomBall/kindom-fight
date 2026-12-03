# Hex 回合制卡牌对局的唯一正常入口。
#
# 流程：连接 → WELCOME(mode 3) → 自动 Start → Map JSON → Snapshot JSON。
# 客户端只做表现与打包命令：合法移动/攻击/部署/建造由快照的
# moves / targets / deploy / build 精确给出，任何客户端本地判定都只是提示。
extends Control

const NetScript = preload("res://scripts/kf_net.gd")
const BoardScript = preload("res://scripts/hex_board.gd")
const CardViewScript = preload("res://scripts/card_view.gd")
const UIStyle = preload("res://scripts/ui_style.gd")
const HexRules = preload("res://scripts/hex_rules.gd")
const HexWire = preload("res://scripts/hex_wire.gd")
const AudioScript = preload("res://scripts/audio.gd")

const SERVER_HOST := "127.0.0.1"
const SERVER_PORT := 9700
const TOOLBAR_TOP := 700.0
const CARD_WIDTH := 132.0
const CARD_HEIGHT := 184.0
const HAND_STEP := 140.0
const HAND_LEFT := 260.0

var net: Node
var board: Node2D
var audio: Node
var ui_font: Font

var server_host := SERVER_HOST
var server_port := SERVER_PORT
var shot_path := ""
var shot_delay := 6.0
var uitest_mode := false
var auto_start := false
var color_choice := 0

var welcome: Dictionary = {}
var welcome_ok := false
var server_mismatch := false
var mismatch_reason := ""
var build_stamp := ""
var my_player := 0
var map_data: Dictionary = {}
var snapshot: Dictionary = {}
var map_ready := false
var match_active := false
var start_sent := false
var got_first_snapshot := false
var selected_slot := -1
var selected_unit_id := -1
var build_mode := false
var pending_command := false
var last_ack: Dictionary = {}
var last_ack_result := -1
var last_ack_command := -1
var sent_actions: Array = []
var reconnect_token := 0
var _last_hover := Vector2i(-1, -1)
var _result_shown := false
var _attack_unit_id := -1

# ---- 节点 ----
var hud_root: Control
var connection_label: Label
var players_panel: Control
var faction_rows: Array = []
var round_label: Label
var active_label: Label
var rolls_label: Label
var order_label: Label
var turn_banner: Label
var resources_label: Label
var territory_label: Label
var deck_label: Label
var cap_label: Label
var passive_label: Label
var evolution_label: Label
var species_headers := {}
var branch_buttons := {}
var branch_descs := {}
var branch_reasons := {}
var unit_title: Label
var unit_stats: Label
var hover_info: Label
var hand_panel: Control
var hand_buttons: Array = []
var hand_info_label: Label
var hint_label: Label
var status_label: Label
var toast_label: Label
var build_button: Button
var end_turn_button: Button
var cancel_button: Button
var mismatch_panel: Control
var mismatch_detail: Label
var result_panel: Control
var result_label: Label
var result_detail: Label
var rematch_button: Button
var lobby_panel: Control
var lobby_status: Label
var lobby_start: Button
var lobby_color_buttons: Array = []
var lobby_preview: Label


func _ready() -> void:
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--server="):
			server_host = arg.split("=", true, 1)[1]
		elif arg.begins_with("--port="):
			server_port = int(arg.split("=", true, 1)[1])
		elif arg.begins_with("--shot="):
			shot_path = arg.split("=", true, 1)[1]
		elif arg.begins_with("--shot-delay="):
			shot_delay = float(arg.split("=", true, 1)[1])
		elif arg.begins_with("--color="):
			color_choice = clampi(int(arg.split("=", true, 1)[1]), 0, 3)
		elif arg == "--uitest":
			uitest_mode = true
		elif arg == "--autostart":
			auto_start = true
	audio = AudioScript.new()
	audio.name = "Audio"
	add_child(audio)
	if uitest_mode:
		audio.enabled = false
	_build_theme()
	var placeholder := get_node_or_null("EditorPlaceholder")
	if placeholder != null:
		placeholder.queue_free()
	_build_board()
	_build_hud()
	_build_lobby()
	_build_mismatch_panel()
	_build_result_panel()
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	_set_hud_visible(false)
	_connect_server()
	if uitest_mode:
		_run_uitest.call_deferred()
	if shot_path != "":
		_take_screenshot()


# ---------------------------------------------------------------- 基础 UI

func _build_theme() -> void:
	var custom := Theme.new()
	var system_font := SystemFont.new()
	system_font.font_names = PackedStringArray([
		"Microsoft YaHei UI", "Microsoft YaHei", "SimHei", "Noto Sans CJK SC",
		"Source Han Sans SC", "WenQuanYi Micro Hei",
	])
	custom.default_font = system_font
	custom.default_font_size = 20
	ui_font = system_font
	theme = custom


func _build_board() -> void:
	board = BoardScript.new()
	board.name = "HexBoard"
	add_child(board)
	board.font = ui_font
	board.hex_clicked.connect(_on_hex_clicked)


func _panel(parent: Node, panel_name: String, position: Vector2, size: Vector2) -> Panel:
	var panel := Panel.new()
	panel.name = panel_name
	panel.position = position
	panel.size = size
	panel.mouse_filter = Control.MOUSE_FILTER_IGNORE
	panel.add_theme_stylebox_override("panel", UIStyle.panel())
	parent.add_child(panel)
	return panel


func _make_label(text: String, size: int, color: Color) -> Label:
	var label := Label.new()
	label.text = text
	label.add_theme_font_size_override("font_size", size)
	label.add_theme_color_override("font_color", color)
	label.add_theme_color_override("font_shadow_color", Color(0, 0, 0, 0.7))
	label.add_theme_constant_override("shadow_offset_x", 1)
	label.add_theme_constant_override("shadow_offset_y", 1)
	label.mouse_filter = Control.MOUSE_FILTER_IGNORE
	return label


func _set_hud_visible(value: bool) -> void:
	if hud_root != null:
		hud_root.visible = value


func _seat_color(seat: int) -> Color:
	return HexRules.seat_color(map_data, seat)


func _seat_name(seat: int) -> String:
	return HexRules.seat_name(map_data, seat)


func _connect_server() -> void:
	reconnect_token += 1
	if net != null:
		net.queue_free()
		net = null
	net = NetScript.new()
	net.name = "Net"
	add_child(net)
	net.connected.connect(_on_connected)
	net.disconnected.connect(_on_disconnected)
	net.message_received.connect(_on_message)
	welcome_ok = false
	start_sent = false
	welcome = {}
	connection_label.text = "连接 %s:%d …" % [server_host, server_port]
	print("[client] 连接 %s:%d" % [server_host, server_port])
	net.connect_to(server_host, server_port)


func _on_connected() -> void:
	connection_label.text = "已连接 · 等待 mode 3 WELCOME…"
	if lobby_panel != null:
		lobby_panel.visible = true
		lobby_status.text = "已连接服务端 · 等待 mode 3 WELCOME…"
		lobby_start.disabled = not welcome_ok
	print("[client] 已连接服务端")


func _on_disconnected() -> void:
	var token := reconnect_token
	match_active = false
	pending_command = false
	welcome_ok = false
	start_sent = false
	connection_label.text = "未连接 · 2.5 秒后重试"
	status_label.text = "服务端未连接，正在重试"
	if lobby_panel != null:
		lobby_panel.visible = true
		lobby_status.text = "未连接服务端 · 2.5 秒后重试"
		lobby_start.disabled = true
	if not server_mismatch:
		hud_root.visible = true
	await get_tree().create_timer(2.5).timeout
	if token == reconnect_token and not server_mismatch:
		_connect_server()


# ---------------------------------------------------------------- HUD 构建

func _build_hud() -> void:
	hud_root = Control.new()
	hud_root.name = "Hud"
	hud_root.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	hud_root.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(hud_root)

	# 左上：四家血量/资源/领地。
	players_panel = _panel(hud_root, "Players", Vector2(14, 12), Vector2(400, 154))
	var players_title := _make_label("四方状态", 15, Color(0.65, 0.74, 0.9))
	players_title.position = Vector2(12, 5)
	players_title.size = Vector2(200, 20)
	players_panel.add_child(players_title)
	for seat in 4:
		var row := Control.new()
		row.position = Vector2(10, 27 + seat * 30)
		row.size = Vector2(380, 28)
		row.mouse_filter = Control.MOUSE_FILTER_IGNORE
		players_panel.add_child(row)
		var dot := ColorRect.new()
		dot.position = Vector2(0, 7)
		dot.size = Vector2(11, 11)
		dot.mouse_filter = Control.MOUSE_FILTER_IGNORE
		row.add_child(dot)
		var name_label := _make_label("", 15, Color.WHITE)
		name_label.position = Vector2(18, 0)
		name_label.size = Vector2(102, 24)
		row.add_child(name_label)
		var hp_label := _make_label("", 14, Color(0.9, 0.94, 1.0))
		hp_label.position = Vector2(122, 0)
		hp_label.size = Vector2(94, 24)
		row.add_child(hp_label)
		var state_label := _make_label("", 12, Color(0.68, 0.76, 0.9))
		state_label.position = Vector2(218, 1)
		state_label.size = Vector2(158, 22)
		row.add_child(state_label)
		faction_rows.append({"name": name_label, "hp": hp_label,
			"state": state_label, "dot": dot})

	# 顶部中间：回合、行动席位、四颗骰子、最终顺序。
	var turn_panel := _panel(hud_root, "Turn", Vector2(426, 12), Vector2(700, 154))
	round_label = _make_label("等待开局", 22, Color("#ffe2a7"))
	round_label.position = Vector2(12, 5)
	round_label.size = Vector2(670, 30)
	turn_panel.add_child(round_label)
	active_label = _make_label("", 15, Color(0.86, 0.93, 1.0))
	active_label.position = Vector2(12, 36)
	active_label.size = Vector2(670, 24)
	turn_panel.add_child(active_label)
	rolls_label = _make_label("", 12, Color(0.72, 0.8, 0.94))
	rolls_label.position = Vector2(12, 61)
	rolls_label.size = Vector2(670, 38)
	rolls_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	turn_panel.add_child(rolls_label)
	order_label = _make_label("", 13, Color("#9fe7ff"))
	order_label.position = Vector2(12, 100)
	order_label.size = Vector2(670, 26)
	order_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	turn_panel.add_child(order_label)
	turn_banner = _make_label("等待服务端…", 14, Color("#ffe2a7"))
	turn_banner.position = Vector2(12, 126)
	turn_banner.size = Vector2(670, 24)
	turn_banner.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	turn_panel.add_child(turn_banner)

	# 右上：钱包 / 领地 / 手牌 / 箭塔上限。
	var economy := _panel(hud_root, "Economy", Vector2(1138, 12), Vector2(448, 118))
	resources_label = _make_label("资源 --", 23, Color("#9fe7ff"))
	resources_label.position = Vector2(12, 4)
	resources_label.size = Vector2(424, 32)
	economy.add_child(resources_label)
	territory_label = _make_label("", 15, Color("#d8e6ff"))
	territory_label.position = Vector2(12, 36)
	territory_label.size = Vector2(424, 24)
	economy.add_child(territory_label)
	deck_label = _make_label("", 14, Color(0.74, 0.84, 0.96))
	deck_label.position = Vector2(12, 60)
	deck_label.size = Vector2(424, 24)
	economy.add_child(deck_label)
	cap_label = _make_label("", 12, Color("#ffcf8a"))
	cap_label.position = Vector2(12, 86)
	cap_label.size = Vector2(424, 22)
	economy.add_child(cap_label)

	# 底部中间：两物种、每物种二选一的紧凑进化树（不遮战场）。
	var species_panel := _panel(hud_root, "Species", Vector2(690, TOOLBAR_TOP), Vector2(500, 196))
	var species_title := _make_label("兵团进化 · 每物种二选一 · 7 资源", 13, Color("#ffdf9a"))
	species_title.position = Vector2(8, 2)
	species_title.size = Vector2(484, 18)
	species_panel.add_child(species_title)
	passive_label = _make_label("", 9, Color(0.75, 0.84, 0.98))
	passive_label.position = Vector2(8, 20)
	passive_label.size = Vector2(484, 16)
	passive_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	species_panel.add_child(passive_label)
	evolution_label = _make_label("", 9, Color("#ffc46b"))
	evolution_label.position = Vector2(8, 38)
	evolution_label.size = Vector2(484, 16)
	species_panel.add_child(evolution_label)
	var block_y := 58.0
	for species in ["spear", "archer"]:
		var block := Control.new()
		block.position = Vector2(8, block_y)
		block.size = Vector2(484, 50)
		block.mouse_filter = Control.MOUSE_FILTER_IGNORE
		species_panel.add_child(block)
		var head := _make_label("", 11, Color(0.9, 0.95, 1.0))
		head.position = Vector2(0, 0)
		head.size = Vector2(88, 22)
		block.add_child(head)
		species_headers[species] = head
		var column := 0
		for branch in HexRules.branches_for(species):
			var x := 92.0 + float(column) * 146.0
			var button := Button.new()
			button.position = Vector2(x, 0)
			button.size = Vector2(140, 26)
			button.add_theme_font_size_override("font_size", 11)
			UIStyle.style_button(button)
			button.pressed.connect(_on_branch_pressed.bind(int(branch.id)))
			block.add_child(button)
			branch_buttons[int(branch.id)] = button
			var desc := _make_label(str(branch.desc), 8, Color(str(branch.tint)))
			desc.position = Vector2(x + 2, 26)
			desc.size = Vector2(140, 14)
			desc.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
			desc.visible = false
			block.add_child(desc)
			branch_descs[int(branch.id)] = desc
			var reason := _make_label("", 8, Color(0.66, 0.74, 0.88))
			reason.position = Vector2(x + 2, 26)
			reason.size = Vector2(140, 24)
			reason.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
			block.add_child(reason)
			branch_reasons[int(branch.id)] = reason
			column += 1
		block_y += 52.0

	# 左下：选中兵团 / 独立行动点 / 悬停信息（不遮战场）。
	var unit_panel := _panel(hud_root, "Unit", Vector2(10, TOOLBAR_TOP), Vector2(240, 196))
	var unit_panel_title := _make_label("兵团 · 独立行动点", 12, Color(0.72, 0.82, 0.96))
	unit_panel_title.position = Vector2(8, 2)
	unit_panel_title.size = Vector2(224, 16)
	unit_panel.add_child(unit_panel_title)
	unit_title = _make_label("未选择兵团", 13, Color("#ffe2a7"))
	unit_title.position = Vector2(8, 18)
	unit_title.size = Vector2(224, 20)
	unit_panel.add_child(unit_title)
	unit_stats = _make_label("点击己方兵团：绿色格移动，红色格攻击。\n每支兵团有独立行动点，不共享。",
		10, Color(0.86, 0.93, 1.0))
	unit_stats.position = Vector2(8, 40)
	unit_stats.size = Vector2(224, 72)
	unit_stats.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	unit_panel.add_child(unit_stats)
	hover_info = _make_label("", 9, Color(0.66, 0.78, 0.92))
	hover_info.position = Vector2(8, 114)
	hover_info.size = Vector2(224, 56)
	hover_info.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	unit_panel.add_child(hover_info)
	hand_info_label = _make_label("", 10, Color(0.66, 0.78, 0.92))
	hand_info_label.position = Vector2(8, 172)
	hand_info_label.size = Vector2(224, 20)
	unit_panel.add_child(hand_info_label)

	# 底部：固定三张手牌 + 操作按钮。
	var bottom := _panel(hud_root, "Bottom", Vector2(0, TOOLBAR_TOP), Vector2(1600, 200))
	bottom.mouse_filter = Control.MOUSE_FILTER_IGNORE
	bottom.z_index = -1
	hand_panel = Control.new()
	hand_panel.name = "Hand"
	hand_panel.position = Vector2(HAND_LEFT, TOOLBAR_TOP + 6)
	hand_panel.size = Vector2(3 * HAND_STEP + CARD_WIDTH, CARD_HEIGHT + 6)
	hand_panel.mouse_filter = Control.MOUSE_FILTER_IGNORE
	hud_root.add_child(hand_panel)
	for slot in 3:
		var view := CardViewScript.new()
		view.slot = slot
		view.slot_key = slot + 1
		view.size = Vector2(CARD_WIDTH, CARD_HEIGHT)
		view.position = Vector2(slot * HAND_STEP, 0)
		view.base_position = view.position
		view.pressed.connect(_on_hand_pressed)
		hand_panel.add_child(view)
		hand_buttons.append(view)

	hint_label = _make_label("", 11, Color("#ffe2a7"))
	hint_label.position = Vector2(1214, TOOLBAR_TOP + 142)
	hint_label.size = Vector2(370, 22)
	hint_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	hud_root.add_child(hint_label)
	status_label = _make_label("", 10, Color(0.68, 0.78, 0.92))
	status_label.position = Vector2(1214, TOOLBAR_TOP + 166)
	status_label.size = Vector2(370, 26)
	status_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	hud_root.add_child(status_label)

	toast_label = _make_label("", 14, Color("#ff9c91"))
	toast_label.position = Vector2(690, 646)
	toast_label.size = Vector2(500, 42)
	toast_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	hud_root.add_child(toast_label)

	build_button = Button.new()
	build_button.text = "建造箭塔 · 2 资源"
	build_button.position = Vector2(1214, TOOLBAR_TOP + 6)
	build_button.size = Vector2(180, 46)
	build_button.add_theme_font_size_override("font_size", 15)
	build_button.toggle_mode = true
	UIStyle.style_button(build_button)
	build_button.pressed.connect(_on_build_pressed)
	hud_root.add_child(build_button)

	end_turn_button = Button.new()
	end_turn_button.text = "结束回合"
	end_turn_button.position = Vector2(1402, TOOLBAR_TOP + 6)
	end_turn_button.size = Vector2(182, 58)
	end_turn_button.add_theme_font_size_override("font_size", 20)
	UIStyle.style_button(end_turn_button, true)
	end_turn_button.pressed.connect(_on_end_turn_pressed)
	hud_root.add_child(end_turn_button)

	cancel_button = Button.new()
	cancel_button.text = "取消选择"
	cancel_button.position = Vector2(1214, TOOLBAR_TOP + 58)
	cancel_button.size = Vector2(180, 36)
	cancel_button.add_theme_font_size_override("font_size", 14)
	UIStyle.style_button(cancel_button)
	cancel_button.pressed.connect(_cancel_selection)
	hud_root.add_child(cancel_button)

	var fit_button := Button.new()
	fit_button.text = "全图"
	fit_button.position = Vector2(1214, TOOLBAR_TOP + 100)
	fit_button.size = Vector2(56, 34)
	fit_button.add_theme_font_size_override("font_size", 13)
	fit_button.tooltip_text = "缩放到整张六边形地图"
	UIStyle.style_button(fit_button)
	fit_button.pressed.connect(func() -> void: board.reset_view())
	hud_root.add_child(fit_button)
	var zoom_in := Button.new()
	zoom_in.text = "＋"
	zoom_in.position = Vector2(1276, TOOLBAR_TOP + 100)
	zoom_in.size = Vector2(44, 34)
	zoom_in.add_theme_font_size_override("font_size", 13)
	UIStyle.style_button(zoom_in)
	zoom_in.pressed.connect(func() -> void: board.zoom_by(1.22))
	hud_root.add_child(zoom_in)
	var zoom_out := Button.new()
	zoom_out.text = "－"
	zoom_out.position = Vector2(1324, TOOLBAR_TOP + 100)
	zoom_out.size = Vector2(44, 34)
	zoom_out.add_theme_font_size_override("font_size", 13)
	UIStyle.style_button(zoom_out)
	zoom_out.pressed.connect(func() -> void: board.zoom_by(0.82))
	hud_root.add_child(zoom_out)

	connection_label = _make_label("", 12, Color(0.55, 0.66, 0.82))
	connection_label.position = Vector2(1380, TOOLBAR_TOP + 104)
	connection_label.size = Vector2(204, 26)
	connection_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_RIGHT
	hud_root.add_child(connection_label)


# ---------------------------------------------------------------- 连接后的颜色大厅

func _build_lobby() -> void:
	lobby_panel = Control.new()
	lobby_panel.name = "Lobby"
	lobby_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	lobby_panel.visible = false
	lobby_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	add_child(lobby_panel)
	var dim := ColorRect.new()
	dim.color = Color(0.02, 0.03, 0.06, 0.86)
	dim.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	lobby_panel.add_child(dim)
	_panel(lobby_panel, "LobbyFrame", Vector2(430, 196), Vector2(740, 500))
	var title := _make_label("四方争夺 · 六边形回合制", 36, Color("#ffe2a7"))
	title.position = Vector2(470, 232)
	title.size = Vector2(660, 48)
	lobby_panel.add_child(title)
	lobby_status = _make_label("正在连接服务端…", 16, Color(0.72, 0.82, 0.96))
	lobby_status.position = Vector2(472, 288)
	lobby_status.size = Vector2(656, 28)
	lobby_panel.add_child(lobby_status)
	var hint := _make_label("四色同权。选择颜色后开始；每回合部署、移动或攻击，最后存活的核心获胜。",
		14, Color(0.68, 0.78, 0.92))
	hint.position = Vector2(472, 320)
	hint.size = Vector2(656, 24)
	lobby_panel.add_child(hint)
	for index in 4:
		var button := Button.new()
		button.text = "%s\n%s" % [HexRules.faction_name(index), HexRules.faction_cap(index)]
		button.position = Vector2(472 + (index % 2) * 330, 360 + (index / 2) * 78)
		button.size = Vector2(318, 66)
		button.toggle_mode = true
		button.add_theme_font_size_override("font_size", 17)
		button.add_theme_color_override("font_color", HexRules.faction_color(index).lightened(0.3))
		UIStyle.style_button(button)
		button.pressed.connect(_on_lobby_color.bind(index))
		lobby_panel.add_child(button)
		lobby_color_buttons.append(button)
	lobby_preview = _make_label("", 13, Color(0.72, 0.82, 0.96))
	lobby_preview.position = Vector2(472, 520)
	lobby_preview.size = Vector2(656, 44)
	lobby_preview.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	lobby_panel.add_child(lobby_preview)
	lobby_start = Button.new()
	lobby_start.text = "进入战场"
	lobby_start.position = Vector2(472, 578)
	lobby_start.size = Vector2(318, 62)
	lobby_start.disabled = true
	lobby_start.add_theme_font_size_override("font_size", 24)
	UIStyle.style_button(lobby_start, true)
	lobby_start.pressed.connect(_on_start_pressed)
	lobby_panel.add_child(lobby_start)
	_on_lobby_color(color_choice)


func _on_lobby_color(index: int) -> void:
	color_choice = clampi(index, 0, 3)
	for i in lobby_color_buttons.size():
		lobby_color_buttons[i].set_pressed_no_signal(i == color_choice)
	if lobby_preview != null:
		lobby_preview.text = "你选择 %s（%s）。四家能力完全相同；颜色只影响座位与视觉。" % [
			HexRules.faction_name(color_choice), HexRules.faction_cap(color_choice)]
	if lobby_start != null:
		lobby_start.text = "以%s进入战场" % HexRules.faction_name(color_choice)


func _on_start_pressed() -> void:
	if not welcome_ok or start_sent:
		return
	_send_start()


func _build_mismatch_panel() -> void:
	mismatch_panel = Control.new()
	mismatch_panel.name = "Mismatch"
	mismatch_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	mismatch_panel.visible = false
	mismatch_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	add_child(mismatch_panel)
	var dim := ColorRect.new()
	dim.color = Color(0.05, 0.025, 0.03, 0.96)
	dim.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	mismatch_panel.add_child(dim)
	_panel(mismatch_panel, "MismatchFrame", Vector2(300, 140), Vector2(1000, 600))
	var title := _make_label("服务端版本不匹配 · 请重新构建并重启", 38, Color("#ffb0a0"))
	title.position = Vector2(340, 178)
	title.size = Vector2(920, 52)
	mismatch_panel.add_child(title)
	mismatch_detail = _make_label("", 20, Color(0.9, 0.94, 1.0))
	mismatch_detail.position = Vector2(350, 244)
	mismatch_detail.size = Vector2(900, 356)
	mismatch_detail.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	mismatch_panel.add_child(mismatch_detail)
	var reconnect := Button.new()
	reconnect.text = "重新连接"
	reconnect.position = Vector2(540, 626)
	reconnect.size = Vector2(240, 58)
	reconnect.add_theme_font_size_override("font_size", 20)
	UIStyle.style_button(reconnect)
	reconnect.pressed.connect(_retry_after_mismatch)
	mismatch_panel.add_child(reconnect)
	var quit := Button.new()
	quit.text = "退出"
	quit.position = Vector2(810, 626)
	quit.size = Vector2(240, 58)
	quit.add_theme_font_size_override("font_size", 20)
	UIStyle.style_button(quit)
	quit.pressed.connect(func() -> void: get_tree().quit())
	mismatch_panel.add_child(quit)


func _build_result_panel() -> void:
	result_panel = Control.new()
	result_panel.name = "Result"
	result_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	result_panel.visible = false
	result_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	add_child(result_panel)
	var dim := ColorRect.new()
	dim.color = Color(0.02, 0.03, 0.06, 0.88)
	dim.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	result_panel.add_child(dim)
	_panel(result_panel, "ResultFrame", Vector2(360, 190), Vector2(880, 500))
	result_label = _make_label("", 62, Color(1.0, 0.85, 0.45))
	result_label.position = Vector2(0, 232)
	result_label.size = Vector2(1600, 76)
	result_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	result_panel.add_child(result_label)
	result_detail = _make_label("", 21, Color(0.86, 0.92, 1.0))
	result_detail.position = Vector2(0, 326)
	result_detail.size = Vector2(1600, 84)
	result_detail.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	result_detail.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	result_panel.add_child(result_detail)
	rematch_button = Button.new()
	rematch_button.text = "再来一局"
	rematch_button.position = Vector2(650, 450)
	rematch_button.size = Vector2(300, 62)
	rematch_button.add_theme_font_size_override("font_size", 23)
	UIStyle.style_button(rematch_button, true)
	rematch_button.pressed.connect(_on_rematch_pressed)
	result_panel.add_child(rematch_button)


# ---------------------------------------------------------------- 网络消息

func _on_message(cmd: int, payload: PackedByteArray) -> void:
	match cmd:
		HexWire.S2C_WELCOME:
			_on_welcome(payload)
		HexWire.S2C_MAP:
			_on_map(payload)
		HexWire.S2C_SNAPSHOT:
			_on_snapshot(payload)
		HexWire.S2C_ACTION_REPLY:
			_on_action_reply(payload)
		HexWire.S2C_ERROR:
			_on_error(payload)
		HexWire.S2C_CARD_POOL:
			pass  # 固定卡牌；102 可以省略。
		_:
			pass


func _on_welcome(payload: PackedByteArray) -> void:
	var info := HexWire.parse_welcome(payload)
	if not bool(info.ok):
		_show_mismatch(str(info.error))
		return
	welcome = info
	build_stamp = str(info.build)
	my_player = int(info.player)
	if board != null:
		board.my_player = my_player
	connection_label.text = "build %s" % build_stamp
	if not bool(info.has_mode):
		_show_mismatch("WELCOME 没有 mode 字节（旧服务端）。客户端只接受 mode 3 六边形回合制。")
		return
	if int(info.mode) != HexWire.MODE_HEX:
		_show_mismatch("WELCOME mode=%d，客户端需要 mode 3（六边形回合制）。" % int(info.mode))
		return
	if int(info.deck) != HexRules.DECK_SIZE or int(info.hand) != HexRules.HAND_SIZE \
			or int(info.cards) != HexRules.CARD_COUNT:
		_show_mismatch("WELCOME 牌组 %d / 手牌 %d / 卡数 %d；客户端需要 6 / 3 / 2。" % [
			int(info.deck), int(info.hand), int(info.cards)])
		return
	welcome_ok = true
	server_mismatch = false
	mismatch_panel.visible = false
	lobby_status.text = "已连接服务端 · 选择颜色后开始（build %s）" % build_stamp
	lobby_start.disabled = false
	_on_lobby_color(color_choice)
	if uitest_mode or auto_start:
		_send_start()
	else:
		_set_hud_visible(false)
		lobby_panel.visible = true
	print("[client] WELCOME mode=3 seat=%d deck=%d hand=%d cards=%d build=%s" % [
		my_player, int(info.deck), int(info.hand), int(info.cards), build_stamp])


func _send_start() -> void:
	if start_sent or not welcome_ok:
		return
	start_sent = true
	if lobby_panel != null:
		lobby_panel.visible = false
	_set_hud_visible(true)
	status_label.text = "等待地图与首帧快照…"
	_send(HexWire.C2S_START, HexWire.start(color_choice))
	hint_label.text = "已发送开始命令（%s），等待地图…" % HexRules.faction_name(color_choice)
	print("[client] C2S_Start color=%d" % color_choice)


func _on_map(payload: PackedByteArray) -> void:
	var parsed := HexWire.parse_map(payload)
	if not bool(parsed.ok):
		_show_mismatch("地图解析失败：%s" % str(parsed.error))
		return
	map_data = parsed
	map_ready = true
	if board != null:
		board.my_player = my_player
		board.set_map(map_data)
	hint_label.text = "地图 %d×%d · %d 个资源点" % [
		int(map_data.cols), int(map_data.rows), (map_data.sites as Array).size()]
	connection_label.text = "build %s" % build_stamp
	if not snapshot.is_empty():
		_refresh_hud()
	print("[client] Map %dx%d layout=%s bases=%d sites=%d has_rules=%s" % [
		int(map_data.cols), int(map_data.rows), str(map_data.layout),
		(map_data.bases as Array).size(), (map_data.sites as Array).size(),
		str(map_data.get("has_rules", false))])


func _on_snapshot(payload: PackedByteArray) -> void:
	var parsed := HexWire.parse_snapshot(payload)
	if not bool(parsed.ok):
		_show_mismatch("快照解析失败：%s" % str(parsed.error))
		return
	if not map_ready:
		_show_mismatch("收到快照但还没有 Map。请重启 mode 3 服务端。")
		return
	var snap: Dictionary = parsed.snap
	if int(snap.viewer) != my_player:
		_show_mismatch("快照 viewer=%d，与 WELCOME 座位 %d 不一致。" % [
			int(snap.viewer), my_player])
		return
	var previous := snapshot
	snapshot = snap
	match_active = true
	pending_command = false
	got_first_snapshot = true
	_validate_selection()
	board.selected_unit_id = selected_unit_id
	board.set_snapshot(snapshot)
	_refresh_hud()
	_detect_result_and_audio(previous)
	if _attack_unit_id >= 0:
		if selected_unit_id == _attack_unit_id:
			var continued := _selected_unit()
			if not continued.is_empty():
				hint_label.text = "攻击已结算 · 剩余 %d AP · 可继续移动" % int(continued.ap)
		_attack_unit_id = -1
	if not _result_shown:
		result_panel.visible = false
	if int(snapshot.revision) >= 0 and not _result_shown:
		status_label.text = "第 %d 回合 · %s" % [
			int(snapshot.round), "你的回合" if int(snapshot.active) == my_player else "等待行动"]
	print("[client] Snapshot rev=%d round=%d active=%d winner=%d hand=%s" % [
		int(snapshot.revision), int(snapshot.round), int(snapshot.active),
		int(snapshot.winner), str(snapshot.hand)])


func _on_action_reply(payload: PackedByteArray) -> void:
	var reply := HexWire.parse_action_reply(payload)
	if not bool(reply.ok):
		_show_toast(str(reply.error))
		return
	last_ack = reply
	last_ack_result = int(reply.result)
	last_ack_command = int(reply.command)
	# 成功回执后继续等 Snapshot（状态权威）；失败立即解除，保留当前选项。
	pending_command = last_ack_result == 0
	var name := HexWire.command_name(last_ack_command)
	if last_ack_result == 0:
		match last_ack_command:
			HexWire.C2S_DEPLOY: audio.play("place")
			HexWire.C2S_BUILD_ARROW: audio.play("build_done")
			HexWire.C2S_EVOLVE: audio.play("upgrade")
			HexWire.C2S_MOVE: audio.play("click", -10.0)
			HexWire.C2S_ATTACK: audio.play("hit")
		_show_toast("%s 已被服务端接受" % name)
		status_label.text = "%s 已接受，等待状态同步" % name
	else:
		_attack_unit_id = -1
		var message := str(reply.message)
		if message == "":
			message = "result %d" % last_ack_result
		_show_toast("%s 被拒绝：%s" % [name, message])
		status_label.text = "%s 被拒绝，状态未改变" % name
	if not snapshot.is_empty():
		_refresh_hud()
	if uitest_mode:
		print("[uitest] action reply command=%d result=%d message=%s" % [
			last_ack_command, last_ack_result, str(reply.message)])


func _on_error(payload: PackedByteArray) -> void:
	var message := HexWire.parse_error_text(payload)
	_show_toast("服务端错误：" + message)
	status_label.text = "服务端错误：" + message


# ---------------------------------------------------------------- 对局刷新

func _can_act() -> bool:
	return match_active and welcome_ok and not server_mismatch \
		and not snapshot.is_empty() and int(snapshot.get("winner", -2)) == -2 \
		and int(snapshot.get("active", -1)) == my_player and not pending_command


func _selected_unit() -> Dictionary:
	if selected_unit_id < 0 or snapshot.is_empty():
		return {}
	for unit in snapshot.get("units", []):
		if int(unit.id) == selected_unit_id:
			return unit
	return {}


func _unit_at(cell: Vector2i) -> Dictionary:
	for unit in snapshot.get("units", []):
		if int(unit.q) == cell.x and int(unit.r) == cell.y:
			return unit
	return {}


func _player(owner: int) -> Dictionary:
	return HexRules.player_of(snapshot, owner)


func _validate_selection() -> void:
	if selected_unit_id >= 0 and _selected_unit().is_empty():
		selected_unit_id = -1
	var hand: Array = snapshot.get("hand", [])
	if selected_slot >= 0 and (selected_slot >= hand.size() or int(hand[selected_slot]) < 0):
		selected_slot = -1
	if int(snapshot.get("winner", -2)) != -2:
		selected_slot = -1
		selected_unit_id = -1
		build_mode = false


func _refresh_hud() -> void:
	if snapshot.is_empty():
		return
	_refresh_players()
	_refresh_turn()
	_refresh_economy()
	_refresh_evolution()
	_refresh_hand()
	_refresh_unit_panel()
	_refresh_actions()
	_update_overlays()
	_refresh_hover()


func _refresh_players() -> void:
	for seat in 4:
		if seat >= faction_rows.size():
			continue
		var row: Dictionary = faction_rows[seat]
		var player := _player(seat)
		var color := _seat_color(seat)
		var hp := int(player.get("hp", 0))
		var maximum := int(player.get("max_hp", 0))
		var active := int(snapshot.get("active", -1)) == seat
		var name_label: Label = row.name
		name_label.text = ("▶ " if active else "") + HexRules.faction_name(
			int((map_data.get("alliances", []) as Array)[seat])
			if seat < (map_data.get("alliances", []) as Array).size() else seat)
		name_label.add_theme_color_override("font_color", color.lightened(0.35))
		var hp_label: Label = row.hp
		hp_label.text = "%d/%d" % [hp, maximum] if hp > 0 else "已淘汰"
		hp_label.add_theme_color_override("font_color",
			Color(0.9, 0.94, 1.0) if hp > 0 else Color(0.48, 0.54, 0.62))
		var state_label: Label = row.state
		state_label.text = "资源 %d · 地 %d" % [
			int(player.get("resources", 0)), int(player.get("territory", 0))]
		state_label.add_theme_color_override("font_color",
			Color("#ffe2a7") if seat == my_player else Color(0.66, 0.75, 0.88))
		row.dot.color = color if hp > 0 else Color("#55606c")


func _refresh_turn() -> void:
	var active := int(snapshot.get("active", -1))
	var winner := int(snapshot.get("winner", -2))
	var overtime := bool(snapshot.get("overtime", false))
	var round_number := int(snapshot.get("round", 1))
	var normal := int(snapshot.get("normal_rounds", 16))
	var last := int(snapshot.get("last_round", 24))
	var phase := "加时" if overtime else "正常阶段"
	round_label.text = "第 %d 回合 · %s · 正常 %d / 加时至 %d" % [
		round_number, phase, normal, last]
	round_label.add_theme_color_override("font_color",
		Color("#ffb35c") if overtime else Color("#ffe2a7"))
	if winner != -2:
		active_label.text = "对局结束 · %s" % _winner_text(winner)
	elif active >= 0:
		active_label.text = "行动席位：%s%s" % [_seat_name(active),
			"（你）" if active == my_player else "（AI）"]
	else:
		active_label.text = "行动席位：等待服务端"
	active_label.add_theme_color_override("font_color",
		Color("#8ce3c4") if active == my_player else Color(0.86, 0.93, 1.0))

	var roll_parts := []
	for roll in snapshot.get("rolls", []):
		roll_parts.append("%s %d+%d=%d" % [
			HexRules.faction_name(int(roll.player)), int(roll.a), int(roll.b),
			int(roll.total)])
	rolls_label.text = "掷骰（2D20）：" + (" · ".join(roll_parts) if not roll_parts.is_empty()
		else "等待开局")
	var order_parts := []
	for index in (snapshot.get("order", []) as Array).size():
		var seat := int(snapshot.order[index])
		order_parts.append("%d %s%s" % [index + 1, _seat_name(seat),
			" ▶" if seat == active else ""])
	order_label.text = "最终顺序：" + (" → ".join(order_parts) if not order_parts.is_empty()
		else "等待掷骰")

	if winner != -2:
		turn_banner.text = "对局结束 · %s" % _winner_text(winner)
		turn_banner.add_theme_color_override("font_color", Color("#ffdf9a"))
	elif active == my_player:
		turn_banner.text = "你的回合 · 第 %d 回合 · 可部署 / 移动 / 攻击 / 建造" % round_number
		turn_banner.add_theme_color_override("font_color", Color("#8ce3c4"))
	elif active >= 0:
		turn_banner.text = "AI 回合 · %s行动中 · 操作已禁用" % _seat_name(active)
		turn_banner.add_theme_color_override("font_color", Color("#ffb35c"))
	else:
		turn_banner.text = "等待服务端推送行动席位"
		turn_banner.add_theme_color_override("font_color", Color(0.72, 0.8, 0.92))


func _refresh_economy() -> void:
	var player := _player(my_player)
	var hand: Array = snapshot.get("hand", [])
	var site_count := 0
	for site in snapshot.get("sites", []):
		if int(site.owner) == my_player:
			site_count += 1
	var towers := 0
	var constructing := 0
	for tower in snapshot.get("towers", []):
		if int(tower.owner) == my_player:
			towers += 1
			if not bool(tower.ready):
				constructing += 1
	var territory := int(player.get("territory", 0))
	resources_label.text = "资源 %d · 累计获得 %d" % [
		int(player.get("resources", 0)), int(player.get("earned", 0))]
	resources_label.add_theme_color_override("font_color",
		Color("#9fe7ff") if _can_act() else Color("#7f93a8"))
	territory_label.text = "领地 %d · 资源点 %d/%d · 箭塔 %d" % [territory, site_count,
		maxi(1, (map_data.get("sites", []) as Array).size()), towers]
	deck_label.text = "手牌 %d/3 · 牌堆 %d · 固定牌组 6（长矛/弓手）" % [
		hand.size(), int(snapshot.get("deck_count", 0))]
	cap_label.text = "箭塔上限 %d（每块己方区域 1）· 施工 %d · 已完成 %d" % [
		maxi(1, territory), constructing, towers - constructing]


func _refresh_evolution() -> void:
	var passive := HexRules.passive_state(snapshot, my_player, map_data)
	var evolution := HexRules.evolution_state(snapshot, my_player, map_data)
	passive_label.text = passive.label + ((" · " + str(passive.reason))
		if str(passive.reason) != "" else "")
	passive_label.add_theme_color_override("font_color",
		Color("#8ce3c4") if bool(passive.unlocked) else Color(0.66, 0.74, 0.88))
	var player := _player(my_player)
	evolution_label.text = "%s · 长矛 %s / 弓手 %s" % [
		evolution.label, HexRules.form_name_for(player, "spear"),
		HexRules.form_name_for(player, "archer")]
	if str(evolution.reason) != "":
		evolution_label.text += " · " + str(evolution.reason)
	evolution_label.add_theme_color_override("font_color",
		Color("#8ce3c4") if bool(evolution.unlocked) else Color("#ffc46b"))
	for species in ["spear", "archer"]:
		var header: Label = species_headers.get(species, null)
		if header != null:
			header.text = "%s · %s" % [HexRules.basic_name(
				HexRules.CARD_SPEAR if species == "spear" else HexRules.CARD_ARCHER),
				HexRules.form_name_for(player, species)]
	for branch in HexRules.BRANCHES:
		var id := int(branch.id)
		var state := HexRules.branch_state(snapshot, my_player, id, map_data)
		var button: Button = branch_buttons[id]
		var selected := bool(state.selected)
		button.text = str(branch.name) + ("  ✓" if selected else "")
		var enabled := bool(state.enabled) and _can_act()
		button.disabled = selected or not enabled
		button.set_pressed_no_signal(selected)
		button.modulate = Color.WHITE if enabled or selected else Color(0.66, 0.7, 0.78)
		button.tooltip_text = str(branch.detail)
		var reason: Label = branch_reasons[id]
		var reason_text := str(state.reason)
		if bool(state.enabled) and not _can_act():
			reason_text += " · 非你回合"
		reason.text = reason_text
		reason.add_theme_color_override("font_color",
			Color("#ffd47a") if selected else (Color("#8ce3c4") if enabled
				else Color(0.58, 0.66, 0.8)))


func _refresh_hand() -> void:
	var hand: Array = snapshot.get("hand", [])
	var resources := int(_player(my_player).get("resources", 0))
	for slot in hand_buttons.size():
		var view = hand_buttons[slot]
		var id := int(hand[slot]) if slot < hand.size() else -1
		if id < 0:
			view.set_card({})
			view.set_selected(false)
			view.modulate = Color(0.5, 0.54, 0.6, 0.6)
			view.tooltip_text = "空手牌槽"
			continue
		var info := HexRules.card_info(id, snapshot, my_player, map_data)
		view.set_card(info)
		view.set_selected(slot == selected_slot)
		var cost := HexRules.card_cost(map_data, id)
		var affordable := resources >= cost
		view.modulate = Color.WHITE if (affordable and _can_act()) else Color(0.58, 0.62, 0.7)
		view.tooltip_text = "%s · 部署花费 %d 资源 · 槽位固定" % [str(info.name), cost]
	hand_info_label.text = "手牌 %d/3 · 牌堆 %d" % [hand.size(),
		int(snapshot.get("deck_count", 0))]


func _refresh_unit_panel() -> void:
	var unit := _selected_unit()
	if unit.is_empty():
		unit_title.text = "未选择兵团"
		unit_stats.text = "点击己方兵团：绿色格移动，红色格攻击。\n绿格数字是移动成本；每支兵团有独立行动点。"
		return
	var owner := int(unit.owner)
	var player := _player(owner)
	var species := HexRules.species_for_card(int(unit.card))
	var unit_name := HexRules.form_name_for(player, species)
	var attack_cost := HexRules.attack_cost(map_data)
	unit_title.text = "%s兵团 #%d%s" % [unit_name, int(unit.id),
		"（你）" if owner == my_player else "（敌方）"]
	unit_title.add_theme_color_override("font_color",
		_my_color(owner) if owner == my_player else Color("#ff9c91"))
	unit_stats.text = "生命 %d/%d · %s\n行动点 %d/%d · 攻击 -%d AP\n射程 %d · 伤害 %d · 形态 %s" % [
		int(unit.hp), int(unit.max_hp),
		"已就绪" if bool(unit.ready) else "未就绪",
		int(unit.ap), int(unit.max_ap), attack_cost,
		int(unit.range), int(unit.damage), HexRules.form_name(
			int(unit.form)) if int(unit.form) > 0 else "基础"]
	if owner == my_player:
		var actions := []
		if (unit.moves as Array).size() > 0:
			actions.append("%d 个移动格" % (unit.moves as Array).size())
		if bool(unit.can_attack) and (unit.targets as Array).size() > 0:
			actions.append("%d 个攻击目标" % (unit.targets as Array).size())
		if (unit.targets as Array).size() > 0 and not bool(unit.can_attack):
			actions.append("当前不可攻击")
		if int(unit.ap) <= 0:
			actions.append("行动点耗尽")
		unit_stats.text += "\n可用行动：" + (" · ".join(actions) if not actions.is_empty()
			else "无合法移动/攻击目标")
		# 旧服务器没有 rules 口径，不能提示“攻击 1 AP 后可继续行军”。
		if bool(map_data.get("has_rules", false)) and bool(unit.can_attack) \
				and int(unit.ap) >= attack_cost \
				and (unit.targets as Array).size() > 0:
			unit_stats.text += "\n攻击后剩余 %d AP，可继续行军" % (int(unit.ap) - attack_cost)


func _my_color(owner: int) -> Color:
	return _seat_color(owner)


func _refresh_actions() -> void:
	var can := _can_act()
	end_turn_button.disabled = not can
	if int(snapshot.get("winner", -2)) != -2:
		end_turn_button.text = "对局结束"
	elif can:
		end_turn_button.text = "结束回合"
	elif int(snapshot.get("active", -1)) >= 0:
		end_turn_button.text = "AI 行动中…"
	else:
		end_turn_button.text = "等待开始"
	var resources := int(_player(my_player).get("resources", 0))
	var build_cells: Array = snapshot.get("build", [])
	var arrow_cost := HexRules.arrow_cost(map_data)
	build_button.disabled = not can or resources < arrow_cost or build_cells.is_empty()
	build_button.set_pressed_no_signal(build_mode)
	build_button.text = "建造箭塔 · %d 资源" % arrow_cost
	if can and resources < arrow_cost:
		build_button.tooltip_text = "资源不足：箭塔需要 %d" % arrow_cost
	elif can and build_cells.is_empty():
		build_button.tooltip_text = "没有合法建造点（每块己方区域 1 座）"
	else:
		build_button.tooltip_text = "在绿色己方空地建造箭塔 · %d 资源 · 施工到下一次己方回合开始" % arrow_cost
	cancel_button.disabled = selected_slot < 0 and selected_unit_id < 0 and not build_mode
	rematch_button.disabled = int(snapshot.get("winner", -2)) == -2


func _refresh_hover() -> void:
	if hover_info == null:
		return
	if board == null or board.hover_hex.x < 0 or map_ready == false:
		hover_info.text = ""
		return
	var cell: Vector2i = board.hover_hex
	var parts := ["%s%d,%d" % ["格子 ", cell.x, cell.y],
		HexRules.terrain_label(map_data, cell.x, cell.y)]
	var selected := _selected_unit()
	if not selected.is_empty():
		for move in selected.moves:
			if int(move.x) == cell.x and int(move.y) == cell.y:
				parts.append("移动到此处消耗 %d AP" % int(move.z))
				break
		for target in selected.targets:
			if target == cell:
				parts.append("攻击目标 · 消耗 %d AP" % HexRules.attack_cost(map_data))
				break
	for site in map_data.get("sites", []):
		if int(site.q) == cell.x and int(site.r) == cell.y:
			var state := HexRules.site_state(snapshot, int(site.id))
			parts.append("S%d %s · 收入 +%d · 守军 %d · %s" % [
				int(site.id), HexRules.site_size_label(site), HexRules.site_income(site),
				HexRules.site_guards(state), _site_caption(state)])
	var unit := _unit_at(cell)
	if not unit.is_empty():
		if HexRules.is_neutral_owner(int(unit.owner)):
			parts.append("中立守军 · 生命 %d/%d · 兵种 %s" % [
				int(unit.hp), int(unit.max_hp), HexRules.basic_name(int(unit.card))])
		else:
			parts.append("%s兵团 · 生命 %d/%d · 独立行动点 %d/%d" % [
				HexRules.faction_name(int(unit.owner)), int(unit.hp), int(unit.max_hp),
				int(unit.ap), int(unit.max_ap)])
	for tower in snapshot.get("towers", []):
		if int(tower.q) == cell.x and int(tower.r) == cell.y:
			parts.append("箭塔%s · 生命 %d/%d · 射程 %d" % [
				"就绪" if bool(tower.ready) else "施工中",
				int(tower.hp), int(tower.max_hp), int(tower.range)])
	hover_info.text = "\n".join(parts)


func _site_caption(state: Dictionary) -> String:
	var owner := int(state.get("owner", -1))
	var capturer := int(state.get("capturer", -1))
	var progress := int(state.get("progress", 0))
	if bool(state.get("contested", false)):
		return "争夺中 · 暂停"
	if capturer >= 0 and progress > 0:
		return "%s占领 %d/%d" % [HexRules.faction_name(capturer), progress,
			HexRules.capture_checks(map_data)]
	if owner >= 0:
		return "%s持有" % HexRules.faction_name(owner)
	return "中立 · 占领得 +1 领地"


func _winner_text(winner: int) -> String:
	if winner == -1:
		return "平局"
	if winner == my_player:
		return "胜利"
	if winner >= 0 and winner < 4:
		return "%s获胜" % _seat_name(winner)
	return "未知"


func _detect_result_and_audio(previous: Dictionary) -> void:
	var winner := int(snapshot.get("winner", -2))
	if winner != -2:
		if not _result_shown:
			_result_shown = true
			result_panel.visible = true
			result_label.text = "胜利" if winner == my_player else (
				"平局" if winner == -1 else "失败")
			result_label.add_theme_color_override("font_color",
				Color("#8ce3c4") if winner == my_player else (
					Color("#ffe2a7") if winner == -1 else Color("#ff9c91")))
			var details := ["第 %d 回合结束 · %s" % [int(snapshot.round),
				"加时" if bool(snapshot.overtime) else "正常阶段"]]
			if winner == -1:
				details.append("第 %d 回合结束仍有多家存活，判定平局。" % int(snapshot.last_round))
			else:
				details.append("%s成为最后的存活核心。" % _seat_name(winner))
			var parts := []
			for seat in 4:
				var player := _player(seat)
				parts.append("%s %d/%d" % [_seat_name(seat),
					int(player.get("hp", 0)), int(player.get("max_hp", 0))])
			details.append(" · ".join(parts))
			result_detail.text = "\n".join(details)
			audio.play("victory" if winner == my_player else "defeat")
			selected_slot = -1
			selected_unit_id = -1
			build_mode = false
		return
	if _result_shown:
		_result_shown = false
		result_panel.visible = false
	if not previous.is_empty():
		var old_hp := {}
		for unit in previous.get("units", []):
			old_hp[int(unit.id)] = int(unit.hp)
		for unit in snapshot.get("units", []):
			var id := int(unit.id)
			if old_hp.has(id) and int(unit.hp) < int(old_hp[id]):
				audio.play("hit", -10.0)
				break


func _update_overlays() -> void:
	if board == null:
		return
	if snapshot.is_empty() or not _can_act():
		board.selected_unit_id = -1
		board.set_overlays({})
		return
	var data := {}
	var unit := _selected_unit()
	board.selected_unit_id = selected_unit_id
	if not unit.is_empty() and int(unit.owner) == my_player:
		var moves := []
		var move_costs := {}
		for move in unit.moves:
			moves.append(Vector2i(move.x, move.y))
			move_costs[HexRules.key(move.x, move.y)] = int(move.z)
		data["moves"] = moves
		data["move_costs"] = move_costs
		data["targets"] = (unit.targets as Array).duplicate()
		data["selected"] = [Vector2i(int(unit.q), int(unit.r))]
	elif build_mode:
		data["build"] = (snapshot.get("build", []) as Array).duplicate()
		data["deploy"] = []
	elif selected_slot >= 0:
		data["deploy"] = (snapshot.get("deploy", []) as Array).duplicate()
		data["build"] = []
	else:
		# 没有选择时也把合法部署/建造区域铺绿，玩家能直接看到可操作空地。
		data["deploy"] = (snapshot.get("deploy", []) as Array).duplicate()
		data["build"] = (snapshot.get("build", []) as Array).duplicate()
	board.set_overlays(data)


# ---------------------------------------------------------------- 交互

func _on_hand_pressed(slot: int) -> void:
	if snapshot.is_empty():
		return
	if not _can_act():
		_show_toast("现在不是你的行动回合，操作已禁用")
		return
	var hand: Array = snapshot.get("hand", [])
	if slot < 0 or slot >= hand.size() or int(hand[slot]) < 0:
		return
	var id := int(hand[slot])
	var cost := HexRules.card_cost(map_data, id)
	var resources := int(_player(my_player).get("resources", 0))
	audio.play("click", -10.0)
	selected_unit_id = -1
	build_mode = false
	if selected_slot == slot:
		selected_slot = -1
		hint_label.text = ""
	else:
		selected_slot = slot
		if resources < cost:
			hint_label.text = "%s 需要 %d 资源（当前 %d）；仍可先查看绿色部署格" % [
				HexRules.basic_name(id), cost, resources]
		else:
			hint_label.text = "点击绿色家园空格部署 %s · %d 资源" % [
				HexRules.basic_name(id), cost]
	_refresh_hud()


func _on_branch_pressed(branch_id: int) -> void:
	if snapshot.is_empty():
		return
	if not _can_act():
		_show_toast("现在不是你的行动回合，不能进化")
		return
	var state := HexRules.branch_state(snapshot, my_player, branch_id)
	if not bool(state.enabled):
		_show_toast("不能进化：%s" % str(state.reason))
		return
	pending_command = true
	_send(HexWire.C2S_EVOLVE, HexWire.evolve(branch_id))
	audio.play("upgrade")
	hint_label.text = "已请求进化：%s（等待服务端快照）" % str(state.branch.name)
	_refresh_actions()


func _on_build_pressed() -> void:
	if snapshot.is_empty() or not _can_act():
		build_button.set_pressed_no_signal(false)
		_show_toast("现在不是你的行动回合，操作已禁用")
		return
	if build_mode:
		build_mode = false
		build_button.set_pressed_no_signal(false)
		hint_label.text = ""
	else:
		build_mode = true
		selected_slot = -1
		selected_unit_id = -1
		build_button.set_pressed_no_signal(true)
		hint_label.text = "点击绿色己方空地建箭塔 · %d 资源 · 施工到下一次己方回合开始" % \
			HexRules.arrow_cost(map_data)
	_refresh_hud()


func _on_end_turn_pressed() -> void:
	if not _can_act():
		_show_toast("现在不是你的行动回合，不能结束回合")
		return
	pending_command = true
	_send(HexWire.C2S_END_TURN, HexWire.end_turn())
	selected_slot = -1
	selected_unit_id = -1
	build_mode = false
	status_label.text = "已结束回合，等待服务端推进"
	_refresh_actions()
	_update_overlays()


func _cancel_selection() -> void:
	selected_slot = -1
	selected_unit_id = -1
	build_mode = false
	if build_button != null:
		build_button.set_pressed_no_signal(false)
	if hint_label != null:
		hint_label.text = ""
	if not snapshot.is_empty():
		_refresh_hud()


func _on_hex_clicked(q: int, r: int) -> void:
	if snapshot.is_empty() or not map_ready:
		return
	var cell := Vector2i(q, r)
	audio.play("click", -12.0)
	if not _can_act():
		_show_toast("现在不是你的行动回合，绿色/红色操作已禁用")
		return
	var unit := _selected_unit()
	if not unit.is_empty():
		var attack_cost := HexRules.attack_cost(map_data)
		for target in unit.targets:
			if target == cell:
				if not bool(unit.can_attack) or int(unit.ap) < attack_cost:
					_show_toast("攻击需要 %d AP（当前 %d），未发送" % [
						attack_cost, int(unit.ap)])
					return
				_send_attack(unit, cell)
				return
		for move in unit.moves:
			if Vector2i(move.x, move.y) == cell:
				if int(unit.ap) < int(move.z):
					_show_toast("行动点不足：移动到此处需要 %d（当前 %d）" % [
						int(move.z), int(unit.ap)])
					return
				_send_move(unit, cell, int(move.z))
				return
		var other := _unit_at(cell)
		if not other.is_empty():
			if int(other.owner) == my_player:
				_select_unit(int(other.id))
			elif HexRules.is_neutral_owner(int(other.owner)):
				_show_toast("中立守军不在当前攻击目标内（先点红色目标格）")
			else:
				_show_toast("敌方兵团不在当前攻击目标内（点击红色格攻击）")
			return
		_show_toast("请选择绿色移动格或红色攻击目标")
		return
	if build_mode:
		if _has_cell(snapshot.get("build", []), cell):
			_send_build(cell)
		else:
			_show_toast("只能建在绿色己方区域空地；每块己方区域 1 座")
		return
	if selected_slot >= 0:
		if _has_cell(snapshot.get("deploy", []), cell):
			_send_deploy(selected_slot, cell)
		else:
			_show_toast("只能部署在绿色家园空格")
		return
	var unit_here := _unit_at(cell)
	if not unit_here.is_empty():
		if int(unit_here.owner) == my_player:
			_select_unit(int(unit_here.id))
		elif HexRules.is_neutral_owner(int(unit_here.owner)):
			_show_toast("中立守军驻守，不可选择；选中己方兵团后点红色格攻击")
		else:
			_show_toast("敌方兵团：选择己方兵团后查看红色攻击目标")
		return
	if _has_cell(snapshot.get("deploy", []), cell):
		_show_toast("先点一张手牌（或按 1-3），再点绿色格部署")
	elif _has_cell(snapshot.get("build", []), cell):
		_show_toast("点「建造箭塔」后再点绿色格")


func _select_unit(unit_id: int) -> void:
	selected_slot = -1
	build_mode = false
	build_button.set_pressed_no_signal(false)
	var unit := {}
	for item in snapshot.get("units", []):
		if int(item.id) == unit_id:
			unit = item
			break
	if unit.is_empty() or HexRules.is_neutral_owner(int(unit.get("owner", -1))):
		selected_unit_id = -1
		hint_label.text = "中立守军不可选择；选中己方兵团后点红色格攻击"
		_refresh_hud()
		return
	selected_unit_id = unit_id
	hint_label.text = "兵团 #%d：绿色格移动（数字=成本）· 红色格攻击 -%d AP · 行动点 %d/%d" % [
		unit_id, HexRules.attack_cost(map_data), int(unit.ap), int(unit.max_ap)]
	_refresh_hud()


func _has_cell(cells: Array, cell: Vector2i) -> bool:
	for item in cells:
		if item == cell:
			return true
	return false


func _send_deploy(slot: int, cell: Vector2i) -> void:
	var hand: Array = snapshot.get("hand", [])
	if slot < 0 or slot >= hand.size() or int(hand[slot]) < 0:
		return
	var cost := HexRules.card_cost(map_data, int(hand[slot]))
	var resources := int(_player(my_player).get("resources", 0))
	if resources < cost:
		_show_toast("资源不足：部署需要 %d，当前 %d" % [cost, resources])
		return
	pending_command = true
	_send(HexWire.C2S_DEPLOY, HexWire.deploy(slot, cell.x, cell.y))
	selected_slot = -1
	status_label.text = "部署已发送：槽 %d → (%d,%d)" % [slot, cell.x, cell.y]
	_refresh_actions()
	_update_overlays()


func _send_move(unit: Dictionary, cell: Vector2i, move_cost: int) -> void:
	if int(unit.get("ap", 0)) < move_cost:
		_show_toast("行动点不足：移动需要 %d（当前 %d），未发送" % [
			move_cost, int(unit.get("ap", 0))])
		return
	pending_command = true
	_send(HexWire.C2S_MOVE, HexWire.move(int(unit.id), cell.x, cell.y))
	status_label.text = "移动已发送（消耗 %d AP）：兵团 #%d → (%d,%d)" % [
		move_cost, int(unit.id), cell.x, cell.y]
	_refresh_actions()
	_update_overlays()


func _send_attack(unit: Dictionary, cell: Vector2i) -> void:
	var attack_cost := HexRules.attack_cost(map_data)
	if not bool(unit.get("can_attack", false)) or int(unit.get("ap", 0)) < attack_cost:
		_show_toast("攻击需要 %d AP 且本回合可攻击，未发送" % attack_cost)
		return
	pending_command = true
	_attack_unit_id = int(unit.id)
	_send(HexWire.C2S_ATTACK, HexWire.attack(int(unit.id), cell.x, cell.y))
	status_label.text = "攻击已发送（消耗 %d AP）：兵团 #%d → (%d,%d)" % [
		attack_cost, int(unit.id), cell.x, cell.y]
	_refresh_actions()
	_update_overlays()


func _send_build(cell: Vector2i) -> void:
	var arrow_cost := HexRules.arrow_cost(map_data)
	if int(_player(my_player).get("resources", 0)) < arrow_cost:
		_show_toast("资源不足：箭塔需要 %d" % arrow_cost)
		return
	pending_command = true
	_send(HexWire.C2S_BUILD_ARROW, HexWire.build_arrow(cell.x, cell.y))
	build_mode = false
	build_button.set_pressed_no_signal(false)
	status_label.text = "建造已发送：箭塔 → (%d,%d)" % [cell.x, cell.y]
	_refresh_actions()
	_update_overlays()


func _on_rematch_pressed() -> void:
	result_panel.visible = false
	_result_shown = false
	snapshot = {}
	selected_slot = -1
	selected_unit_id = -1
	build_mode = false
	match_active = false
	pending_command = false
	status_label.text = "已请求再来一局，等待 Map / Snapshot…"
	_send(HexWire.C2S_REMATCH, HexWire.rematch())


func _send(cmd: int, payload: PackedByteArray) -> void:
	sent_actions.append({"cmd": cmd, "payload": payload.duplicate()})
	if net != null and net.is_socket_open():
		net.send(cmd, payload)


# ---------------------------------------------------------------- 版本横幅/重连

func _show_mismatch(reason: String) -> void:
	server_mismatch = true
	welcome_ok = false
	mismatch_reason = reason
	match_active = false
	pending_command = false
	welcome_ok = false
	_set_hud_visible(false)
	result_panel.visible = false
	mismatch_panel.visible = true
	if lobby_panel != null:
		lobby_panel.visible = false
	var mode_text := "缺失" if not bool(welcome.get("has_mode", false)) \
		else str(welcome.get("mode", -1))
	mismatch_detail.text = (
		"%s\n\n"
		+ "客户端要求：WELCOME mode 3、牌组 6 / 手牌 3 / 卡数 2、Map/Snapshot version 1、layout odd-r。\n"
		+ "当前 build：%s\n"
		+ "当前 WELCOME：座位 %d / 牌组 %d / 手牌 %d / 卡数 %d / mode %s\n\n"
		+ "不要复用旧进程或旧端口。请重新构建并重启 mode 3 服务端：\n"
		+ "  .\\build.ps1\n"
		+ "  .\\run-demo.cmd\n"
		+ "然后点「重新连接」。旧服务端/旧模式不能进入六边形回合制。"
	) % [reason, build_stamp if build_stamp != "" else "未知", my_player,
		int(welcome.get("deck", 0)), int(welcome.get("hand", 0)),
		int(welcome.get("cards", 0)), mode_text]
	push_warning("[client] 服务端版本不匹配：%s" % reason)
	if net != null:
		net.disconnect_peer()


func _retry_after_mismatch() -> void:
	server_mismatch = false
	welcome_ok = false
	mismatch_panel.visible = false
	map_ready = false
	map_data = {}
	snapshot = {}
	_result_shown = false
	_set_hud_visible(false)
	_connect_server()


# ---------------------------------------------------------------- 输入/音效

func _unhandled_key_input(event: InputEvent) -> void:
	var key := event as InputEventKey
	if key == null or not key.pressed or key.echo:
		return
	if key.keycode == KEY_M and audio != null:
		var on: bool = audio.toggle()
		_show_toast("音效：%s" % ("开" if on else "关"))
		get_viewport().set_input_as_handled()
		return
	if key.keycode == KEY_F and board != null:
		board.reset_view()
		get_viewport().set_input_as_handled()
		return
	if key.keycode == KEY_ESCAPE:
		_cancel_selection()
		get_viewport().set_input_as_handled()
		return
	if server_mismatch or not match_active:
		return
	if key.keycode >= KEY_1 and key.keycode <= KEY_3:
		_on_hand_pressed(key.keycode - KEY_1)
		get_viewport().set_input_as_handled()
	elif key.keycode == KEY_B:
		_on_build_pressed()
		get_viewport().set_input_as_handled()
	elif key.keycode == KEY_SPACE or key.keycode == KEY_ENTER:
		_on_end_turn_pressed()
		get_viewport().set_input_as_handled()


func _process(_delta: float) -> void:
	if board != null and board.hover_hex != _last_hover:
		_last_hover = board.hover_hex
		_refresh_hover()


func _show_toast(message: String) -> void:
	if toast_label == null:
		return
	toast_label.text = message
	toast_label.modulate = Color(1, 1, 1, 1)
	var tween := create_tween()
	tween.tween_interval(2.0)
	tween.tween_property(toast_label, "modulate", Color(1, 1, 1, 0), 0.8)


# ---------------------------------------------------------------- 截图 / 真实服务端烟雾

func _take_screenshot() -> void:
	await get_tree().create_timer(shot_delay).timeout
	await RenderingServer.frame_post_draw
	var image := get_viewport().get_texture().get_image()
	var error := image.save_png(shot_path)
	print("[client] 截图 %s (err=%d)" % [shot_path, error])
	get_tree().quit()


func _wait_until(condition: Callable, timeout: float) -> bool:
	var elapsed := 0.0
	while elapsed < timeout:
		if condition.call():
			return true
		await get_tree().create_timer(0.1).timeout
		elapsed += 0.1
	return false


func _uitest_click_map(cell: Vector2i) -> void:
	var center: Vector2 = board.hex_center(cell)
	var screen: Vector2 = board.world_to_screen(center)
	if not board.VIEW_RECT.has_point(screen):
		board.focus_cell(cell.x, cell.y)
		await get_tree().process_frame
		screen = board.world_to_screen(center)
	var click := InputEventMouseButton.new()
	click.button_index = MOUSE_BUTTON_LEFT
	click.pressed = true
	click.position = screen
	click.global_position = screen
	get_viewport().push_input(click, true)
	click.pressed = false
	get_viewport().push_input(click, true)


func _last_sent_command() -> Dictionary:
	return sent_actions.back() if not sent_actions.is_empty() else {}


func _run_uitest() -> void:
	if not await _wait_until(func() -> bool: return welcome_ok, 15.0):
		push_error("[uitest] 没收到 mode 3 WELCOME（或服务端版本不匹配）")
		get_tree().quit(1)
		return
	if int(welcome.deck) != 6 or int(welcome.hand) != 3 or int(welcome.cards) != 2:
		push_error("[uitest] WELCOME 牌组/手牌/卡数不是 6/3/2")
		get_tree().quit(1)
		return
	if not start_sent:
		push_error("[uitest] WELCOME mode 3 后没有自动发送 Start")
		get_tree().quit(1)
		return
	if not await _wait_until(func() -> bool: return map_ready and not snapshot.is_empty(), 12.0):
		push_error("[uitest] 没收到 Map 或 Snapshot")
		get_tree().quit(1)
		return
	if int(map_data.cols) != 33 or int(map_data.rows) != 25 \
			or str(map_data.layout) != "odd-r":
		push_error("[uitest] 地图不是 33×25 odd-r：%sx%s %s" % [
			str(map_data.cols), str(map_data.rows), str(map_data.layout)])
		get_tree().quit(1)
		return
	if not bool(map_data.get("has_rules", false)):
		push_error("[uitest] 统一地图缺少 rules")
		get_tree().quit(1)
		return
	var terrain: Array = map_data.terrain
	for value in terrain:
		if int(value) < 0 or int(value) > 7:
			push_error("[uitest] 地形越界：%s" % str(value))
			get_tree().quit(1)
			return
	if (map_data.rules.terrain_costs as Array).size() != 8:
		push_error("[uitest] rules.terrain_costs 不是 8 项")
		get_tree().quit(1)
		return
	if (map_data.bases as Array).size() != 4 or (map_data.sites as Array).size() != 9:
		push_error("[uitest] 基地/资源点数量错误")
		get_tree().quit(1)
		return
	if (snapshot.hand as Array).size() != 3:
		push_error("[uitest] 快照不是固定 3 张手牌")
		get_tree().quit(1)
		return
	if (snapshot.order as Array).size() != 4:
		push_error("[uitest] 最终顺序不是 4 个席位")
		get_tree().quit(1)
		return
	if (snapshot.rolls as Array).size() < 4:
		push_error("[uitest] 掷骰记录少于 4 条")
		get_tree().quit(1)
		return
	print("[uitest] WELCOME/map %dx%d odd-r/%d sites/4 rolls 通过" % [
		int(map_data.cols), int(map_data.rows), (map_data.sites as Array).size()])

	if not await _wait_until(func() -> bool: return _can_act(), 15.0):
		push_error("[uitest] 10 秒内没有轮到 viewer 座位")
		get_tree().quit(1)
		return
	var slot := -1
	var hand: Array = snapshot.hand
	var resources := int(_player(my_player).get("resources", 0))
	for index in hand.size():
		var id := int(hand[index])
		if id >= 0 and HexRules.card_cost(map_data, id) <= resources:
			slot = index
			break
	if slot < 0:
		push_error("[uitest] 没有可负担的手牌")
		get_tree().quit(1)
		return
	if (snapshot.deploy as Array).is_empty():
		push_error("[uitest] 快照没有合法部署格")
		get_tree().quit(1)
		return
	_on_hand_pressed(slot)
	var deploy_cell: Vector2i = snapshot.deploy[0]
	var before_units := (snapshot.units as Array).size()
	await _uitest_click_map(deploy_cell)
	if not await _wait_until(func() -> bool:
		var last := _last_sent_command()
		return not last.is_empty() and int(last.cmd) == HexWire.C2S_DEPLOY, 2.0):
		push_error("[uitest] 点击部署格没有产生 C2S_Deploy")
		get_tree().quit(1)
		return
	var deploy_payload: PackedByteArray = _last_sent_command().payload
	if deploy_payload != HexWire.deploy(slot, deploy_cell.x, deploy_cell.y):
		push_error("[uitest] 部署载荷与点击格子不一致：%s" % str(deploy_payload))
		get_tree().quit(1)
		return
	if not await _wait_until(func() -> bool: return (snapshot.units as Array).size() > before_units, 8.0) \
			and last_ack_result != 0:
		push_error("[uitest] 部署未被服务端接受 result=%d" % last_ack_result)
		get_tree().quit(1)
		return
	print("[uitest] 真实点击部署载荷 (%d,%d) 通过" % [deploy_cell.x, deploy_cell.y])

	# 选中新兵团；有合法移动/目标就再验证一次真实点击载荷。
	var own_id := -1
	for unit in snapshot.units:
		if int(unit.owner) == my_player:
			own_id = int(unit.id)
			break
	if own_id >= 0:
		_select_unit(own_id)
		var unit := _selected_unit()
		if not (unit.targets as Array).is_empty():
			# 增量覆盖：真实服务端接受攻击后，同一兵团仍可继续行军。
			var target: Vector2i = unit.targets[0]
			var revision_before := int(snapshot.revision)
			await _uitest_click_map(target)
			if not await _wait_until(func() -> bool:
				var last := _last_sent_command()
				return not last.is_empty() and int(last.cmd) == HexWire.C2S_ATTACK, 2.0):
				push_error("[uitest] 点击红色目标没有产生 C2S_Attack")
				get_tree().quit(1)
				return
			print("[uitest] 真实点击攻击载荷通过")
			if await _wait_until(func() -> bool:
				return int(snapshot.revision) > revision_before and not pending_command, 8.0):
				var after := _selected_unit()
				if not after.is_empty() and not (after.moves as Array).is_empty():
					var move: Vector3i = after.moves[0]
					await _uitest_click_map(Vector2i(move.x, move.y))
					if not await _wait_until(func() -> bool:
						var last := _last_sent_command()
						return not last.is_empty() and int(last.cmd) == HexWire.C2S_MOVE, 2.0):
						push_error("[uitest] 攻击后点击绿色移动格没有产生 C2S_Move")
						get_tree().quit(1)
						return
					print("[uitest] 真实服务端攻击后继续移动通过")
		elif not (unit.moves as Array).is_empty():
			var move: Vector3i = unit.moves[0]
			await _uitest_click_map(Vector2i(move.x, move.y))
			if not await _wait_until(func() -> bool:
				var last := _last_sent_command()
				return not last.is_empty() and int(last.cmd) == HexWire.C2S_MOVE, 2.0):
				push_error("[uitest] 点击绿色移动格没有产生 C2S_Move")
				get_tree().quit(1)
				return
			var move_payload: PackedByteArray = _last_sent_command().payload
			if move_payload != HexWire.move(own_id, move.x, move.y):
				push_error("[uitest] 移动载荷不一致")
				get_tree().quit(1)
				return
			print("[uitest] 真实点击移动载荷通过")
		if pending_command:
			await _wait_until(func() -> bool: return not pending_command, 8.0)
	if _can_act():
		_on_end_turn_pressed()
		await get_tree().process_frame
		var last := _last_sent_command()
		if last.is_empty() or int(last.cmd) != HexWire.C2S_END_TURN:
			push_error("[uitest] End Turn 没有产生 C2S_EndTurn")
			get_tree().quit(1)
			return
		print("[uitest] End Turn 载荷通过")
	print("[uitest] hex 回合制 UI 烟雾测试通过")
	get_tree().quit(0)
