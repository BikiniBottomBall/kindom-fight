# 真实 OpenGL 渲染证据：注入 mode-3 夹具，抓 1600×900 画面并检查
# 六边形地块、绿色移动/部署覆盖和红色攻击目标确实画出来。
#
# 必须用带窗口的 Godot 跑（不要 --headless）：
#   godot --path client/godot --script res://tests/test_hex_render.gd
extends SceneTree

const Main = preload("res://scripts/hex_main.gd")
const Fixture = preload("res://tests/hex_fixture.gd")

var _passed := 0
var _failed := 0


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	if DisplayServer.get_name() == "headless":
		print("[skip] 无头模式没有 OpenGL；渲染测试需要带窗口的 Godot")
		quit(0)
		return
	var main = Main.new()
	main.auto_start = true
	main.server_port = 59999
	root.add_child(main)
	await process_frame
	main.audio.enabled = false
	main.reconnect_token += 1
	if main.net != null:
		main.net.queue_free()
		main.net = null
	main._on_welcome(Fixture.welcome_bytes())
	main._on_map(Fixture.map_bytes())
	main._on_snapshot(Fixture.snapshot_bytes())
	await process_frame
	main._select_unit(1)
	for i in 8:
		await process_frame
	await RenderingServer.frame_post_draw

	var image: Image = root.get_texture().get_image()
	_ok(image.get_width() == 1600 and image.get_height() == 900,
		"渲染目标为 1600×900，实际 %dx%d" % [image.get_width(), image.get_height()])
	_ok(DisplayServer.get_name() != "headless", "使用真实显示后端：%s" % DisplayServer.get_name())
	var adapter := RenderingServer.get_video_adapter_name()
	_ok(adapter != "", "有 GPU 适配器：%s" % adapter)
	var method := str(ProjectSettings.get_setting("rendering/renderer/rendering_method", ""))
	_ok(method == "gl_compatibility", "项目使用 gl_compatibility，实际 %s" % method)

	var distinct := {}
	var green := 0
	var red := 0
	var lit := 0
	for y in range(0, image.get_height(), 2):
		for x in range(0, image.get_width(), 2):
			var color := image.get_pixel(x, y)
			var key := ((color.r8 >> 3) << 10) | ((color.g8 >> 3) << 5) | (color.b8 >> 3)
			distinct[key] = true
			if color.r8 > 18 or color.g8 > 18 or color.b8 > 18:
				lit += 1
			if color.g8 > color.r8 + 24 and color.g8 > color.b8 + 16 and color.g8 > 70:
				green += 1
			if color.r8 > color.g8 + 32 and color.r8 > color.b8 + 16 and color.r8 > 90:
				red += 1
	_ok(distinct.size() > 80, "画面有足够多的色块（3D 地形/建筑），实际 %d" % distinct.size())
	_ok(lit > 5000, "画面不是黑屏，非背景采样 %d" % lit)
	_ok(green > 40, "绿色合法移动/部署覆盖可见，采样 %d" % green)
	_ok(red > 20, "红色攻击目标预览可见，采样 %d" % red)
	# 直接采样已知合法移动格/攻击目标格，证明覆盖不是地形颜色。
	var move_screen: Vector2 = main.board.world_to_screen(
		main.board.hex_center(Vector2i(4, 4)))
	var target_screen: Vector2 = main.board.world_to_screen(
		main.board.hex_center(Vector2i(6, 3)))
	if main.board.VIEW_RECT.has_point(move_screen) \
			and main.board.VIEW_RECT.has_point(target_screen):
		var move_color := image.get_pixel(int(move_screen.x), int(move_screen.y))
		var target_color := image.get_pixel(int(target_screen.x), int(target_screen.y))
		_ok(move_color.g8 > move_color.r8 + 12 and move_color.g8 > move_color.b8 + 6,
			"合法移动格实际像素偏绿：%s" % str(move_color))
		_ok(target_color.r8 > target_color.g8 + 12 and target_color.r8 > target_color.b8 + 6,
			"攻击目标格实际像素偏红：%s" % str(target_color))
	else:
		_ok(false, "移动/目标格在棋盘视口内")

	var root_dir := ProjectSettings.globalize_path("res://")
	var out_dir := root_dir.path_join("../..").simplify_path().path_join("out")
	var shot := out_dir.path_join("hex-render-evidence.png")
	var error := image.save_png(shot)
	print("[render] 证据截图 %s (err=%d) colors=%d green=%d red=%d adapter=%s" % [
		shot, error, distinct.size(), green, red, adapter])
	_ok(error == OK, "证据截图写入成功")

	# 同一格的大资源点 + 中立守军：血条可见、守军不被据点高塔遮住。
	var guard_cell := Vector2i(12, 9)
	var guard_center: Vector2 = main.board.hex_center(guard_cell)
	var guard_bar: Vector2 = main.board.world_to_screen(guard_center, 72.0)
	if main.board.VIEW_RECT.has_point(guard_bar):
		var bar_color := image.get_pixel(int(guard_bar.x - 20), int(guard_bar.y + 1))
		_ok(bar_color.r8 > 180 and bar_color.g8 > 170 and bar_color.b8 > 150
			and bar_color.r8 >= bar_color.b8,
			"中立守军血条为骨色中性色：%s" % str(bar_color))
	else:
		_ok(false, "中立守军血条在棋盘视口内")
	var neutral_body := 0
	for dy in range(-14, 15, 2):
		for dx in range(-14, 15, 2):
			var point: Vector2 = main.board.world_to_screen(guard_center, 30.0) + Vector2(dx, dy)
			if not main.board.VIEW_RECT.has_point(point):
				continue
			var body := image.get_pixel(int(point.x), int(point.y))
			if body.r8 > 165 and body.g8 > 155 and body.b8 > 135:
				neutral_body += 1
	_ok(neutral_body > 5, "同格守军在中性色模型上可见，采样 %d" % neutral_body)

	main.board.focus_cell(guard_cell.x, guard_cell.y)
	for i in 6:
		await process_frame
	await RenderingServer.frame_post_draw
	var zoom_image: Image = root.get_texture().get_image()
	var zoom_shot := out_dir.path_join("hex-site-guard-evidence.png")
	var zoom_error := zoom_image.save_png(zoom_shot)
	print("[render] 大点+守军特写 %s (err=%d)" % [zoom_shot, zoom_error])
	_ok(zoom_error == OK, "大点+守军特写写入成功")
	var zoom_bar: Vector2 = main.board.world_to_screen(guard_center, 72.0)
	if main.board.VIEW_RECT.has_point(zoom_bar):
		var zoom_color := zoom_image.get_pixel(int(zoom_bar.x - 20), int(zoom_bar.y + 1))
		_ok(zoom_color.r8 > 180 and zoom_color.g8 > 170 and zoom_color.b8 > 150
			and zoom_color.r8 >= zoom_color.b8,
			"特写下守军血条仍可见：%s" % str(zoom_color))
	# 八地形展示带：4×2 的 0..7 地形全部在同一画面里，放大后抓第二张证据。
	main.board.hover_hex = Vector2i(-1, -1)
	main.board.focus_cell(9, 18)
	for i in 8:
		await process_frame
	await RenderingServer.frame_post_draw
	var terrain_image: Image = root.get_texture().get_image()
	var terrain_shot := out_dir.path_join("hex-terrain-eight-evidence.png")
	var terrain_error := terrain_image.save_png(terrain_shot)
	print("[render] 八地形证据截图 %s (err=%d)" % [terrain_shot, terrain_error])
	_ok(terrain_error == OK, "八地形证据截图写入成功")
	var showcase := [Vector2i(6, 18), Vector2i(7, 18), Vector2i(8, 18),
		Vector2i(9, 18), Vector2i(10, 18), Vector2i(11, 18),
		Vector2i(12, 18), Vector2i(13, 18)]
	var averages := []
	var pixel_stats := []
	for kind in showcase.size():
		var cell: Vector2i = showcase[kind]
		var surface: float = main.board.cell_surface(cell)
		var center: Vector2 = main.board.world_to_screen(
			main.board.hex_center(cell), surface)
		_ok(main.board.VIEW_RECT.has_point(center), "展示带地形 %d 在视口内" % kind)
		var total := Color(0, 0, 0, 0)
		var samples := 0
		var non_background := 0
		var blue_px := 0
		var green_px := 0
		var warm_px := 0
		for dy in range(-16, 17, 4):
			for dx in range(-16, 17, 4):
				var point := center + Vector2(dx, dy)
				if not main.board.VIEW_RECT.has_point(point):
					continue
				var color := terrain_image.get_pixel(int(point.x), int(point.y))
				total += color
				samples += 1
				if color.r8 > 24 or color.g8 > 24 or color.b8 > 24:
					non_background += 1
				if color.b8 > color.r8 + 12 and color.b8 > color.g8 + 4:
					blue_px += 1
				if color.g8 > color.r8 + 10 and color.g8 > color.b8 + 4:
					green_px += 1
				if color.r8 > color.b8 + 12 and color.r8 > 70:
					warm_px += 1
		_ok(samples > 20 and non_background > 20,
			"地形 %d 在画面中有实体像素" % kind)
		averages.append(total / float(maxi(1, samples)))
		pixel_stats.append({"blue": blue_px, "green": green_px, "warm": warm_px})
	_ok((pixel_stats[4] as Dictionary).blue > 4, "河流可见水色像素")
	_ok((pixel_stats[5] as Dictionary).blue > 4, "湖泊可见水色像素")
	_ok((pixel_stats[6] as Dictionary).warm > 4, "桥可见木色像素")
	_ok((pixel_stats[0] as Dictionary).green > 8, "平地呈陆地绿")
	_ok((pixel_stats[2] as Dictionary).green > 8, "林地呈陆地绿")
	var bridge_avg: Color = averages[6]
	var ford_avg: Color = averages[7]
	var color_delta := absf(bridge_avg.r - ford_avg.r) + absf(bridge_avg.g - ford_avg.g) \
		+ absf(bridge_avg.b - ford_avg.b)
	_ok(color_delta > 0.04,
		"桥与浅滩平均色可区分：%s vs %s (delta=%.3f)" % [
			str(bridge_avg), str(ford_avg), color_delta])

	# 构筑 HUD：hand_details/事件格/封印/己方陷阱/塔面板/生产与进化按钮。
	main._on_snapshot(Fixture.expanded_snapshot_bytes())
	await process_frame
	main._select_building(13)
	for i in 4:
		await process_frame
	await RenderingServer.frame_post_draw
	var hud_image: Image = root.get_texture().get_image()
	var hud_shot := out_dir.path_join("hex-deckbuilding-evidence.png")
	var hud_error := hud_image.save_png(hud_shot)
	print("[render] 构筑 HUD 证据截图 %s (err=%d)" % [hud_shot, hud_error])
	_ok(hud_error == OK, "构筑 HUD 证据截图写入成功")
	_ok(main.building_panel.visible, "建筑面板可见")
	_ok(main.evolution_buttons.size() == 2, "进化塔显示两个分支按钮")
	_ok(str(main.hand_buttons[2].card.kind) == "event", "手牌显示事件卡")
	_ok(str(main.alliance_label.text).contains("阵营被动"), "HUD 显示阵营被动")
	var hud_lit := 0
	for y in range(180, 560, 4):
		for x in range(1220, 1588, 4):
			var color := hud_image.get_pixel(x, y)
			if color.r8 > 40 or color.g8 > 40 or color.b8 > 40:
				hud_lit += 1
	_ok(hud_lit > 100, "右侧建筑面板有实际绘制像素：%d" % hud_lit)

	# 事件格 / 封印 / 己方陷阱：关闭面板并对准事件带抓第二张证据。
	main._cancel_selection()
	main.board.reset_view()
	main.board.focus_cell(5, 4)
	for i in 8:
		await process_frame
	await RenderingServer.frame_post_draw
	var event_image: Image = root.get_texture().get_image()
	var event_shot := out_dir.path_join("hex-event-markers-evidence.png")
	var event_error := event_image.save_png(event_shot)
	print("[render] 事件标记证据截图 %s (err=%d)" % [event_shot, event_error])
	_ok(event_error == OK, "事件标记证据截图写入成功")
	var event_screen: Vector2 = main.board.world_to_screen(
		main.board.hex_center(Vector2i(6, 4)))
	var blocked_screen: Vector2 = main.board.world_to_screen(
		main.board.hex_center(Vector2i(4, 5)))
	_ok(main.board.VIEW_RECT.has_point(event_screen)
		and main.board.VIEW_RECT.has_point(blocked_screen),
		"事件/封印格在取景内")
	_ok(str(main.snapshot.effects.event_cells[0].used) == "false",
		"事件格未触发状态来自快照")
	_ok((main.snapshot.effects.traps as Array).size() == 1,
		"只绘制 viewer 己方陷阱")

	print("\n%d 通过 / %d 失败" % [_passed, _failed])
	main.free()
	quit(1 if _failed > 0 else 0)


func _ok(condition: bool, what: String) -> void:
	if condition:
		_passed += 1
	else:
		_failed += 1
		printerr("  [FAIL] ", what)
