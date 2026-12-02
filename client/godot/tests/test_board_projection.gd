extends SceneTree

const Board = preload("res://scripts/board.gd")

var _failures := 0


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	var board := Board.new()
	root.add_child(board)
	var points := [Vector2(0, 0), Vector2(2390, 1610), Vector2(4799, 3199)]
	board.reset_zoom()
	for point: Vector2 in points:
		_expect(Board.VIEW_RECT.has_point(board.world_to_screen(point)), "Full map fits the battlefield viewport")
	_check_projection(board, points)
	board.zoom_by(2.6)
	board.focus_on(Vector2(1450, 1280))
	_check_projection(board, points)

	var cursor := Board.VIEW_RECT.get_center() + Vector2(80, -72)
	var anchor := board.screen_to_world(cursor)
	board._zoom_at(1.15, cursor)
	_expect(anchor.distance_to(board.screen_to_world(cursor)) < 0.01, "Zoom stays anchored to the cursor")
	_check_projection(board, points)

	var tower := Vector2(1450, 1280)
	board.set_snapshot({"towers": [
		{"id": 23, "x": tower.x, "y": tower.y, "owner": 0, "hp": 200},
		{"id": 24, "x": tower.x + 80, "y": tower.y, "owner": 1, "hp": 200},
	]})
	await physics_frame
	await physics_frame
	var roof := board._battle.project(tower, 55.0) + Board.VIEW_RECT.position
	var picked := board.pick_structure(board.screen_to_world(roof))
	_expect(picked == {"kind": 1, "index": 23}, "Clicking a roof selects the model above the ground target")
	var enemy_roof := board._battle.project(tower + Vector2(80, 0), 55.0) + Board.VIEW_RECT.position
	_expect(board.pick_structure(board.screen_to_world(enemy_roof)).is_empty(), "Enemy models are not selected as friendly structures")

	if _failures == 0:
		print("[board projection] Camera projection, fit, zoom anchor and structure picking passed")
	quit(1 if _failures else 0)


func _check_projection(board: Node2D, points: Array) -> void:
	for point: Vector2 in points:
		var pixel: Vector2 = board.world_to_screen(point)
		var actual: Vector2 = board._battle.project(point) + Board.VIEW_RECT.position
		_expect(pixel.distance_to(actual) < 0.1, "Input projection agrees with Camera3D")
		_expect(board.screen_to_world(pixel).distance_to(point) < 0.01, "A screen click maps back to its ground point")


func _expect(condition: bool, message: String) -> void:
	if not condition:
		_failures += 1
		push_error(message)
