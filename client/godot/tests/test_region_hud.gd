# 脱网 HUD 冒烟：用固定字节喂 main.gd，走完开始页 → 对局 HUD → 快照刷新，
# 抓的是运行期错误（节点路径/类型/文案），不依赖 C++ 服务端。
#
#   godot --headless --path client/godot --script res://tests/test_region_hud.gd
extends SceneTree

const Main = preload("res://scripts/main.gd")
const Fixture = preload("res://tests/region_fixture.gd")
const Rules = preload("res://scripts/region_rules.gd")

var _passed := 0
var _failed := 0


func _initialize() -> void:
	print("运行地区战 HUD 夹具测试")
	_run.call_deferred()


func _run() -> void:
	var main = Main.new()
	main.server_port = 59999
	root.add_child(main)
	main.audio.enabled = false  # 无头测试不启动音频播放，避免退出时 AudioStreamPlayback 泄漏
	await process_frame
	# 夹具不碰 socket：拿掉 Net，避免重连定时器在断言中途改 UI。
	if main.net != null:
		main.net.queue_free()
		main.net = null

	main._on_message(101, Fixture.welcome())
	main._on_message(102, Fixture.card_pool())
	main._on_message(111, Fixture.map())
	main._on_message(104, Fixture.match_start())
	main._on_message(106, Fixture.snapshot())
	await process_frame

	_ok(main.match_active, "夹具快照后应进入对局")
	_ok(bool(main.snapshot.get("region_extension", false)), "夹具扩展 v1 应被接受")
	_eq(int(main.snapshot.region.territory), 2, "HUD region territory")
	_ok(str(main.ap_label.text).contains("3 / 4"), "行动点显示余额/上限")
	_ok(str(main.territory_label.text).contains("资源点 2/9"), "HUD 显示己方资源点 2/9")
	_ok(str(main.evolution_label.text).contains("进化 7 / 累计 8"), "HUD 显示余额与累计")
	_ok(str(main.hand_info_label.text).contains("手牌 3"), "HUD 显示手牌 3")
	var fit_found := false
	for child in main.hud_root.get_children():
		if child is Button and str(child.text) == "全图":
			fit_found = true
	_ok(fit_found, "HUD 提供全图控件，便于发现 9 个资源点")
	_ok(str(main.status_label.text).contains(Rules.faction_name(2)), "座位 0 的颜色来自 Map 映射")
	_ok(main.faction_rows[0].name.text == Rules.faction_name(2), "四家状态第一行用座位映射颜色")
	_ok(main.faction_rows[1].name.text == Rules.faction_name(0), "四家状态其他座位颜色也正确")

	_eq(main.hand_buttons.size(), 3, "HUD 只有 3 个手牌槽")
	_ok(main.hand_buttons[0].visible, "第一槽可见")
	_ok(str(main.hand_buttons[0].card.name) == "守卫枪阵", "长矛卡显示进化形态")
	_ok(int(main.hand_buttons[0].card.ap) == 1, "进化后长矛费用仍 1 AP")
	_ok(str(main.hand_buttons[1].card.name) == "速射弓队", "弓手卡显示第二分支")
	_ok(int(main.hand_buttons[1].card.ap) == 2, "进化后弓手费用仍 2 AP")

	var guard: Button = main.branch_buttons[0]
	var assault: Button = main.branch_buttons[1]
	_ok(guard.disabled and assault.disabled, "长矛已选守卫时两个分支都不可再点")
	_ok(str(main.branch_reasons[0].text).contains("已选择"), "已选分支原因")
	_ok(str(main.branch_reasons[1].text).contains("已选"), "另一分支给出已选原因")
	_ok(str(main.passive_label.text).contains("+10%"), "部署被动文案")
	# 未选物种且资源足够：按钮可用且明确写出 7 资源花费。
	var free_snap: Dictionary = main.snapshot.duplicate(true)
	free_snap.region.archer_form = 0
	main._refresh_species(free_snap)
	var long_range: Button = main.branch_buttons[2]
	_ok(not long_range.disabled, "未选弓手分支且资源足够时应可点")
	_ok(str(main.branch_reasons[2].text).contains("花费 7 进化资源"), "可点分支显示花费")
	main._refresh_species(main.snapshot)

	# 选择/取消手牌不移动卡槽（槽位绑定），费用/身份不变。
	var before: Vector2 = main.hand_buttons[1].position
	main._on_hand_pressed(1)
	_ok(main.selected_slot == 1, "点手牌进入选择")
	_ok(main.hand_buttons[1].position != before, "选中只做视觉抬起，卡槽不换位")
	main._cancel_selection()
	_ok(main.selected_slot == -1, "取消选择清空")

	# 加时/观战/结算不依赖 C++ 也能检查 HUD 状态机。
	var overtime_snap: Dictionary = main.snapshot.duplicate(true)
	overtime_snap.tick = 360 * 20 + 40
	overtime_snap.remaining = 61
	main._refresh_hud(overtime_snap)
	_ok(main.region_overtime, "正常阶段结束后进入加时状态")
	_ok(str(main.phase_label.text).contains("加时"), "阶段文案显示加时")
	_ok(str(main.phase_label.text).contains("+50%"), "加时文案显示攻城 +50%")
	_ok(str(main.timer_label.text) == "1:01", "加时倒计时用当前阶段剩余秒数")

	var spectate_snap: Dictionary = main.snapshot.duplicate(true)
	spectate_snap.bases[0] = 0
	main._refresh_hud(spectate_snap)
	_ok(main.spectating, "自家基地核心摧毁后进入观战")
	_ok(str(main.status_label.text).contains("观战"), "观战状态有明确文案")
	_ok(main.build_button.disabled, "观战时禁用建塔")

	main._on_match_over(Fixture.match_over())
	_ok(main.result_panel.visible, "MatchOver 打开结算页")
	_ok(str(main.result_label.text) == "平局", "加时多家存活判平局")
	_ok(str(main.result_detail.text).contains("加时"), "结算说明加时平局")
	_ok(str(main.result_bases.text).contains("已摧毁"), "结算列出已摧毁基地")

	# 旧服务端 12/5 必须在 WELCOME 就被拒绝，不能先发 Start 再退回旧玩法。
	var old_welcome: PackedByteArray = Fixture.welcome()
	old_welcome[4] = 12
	old_welcome[5] = 5
	main._on_welcome(old_welcome)
	_ok(main.server_mismatch, "WELCOME 12/5 立即判版本不匹配")
	_ok(not main.match_active, "版本不匹配时不得进入对局")
	_ok(main.mismatch_panel.visible, "版本不匹配页可见")
	_ok(str(main.mismatch_detail.text).contains("牌组 12 / 手牌 5"), "提示旧牌组/手牌尺寸")
	_ok(str(main.mismatch_detail.text).contains("build.ps1"), "提示重新构建服务端")

	main.free()
	await process_frame
	print("\n%d 通过 / %d 失败" % [_passed, _failed])
	quit(1 if _failed > 0 else 0)


func _ok(condition: bool, what: String) -> void:
	if condition:
		_passed += 1
	else:
		_failed += 1
		printerr("  [FAIL] ", what)


func _eq(actual: int, expected: int, what: String) -> void:
	_ok(actual == expected, "%s：实际 %d，期望 %d" % [what, actual, expected])
