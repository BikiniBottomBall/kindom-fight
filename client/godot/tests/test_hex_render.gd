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
	print("\n%d 通过 / %d 失败" % [_passed, _failed])
	main.free()
	quit(1 if _failed > 0 else 0)


func _ok(condition: bool, what: String) -> void:
	if condition:
		_passed += 1
	else:
		_failed += 1
		printerr("  [FAIL] ", what)
