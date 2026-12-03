# odd-r（尖顶六边形、奇数行右移半格）↔ axial ↔ 世界坐标的脱网测试。
extends SceneTree

const HexRules = preload("res://scripts/hex_rules.gd")
const Fixture = preload("res://tests/hex_fixture.gd")

const SIZE := 96.0
var _passed := 0
var _failed := 0


func _initialize() -> void:
	print("运行 hex 坐标/odd-r 测试")
	_run()
	print("\n%d 通过 / %d 失败" % [_passed, _failed])
	quit(1 if _failed > 0 else 0)


func _run() -> void:
	_check_axial_conversion()
	_check_all_centers_round_trip()
	_check_odd_rows_shift_right()
	_check_edges_and_neighbors()
	_check_pointy_top_corners()
	_check_contract_cells()
	_check_distance_radius()


func _check_axial_conversion() -> void:
	_eq(HexRules.axial_of(3, 3), Vector2i(2, 3), "odd-r (3,3) → axial (2,3)")
	_eq(HexRules.axial_of(3, 4), Vector2i(1, 4), "odd-r (3,4) → axial (1,4)")
	_eq(HexRules.axial_of(7, 0), Vector2i(7, 0), "偶数行不偏移")
	for r in range(-3, 12):
		for q in range(-3, 12):
			var axial := HexRules.axial_of(q, r)
			_eq(HexRules.odd_r_of(axial.x, axial.y), Vector2i(q, r),
				"odd-r ↔ axial 往返 (%d,%d)" % [q, r])


func _check_all_centers_round_trip() -> void:
	var failures := 0
	for r in Fixture.ROWS:
		for q in Fixture.COLS:
			var world := HexRules.hex_to_world(q, r, SIZE)
			var back := HexRules.world_to_hex(world, SIZE)
			if back != Vector2i(q, r):
				failures += 1
				if failures <= 5:
					printerr("  [FAIL] 中心往返 (%d,%d) → %s" % [q, r, str(back)])
	_eq(failures, 0, "全部 %d 个六边形中心都能点回权威 odd-r 坐标" % (
		Fixture.COLS * Fixture.ROWS))


func _check_odd_rows_shift_right() -> void:
	var even_x := HexRules.hex_to_world(5, 2, SIZE).x
	var odd_x := HexRules.hex_to_world(5, 3, SIZE).x
	_ok(is_equal_approx(odd_x - even_x, SIZE * sqrt(3.0) * 0.5),
		"奇数行向右移半格（尖顶 odd-r）")
	_ok(HexRules.hex_to_world(5, 3, SIZE).y - HexRules.hex_to_world(5, 2, SIZE).y
		== SIZE * 1.5, "行距 1.5*size")
	_ok(is_equal_approx(HexRules.hex_to_world(6, 2, SIZE).x
		- HexRules.hex_to_world(5, 2, SIZE).x, SIZE * sqrt(3.0)),
		"列距 sqrt(3)*size")


func _check_edges_and_neighbors() -> void:
	var origin := Vector2i(8, 7)
	var neighbor := Vector2i(9, 7)
	_eq(HexRules.hex_distance(origin, neighbor), 1, "相邻格距离 1")
	var from := HexRules.hex_to_world(origin.x, origin.y, SIZE)
	var to := HexRules.hex_to_world(neighbor.x, neighbor.y, SIZE)
	_eq(HexRules.world_to_hex(from.lerp(to, 0.2), SIZE), origin,
		"靠近本格一侧的点击归本格")
	_eq(HexRules.world_to_hex(from.lerp(to, 0.8), SIZE), neighbor,
		"靠近邻格一侧的点击归邻格")
	var neighbors := HexRules.neighbors(origin.x, origin.y)
	_eq(neighbors.size(), 6, "六个方向邻居")
	var unique := {}
	for cell in neighbors:
		unique[cell] = true
		_eq(HexRules.hex_distance(origin, cell), 1, "邻居距离必须为 1")
	_eq(unique.size(), 6, "六个邻居互不重复")


func _check_pointy_top_corners() -> void:
	var corners := HexRules.hex_corners(6, 4, SIZE)
	var center := HexRules.hex_to_world(6, 4, SIZE)
	var has_top := false
	var has_bottom := false
	for corner in corners:
		if absf(corner.x - center.x) < 0.001 and absf(corner.y - (center.y + SIZE)) < 0.001:
			has_bottom = true
		if absf(corner.x - center.x) < 0.001 and absf(corner.y - (center.y - SIZE)) < 0.001:
			has_top = true
	_ok(has_top and has_bottom, "尖顶六边形在正上/正下有顶点（flat 边在左右）")


func _check_contract_cells() -> void:
	for base in Fixture.BASES:
		var cell := Vector2i(int(base.q), int(base.r))
		_eq(HexRules.world_to_hex(HexRules.hex_to_world(cell.x, cell.y, SIZE), SIZE),
			cell, "契约基地坐标可点选：%s" % str(cell))
	for site in Fixture.SITES:
		var cell := Vector2i(int(site.q), int(site.r))
		_eq(HexRules.world_to_hex(HexRules.hex_to_world(cell.x, cell.y, SIZE), SIZE),
			cell, "契约资源点坐标可点选：%s" % str(cell))


func _check_distance_radius() -> void:
	var cells := HexRules.cells_within(12, 9, 2)
	_eq(cells.size(), 19, "半径 2 共 19 格")
	for cell in cells:
		_ok(HexRules.hex_distance(Vector2i(12, 9), cell) <= 2, "cells_within 距离约束")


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
