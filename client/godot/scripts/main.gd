# 地区争夺战客户端：连接 → 选颜色 → 对局 HUD → 结算。
#
# 这个文件只做表现和意图打包。行动点、进化资格、占点、塔位、
# 伤害和胜负全部由 C++ 服务端裁决；快照扩展缺失时明确拒绝旧玩法。
extends Control

const NetScript = preload("res://scripts/kf_net.gd")
const BoardScript = preload("res://scripts/board.gd")
const CardViewScript = preload("res://scripts/card_view.gd")
const UIStyle = preload("res://scripts/ui_style.gd")
const SnapshotParser = preload("res://scripts/snapshot_parser.gd")
const RegionRules = preload("res://scripts/region_rules.gd")
const AudioScript = preload("res://scripts/audio.gd")

const SERVER_HOST := "127.0.0.1"
const SERVER_PORT := 9700

# 消息号，必须和 src/rts/wire.h 一致。
const C2S_PLAY := 105
const C2S_REMATCH := 109
const C2S_UPGRADE := 116
const C2S_SET_PAUSE := 130
const C2S_PROTOTYPE_START := 132
const C2S_SQUAD_ORDER := 135
const C2S_PROTOTYPE_BUILD := 137

const S2C_WELCOME := 101
const S2C_CARD_POOL := 102
const S2C_MATCH_START := 104
const S2C_SNAPSHOT := 106
const S2C_MATCH_OVER := 107
const S2C_ERROR := 108
const S2C_PLAY_ACK := 110
const S2C_MAP := 111
const S2C_UPGRADE_ACK := 117
const S2C_TERRITORY := 122
const S2C_SQUAD_ORDER_ACK := 136
const S2C_PROTOTYPE_BUILD_ACK := 138
const S2C_PAUSE_STATE := 131

const TOOLBAR_TOP := 700.0
const CARD_WIDTH := 132.0
const CARD_HEIGHT := 184.0
const HAND_STEP := 140.0
const HAND_LEFT := 500.0
const UNIT_PLACE_RADIUS := 640.0

var net: Node
var board: Node2D
var audio: Node
var ui_font: Font

var server_host := SERVER_HOST
var server_port := SERVER_PORT
var shot_path := ""
var shot_delay := 6.0
var uitest_mode := false

var build_stamp := ""
var welcome_ok := false
var server_mismatch := false
var mismatch_reason := ""
var deck_size := 0
var hand_size := 0
var my_player := 0
var my_color := 0
var cards := {}
var snapshot: Dictionary = {}
var got_first_snapshot := false
var match_active := false
var region_mode := false
var region_normal_seconds := 0
var region_overtime := false
var spectating := false
var base_max_hp: Array = []

var selected_slot := -1
var selected_squad := -1
var squad_order := 0
var arrow_mode := false
var pause_pending := false
var pending_builds: Array = []
var last_ack_result := -1
var last_upgrade_ack := -1
var reconnect_token := 0

# ---- 节点 ----
var hud_root: Control
var menu_panel: Control
var menu_status: Label
var menu_start: Button
var menu_color_buttons: Array[Button] = []
var menu_preview: Label
var conn_label: Label
var timer_label: Label
var phase_label: Label
var stamp_label: Label
var faction_rows: Array = []
var ap_label: Label
var territory_label: Label
var evolution_label: Label
var hand_info_label: Label
var base_label: Label
var status_label: Label
var toast_label: Label
var hint_label: Label
var hand_panel: Control
var hand_buttons: Array = []
var species_panel: Control
var passive_label: Label
var species_headers := {}
var branch_buttons := {}
var branch_descs := {}
var branch_reasons := {}
var squad_panel: Control
var squad_buttons: Array[Button] = []
var order_buttons: Array[Button] = []
var squad_info: Label
var build_button: Button
var cancel_button: Button
var pause_panel: Control
var result_panel: Control
var result_label: Label
var result_detail: Label
var result_bases: Label
var mismatch_panel: Control
var mismatch_title: Label
var mismatch_detail: Label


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
		elif arg == "--uitest" or arg == "--region-uitest":
			uitest_mode = true
	audio = AudioScript.new()
	audio.name = "Audio"
	add_child(audio)
	if uitest_mode:
		audio.enabled = false  # 无头 UI 测试不启动播放，避免退出时音频播放对象泄漏
	_build_theme()
	var placeholder := get_node_or_null("EditorPlaceholder")
	if placeholder != null:
		placeholder.queue_free()
	_build_board()
	_build_hud()
	_build_menu()
	_build_pause_panel()
	_build_result_panel()
	_build_mismatch_panel()
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	_set_hud_visible(false)
	menu_panel.visible = true
	_connect_server()

	if uitest_mode:
		_run_region_uitest.call_deferred()
	if shot_path != "":
		_take_screenshot()


# ---------------------------------------------------------------- 主题/战场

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
	board.name = "Board"
	add_child(board)
	board.font = ui_font
	board.play_requested.connect(_on_play_requested)


func _seat_name(seat: int) -> String:
	if board == null:
		return RegionRules.faction_name(seat)
	return board.faction_name(seat)


func _seat_color(seat: int) -> Color:
	if board == null:
		return RegionRules.FACTION_COLORS[clampi(seat, 0, 3)]
	return board.faction_color(seat)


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
	print("[client] 连接 %s:%d" % [server_host, server_port])
	net.connect_to(server_host, server_port)


func _on_connected() -> void:
	menu_status.text = "已连接服务端，等待欢迎包…"
	conn_label.text = "正在等待服务端欢迎包…"
	print("[client] 已连接服务端")


func _on_disconnected() -> void:
	var token := reconnect_token
	match_active = false
	pause_pending = false
	pause_panel.visible = false
	menu_status.text = "未连接服务端 · 先运行 .\\run-demo.cmd，2.5 秒后重试"
	conn_label.text = "未连接服务端 · 正在重试"
	if not server_mismatch:
		menu_panel.visible = true
		_set_hud_visible(false)
	await get_tree().create_timer(2.5).timeout
	if token == reconnect_token and not server_mismatch and not match_active:
		_connect_server()


# ---------------------------------------------------------------- 开始页

func _build_menu() -> void:
	menu_panel = Control.new()
	menu_panel.name = "Menu"
	menu_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	menu_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	add_child(menu_panel)

	var background := ColorRect.new()
	background.color = Color("#070a12")
	background.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	menu_panel.add_child(background)

	var title := _make_label("四方地区争夺", 64, Color(1.0, 0.85, 0.45))
	title.position = Vector2(110, 74)
	title.size = Vector2(900, 80)
	menu_panel.add_child(title)

	var subtitle := _make_label("最后存活 · 四色同权 · 固定 6 张兵团牌 · 9 个资源点", 23,
		Color(0.72, 0.8, 0.94))
	subtitle.position = Vector2(114, 150)
	subtitle.size = Vector2(1000, 36)
	menu_panel.add_child(subtitle)

	conn_label = _make_label("正在连接服务端…", 18, Color(0.62, 0.7, 0.86))
	conn_label.position = Vector2(114, 190)
	conn_label.size = Vector2(760, 30)
	menu_panel.add_child(conn_label)

	menu_status = _make_label("", 15, Color(0.56, 0.66, 0.82))
	menu_status.position = Vector2(114, 214)
	menu_status.size = Vector2(760, 24)
	menu_panel.add_child(menu_status)

	# 四个颜色/席位按钮：能力完全一致，只换颜色和名字。
	for i in 4:
		var button := Button.new()
		button.text = "%s · %s\n同兵力 · 同经济 · 同基地血量" % [
			RegionRules.faction_name(i), RegionRules.faction_cap(i)]
		button.position = Vector2(114, 244 + i * 96)
		button.size = Vector2(430, 78)
		button.toggle_mode = true
		button.alignment = HORIZONTAL_ALIGNMENT_LEFT
		UIStyle.style_button(button)
		button.add_theme_font_size_override("font_size", 19)
		button.add_theme_color_override("font_color", RegionRules.FACTION_COLORS[i].lightened(0.3))
		button.pressed.connect(_on_menu_color.bind(i))
		menu_panel.add_child(button)
		menu_color_buttons.append(button)

	menu_start = Button.new()
	menu_start.text = "进入战场"
	menu_start.position = Vector2(114, 660)
	menu_start.size = Vector2(430, 70)
	menu_start.disabled = true
	UIStyle.style_button(menu_start, true)
	menu_start.add_theme_font_size_override("font_size", 28)
	menu_start.pressed.connect(_on_start_pressed)
	menu_panel.add_child(menu_start)

	var quit := Button.new()
	quit.text = "退出"
	quit.position = Vector2(560, 660)
	quit.size = Vector2(160, 70)
	UIStyle.style_button(quit)
	quit.add_theme_font_size_override("font_size", 22)
	quit.pressed.connect(func() -> void: get_tree().quit())
	menu_panel.add_child(quit)

	var legend := _make_label(
		"规则\n"
		+ "  · 基地核心同点固定家园，家园不可占领\n"
		+ "  · 1 个中央 + 8 个资源点，共 9 个可争夺点\n"
		+ "  · 单方站在占领圈内 5 秒易手；多方同时进入则暂停\n"
		+ "  · 每持有 1 点 +1 领地、+1 行动点上限、额外产出\n"
		+ "  · 基地核心 5200；最后存活获胜，同轮全灭/加时到点平局\n\n"
		+ "固定牌组\n"
		+ "  6 张 = 长矛 ×3 + 弓手 ×3；手牌 3，部署后立刻补牌\n"
		+ "  长矛 1 AP，弓手 2 AP；兵团全灭才回牌堆尾\n\n"
		+ "进化\n"
		+ "  领地 ≥2 且累计进化 ≥3：长矛 +10% 生命 / 弓手 +10% 射程\n"
		+ "  领地 ≥2 且累计进化 ≥7：每物种花 7 资源二选一分支\n"
		+ "  进化只改变之后部署的兵团，卡槽、卡牌身份和费用不变",
		18, Color(0.72, 0.8, 0.92))
	legend.position = Vector2(650, 244)
	legend.size = Vector2(880, 500)
	legend.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	menu_panel.add_child(legend)

	menu_preview = _make_label("", 17, Color(0.82, 0.88, 1.0))
	menu_preview.position = Vector2(650, 612)
	menu_preview.size = Vector2(880, 120)
	menu_preview.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	menu_panel.add_child(menu_preview)
	_on_menu_color(my_color)


func _on_menu_color(index: int) -> void:
	my_color = index
	for i in menu_color_buttons.size():
		menu_color_buttons[i].set_pressed_no_signal(i == index)
	if menu_preview != null:
		menu_preview.text = "你选择 %s（%s）。四家能力完全相同，胜负只取决于占点、进化与核心攻防。" % [
			RegionRules.faction_name(index), RegionRules.faction_cap(index)]


func _on_start_pressed() -> void:
	if server_mismatch or not welcome_ok:
		return
	if net == null or not net.is_socket_open():
		menu_status.text = "服务端未连接 · 正在重试…"
		return
	menu_start.disabled = true
	menu_panel.visible = false
	status_label.text = "正在开局…"
	# 固定牌组由服务端初始化；这里只交颜色/席位，不再交 C2S_Deck。
	net.send(C2S_PROTOTYPE_START, PackedByteArray([my_color]))


# ---------------------------------------------------------------- HUD

func _build_hud() -> void:
	hud_root = Control.new()
	hud_root.name = "Hud"
	hud_root.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	hud_root.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(hud_root)

	# 左上：四家状态。
	var faction_panel := _panel(hud_root, "Factions", Vector2(14, 12), Vector2(456, 144))
	var faction_title := _make_label("四方状态", 16, Color(0.65, 0.74, 0.9))
	faction_title.position = Vector2(12, 6)
	faction_title.size = Vector2(200, 22)
	faction_panel.add_child(faction_title)
	for i in 4:
		var row := Control.new()
		row.position = Vector2(10, 28 + i * 28)
		row.size = Vector2(430, 26)
		row.mouse_filter = Control.MOUSE_FILTER_IGNORE
		faction_panel.add_child(row)
		var dot := ColorRect.new()
		dot.color = RegionRules.FACTION_COLORS[i]
		dot.position = Vector2(0, 5)
		dot.size = Vector2(12, 12)
		dot.mouse_filter = Control.MOUSE_FILTER_IGNORE
		row.add_child(dot)
		var name_label := _make_label(RegionRules.faction_name(i), 16,
			RegionRules.FACTION_COLORS[i].lightened(0.35))
		name_label.position = Vector2(20, 0)
		name_label.size = Vector2(76, 24)
		row.add_child(name_label)
		var hp_label := _make_label("--", 16, Color(0.9, 0.94, 1.0))
		hp_label.position = Vector2(96, 0)
		hp_label.size = Vector2(160, 24)
		row.add_child(hp_label)
		var state_label := _make_label("", 14, Color(0.68, 0.76, 0.9))
		state_label.position = Vector2(258, 1)
		state_label.size = Vector2(166, 22)
		row.add_child(state_label)
		faction_rows.append({"hp": hp_label, "state": state_label, "dot": dot,
			"name": name_label})

	# 顶部中间：计时/阶段/构建号。
	var timer_panel := _panel(hud_root, "Timer", Vector2(486, 12), Vector2(388, 84))
	timer_label = _make_label("--:--", 34, Color(0.96, 0.96, 1.0))
	timer_label.position = Vector2(12, 2)
	timer_label.size = Vector2(180, 46)
	timer_panel.add_child(timer_label)
	phase_label = _make_label("等待开局", 16, Color(0.68, 0.78, 0.94))
	phase_label.position = Vector2(12, 50)
	phase_label.size = Vector2(360, 24)
	timer_panel.add_child(phase_label)
	stamp_label = _make_label("", 12, Color(0.5, 0.6, 0.76))
	stamp_label.position = Vector2(190, 8)
	stamp_label.size = Vector2(190, 20)
	stamp_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_RIGHT
	timer_panel.add_child(stamp_label)

	# 右上：行动点 / 领地 / 进化资源。
	var economy := _panel(hud_root, "Economy", Vector2(1198, 12), Vector2(388, 118))
	ap_label = _make_label("行动点 --", 30, Color("#9fe7ff"))
	ap_label.position = Vector2(12, 4)
	ap_label.size = Vector2(360, 40)
	economy.add_child(ap_label)
	territory_label = _make_label("领地 -- · 资源点 --/9", 17, Color("#d8e6ff"))
	territory_label.position = Vector2(12, 48)
	territory_label.size = Vector2(360, 24)
	economy.add_child(territory_label)
	evolution_label = _make_label("进化 -- / 累计 --", 17, Color("#f0c05a"))
	evolution_label.position = Vector2(12, 74)
	evolution_label.size = Vector2(360, 24)
	economy.add_child(evolution_label)

	# 右中：两个物种、每个两条分支。
	species_panel = _panel(hud_root, "Species", Vector2(1198, 142), Vector2(388, 462))
	var species_title := _make_label("兵团进化 · 每物种二选一", 20, Color("#ffdf9a"))
	species_title.position = Vector2(12, 6)
	species_title.size = Vector2(360, 28)
	species_panel.add_child(species_title)
	passive_label = _make_label("", 14, Color(0.75, 0.84, 0.98))
	passive_label.position = Vector2(12, 34)
	passive_label.size = Vector2(360, 44)
	passive_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	species_panel.add_child(passive_label)
	var evolution_state := _make_label("", 14, Color("#ffc46b"))
	evolution_state.position = Vector2(12, 78)
	evolution_state.size = Vector2(360, 22)
	species_panel.add_child(evolution_state)
	evolution_label.set_meta("state_label", evolution_state)

	var block_y := 106.0
	for species in ["spear", "archer"]:
		var block := Control.new()
		block.position = Vector2(10, block_y)
		block.size = Vector2(368, 166)
		block.mouse_filter = Control.MOUSE_FILTER_IGNORE
		species_panel.add_child(block)
		var head := _make_label("", 17, Color(0.9, 0.95, 1.0))
		head.position = Vector2(2, 0)
		head.size = Vector2(360, 24)
		block.add_child(head)
		species_headers[species] = head
		var column := 0
		for branch in RegionRules.branches_for(species):
			var x := column * 184.0
			var button := Button.new()
			button.position = Vector2(x, 28)
			button.size = Vector2(176, 34)
			button.add_theme_font_size_override("font_size", 15)
			UIStyle.style_button(button)
			button.pressed.connect(_on_branch_pressed.bind(int(branch.id)))
			block.add_child(button)
			branch_buttons[int(branch.id)] = button
			var desc := _make_label(str(branch.desc), 11, Color(str(branch.tint)))
			desc.position = Vector2(x + 2, 64)
			desc.size = Vector2(174, 18)
			block.add_child(desc)
			branch_descs[int(branch.id)] = desc
			var reason := _make_label("", 11, Color(0.66, 0.74, 0.88))
			reason.position = Vector2(x + 2, 82)
			reason.size = Vector2(174, 48)
			reason.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
			block.add_child(reason)
			branch_reasons[int(branch.id)] = reason
			column += 1
		block_y += 170.0

	# 左下：兵团指挥。
	squad_panel = _panel(hud_root, "Squads", Vector2(14, 548), Vector2(512, 142))
	var squad_title := _make_label("兵团指挥 · 点兵团再点地图", 15, Color(0.7, 0.8, 0.95))
	squad_title.position = Vector2(10, 4)
	squad_title.size = Vector2(480, 22)
	squad_panel.add_child(squad_title)
	squad_info = _make_label("还没有在场兵团", 13, Color(0.62, 0.72, 0.88))
	squad_info.position = Vector2(10, 108)
	squad_info.size = Vector2(490, 26)
	squad_panel.add_child(squad_info)
	for i in 8:
		var button := Button.new()
		button.visible = false
		button.position = Vector2(10 + (i % 4) * 100, 28 + (i / 4) * 34)
		button.size = Vector2(94, 30)
		button.add_theme_font_size_override("font_size", 13)
		UIStyle.style_button(button)
		button.pressed.connect(_on_squad_button_pressed.bind(button))
		squad_panel.add_child(button)
		squad_buttons.append(button)
	for order in 3:
		var button := Button.new()
		button.visible = false
		button.text = ["进攻 / 改道", "驻守", "撤回基地"][order]
		button.position = Vector2(10 + order * 136, 70)
		button.size = Vector2(128, 30)
		button.add_theme_font_size_override("font_size", 13)
		UIStyle.style_button(button)
		button.pressed.connect(_on_order_pressed.bind(order))
		squad_panel.add_child(button)
		order_buttons.append(button)

	# 底部：手牌 + 箭塔 + 提示。
	var bottom := _panel(hud_root, "Bottom", Vector2(0, TOOLBAR_TOP), Vector2(1600, 200))
	bottom.mouse_filter = Control.MOUSE_FILTER_IGNORE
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

	build_button = Button.new()
	build_button.text = "建造箭塔 · 2 AP"
	build_button.position = Vector2(16, 714)
	build_button.size = Vector2(210, 46)
	build_button.toggle_mode = true
	build_button.add_theme_font_size_override("font_size", 18)
	UIStyle.style_button(build_button)
	build_button.pressed.connect(_on_build_arrow_pressed)
	hud_root.add_child(build_button)

	cancel_button = Button.new()
	cancel_button.text = "取消选择"
	cancel_button.position = Vector2(16, 768)
	cancel_button.size = Vector2(210, 36)
	cancel_button.add_theme_font_size_override("font_size", 15)
	UIStyle.style_button(cancel_button)
	cancel_button.pressed.connect(_cancel_selection)
	hud_root.add_child(cancel_button)

	var fit_button := Button.new()
	fit_button.text = "全图"
	fit_button.position = Vector2(16, 812)
	fit_button.size = Vector2(96, 34)
	fit_button.tooltip_text = "缩放到全图，查看 9 个资源点与四家路线"
	fit_button.add_theme_font_size_override("font_size", 15)
	UIStyle.style_button(fit_button)
	fit_button.pressed.connect(func() -> void: board.reset_zoom())
	hud_root.add_child(fit_button)
	var zoom_in := Button.new()
	zoom_in.text = "＋"
	zoom_in.position = Vector2(120, 812)
	zoom_in.size = Vector2(46, 34)
	zoom_in.add_theme_font_size_override("font_size", 15)
	UIStyle.style_button(zoom_in)
	zoom_in.pressed.connect(func() -> void: board.zoom_by(1.25))
	hud_root.add_child(zoom_in)
	var zoom_out := Button.new()
	zoom_out.text = "－"
	zoom_out.position = Vector2(172, 812)
	zoom_out.size = Vector2(46, 34)
	zoom_out.add_theme_font_size_override("font_size", 15)
	UIStyle.style_button(zoom_out)
	zoom_out.pressed.connect(func() -> void: board.zoom_by(0.8))
	hud_root.add_child(zoom_out)

	base_label = _make_label("", 16, Color(0.9, 0.95, 1.0))
	base_label.position = Vector2(242, 714)
	base_label.size = Vector2(250, 26)
	hud_root.add_child(base_label)

	hand_info_label = _make_label("", 14, Color(0.62, 0.74, 0.9))
	hand_info_label.position = Vector2(242, 744)
	hand_info_label.size = Vector2(250, 24)
	hud_root.add_child(hand_info_label)

	status_label = _make_label("", 14, Color(0.66, 0.76, 0.92))
	status_label.position = Vector2(242, 770)
	status_label.size = Vector2(250, 70)
	status_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	hud_root.add_child(status_label)

	hint_label = _make_label("", 18, Color("#ffe2a7"))
	hint_label.position = Vector2(1070, 706)
	hint_label.size = Vector2(510, 34)
	hint_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_RIGHT
	hud_root.add_child(hint_label)

	toast_label = _make_label("", 18, Color("#ff9c91"))
	toast_label.position = Vector2(1070, 744)
	toast_label.size = Vector2(510, 44)
	toast_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_RIGHT
	toast_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	hud_root.add_child(toast_label)

	# 顶部中间的空地显示当前阶段，底部中间留白给手牌；这些节点统一显隐。
	_set_hud_visible(false)


func _panel(parent: Node, name: String, position: Vector2, size: Vector2) -> Panel:
	var panel := Panel.new()
	panel.name = name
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
	if not value:
		selected_slot = -1
		selected_squad = -1
		arrow_mode = false
		if board != null:
			board.selected_squad_slot = -1
			board.set_placement(false, -1)


# ---------------------------------------------------------------- 结算/暂停/不匹配

func _build_pause_panel() -> void:
	pause_panel = Control.new()
	pause_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	pause_panel.visible = false
	pause_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	add_child(pause_panel)
	var dim := ColorRect.new()
	dim.color = Color(0.02, 0.03, 0.06, 0.9)
	dim.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	pause_panel.add_child(dim)
	var title := _make_label("已暂停", 52, Color(1.0, 0.85, 0.45))
	title.position = Vector2(0, 270)
	title.size = Vector2(1600, 70)
	title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	pause_panel.add_child(title)
	var resume := Button.new()
	resume.text = "继续游戏"
	resume.position = Vector2(640, 390)
	resume.size = Vector2(320, 64)
	resume.add_theme_font_size_override("font_size", 24)
	UIStyle.style_button(resume)
	resume.pressed.connect(func() -> void: _set_paused(false))
	pause_panel.add_child(resume)
	var back := Button.new()
	back.text = "返回开始页"
	back.position = Vector2(640, 470)
	back.size = Vector2(320, 64)
	back.add_theme_font_size_override("font_size", 24)
	UIStyle.style_button(back)
	back.pressed.connect(_leave_match)
	pause_panel.add_child(back)


func _build_result_panel() -> void:
	result_panel = Control.new()
	result_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	result_panel.visible = false
	result_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	add_child(result_panel)
	var dim := ColorRect.new()
	dim.color = Color(0.02, 0.03, 0.06, 0.94)
	dim.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	result_panel.add_child(dim)
	_panel(result_panel, "ResultFrame", Vector2(420, 200), Vector2(760, 480))
	result_label = _make_label("", 68, Color(1.0, 0.85, 0.45))
	result_label.position = Vector2(0, 236)
	result_label.size = Vector2(1600, 82)
	result_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	result_panel.add_child(result_label)
	result_detail = _make_label("", 26, Color(0.86, 0.92, 1.0))
	result_detail.position = Vector2(0, 330)
	result_detail.size = Vector2(1600, 38)
	result_detail.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	result_panel.add_child(result_detail)
	result_bases = _make_label("", 21, Color(0.7, 0.78, 0.95))
	result_bases.position = Vector2(0, 390)
	result_bases.size = Vector2(1600, 36)
	result_bases.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	result_panel.add_child(result_bases)
	var rematch := Button.new()
	rematch.text = "再来一局"
	rematch.position = Vector2(560, 548)
	rematch.size = Vector2(230, 64)
	rematch.add_theme_font_size_override("font_size", 24)
	UIStyle.style_button(rematch, true)
	rematch.pressed.connect(_on_rematch)
	result_panel.add_child(rematch)
	var back := Button.new()
	back.text = "返回开始页"
	back.position = Vector2(810, 548)
	back.size = Vector2(230, 64)
	back.add_theme_font_size_override("font_size", 24)
	UIStyle.style_button(back)
	back.pressed.connect(_leave_match)
	result_panel.add_child(back)


func _build_mismatch_panel() -> void:
	mismatch_panel = Control.new()
	mismatch_panel.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	mismatch_panel.visible = false
	mismatch_panel.mouse_filter = Control.MOUSE_FILTER_STOP
	add_child(mismatch_panel)
	var dim := ColorRect.new()
	dim.color = Color(0.05, 0.025, 0.03, 0.96)
	dim.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	mismatch_panel.add_child(dim)
	_panel(mismatch_panel, "MismatchFrame", Vector2(300, 170), Vector2(1000, 560))
	mismatch_title = _make_label("服务端版本不匹配", 42, Color("#ffb0a0"))
	mismatch_title.position = Vector2(340, 210)
	mismatch_title.size = Vector2(920, 54)
	mismatch_panel.add_child(mismatch_title)
	mismatch_detail = _make_label("", 22, Color(0.88, 0.92, 1.0))
	mismatch_detail.position = Vector2(350, 286)
	mismatch_detail.size = Vector2(900, 340)
	mismatch_detail.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	mismatch_panel.add_child(mismatch_detail)
	var reconnect := Button.new()
	reconnect.text = "重新连接"
	reconnect.position = Vector2(540, 650)
	reconnect.size = Vector2(240, 60)
	reconnect.add_theme_font_size_override("font_size", 22)
	UIStyle.style_button(reconnect)
	reconnect.pressed.connect(_retry_after_mismatch)
	mismatch_panel.add_child(reconnect)
	var quit := Button.new()
	quit.text = "退出"
	quit.position = Vector2(810, 650)
	quit.size = Vector2(240, 60)
	quit.add_theme_font_size_override("font_size", 22)
	UIStyle.style_button(quit)
	quit.pressed.connect(func() -> void: get_tree().quit())
	mismatch_panel.add_child(quit)


func _show_mismatch(reason: String) -> void:
	server_mismatch = true
	welcome_ok = false
	mismatch_reason = reason
	match_active = false
	pause_panel.visible = false
	_set_hud_visible(false)
	menu_panel.visible = false
	result_panel.visible = false
	mismatch_panel.visible = true
	mismatch_title.text = "服务端版本不匹配 · 请重新构建并重启"
	mismatch_detail.text = (
		"%s\n\n"
		+ "客户端要求：WELCOME 模式 2、固定牌组 6 / 手牌 3、快照扩展 v1（8 字节）。\n"
		+ "当前服务端 build：%s\n"
		+ "当前 WELCOME：牌组 %d / 手牌 %d / 模式 %s\n\n"
		+ "不要复用旧进程或旧端口。请执行：\n"
		+ "  .\\build.ps1\n"
		+ "  .\\run-demo.cmd\n"
		+ "然后再点「重新连接」。旧服务端缺少新协议，不能进入旧玩法。"
	) % [reason, build_stamp if build_stamp != "" else "未知", deck_size, hand_size,
		"地区战" if region_mode else "旧模式/未知"]
	push_warning("[client] 服务端版本不匹配：%s" % reason)
	if net != null:
		net.disconnect_peer()


func _retry_after_mismatch() -> void:
	server_mismatch = false
	welcome_ok = false
	mismatch_panel.visible = false
	menu_panel.visible = true
	menu_status.text = "重新连接服务端…"
	_connect_server()


func _leave_match() -> void:
	match_active = false
	pause_panel.visible = false
	result_panel.visible = false
	_set_hud_visible(false)
	menu_panel.visible = true
	menu_start.disabled = not welcome_ok
	if net != null:
		net.disconnect_peer()
	await get_tree().create_timer(0.15).timeout
	if not server_mismatch:
		_connect_server()


# ---------------------------------------------------------------- 网络消息

func _on_message(cmd: int, payload: PackedByteArray) -> void:
	match cmd:
		S2C_WELCOME:
			_on_welcome(payload)
		S2C_CARD_POOL:
			_parse_card_pool(payload)
			_refresh_menu_state()
		S2C_MAP:
			_on_map(payload)
		S2C_MATCH_START:
			_on_match_start(payload)
		S2C_SNAPSHOT:
			_on_snapshot(payload)
		S2C_TERRITORY:
			_on_territory(payload)
		S2C_PLAY_ACK:
			_on_play_ack(payload)
		S2C_UPGRADE_ACK:
			_on_upgrade_ack(payload)
		S2C_PROTOTYPE_BUILD_ACK:
			_on_build_ack(payload)
		S2C_SQUAD_ORDER_ACK:
			_on_squad_ack(payload)
		S2C_MATCH_OVER:
			_on_match_over(payload)
		S2C_PAUSE_STATE:
			pause_pending = false
			if match_active and payload.size() == 1:
				pause_panel.visible = payload[0] == 1
		S2C_ERROR:
			var message := "服务端错误：" + _read_text(_reader(payload))
			_show_toast(message)
			menu_status.text = message
		_:
			pass


func _reader(payload: PackedByteArray) -> StreamPeerBuffer:
	var buffer := StreamPeerBuffer.new()
	buffer.big_endian = true
	buffer.data_array = payload
	return buffer


func _read_text(buffer: StreamPeerBuffer) -> String:
	var length := buffer.get_u16()
	if length <= 0:
		return ""
	var raw: PackedByteArray = buffer.get_data(length)[1]
	return raw.get_string_from_utf8()


func _on_welcome(payload: PackedByteArray) -> void:
	var b := _reader(payload)
	my_player = b.get_u8()
	b.get_u8()  # ai
	b.get_u8()  # human
	b.get_u8()  # players
	deck_size = b.get_u8()
	hand_size = b.get_u8()
	b.get_u8()  # pool size
	build_stamp = _read_text(b)
	var mode := b.get_u8() if b.get_available_bytes() > 0 else 0
	region_mode = mode == 2
	board.my_player = my_player
	stamp_label.text = "build " + build_stamp
	if mode != 2:
		_show_mismatch("WELCOME 不是地区战模式 2（收到 %d）。新客户端只支持地区争夺。" % mode)
		return
	if deck_size != RegionRules.DECK_SIZE or hand_size != RegionRules.HAND_SIZE:
		_show_mismatch("仍在使用旧地区战牌组：WELCOME 牌组 %d / 手牌 %d。" % [deck_size, hand_size])
		return
	welcome_ok = true
	server_mismatch = false
	mismatch_panel.visible = false
	menu_panel.visible = true
	_set_hud_visible(false)
	menu_start.disabled = cards.is_empty()
	menu_status.text = "已连接 · %s · build %s" % [
		RegionRules.faction_name(my_color), build_stamp]
	conn_label.text = "已连接 · 选择颜色后进入战场"
	_refresh_menu_state()
	print("[client] WELCOME 玩家=%d 牌组=%d 手牌=%d build=%s" % [
		my_player, deck_size, hand_size, build_stamp])


func _on_map(payload: PackedByteArray) -> void:
	var b := _reader(payload)
	var map_cols := b.get_u16()
	var map_rows := b.get_u16()
	b.get_u16()  # tile_size
	base_max_hp = []
	for i in 4:
		base_max_hp.append(b.get_u16())
	var base_positions := []
	for i in 4:
		base_positions.append(Vector2(b.get_16(), b.get_16()))
	var alliances := []
	for i in 4:
		alliances.append(b.get_u8())
	var tile_bytes: PackedByteArray = b.get_data(map_cols * map_rows)[1]
	board.set_map(map_cols, map_rows, tile_bytes, base_positions, base_max_hp, alliances)
	if my_player >= 0 and my_player < alliances.size():
		my_color = int(alliances[my_player])
	_refresh_menu_state()
	if not snapshot.is_empty():
		_refresh_factions(snapshot)


func _parse_card_pool(payload: PackedByteArray) -> void:
	cards.clear()
	var b := _reader(payload)
	var count := b.get_u16()
	for i in count:
		var id := b.get_u16()
		var alliance := b.get_u8()
		var kind := b.get_u8()
		var costs := [b.get_u16(), b.get_u16(), b.get_u16(), b.get_u16()]
		var radius := b.get_u16()
		var building := int(b.get_u8())
		var spell := int(b.get_u8())
		if building == 255:
			building = -1
		var name := _read_text(b)
		cards[id] = {"id": id, "name": name, "costs": costs, "kind": kind,
			"alliance": alliance, "radius": radius, "building": building, "spell": spell}
	# 新服务端只发固定牌组的两种兵团；即使卡表暂时为空也要能显示固定牌。
	for id in [RegionRules.SPEAR_ID, RegionRules.ARCHER_ID]:
		if not cards.has(id):
			cards[id] = {"id": id, "name": RegionRules.species_basic_name(id),
				"costs": [], "kind": 0, "alliance": -1, "radius": 0,
				"building": -1, "spell": 0}
	print("[client] 卡表 %d 张" % cards.size())


func _refresh_menu_state() -> void:
	if not welcome_ok:
		return
	menu_start.disabled = cards.is_empty()
	if cards.is_empty():
		menu_status.text = "已连接，等待卡表…"
	else:
		menu_status.text = "已连接 · %s · build %s · 点击进入战场" % [
			RegionRules.faction_name(my_color), build_stamp]


func _on_match_start(payload: PackedByteArray) -> void:
	var b := _reader(payload)
	b.get_u8()
	var total_seconds := b.get_u16()
	b.get_u16()  # hq unlock（新地区战不使用）
	region_normal_seconds = total_seconds
	region_overtime = false
	snapshot = {}
	got_first_snapshot = false
	match_active = true
	spectating = false
	pending_builds.clear()
	board.pending_tower_points = pending_builds
	selected_slot = -1
	selected_squad = -1
	squad_order = 0
	arrow_mode = false
	last_ack_result = -1
	last_upgrade_ack = -1
	menu_panel.visible = false
	result_panel.visible = false
	pause_panel.visible = false
	mismatch_panel.visible = false
	build_button.set_pressed_no_signal(false)
	_set_hud_visible(true)
	_show_toast("最后存活获胜 · 占点获得领地与行动点上限")
	print("[client] 地区战开局：%d 秒正常阶段" % total_seconds)


func _on_snapshot(payload: PackedByteArray) -> void:
	var snap := SnapshotParser.parse(payload, true)
	if not snap.get("ok", false):
		push_warning("快照解析失败：%s" % snap.get("error", "unknown"))
		_show_toast("快照解析失败，等待下一帧")
		return
	if bool(snap.get("region_missing_extension", false)):
		_show_mismatch("快照缺少地区战扩展 8 字节（旧服务端）。")
		return
	if not bool(snap.get("region_extension", false)):
		_show_mismatch("地区战快照扩展版本 %d，客户端需要 v1。" % int(snap.get("region_version", -1)))
		return
	if int(snap.get("hand", []).size()) != RegionRules.HAND_SIZE:
		_show_mismatch("快照手牌 %d 张，客户端需要 %d 张固定手牌。" % [
			int(snap.get("hand", []).size()), RegionRules.HAND_SIZE])
		return
	if deck_size != RegionRules.DECK_SIZE:
		_show_mismatch("WELCOME 牌组不是 6 张。")
		return
	snapshot = snap
	board.set_snapshot(snap)
	_prune_pending_builds(snap)
	_refresh_hud(snap)
	if not got_first_snapshot:
		got_first_snapshot = true
		if my_player < board.bases.size():
			board.focus_on(board.bases[my_player])
		print("[client] 首帧 tick=%d AP=%d/%d 领地=%d 进化=%d 资源点=%d" % [
			int(snap.get("tick", 0)), int(snap.prototype.resource),
			int(snap.prototype.capacity), int(snap.region.territory),
			int(snap.region.earned), RegionRules.resource_points(snap).size()])


func _prune_pending_builds(snap: Dictionary) -> void:
	if pending_builds.is_empty():
		return
	var kept: Array = []
	for point in pending_builds:
		var confirmed := false
		for tower in snap.get("towers", []):
			if int(tower.get("owner", -1)) != my_player:
				continue
			if (Vector2(float(tower.x), float(tower.y)) as Vector2).distance_to(point) < 60.0:
				confirmed = true
				break
		if not confirmed:
			kept.append(point)
	pending_builds = kept
	board.pending_tower_points = pending_builds


func _on_territory(payload: PackedByteArray) -> void:
	var b := _reader(payload)
	var length := b.get_u16()
	var mask := PackedByteArray()
	mask.resize(length)
	for i in length:
		mask[i] = b.get_u8()
	board.set_territory_mask(mask)
	board.queue_redraw()


func _on_play_ack(payload: PackedByteArray) -> void:
	var b := _reader(payload)
	var slot := b.get_u8()
	last_ack_result = b.get_u8()
	if last_ack_result == 0:
		audio.play("place")
		_show_toast("兵团已部署")
	else:
		_show_toast(_play_result_text(last_ack_result))
		selected_slot = -1
		board.set_placement(false, -1)
		_refresh_hand()
	if uitest_mode:
		print("[uitest] 出牌回执 slot=%d result=%d" % [slot, last_ack_result])


func _on_upgrade_ack(payload: PackedByteArray) -> void:
	var b := _reader(payload)
	var branch_id := b.get_u8()
	var taken := b.get_u8()
	last_upgrade_ack = b.get_u8()
	if last_upgrade_ack == 0:
		var branch := RegionRules.branch_by_id(branch_id)
		audio.play("upgrade")
		_show_toast("进化完成：%s（taken=%d）" % [str(branch.get("name", "分支")), taken])
	else:
		_show_toast("进化被拒绝：%s" % _play_result_text(last_upgrade_ack))
	if uitest_mode:
		print("[uitest] 进化回执 branch=%d taken=%d result=%d" % [
			branch_id, taken, last_upgrade_ack])


func _on_build_ack(payload: PackedByteArray) -> void:
	var result := _reader(payload).get_u8()
	if result == 0:
		audio.play("build_done")
		_show_toast("箭塔已开工 · 12 秒后完工")
		arrow_mode = false
		build_button.set_pressed_no_signal(false)
		board.set_placement(false, -1)
		hint_label.text = ""
	else:
		if not pending_builds.is_empty():
			pending_builds.pop_back()
			board.pending_tower_points = pending_builds
		_show_toast("建塔失败：%s" % _play_result_text(result))
	if uitest_mode:
		print("[uitest] 建塔回执 result=%d" % result)


func _on_squad_ack(payload: PackedByteArray) -> void:
	var result := _reader(payload).get_u8()
	if result != 0:
		_show_toast("兵团指令失败：%s" % _play_result_text(result))


# ---------------------------------------------------------------- 对局 HUD 刷新

func _refresh_hud(snap: Dictionary) -> void:
	var region := RegionRules.region_of(snap)
	var proto: Dictionary = snap.get("prototype", {})
	spectating = int(snap.get("bases", [0])[my_player]) <= 0
	ap_label.text = "行动点 %d / %d" % [int(proto.get("resource", 0)), int(proto.get("capacity", 0))]
	var owned_points: int = max(0, RegionRules.territory_count(snap, my_player) - 1)
	var contested := 0
	for node in RegionRules.resource_points(snap):
		if (int(node.get("flags", 0)) & 4) != 0:
			contested += 1
	territory_label.text = "领地 %d · 资源点 %d/9 · 箭塔 %d%s" % [
		int(region.get("territory", 0)), owned_points,
		RegionRules.arrow_tower_count(snap, my_player),
		(" · 争夺 %d" % contested) if contested > 0 else ""]
	evolution_label.text = "进化 %d / 累计 %d · 分支 %s" % [
		int(region.get("resource", 0)), int(region.get("earned", 0)),
		"可进化" if bool(region.get("evolution_unlocked", false)) else "未解锁"]
	var state_label: Label = evolution_label.get_meta("state_label", null)
	if state_label != null:
		var evo := RegionRules.evolution_state(snap)
		state_label.text = evo.reason if not bool(evo.unlocked) else "分支已开放：每个物种选一条"
		state_label.add_theme_color_override("font_color",
			Color("#ffc46b") if not bool(evo.unlocked) else Color("#8ce3c4"))
	base_label.text = "基地核心 %d / %d" % [
		int(snap.get("bases", [0])[my_player]),
		int(base_max_hp[my_player]) if my_player < base_max_hp.size() else 0]
	hand_info_label.text = "手牌 %d · 牌堆 %d · 固定牌组 6" % [
		snap.get("hand", []).size(), int(proto.get("deck_count", 0))]
	_refresh_factions(snap)
	_refresh_phase(snap)
	_refresh_species(snap)
	_refresh_hand()
	_refresh_squads(snap)
	_refresh_actions(snap)


func _refresh_factions(snap: Dictionary) -> void:
	var bases: Array = snap.get("bases", [])
	for i in 4:
		var row: Dictionary = faction_rows[i]
		var hp := int(bases[i]) if i < bases.size() else 0
		var maximum := int(base_max_hp[i]) if i < base_max_hp.size() else hp
		row.hp.text = "%d/%d" % [hp, maximum]
		var territory := RegionRules.territory_count(snap, i)
		var state := ""
		if i == my_player:
			state = "你"
		if hp <= 0:
			state = "已摧毁"
		else:
			state += (" · " if state != "" else "") + "领%d" % territory
		row.state.text = state
		row.name.text = _seat_name(i)
		row.name.add_theme_color_override("font_color", _seat_color(i).lightened(0.35))
		row.dot.color = _seat_color(i) if hp > 0 else Color("#55606c")
		row.hp.add_theme_color_override("font_color",
			Color(0.9, 0.94, 1.0) if hp > 0 else Color(0.5, 0.56, 0.64))


func _refresh_phase(snap: Dictionary) -> void:
	var proto: Dictionary = snap.get("prototype", {})
	var left := int(snap.get("remaining", 0))
	var overtime := region_normal_seconds > 0 and int(snap.get("tick", 0)) >= region_normal_seconds * 20
	if overtime and not region_overtime and match_active:
		_show_toast("进入加时 · 全体兵团攻城伤害 +50%")
	region_overtime = overtime
	var opening := int(proto.get("opening_left", 0))
	if opening > 0:
		phase_label.text = "备战 %d 秒 · 可部署与下令" % opening
		phase_label.add_theme_color_override("font_color", Color("#9fe7ff"))
	elif bool(snap.get("phase", 1) == 2):
		phase_label.text = "对局结束"
		phase_label.add_theme_color_override("font_color", Color("#ffb0a0"))
	elif overtime:
		phase_label.text = "加时 · 攻城 +50% · 多家存活则平局"
		phase_label.add_theme_color_override("font_color", Color("#ffc46b"))
	else:
		phase_label.text = "正常阶段 · 最后存活获胜"
		phase_label.add_theme_color_override("font_color", Color("#9fc6e8"))
	timer_label.text = "%d:%02d" % [left / 60, left % 60]
	timer_label.add_theme_color_override("font_color",
		Color("#ffb35c") if overtime else Color(0.96, 0.96, 1.0))
	status_label.text = "观战中 · 基地核心被摧毁，等待最后存活判定" if spectating \
		else "%s · 座位 %d · %s" % [_seat_name(my_player), my_player + 1,
			RegionRules.faction_cap(my_color)]


func _refresh_species(snap: Dictionary) -> void:
	var region := RegionRules.region_of(snap)
	var passive := RegionRules.passive_state(snap)
	passive_label.text = passive.label + ((" · " + passive.reason) if passive.reason != "" else "")
	passive_label.add_theme_color_override("font_color",
		Color("#8ce3c4") if bool(passive.unlocked) else Color(0.66, 0.74, 0.88))
	for species in ["spear", "archer"]:
		var form := RegionRules.species_form(region, species)
		var branch := RegionRules.form_branch(species, form)
		var header: Label = species_headers.get(species, null)
		if header != null:
			var basic := RegionRules.species_basic_name(RegionRules.species_id(species))
			header.text = "%s · %s%s" % [basic,
				"基础" if branch.is_empty() else str(branch.name),
				"" if branch.is_empty() else "（已进化）"]
			header.add_theme_color_override("font_color",
				Color("#dce9ff") if branch.is_empty() else Color(str(branch.tint)))
	for branch in RegionRules.BRANCHES:
		var id := int(branch.id)
		var state := RegionRules.branch_state(snap, id)
		var button: Button = branch_buttons[id]
		var selected := bool(state.selected)
		button.text = str(branch.name) + ("  ✓" if selected else "")
		button.disabled = selected or not bool(state.enabled)
		button.set_pressed_no_signal(selected)
		button.modulate = Color.WHITE if bool(state.enabled) or selected else Color(0.66, 0.7, 0.78)
		button.tooltip_text = str(branch.detail)
		var reason: Label = branch_reasons[id]
		reason.text = str(state.reason)
		reason.add_theme_color_override("font_color",
			Color("#ffd47a") if selected else (Color("#8ce3c4") if bool(state.enabled)
				else Color(0.58, 0.66, 0.8)))


func _refresh_hand() -> void:
	var hand: Array = snapshot.get("hand", [])
	var proto: Dictionary = snapshot.get("prototype", {})
	var ap := int(proto.get("resource", 0))
	for slot in hand_buttons.size():
		var view = hand_buttons[slot]
		var id := int(hand[slot]) if slot < hand.size() else -1
		if id < 0:
			view.visible = false
			continue
		view.visible = true
		var info := RegionRules.card_info(id, snapshot, cards.get(id, {}))
		view.set_card(info)
		view.set_selected(slot == selected_slot)
		var cost := RegionRules.card_ap_cost(id)
		view.modulate = Color.WHITE if ap >= cost and not spectating else Color(0.55, 0.58, 0.66)
		view.tooltip_text = "%s · %d AP · %s" % [str(info.name), cost,
			str(info.get("variant_desc", "基础形态"))]


func _refresh_squads(snap: Dictionary) -> void:
	var squads: Dictionary = snap.get("prototype", {}).get("squads", {})
	var handles := []
	for squad in squads.values():
		if int(squad.get("owner", -1)) == my_player:
			handles.append(int(squad.get("slot", -1)))
	handles.sort()
	if selected_squad >= 0 and not handles.has(selected_squad):
		selected_squad = -1
		board.selected_squad_slot = -1
	for i in squad_buttons.size():
		var button: Button = squad_buttons[i]
		button.visible = i < handles.size()
		if not button.visible:
			continue
		var handle := int(handles[i])
		button.set_meta("handle", handle)
		button.text = "兵团 %d%s" % [handle + 1, " ✓" if handle == selected_squad else ""]
		button.modulate = Color("#ffdc91") if handle == selected_squad else Color.WHITE
	for button in order_buttons:
		button.visible = selected_squad >= 0 and not spectating
	squad_info.text = "还没有在场兵团" if handles.is_empty() else (
		"选中兵团 %d · %s" % [selected_squad + 1,
			["进攻 / 改道", "驻守", "撤回基地"][clampi(squad_order, 0, 2)]] if selected_squad >= 0
		else "在场 %d 支 · 点兵团再点地图下令" % handles.size())


func _refresh_actions(snap: Dictionary) -> void:
	var proto: Dictionary = snap.get("prototype", {})
	build_button.disabled = spectating or int(proto.get("resource", 0)) < 2
	build_button.text = "建造箭塔 · 2 AP"
	cancel_button.disabled = selected_slot < 0 and selected_squad < 0 and not arrow_mode


# ---------------------------------------------------------------- 交互

func _on_hand_pressed(slot: int) -> void:
	if not match_active or spectating:
		return
	var hand: Array = snapshot.get("hand", [])
	if slot < 0 or slot >= hand.size() or int(hand[slot]) < 0:
		return
	var id := int(hand[slot])
	var proto: Dictionary = snapshot.get("prototype", {})
	var cost := RegionRules.card_ap_cost(id)
	var ap := int(proto.get("resource", 0))
	if ap < cost:
		_show_toast("行动点不足：%s 需要 %d，当前 %d" % [
			RegionRules.species_basic_name(id), cost, ap])
		return
	_cancel_selection()
	selected_slot = slot
	audio.play("click", -8.0)
	board.set_placement(true, 0)
	hint_label.text = "点击基地附近部署 %s · %d AP" % [
		RegionRules.species_basic_name(id), cost]
	_refresh_hand()


func _on_branch_pressed(branch_id: int) -> void:
	if not match_active or spectating:
		return
	var state := RegionRules.branch_state(snapshot, branch_id)
	if not bool(state.get("enabled", false)):
		_show_toast("不能进化：%s" % str(state.get("reason", "条件不足")))
		return
	var payload := PackedByteArray([branch_id])
	net.send(C2S_UPGRADE, payload)
	_show_toast("已请求进化：%s" % str(state.branch.name))


func _on_squad_button_pressed(button: Button) -> void:
	_on_squad_selected(int(button.get_meta("handle", -1)))


func _on_squad_selected(handle: int) -> void:
	if not match_active or spectating or handle < 0:
		return
	if selected_squad == handle:
		selected_squad = -1
		board.selected_squad_slot = -1
		hint_label.text = ""
		_refresh_squads(snapshot)
		return
	_cancel_selection()
	selected_squad = handle
	squad_order = 0
	board.selected_squad_slot = handle
	hint_label.text = "兵团 %d：点地图进攻/改道，或选驻守、撤回" % (handle + 1)
	_refresh_squads(snapshot)


func _on_order_pressed(order: int) -> void:
	if selected_squad < 0:
		return
	squad_order = order
	if order == 2:
		_send_squad_order(Vector2.ZERO)
		hint_label.text = "兵团正在撤回基地"
	else:
		hint_label.text = "点击地图选择%s点" % ("驻守" if order == 1 else "进攻/改道")
	_refresh_squads(snapshot)


func _send_squad_order(point: Vector2) -> void:
	if selected_squad < 0:
		return
	var payload := PackedByteArray([selected_squad & 0xFF, squad_order & 0xFF])
	payload.append_array(_point_payload(point))
	net.send(C2S_SQUAD_ORDER, payload)


func _on_build_arrow_pressed() -> void:
	if not match_active or spectating:
		build_button.set_pressed_no_signal(false)
		return
	if arrow_mode:
		_cancel_selection()
		return
	var ap := int(snapshot.get("prototype", {}).get("resource", 0))
	if ap < 2:
		_show_toast("行动点不足：箭塔需要 2，当前 %d" % ap)
		build_button.set_pressed_no_signal(false)
		return
	_cancel_selection()
	arrow_mode = true
	build_button.set_pressed_no_signal(true)
	board.set_placement(true, 2, 4)
	board.placement_tower_kind = 1
	hint_label.text = "点己方领地内空地：每块领地一座箭塔 · 2 AP · 12 秒建造"


func _cancel_selection() -> void:
	selected_slot = -1
	selected_squad = -1
	squad_order = 0
	arrow_mode = false
	if build_button != null:
		build_button.set_pressed_no_signal(false)
	if board != null:
		board.selected_squad_slot = -1
		board.set_placement(false, -1)
	if hint_label != null:
		hint_label.text = ""
	_refresh_hand()
	if not snapshot.is_empty():
		_refresh_squads(snapshot)


func _on_play_requested(point: Vector2) -> void:
	var world_pos := point.round()
	if not match_active or spectating or pause_panel.visible:
		return
	if selected_squad >= 0:
		_send_squad_order(world_pos)
		return
	if arrow_mode:
		var check := RegionRules.can_build_arrow(snapshot, my_player, world_pos, pending_builds)
		if not bool(check.get("ok", false)):
			_show_toast(str(check.get("reason", "不能建在这里")))
			return
		if not board.placement_ok_at(world_pos):
			_show_toast("这里放不下：需要己方领地内可建造空地，且不能压到已有建筑/基地")
			return
		var payload := PackedByteArray([2])  # PrototypeBuild::Arrow
		payload.append_array(_point_payload(world_pos))
		net.send(C2S_PROTOTYPE_BUILD, payload)
		pending_builds.append(world_pos)
		board.pending_tower_points = pending_builds
		arrow_mode = false
		build_button.set_pressed_no_signal(false)
		board.set_placement(false, -1)
		hint_label.text = "箭塔已发送，等待服务端确认"
		return
	if selected_slot < 0:
		# 点地图空白 = 打开当前资源点说明，给新玩家一个明确反馈。
		for node in RegionRules.resource_points(snapshot):
			if world_pos.distance_to(Vector2(node.x, node.y)) <= float(node.get("radius", 160)):
				_show_toast(RegionRules.node_state_text(node, my_player, board.alliances))
				return
		return
	var hand: Array = snapshot.get("hand", [])
	if selected_slot >= hand.size() or int(hand[selected_slot]) < 0:
		return
	if my_player < board.bases.size() and \
			world_pos.distance_to(board.bases[my_player]) > UNIT_PLACE_RADIUS:
		_show_toast("兵团只能部署在基地附近（640 范围内）")
		return
	_send_play(selected_slot, world_pos)


func _send_play(slot: int, point: Vector2) -> void:
	var payload := PackedByteArray([slot])
	payload.append_array(_point_payload(point))
	net.send(C2S_PLAY, payload)
	selected_slot = -1
	board.set_placement(false, -1)
	hint_label.text = "等待服务端确认部署…"


func _point_payload(point: Vector2) -> PackedByteArray:
	var x := roundi(point.x)
	var y := roundi(point.y)
	return PackedByteArray([(x >> 8) & 255, x & 255, (y >> 8) & 255, y & 255])


func _on_rematch() -> void:
	result_panel.visible = false
	_set_hud_visible(true)
	status_label.text = "再来一局…"
	net.send(C2S_REMATCH, PackedByteArray())


# ---------------------------------------------------------------- 结算

func _on_match_over(payload: PackedByteArray) -> void:
	var b := _reader(payload)
	var winner := b.get_u8()
	var reason := b.get_u8()
	var bases := []
	for i in 4:
		bases.append(b.get_u16())
	match_active = false
	pause_panel.visible = false
	pause_pending = false
	_set_hud_visible(false)
	selected_slot = -1
	selected_squad = -1
	result_panel.visible = true
	_set_hud_visible(false)
	# 结算页要显示四家状态，保持 HUD 隐藏但把结果写清楚。
	if winner == my_player:
		audio.play("victory")
	else:
		audio.play("defeat")
	var headline := "平局"
	if winner != 255:
		headline = "胜利" if winner == my_player else "失败 · %s 获胜" % _seat_name(winner)
	var detail := ""
	match reason:
		1:
			detail = "同一轮伤害同时摧毁全部基地核心 · 同时全灭平局" if winner == 255 \
				else "击破最后敌对基地核心 · 最后存活获胜"
		3:
			detail = "加时到点仍有多家存活 · 平局"
		2:
			detail = "加时到点 · 按基地核心剩余血量判定"
		_:
			detail = "地区战结束"
	var parts := []
	for p in 4:
		var hp := int(bases[p]) if p < bases.size() else 0
		var maximum := int(base_max_hp[p]) if p < base_max_hp.size() else hp
		parts.append("%s %s" % [_seat_name(p),
			"存活 %d/%d" % [hp, maximum] if hp > 0 else "已摧毁"])
	result_label.text = headline
	result_detail.text = detail
	result_bases.text = "    ".join(parts)


# ---------------------------------------------------------------- 暂停/输入

func _set_paused(paused: bool) -> void:
	if not match_active or pause_pending:
		return
	pause_pending = true
	net.send(C2S_SET_PAUSE, PackedByteArray([int(paused)]))
	await get_tree().create_timer(3.0).timeout
	if pause_pending:
		pause_pending = false
		_show_toast("服务端未确认暂停/继续，请检查服务端版本")


func _unhandled_key_input(event: InputEvent) -> void:
	var key := event as InputEventKey
	if key == null or not key.pressed or key.echo:
		return
	if key.keycode == KEY_M and audio != null:
		var on: bool = audio.toggle()
		_show_toast("音效：%s" % ("开" if on else "关"))
		get_viewport().set_input_as_handled()
		return
	if key.keycode == KEY_ESCAPE:
		if menu_panel.visible or mismatch_panel.visible:
			return
		if match_active:
			pause_panel.visible = not pause_panel.visible
			_set_paused(pause_panel.visible)
		else:
			_cancel_selection()
		get_viewport().set_input_as_handled()


func _input(event: InputEvent) -> void:
	if event is InputEventKey and event.pressed and not event.echo:
		if not match_active or pause_panel.visible or menu_panel.visible:
			return
		if event.keycode >= KEY_1 and event.keycode <= KEY_3:
			_on_hand_pressed(event.keycode - KEY_1)


# ---------------------------------------------------------------- 文案/杂项

func _play_result_text(result: int) -> String:
	match result:
		2: return "手牌槽位无效（可能已经补牌）"
		3: return "行动点不足"
		4: return "位置无效：兵团需在基地附近可通行地面，箭塔需己方领地内空地"
		5: return "兵团数量已满（等待某支兵团全灭）"
		6: return "建筑数量已满"
		7: return "未知卡牌"
		8: return "尚未解锁：检查领地与累计进化资源"
		9: return "建造冷却中"
		10: return "这张兵团卡已在场（全灭后回牌堆）"
		11: return "兵团已离场"
		12: return "目标区域没有视野"
		13: return "分支不可用"
		_: return "操作被服务端拒绝（code %d）" % result


func _show_toast(message: String) -> void:
	if toast_label == null:
		return
	toast_label.text = message
	toast_label.modulate = Color(1, 1, 1, 1)
	var tween := create_tween()
	tween.tween_interval(1.5)
	tween.tween_property(toast_label, "modulate", Color(1, 1, 1, 0), 0.7)


func _take_screenshot() -> void:
	await get_tree().create_timer(shot_delay).timeout
	await RenderingServer.frame_post_draw
	var image := get_viewport().get_texture().get_image()
	var err := image.save_png(shot_path)
	print("[client] 截图 %s (err=%d)" % [shot_path, err])
	get_tree().quit()


# ---------------------------------------------------------------- 真实服务端烟雾测试

func _wait_until(condition: Callable, timeout: float) -> bool:
	var elapsed := 0.0
	while elapsed < timeout:
		if condition.call():
			return true
		await get_tree().create_timer(0.1).timeout
		elapsed += 0.1
	return false


func _uitest_click_map(point: Vector2) -> void:
	var click := InputEventMouseButton.new()
	click.button_index = MOUSE_BUTTON_LEFT
	click.pressed = true
	click.position = board.world_to_screen(point)
	click.global_position = click.position
	get_viewport().push_input(click, true)
	click.pressed = false
	get_viewport().push_input(click, true)


func _run_region_uitest() -> void:
	if not await _wait_until(func() -> bool: return welcome_ok, 15.0):
		push_error("[uitest] 没收到新版 WELCOME")
		get_tree().quit(1)
		return
	if not await _wait_until(func() -> bool: return not cards.is_empty(), 10.0):
		push_error("[uitest] 没收到卡表")
		get_tree().quit(1)
		return
	_on_menu_color(2)
	_on_start_pressed()
	if not await _wait_until(func() -> bool: return match_active and snapshot.has("region"), 12.0):
		push_error("[uitest] 地区战未启动或快照没有 region 扩展")
		get_tree().quit(1)
		return
	if board.alliances.size() == 4 and int(board.alliances[my_player]) != 2:
		push_error("[uitest] 选择的颜色没有映射到座位：seat=%d alliances=%s" % [
			my_player, str(board.alliances)])
		get_tree().quit(1)
		return
	if _seat_name(my_player) != RegionRules.faction_name(2):
		push_error("[uitest] HUD 没有使用座位→颜色映射：%s" % _seat_name(my_player))
		get_tree().quit(1)
		return
	print("[uitest] 非零颜色选择映射：座位 %d → %s" % [my_player, _seat_name(my_player)])
	if deck_size != RegionRules.DECK_SIZE or hand_size != RegionRules.HAND_SIZE:
		push_error("[uitest] WELCOME 牌组/手牌尺寸不正确：%d/%d" % [deck_size, hand_size])
		get_tree().quit(1)
		return
	if not bool(snapshot.get("region_extension", false)):
		push_error("[uitest] 快照 region 扩展缺失")
		get_tree().quit(1)
		return
	if snapshot.get("hand", []).size() != 3:
		push_error("[uitest] 起手不是 3 张")
		get_tree().quit(1)
		return
	var points := RegionRules.resource_points(snapshot)
	var homes := RegionRules.home_markers(snapshot)
	if points.size() != 9 or homes.size() != 4:
		push_error("[uitest] 资源点/家园数量错误：资源 %d 家园 %d" % [points.size(), homes.size()])
		get_tree().quit(1)
		return
	var center := 0
	for node in points:
		if int(node.kind) == RegionRules.KIND_CENTER:
			center += 1
	if center != 1:
		push_error("[uitest] 中央资源点数量错误：%d" % center)
		get_tree().quit(1)
		return
	print("[uitest] WELCOME/手牌3/9资源点+4家园/快照扩展 v1 通过")

	# 部署一张可负担的兵团牌，确认 C2S_Play 回执与兵团句柄。
	var slot := -1
	for i in snapshot.get("hand", []).size():
		var id := int(snapshot.hand[i])
		if id < 0:
			continue
		var cost := RegionRules.card_ap_cost(id)
		if cost <= int(snapshot.prototype.resource):
			slot = i
			break
	if slot < 0:
		push_error("[uitest] 开局没有可负担的兵团牌")
		get_tree().quit(1)
		return
	_on_hand_pressed(slot)
	var base: Vector2 = board.bases[my_player]
	_uitest_click_map(base + Vector2(120, 80))
	if not await _wait_until(func() -> bool: return last_ack_result == 0 and \
			not snapshot.get("prototype", {}).get("squads", {}).is_empty(), 5.0):
		push_error("[uitest] 兵团部署失败 result=%d" % last_ack_result)
		get_tree().quit(1)
		return
	print("[uitest] 兵团部署与补牌回执通过")

	# 选中兵团并下达进攻命令，确认独立句柄的命令仍走 C2S_SquadOrder。
	var handle := -1
	for squad in snapshot.prototype.squads.values():
		if int(squad.owner) == my_player:
			handle = int(squad.slot)
			break
	if handle < 0:
		push_error("[uitest] 快照里没有我方兵团句柄")
		get_tree().quit(1)
		return
	_on_squad_selected(handle)
	_on_order_pressed(0)
	var target := Vector2(points[0].x, points[0].y)
	_uitest_click_map(target)
	if not await _wait_until(func() -> bool:
		for squad in snapshot.prototype.squads.values():
			if int(squad.owner) == my_player and int(squad.slot) == handle:
				return (squad.target as Vector2).distance_to(target) < 8.0
		return false, 5.0):
		push_error("[uitest] 兵团命令没有同步到快照目标")
		get_tree().quit(1)
		return
	print("[uitest] 兵团独立句柄进攻命令通过")

	# 建塔：等行动点回到 2 再开工；12 秒是单塔施工时间，不是全局冷却。
	if not await _wait_until(func() -> bool: return int(snapshot.prototype.resource) >= 2, 20.0):
		push_error("[uitest] 行动点没有回到 2，无法验证箭塔")
		get_tree().quit(1)
		return
	build_button.pressed.emit()
	await get_tree().process_frame
	var site := base + Vector2(200, 0)
	_uitest_click_map(site)
	if not await _wait_until(func() -> bool:
		for tower in snapshot.get("towers", []):
			if int(tower.owner) == my_player and int(tower.kind) == 1:
				return true
		return false, 6.0):
		push_error("[uitest] 箭塔建造未同步（site=%s）" % str(site))
		get_tree().quit(1)
		return
	print("[uitest] 领地箭塔建造通过（施工进度由快照 tower.progress 驱动）")

	# 进化按钮：短局通常尚未解锁；必须给出可读的锁定原因（不能用空白）。
	var locked_text := ""
	for id in branch_reasons:
		var label: Label = branch_reasons[id]
		if label.text != "":
			locked_text = label.text
			break
	if locked_text == "":
		push_error("[uitest] 进化分支没有锁定原因")
		get_tree().quit(1)
		return
	print("[uitest] 进化锁定提示：%s" % locked_text)
	print("[uitest] 新版地区战 UI 烟雾测试通过")
	get_tree().quit(0)
