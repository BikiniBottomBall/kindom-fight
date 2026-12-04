# 六边形棋盘：SubViewport 里的 45° 3D 战场 + 2D 标签，输入一律走 3D 射线。
#
# 关键不变量：点击 → Camera3D 射线 ∩ y=0 → world_to_hex(odd-r)，
# 画格子也用同一个 hex_to_world。因此点击返回的 (q,r) 就是服务端 Map/Snapshot 的坐标。
extends Node2D

const Battlefield = preload("res://scripts/hex_battlefield.gd")
const HexRules = preload("res://scripts/hex_rules.gd")

signal hex_clicked(q: int, r: int)

# 面板之外的中空区域：默认全图必须露出四角核心与家园部署格。
const VIEW_RECT := Rect2(12, 176, 1576, 522)
const MIN_ZOOM := 0.72
const MAX_ZOOM := 5.0
const HEX_SIZE := 96.0

var map_data: Dictionary = {}
var snapshot: Dictionary = {}
var my_player := 0
var selected_unit_id := -1
var selected_building_id := -1
var hover_hex := Vector2i(-1, -1)
var font: Font

var _battle := Battlefield.new()
var _view := SubViewport.new()
var _fit_size := 900.0
var _zoom := 1.0
var _focus := Vector2.ZERO
var _dragging := false
var _overlays: Dictionary = {}


func _ready() -> void:
	_view.size = Vector2i(VIEW_RECT.size)
	_view.own_world_3d = true
	_view.msaa_3d = Viewport.MSAA_2X
	_view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	add_child(_view)
	_view.add_child(_battle)
	_battle.set_camera(_focus, _fit_size)


func set_map(value: Dictionary) -> void:
	map_data = value
	_battle.set_map(value)
	_fit_size = _battle.fit_size(VIEW_RECT.size)
	_zoom = 1.0
	_focus = _battle.map_center()
	_update_camera()
	queue_redraw()


func set_snapshot(value: Dictionary) -> void:
	snapshot = value
	_battle.set_snapshot(value)
	queue_redraw()


func set_overlays(value: Dictionary) -> void:
	_overlays = value
	_battle.set_overlays(value)
	queue_redraw()


# ---------------------------------------------------------------- 相机

func reset_view() -> void:
	_zoom = 1.0
	_focus = _battle.map_center()
	_update_camera()


func focus_cell(q: int, r: int) -> void:
	_focus = HexRules.hex_to_world(q, r, HEX_SIZE)
	_zoom = maxf(_zoom, 1.8)
	_update_camera()


func zoom_by(factor: float) -> void:
	_zoom_at(factor, VIEW_RECT.get_center())


func _zoom_at(factor: float, anchor: Vector2) -> void:
	var before := screen_to_world(anchor)
	_zoom = clampf(_zoom * factor, MIN_ZOOM, MAX_ZOOM)
	_update_camera()
	var after := screen_to_world(anchor)
	if is_finite(before.x) and is_finite(after.x):
		_focus += before - after
		_update_camera()


func _update_camera() -> void:
	_zoom = clampf(_zoom, MIN_ZOOM, MAX_ZOOM)
	var size := _fit_size / _zoom
	var bounds: Rect2 = _battle.map_bounds()
	if bounds.size.x > 0.0:
		var margin := HEX_SIZE * 1.2
		_focus.x = clampf(_focus.x, bounds.position.x - margin,
			bounds.end.x + margin)
		_focus.y = clampf(_focus.y, bounds.position.y - margin,
			bounds.end.y + margin)
	_battle.set_camera(_focus, size)
	queue_redraw()


func screen_to_world(point: Vector2) -> Vector2:
	if not VIEW_RECT.has_point(point):
		return Vector2(INF, INF)
	return _battle.pick_ground(point - VIEW_RECT.position)


func world_to_screen(point: Vector2, height := 0.0) -> Vector2:
	return _battle.project(point, height) + VIEW_RECT.position


## 单位/格标/hover/高亮统一使用该格的可站立面高度，避免埋进 GLB 地形。
func cell_surface(cell: Vector2i) -> float:
	return _battle.surface_height_at(cell.x, cell.y) if _battle != null else 0.0


## 屏幕坐标 → odd-r 格子。越界/射线未命中返回 (-1,-1)。
## 抬高的地块会遮挡 y=0 射线落点，因此在候选邻格里再按抬高后的顶面多边形择高。
func hex_at_screen(point: Vector2) -> Vector2i:
	var world := screen_to_world(point)
	if not is_finite(world.x):
		return Vector2i(-1, -1)
	var cell := HexRules.world_to_hex(world, HEX_SIZE)
	if not HexRules.in_bounds(map_data, cell.x, cell.y):
		return Vector2i(-1, -1)
	if _battle == null:
		return cell
	var best := Vector2i(-1, -1)
	var best_height := -INF
	var best_distance := INF
	for candidate in HexRules.cells_within(cell.x, cell.y, 1):
		if not HexRules.in_bounds(map_data, candidate.x, candidate.y):
			continue
		var surface := cell_surface(candidate)
		var polygon := PackedVector2Array()
		for corner in HexRules.hex_corners(candidate.x, candidate.y, HEX_SIZE):
			polygon.append(world_to_screen(corner, surface))
		if not Geometry2D.is_point_in_polygon(point, polygon):
			continue
		var center_screen := world_to_screen(
			HexRules.hex_to_world(candidate.x, candidate.y, HEX_SIZE), surface)
		var distance := point.distance_squared_to(center_screen)
		if surface > best_height + 0.01 \
				or (absf(surface - best_height) <= 0.01 and distance < best_distance):
			best = candidate
			best_height = surface
			best_distance = distance
	return best if best.x >= 0 else cell


func hex_center(cell: Vector2i) -> Vector2:
	return HexRules.hex_to_world(cell.x, cell.y, HEX_SIZE)


func click_at(point: Vector2) -> void:
	var cell := hex_at_screen(point)
	if cell.x >= 0:
		hex_clicked.emit(cell.x, cell.y)


# ---------------------------------------------------------------- 输入

func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventMouseButton:
		var button := event as InputEventMouseButton
		if button.button_index == MOUSE_BUTTON_RIGHT \
				or button.button_index == MOUSE_BUTTON_MIDDLE:
			_dragging = button.pressed and VIEW_RECT.has_point(button.position)
			if _dragging:
				get_viewport().set_input_as_handled()
			return
		if not button.pressed or not VIEW_RECT.has_point(button.position):
			return
		if button.button_index == MOUSE_BUTTON_WHEEL_UP \
				or button.button_index == MOUSE_BUTTON_WHEEL_DOWN:
			_zoom_at(1.16 if button.button_index == MOUSE_BUTTON_WHEEL_UP else 1.0 / 1.16,
				button.position)
			get_viewport().set_input_as_handled()
		elif button.button_index == MOUSE_BUTTON_LEFT:
			click_at(button.position)
			get_viewport().set_input_as_handled()
	elif event is InputEventMouseMotion and _dragging:
		var motion := event as InputEventMouseMotion
		if (motion.button_mask & (MOUSE_BUTTON_MASK_RIGHT | MOUSE_BUTTON_MASK_MIDDLE)) == 0:
			_dragging = false
			return
		var before := screen_to_world(motion.position - motion.relative)
		var after := screen_to_world(motion.position)
		if is_finite(before.x) and is_finite(after.x):
			_focus += before - after
			_update_camera()
		get_viewport().set_input_as_handled()


func _process(_delta: float) -> void:
	var mouse := get_global_mouse_position()
	var cell := hex_at_screen(mouse) if VIEW_RECT.has_point(mouse) else Vector2i(-1, -1)
	if cell != hover_hex:
		hover_hex = cell
		queue_redraw()


# ---------------------------------------------------------------- 绘制

func _draw() -> void:
	var background := Color("#0b1118")
	draw_rect(Rect2(0, 0, 1600, 900), background)
	draw_texture_rect(_view.get_texture(), VIEW_RECT, false)
	_draw_overlays()
	_draw_effects()
	_draw_labels()
	if hover_hex.x >= 0:
		_draw_hover()
	draw_rect(Rect2(0, VIEW_RECT.end.y, 1600, 900 - VIEW_RECT.end.y), background)
	draw_rect(Rect2(0, 0, 1600, VIEW_RECT.position.y), background)
	draw_rect(Rect2(0, 0, VIEW_RECT.position.x, 900), background)
	draw_rect(Rect2(VIEW_RECT.end.x, 0, 1600 - VIEW_RECT.end.x, 900), background)


func _draw_overlays() -> void:
	if _overlays.is_empty():
		return
	var order := ["deploy", "barracks", "build", "moves", "targets", "selected",
		"selected_building"]
	var colors := {
		"deploy": Color(0.23, 1.0, 0.54, 0.25),
		"barracks": Color(0.35, 0.82, 1.0, 0.30),
		"build": Color(0.42, 1.0, 0.30, 0.28),
		"moves": Color(0.20, 1.0, 0.48, 0.42),
		"targets": Color(1.0, 0.24, 0.20, 0.46),
		"selected": Color(1.0, 0.86, 0.30, 0.58),
		"selected_building": Color(1.0, 0.78, 0.28, 0.48),
	}
	for kind in order:
		if not _overlays.has(kind):
			continue
		for cell: Vector2i in _overlays[kind]:
			if not HexRules.in_bounds(map_data, cell.x, cell.y):
				continue
			var surface := cell_surface(cell)
			var center := HexRules.hex_to_world(cell.x, cell.y, HEX_SIZE)
			if not VIEW_RECT.has_point(world_to_screen(center, surface)):
				continue
			var polygon := PackedVector2Array()
			for corner in HexRules.hex_corners(cell.x, cell.y, HEX_SIZE * 0.90):
				polygon.append(world_to_screen(corner, surface + 0.8))
			if polygon.size() < 3:
				continue
			draw_colored_polygon(polygon, colors[kind])
			var outline := polygon.duplicate()
			outline.append(outline[0])
			draw_polyline(outline, Color(colors[kind], 0.95), 1.6, true)
			if kind == "moves":
				var costs: Dictionary = _overlays.get("move_costs", {})
				var cost := int(costs.get(HexRules.key(cell.x, cell.y), 0))
				if cost > 0:
					_draw_move_cost(world_to_screen(center, surface + 0.8), cost)


func _draw_move_cost(center: Vector2, cost: int) -> void:
	if font == null:
		return
	var text := "%d" % cost
	var font_size := 11
	var width := font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size).x
	var origin := center - Vector2(width * 0.5, 0)
	draw_rect(Rect2(origin - Vector2(6, 8), Vector2(width + 12, 16)),
		Color("#0d2117dd"))
	draw_string(font, origin, text, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size,
		Color("#eaffd9"))


func _draw_hover() -> void:
	var surface := cell_surface(hover_hex)
	var corners := PackedVector2Array()
	for corner in HexRules.hex_corners(hover_hex.x, hover_hex.y, HEX_SIZE):
		corners.append(world_to_screen(corner, surface + 0.8))
	if corners.size() > 0:
		corners.append(corners[0])
		draw_polyline(corners, Color(0.86, 0.96, 1.0, 0.85), 2.2, true)


## 事件格、己方陷阱、被封印格：全部只读快照 effects，不在客户端判规则。
func _draw_effects() -> void:
	if snapshot.is_empty():
		return
	var effects: Dictionary = snapshot.get("effects", {})
	for blocked: Vector2i in effects.get("blocked", []):
		if not HexRules.in_bounds(map_data, blocked.x, blocked.y):
			continue
		if not _is_sealed_cell(blocked):
			continue
		var surface := cell_surface(blocked)
		var polygon := PackedVector2Array()
		for corner in HexRules.hex_corners(blocked.x, blocked.y, HEX_SIZE * 0.72):
			polygon.append(world_to_screen(corner, surface + 1.2))
		if polygon.size() < 3:
			continue
		draw_colored_polygon(polygon, Color(0.22, 0.06, 0.08, 0.55))
		var outline := polygon.duplicate()
		outline.append(outline[0])
		draw_polyline(outline, Color("#ff7b6b"), 2.0, true)
		_label(world_to_screen(HexRules.hex_to_world(blocked.x, blocked.y, HEX_SIZE),
			surface + 20.0), "封印", Color("#ffb0a0"), 10)
	for event in effects.get("event_cells", []):
		var cell := Vector2i(int(event.q), int(event.r))
		if not HexRules.in_bounds(map_data, cell.x, cell.y):
			continue
		var used := bool(event.used)
		var surface := cell_surface(cell)
		var polygon := PackedVector2Array()
		for corner in HexRules.hex_corners(cell.x, cell.y, HEX_SIZE * 0.82):
			polygon.append(world_to_screen(corner, surface + 1.0))
		if polygon.size() < 3:
			continue
		draw_colored_polygon(polygon,
			Color(0.28, 0.22, 0.08, 0.22) if used else Color(0.95, 0.72, 0.20, 0.20))
		var outline := polygon.duplicate()
		outline.append(outline[0])
		draw_polyline(outline, Color("#8d866f") if used else Color("#ffd479"), 2.2, true)
		_label(world_to_screen(HexRules.hex_to_world(cell.x, cell.y, HEX_SIZE),
			surface + 26.0), "已触发" if used else "事件 ?",
			Color("#9a9484") if used else Color("#ffe2a7"), 10)
	for trap in effects.get("traps", []):
		var cell := Vector2i(int(trap.q), int(trap.r))
		if not HexRules.in_bounds(map_data, cell.x, cell.y):
			continue
		var surface := cell_surface(cell)
		var polygon := PackedVector2Array()
		for corner in HexRules.hex_corners(cell.x, cell.y, HEX_SIZE * 0.44):
			polygon.append(world_to_screen(corner, surface + 1.2))
		if polygon.size() < 3:
			continue
		draw_colored_polygon(polygon, Color(0.32, 0.10, 0.36, 0.42))
		var outline := polygon.duplicate()
		outline.append(outline[0])
		draw_polyline(outline, Color("#c792ea"), 1.8, true)
		_label(world_to_screen(HexRules.hex_to_world(cell.x, cell.y, HEX_SIZE),
			surface + 18.0), "陷", Color("#d9b3ff"), 11)


## effects.blocked 在服务端也包含占位/占用地块；只有空地封印才画“封印”。
func _is_sealed_cell(cell: Vector2i) -> bool:
	if not HexRules.terrain_passable(map_data, cell.x, cell.y):
		return false
	for unit in snapshot.get("units", []):
		if int(unit.q) == cell.x and int(unit.r) == cell.y:
			return false
	for tower in snapshot.get("towers", []):
		if int(tower.q) == cell.x and int(tower.r) == cell.y:
			return false
	for base in map_data.get("bases", []):
		if int(base.q) == cell.x and int(base.r) == cell.y:
			return false
	return true


func _draw_labels() -> void:
	if font == null or map_data.is_empty():
		return
	var alliances: Array = map_data.get("alliances", [])
	for base in map_data.get("bases", []):
		var owner := int(base.owner)
		var player := HexRules.player_of(snapshot, owner)
		var hp := int(player.get("hp", 0))
		var maximum := int(player.get("max_hp", int(base.max_hp)))
		var center := HexRules.hex_to_world(int(base.q), int(base.r), HEX_SIZE)
		var base_surface := cell_surface(Vector2i(int(base.q), int(base.r)))
		var screen := world_to_screen(center, 150.0 + base_surface)
		var color := HexRules.seat_color(map_data, owner)
		if hp <= 0:
			color = Color("#69737c")
		_label_bar(screen, 104, hp, maximum, color)
		_label(screen + Vector2(0, -7),
			"%s核心 %d/%d" % [HexRules.faction_name(int(alliances[owner])) if owner < alliances.size() else "?", hp, maximum],
			color.lightened(0.26), 14)
	for site in map_data.get("sites", []):
		var site_id := int(site.id)
		var state := HexRules.site_state(snapshot, site_id)
		var cell := Vector2i(int(site.q), int(site.r))
		var center := HexRules.hex_to_world(cell.x, cell.y, HEX_SIZE)
		var surface := cell_surface(cell)
		var owner := int(state.get("owner", -1))
		var capturer := int(state.get("capturer", -1))
		var progress := int(state.get("progress", 0))
		var capture_checks := HexRules.capture_checks(map_data)
		var contested := bool(state.get("contested", false))
		var guards := HexRules.site_guards(state)
		var income := HexRules.site_income(site)
		var hovered := hover_hex == cell
		var active := owner >= 0 or capturer >= 0 or progress > 0 or contested or guards > 0
		var color := HexRules.seat_color(map_data, owner) if owner >= 0 else Color("#d8ccff")
		var occupied := _has_unit_at(cell)
		var label_at: Vector2
		if occupied or HexRules.site_size(site) == "large":
			# 大点塔冠高、或有兵团同格时，标签落到格子下方，别盖住模型/兵团。
			label_at = world_to_screen(center, surface) + Vector2(0, 22)
		else:
			label_at = world_to_screen(center,
				surface + (55.0 if active or hovered else 34.0))
		if hovered:
			_label(label_at, "S%d %s · 收入 +%d · 守军 %d · %s" % [
					site_id, HexRules.site_size_label(site), income, guards,
					_site_short(state)],
				color.lightened(0.24), 12)
		elif active:
			_label(label_at, HexRules.site_badge(site, state),
				color.lightened(0.2), 11)
		else:
			_label(label_at, HexRules.site_badge(site, state),
				Color("#d8ccff"), 10)
		if not active and not hovered:
			continue
		var screen := world_to_screen(center, surface)
		var ring_radius := _screen_radius(center, HEX_SIZE * HexRules.SITE_RADIUS_PX, surface)
		if ring_radius > 1.0:
			if owner >= 0:
				draw_arc(screen, ring_radius, 0.0, TAU, 40,
					Color(HexRules.seat_color(map_data, owner), 0.8), 2.6, true)
			elif guards > 0:
				draw_arc(screen, ring_radius, 0.0, TAU, 40,
					Color(HexRules.NEUTRAL_COLOR, 0.8), 2.4, true)
			if capturer >= 0 and progress > 0:
				var fraction := clampf(float(progress) / float(capture_checks), 0.0, 1.0)
				draw_arc(screen, ring_radius + 5.0, -PI * 0.5,
					-PI * 0.5 + TAU * fraction, 40,
					HexRules.seat_color(map_data, capturer), 4.0, true)
			if contested:
				for step in 8:
					var start := TAU * float(step) / 8.0
					draw_arc(screen, ring_radius + 10.0, start, start + TAU / 16.0,
						8, Color("#ffb35c"), 4.0, true)
	for tower in snapshot.get("towers", []):
		var center := HexRules.hex_to_world(int(tower.q), int(tower.r), HEX_SIZE)
		var tower_cell := Vector2i(int(tower.q), int(tower.r))
		var color := HexRules.seat_color(map_data, int(tower.owner))
		var hovered := hover_hex == tower_cell
		var selected := int(tower.id) == selected_building_id
		if selected or hovered or not bool(tower.ready):
			var screen := world_to_screen(center, 92.0 + cell_surface(tower_cell))
			var kind_name := HexRules.tower_kind_name(int(tower.get("kind", 0)))
			var caption := "%s %s · 攻 %d · 生命 %d/%d" % [
				kind_name, "就绪" if bool(tower.ready) else "施工中",
				int(tower.get("damage", 0)), int(tower.hp), int(tower.max_hp)]
			_label(screen, caption, color.lightened(0.24), 11)
			_label_bar(screen + Vector2(0, 5), 62, int(tower.hp), int(tower.max_hp), color)
		if selected:
			var ring := world_to_screen(center, cell_surface(tower_cell))
			var radius := _screen_radius(center, HEX_SIZE * 0.92, cell_surface(tower_cell))
			if radius > 1.0:
				draw_arc(ring, radius, 0.0, TAU, 36, Color("#ffd479"), 3.2, true)
	for unit in snapshot.get("units", []):
		var center := HexRules.hex_to_world(int(unit.q), int(unit.r), HEX_SIZE)
		var unit_cell := Vector2i(int(unit.q), int(unit.r))
		var screen := world_to_screen(center, 72.0 + cell_surface(unit_cell))
		var owner := int(unit.owner)
		var neutral := HexRules.is_neutral_owner(owner)
		var color := HexRules.unit_color(map_data, owner)
		var id := int(unit.id)
		var show_name := id == selected_unit_id or hover_hex == unit_cell
		if show_name:
			var unit_name := HexRules.unit_name(int(unit.card), int(unit.form))
			var name := "中立守军 · %s · 攻 %d · 血 %d/%d" % [
				unit_name, int(unit.damage), int(unit.hp), int(unit.max_hp)] \
				if neutral else "%s · 攻 %d · 射 %d · 血 %d/%d · AP %d/%d%s" % [
				unit_name, int(unit.damage), int(unit.range), int(unit.hp),
				int(unit.max_hp), int(unit.ap), int(unit.max_ap),
				" · 可攻" if bool(unit.can_attack) else ""]
			_label(screen + Vector2(0, -10), name, color.lightened(0.3), 10)
		_label_bar(screen, 46, int(unit.hp), int(unit.max_hp), color)
	if hover_hex.x >= 0:
		var hover_terrain := HexRules.terrain_at(map_data, hover_hex.x, hover_hex.y)
		if map_data.has("terrain") and hover_terrain != HexRules.TERRAIN_PLAIN:
			_label(world_to_screen(HexRules.hex_to_world(hover_hex.x, hover_hex.y, HEX_SIZE),
				cell_surface(hover_hex) + 18.0) + Vector2(0, -20),
				HexRules.terrain_label(map_data, hover_hex.x, hover_hex.y),
				Color("#ffb0a0") if HexRules.terrain_cost(map_data, hover_hex.x, hover_hex.y) == 0
				else Color("#d9f0c8"), 12)


func _site_short(state: Dictionary) -> String:
	var owner := int(state.get("owner", -1))
	var capturer := int(state.get("capturer", -1))
	var progress := int(state.get("progress", 0))
	if bool(state.get("contested", false)):
		return "争夺"
	if capturer >= 0 and progress > 0:
		return "%s %d/%d" % [HexRules.faction_name(capturer), progress,
			HexRules.capture_checks(map_data)]
	if owner >= 0:
		return "%s" % HexRules.faction_name(owner)
	return "中立"


func _has_unit_at(cell: Vector2i) -> bool:
	for unit in snapshot.get("units", []):
		if int(unit.q) == cell.x and int(unit.r) == cell.y:
			return true
	return false


func _screen_radius(center: Vector2, world_radius: float, height := 0.0) -> float:
	var edge := world_to_screen(center + Vector2(world_radius, 0.0), height)
	return edge.distance_to(world_to_screen(center, height))


func _label_bar(center: Vector2, width: float, hp: int, maximum: int, color: Color) -> void:
	if not VIEW_RECT.has_point(center) or maximum <= 0:
		return
	var origin := center - Vector2(width * 0.5, 0)
	draw_rect(Rect2(origin - Vector2.ONE, Vector2(width + 2, 5)), Color("#0d141bee"))
	draw_rect(Rect2(origin, Vector2(width * clampf(float(hp) / maximum, 0.0, 1.0), 3)), color)


func _label(center: Vector2, caption: String, color: Color, font_size: int) -> void:
	if font == null or not VIEW_RECT.has_point(center):
		return
	var width := font.get_string_size(caption, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size).x
	var origin := center - Vector2(width * 0.5, 0)
	draw_rect(Rect2(origin - Vector2(5, font_size), Vector2(width + 10, font_size + 5)),
		Color("#111a22e8"))
	draw_string(font, origin, caption, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size, color)
