# 45-degree orthographic battlefield. Simulation coordinates stay on the X/Z plane.
extends Node2D

const Battlefield = preload("res://scripts/battlefield_3d.gd")
const Models = preload("res://scripts/battle_models.gd")
const SnapshotParser = preload("res://scripts/snapshot_parser.gd")
const RegionRules = preload("res://scripts/region_rules.gd")

signal play_requested(world_pos: Vector2)

const FIELD_W := 4800.0
const FIELD_H := 3200.0
const VIEW_W := 1600.0
const VIEW_H := 900.0
const TILE := 20.0
const TOWER_RANGE := 280.0   # 和服务器 kTowerRange 保持一致
const kTickHz := 20.0
const PLACE_RADIUS := 640.0

var snapshot: Dictionary = {}
var my_player := 0
var selected_squad_slot := -1
var point_targeting := false
var placement_support_kind := -1
var selected_kind := -1  # 0 = 单位/建筑（只能放基地周围），1 = 法术（随便放）
var placement_active := false
var font: Font
var hover := Vector2(-1, -1)
var preview_radius := 0      # 建筑占地半径 / 法术作用半径（像素）
var preview_spell := 0       # 0 无 / 1 火 / 2 治疗 / 3 冰 / 4 集结 / 5 开路
var forced_hover := Vector2(-1, -1)   # 截图演示用：钉住预览位置
var territory_mask := PackedByteArray()   # 60×40，每格 = 4×4 地板格（服务器下发）
var pending_tower_points: Array = []       # 已发送、服务端快照还没确认的塔位（每块领地一座）
var show_territory := false                # 工具栏「领地」按钮：把自己的领地铺在地图上
const MASK_COLS := 60
const MASK_ROWS := 40
const FOOTPRINT_TILES := 4

var tiles := PackedByteArray()
var cols := 30
var rows := 20
var bases: Array = []        # Vector2 × 4
var base_max_hp: Array = []  # 每家的基地满血（先锋军团更高）
var alliances: Array = []    # 每家的联盟编号：seat -> 颜色/阵营 id（S2C_Map 权威）

const MIN_ZOOM := 1.0
const MAX_ZOOM := 4.0
const GROUND_Y := 0.7071067811865476
const MARK_SCALE := 1.0 / 3.0
const VIEW_RECT := Rect2(12, 10, 1576, 698)
const FIELD := Vector2(FIELD_W, FIELD_H)
const FIELD_RECT := Rect2(Vector2.ZERO, FIELD)

# Render tactical marks on a texture that the 3D scene places on the ground.
class GroundMarks extends Node2D:
	var paint: Callable
	func _draw() -> void:
		paint.call(self)

var _battle := Battlefield.new()
var _battle_view := SubViewport.new()
var _ground_view := SubViewport.new()
var _marks := GroundMarks.new()
var _scale := 1.0
var _offset := Vector2.ZERO
var _zoom := 2.6
var _center := FIELD * 0.5
var _dragging := false
var _previous_positions := {}
var _unit_positions := {}
var _interpolation := 1.0
var _fx: Array = []
var _shake := 0.0
var _prev_buildings := {}
var _prev_towers := {}
var _prev_base_hp := {}
var _ground_dirty := true
var _last_targeting := false
var _last_territory := false
var _last_squad := -1
var _last_pending := 0
var _occluded := {}


func _ready() -> void:
	_ground_view.world_2d = World2D.new()
	_ground_view.size = Vector2i(FIELD * MARK_SCALE)
	_ground_view.transparent_bg = true
	_ground_view.render_target_update_mode = SubViewport.UPDATE_DISABLED
	add_child(_ground_view)
	_marks.paint = _draw_ground
	_ground_view.add_child(_marks)

	_battle_view.size = Vector2i(VIEW_RECT.size)
	_battle_view.own_world_3d = true
	_battle_view.msaa_3d = Viewport.MSAA_2X
	add_child(_battle_view)
	_battle_view.add_child(_battle)
	_battle.setup(FIELD, _ground_view.get_texture())
	_update_camera()


func focus_on(point: Vector2) -> void:
	_center = point
	_update_camera()


func zoom_by(factor: float) -> void:
	_zoom_at(factor, VIEW_RECT.get_center())


func reset_zoom() -> void:
	_zoom = MIN_ZOOM
	focus_on(FIELD * 0.5)


func _zoom_at(factor: float, anchor: Vector2) -> void:
	var world_anchor := screen_to_world(anchor)
	_zoom = clampf(_zoom * factor, MIN_ZOOM, MAX_ZOOM)
	_update_camera()
	_center += world_anchor - screen_to_world(anchor)
	_update_camera()


func _update_camera() -> void:
	var fit := minf((VIEW_RECT.size.x - 80.0) / FIELD_W,
		(VIEW_RECT.size.y - 110.0) / (FIELD_H * GROUND_Y))
	_scale = fit * _zoom
	_center = _center.clamp(Vector2.ZERO, FIELD)
	if is_equal_approx(_zoom, MIN_ZOOM):
		_center = FIELD * 0.5
	var focus := _center
	if _shake > 0.0:
		var now := Time.get_ticks_msec() * 0.001
		focus += Vector2(sin(now * 47.0), cos(now * 39.0)) * (_shake * 6.0 / _scale)
	_offset = VIEW_RECT.get_center() - focus * Vector2(_scale, _scale * GROUND_Y)
	_battle.set_camera(focus, VIEW_RECT.size.y / _scale)
	queue_redraw()


func set_map(map_cols: int, map_rows: int, map_tiles: PackedByteArray, base_positions: Array,
		base_max: Array, map_alliances: Array) -> void:
	cols = map_cols
	rows = map_rows
	tiles = map_tiles
	bases = base_positions
	base_max_hp = base_max
	alliances = map_alliances
	_battle.set_factions(alliances)
	if cols > 0 and rows > 0 and tiles.size() >= cols * rows:
		_battle.set_map(cols, rows, tiles)
	_ground_dirty = true


## 座位号是命令/归属 ID；颜色是 S2C_Map 的 seat -> 阵营映射。
func faction_color(seat: int) -> Color:
	if seat >= 0 and seat < alliances.size():
		return Models.faction(int(alliances[seat]))
	return Models.faction(seat)


func faction_name(seat: int) -> String:
	if seat >= 0 and seat < alliances.size():
		return RegionRules.faction_name(int(alliances[seat]))
	return RegionRules.faction_name(seat)


func set_snapshot(value: Dictionary) -> void:
	_previous_positions = _unit_positions.duplicate()
	_detect_fx(value)
	snapshot = value
	_interpolation = 0.0
	var units: Array = snapshot.get("units", [])
	_battle.sync_structures(snapshot, bases, my_player)
	_battle.sync_units(units, snapshot.get("prototype", {}).get("squads", {}))
	_update_units()
	_ground_dirty = true
	queue_redraw()


func screen_to_world(point: Vector2) -> Vector2:
	return (point - _offset) / Vector2(_scale, _scale * GROUND_Y)


func world_to_screen(point: Vector2) -> Vector2:
	return point * Vector2(_scale, _scale * GROUND_Y) + _offset


func _process(delta: float) -> void:
	if _interpolation < 1.0:
		_interpolation = minf(1.0, _interpolation + delta * kTickHz)
		_update_units()
		queue_redraw()
	if not _fx.is_empty():
		for fx in _fx:
			fx.ttl = float(fx.ttl) - delta
		_fx = _fx.filter(func(item): return float(item.ttl) > 0.0)
		_ground_dirty = true
	if _shake > 0.0:
		_shake = maxf(0.0, _shake - delta * 2.2)
		_update_camera()
	var mouse := get_global_mouse_position()
	var point := Vector2(-1, -1)
	if VIEW_RECT.has_point(mouse):
		point = screen_to_world(mouse).round()
	if forced_hover.x >= 0.0:
		point = forced_hover
	var aiming := point_targeting or selected_squad_slot >= 0
	if hover != point and (aiming or placement_active):
		_ground_dirty = true
	hover = point
	if (aiming != _last_targeting or show_territory != _last_territory
			or selected_squad_slot != _last_squad
			or pending_tower_points.size() != _last_pending):
		_last_targeting = aiming
		_last_territory = show_territory
		_last_squad = selected_squad_slot
		_last_pending = pending_tower_points.size()
		_ground_dirty = true
	if _ground_dirty:
		_ground_dirty = false
		_marks.queue_redraw()
		_ground_view.render_target_update_mode = SubViewport.UPDATE_ONCE


func _update_units() -> void:
	_unit_positions.clear()
	_occluded.clear()
	for unit in snapshot.get("units", []):
		var id := int(unit.id)
		var destination := Vector2(unit.x, unit.y)
		var from: Vector2 = _previous_positions.get(id, destination)
		var point := from.lerp(destination, _interpolation)
		_unit_positions[id] = point
		if _battle.pose_unit(id, point, destination - from, int(unit.owner) == my_player):
			_occluded[id] = true


func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventMouseButton:
		var button := event as InputEventMouseButton
		if button.button_index == MOUSE_BUTTON_RIGHT or button.button_index == MOUSE_BUTTON_MIDDLE:
			_dragging = button.pressed and VIEW_RECT.has_point(button.position)
			if _dragging:
				get_viewport().set_input_as_handled()
			return
		if not button.pressed or not VIEW_RECT.has_point(button.position):
			return
		match button.button_index:
			MOUSE_BUTTON_WHEEL_UP, MOUSE_BUTTON_WHEEL_DOWN:
				_zoom_at(1.15 if button.button_index == MOUSE_BUTTON_WHEEL_UP else 1.0 / 1.15,
					button.position)
			MOUSE_BUTTON_LEFT:
				var point := screen_to_world(button.position)
				if not FIELD_RECT.has_point(point):
					return
				play_requested.emit(point)
			_:
				return
		get_viewport().set_input_as_handled()
	elif event is InputEventMouseMotion and _dragging:
		if (event.button_mask & (MOUSE_BUTTON_MASK_RIGHT | MOUSE_BUTTON_MASK_MIDDLE)) == 0:
			_dragging = false
			return
		_center -= event.relative / Vector2(_scale, _scale * GROUND_Y)
		_update_camera()
		get_viewport().set_input_as_handled()


func _draw() -> void:
	var fill := Color("#111820")
	draw_rect(Rect2(0, 0, VIEW_W, VIEW_H), fill)
	draw_texture_rect(_battle_view.get_texture(), VIEW_RECT, false)
	_draw_labels()
	draw_rect(Rect2(0, VIEW_RECT.end.y, VIEW_W, VIEW_H - VIEW_RECT.end.y), fill)
	draw_rect(Rect2(0, 0, VIEW_W, VIEW_RECT.position.y), fill)
	draw_rect(Rect2(0, 0, VIEW_RECT.position.x, VIEW_H), fill)
	draw_rect(Rect2(VIEW_RECT.end.x, 0, VIEW_W - VIEW_RECT.end.x, VIEW_H), fill)


func _draw_ground(canvas: Node2D) -> void:
	canvas.draw_set_transform(Vector2.ZERO, 0.0, Vector2(_ground_view.size) / FIELD)
	_draw_prototype_fog(canvas)
	if show_territory and territory_mask.size() >= MASK_COLS * MASK_ROWS:
		for row in MASK_ROWS:
			for col in MASK_COLS:
				if _cell_owned(col, row):
					var rect := Rect2(Vector2(col, row) * TILE * FOOTPRINT_TILES, Vector2.ONE * TILE * FOOTPRINT_TILES)
					canvas.draw_rect(rect, Color(0.19, 0.95, 0.58, 0.22))
					canvas.draw_rect(rect, Color(0.42, 1.0, 0.75, 0.64), false, 2.8)
	for site in snapshot.get("nodes", []):
		var point := Vector2(site.x, site.y)
		var kind := int(site.get("kind", -1))
		var radius := float(site.get("radius", 160))
		var owner := int(site.owner)
		var tone := faction_color(owner)
		if kind == RegionRules.KIND_HOME:
			# 家园是固定归属、不可占领的建造区：实心外环 + 无进度圈。
			canvas.draw_circle(point, radius, Color(tone, 0.07))
			canvas.draw_arc(point, radius, 0, TAU, 72, Color(tone, 0.75), 3.0, true)
			canvas.draw_arc(point, radius + 9.0, 0, TAU, 72, Color(tone, 0.24), 2.0, true)
			continue
		canvas.draw_circle(point, radius, Color(tone, 0.10))
		canvas.draw_arc(point, radius, 0, TAU, 72, Color(tone, 0.9), 4.0, true)
		if kind == RegionRules.KIND_CENTER:
			canvas.draw_arc(point, radius + 6.0, 0, TAU, 72, Color("#ffe397"), 2.0, true)
		elif kind == RegionRules.KIND_RESOURCE:
			canvas.draw_arc(point, radius + 6.0, 0, TAU, 72, Color("#b7d5ff"), 2.0, true)
		if int(site.capturer) >= 0 and int(site.progress) > 0:
			canvas.draw_arc(point, radius + 10.0, -PI * 0.5, -PI * 0.5 + TAU * float(site.progress) / 100.0,
				52, faction_color(int(site.capturer)), 6.0, true)
		if int(site.get("flags", 0)) & 4:
			canvas.draw_arc(point, radius + 20.0, 0, TAU, 72, Color("#ffb35c"), 5.0, true)
		if int(site.get("flags", 0)) & 2:
			canvas.draw_arc(point, radius + 20.0, 0, TAU, 72, Color("#ffe397"), 4.0, true)
	if snapshot.has("prototype") and not snapshot.get("region_battle", false):
		canvas.draw_arc(snapshot.prototype.site, 52.0, 0, TAU, 36, Color("#ffc27b"), 4.0, true)
	for point in pending_tower_points:
		var pending: Vector2 = point
		canvas.draw_circle(pending, 34.0, Color("#8cdef9aa"))
		canvas.draw_arc(pending, 34.0, 0, TAU, 32, Color("#d8f5ff"), 3.0, true)
		canvas.draw_arc(pending, 46.0, -PI * 0.5, PI * 1.5, 40, Color("#8cdef9"), 2.0, true)
	for building in snapshot.get("buildings", []):
		if int(building.owner) == my_player and int(building.rally_x) >= 0:
			_draw_order(canvas, Vector2(building.x, building.y), Vector2(building.rally_x, building.rally_y),
				Color("#a3d9ff"))
	for tower in snapshot.get("towers", []):
		if int(tower.get("disabled", 0)) > 0:
			canvas.draw_arc(Vector2(tower.x, tower.y), 31.0, 0.0, TAU, 32, Color("#a6e4ff"), 4.0, true)
	var squads: Dictionary = snapshot.get("prototype", {}).get("squads", {})
	for unit in snapshot.get("units", []):
		var squad: Dictionary = squads.get(int(unit.id), {})
		var point := Vector2(unit.x, unit.y)
		var tone := faction_color(int(unit.owner))
		if not squad.is_empty():
			var selected := int(unit.owner) == my_player and int(squad.slot) == selected_squad_slot
			canvas.draw_arc(point, 48.0, 0.0, TAU, 32, Color(tone, 0.9), 5.0 if selected else 3.0, true)
			if selected and point.distance_to(squad.target) > 80.0:
				_draw_order(canvas, point, squad.target, tone)
		if int(unit.flags) & 2:
			canvas.draw_arc(point, 23.0 if squad.is_empty() else 55.0, 0, TAU, 32, Color("#ffda7e"), 3.0, true)
		if int(unit.flags) & 5:
			canvas.draw_arc(point, 19.0 if squad.is_empty() else 52.0, 0, TAU, 32, Color("#9fe9ff"), 3.0, true)
	_draw_placement(canvas)
	if _last_targeting and not placement_active and FIELD_RECT.has_point(hover):
		canvas.draw_arc(hover, 18.0, 0, TAU, 24, Color("#d1f0ff"), 4.0, true)
		canvas.draw_circle(hover, 4.0, Color("#d1f0ff"))
	_draw_fx(canvas)
	_draw_effects(canvas)


func _draw_order(canvas: Node2D, from: Vector2, to: Vector2, tone: Color) -> void:
	canvas.draw_dashed_line(from, to, Color(tone, 0.8), 3.0, 20.0, true, true)
	canvas.draw_arc(to, 15.0, 0.0, TAU, 24, tone, 4.0, true)


func _draw_labels() -> void:
	if font == null:
		return
	var region := bool(snapshot.get("region_battle", false))
	var base_hp: Array = snapshot.get("bases", [])
	for owner in mini(bases.size(), base_hp.size()):
		var hp := int(base_hp[owner])
		var maximum := int(base_max_hp[owner]) if owner < base_max_hp.size() else hp
		var alive := hp > 0
		var point: Vector2 = _region_base_point(owner) if region else bases[owner]
		if not region and not alive:
			continue
		var screen := _label_point(point, 82)
		var tone := faction_color(owner)
		if region:
			var caption := "家园 · 不可占领 · 基地核心 已摧毁" if not alive \
				else "家园 · 不可占领 · 基地核心 %d/%d" % [hp, maximum]
			_bar(screen, 82, hp, maximum, tone if alive else Color("#6b7682"))
			_label(screen + Vector2(0, -7), caption, tone.lightened(0.18) if alive else Color("#ff8a80"), 14)
		else:
			_bar(screen, 70, hp, maximum, tone)
			_label(screen + Vector2(0, -6), "%d" % hp, Color("#eef5fa"), 14)
	for site in snapshot.get("nodes", []):
		var kind := int(site.kind)
		if region:
			# 家园标记和基地核心同点：基地标签已经写了“家园 · 不可占领”，这里跳过。
			if kind == RegionRules.KIND_HOME:
				continue
			if kind != RegionRules.KIND_CENTER and kind != RegionRules.KIND_RESOURCE:
				continue
			var region_owner := int(site.owner)
			var point := Vector2(site.x, site.y)
			var screen := _label_point(point, 52)
			var tone := faction_color(region_owner)
			if region_owner < 0:
				tone = Models.NEUTRAL
			var caption := RegionRules.node_state_text(site, my_player, alliances)
			_label(screen + Vector2(0, -8), caption,
				tone.lightened(0.24) if region_owner >= 0 else Color("#d8ccff"),
				16 if kind == RegionRules.KIND_CENTER else 14)
			var hp := int(site.get("core_hp", 0))
			if hp > 0:
				_bar(screen, 62, hp, int(site.get("core_max", hp)), tone)
			continue
		if kind < 2:
			continue
		var point := Vector2(site.x, site.y)
		var screen := _label_point(point, 68 if kind == 6 else 52)
		var tone := faction_color(int(site.owner))
		var caption := str(["", "", "高资源片区", "城市据点", "中立据点", "地区关键据点", "个人据点"][clampi(kind, 0, 6)])
		var owner := int(site.owner)
		if kind == 5:
			caption += " · " + (["蓝方", "红方", "绿方", "金方"][owner] if owner >= 0 and owner < 4 else "地方守军")
		var progress := int(site.progress)
		if progress > 0:
			caption += " · %d%%" % progress
		elif int(site.get("flags", 0)) & 4:
			caption += " · 争夺中"
		_label(screen + Vector2(0, -8), caption, tone.lightened(0.2), 16 if kind == 5 else 14)
		var hp := int(site.get("core_hp", 0))
		if hp > 0:
			_bar(screen, 62, hp, int(site.get("core_max", hp)), tone)
	for key in ["buildings", "towers"]:
		for item in snapshot.get(key, []):
			var progress := int(item.get("progress", 100))
			var point := Vector2(item.x, item.y)
			var height := 55.0 if key == "towers" else 50.0
			var screen := _label_point(point, height * lerpf(0.24, 1.0, progress / 100.0) + 6)
			if progress < 100:
				_bar(screen, 30, progress, 100, Color("#8cdef9"))
			else:
				var maximum := int(item.get("max_hp", item.get("max", 1)))
				_bar(screen, 30, int(item.hp), maximum, faction_color(int(item.owner)))
	var squads: Dictionary = snapshot.get("prototype", {}).get("squads", {})
	for unit in snapshot.get("units", []):
		var id := int(unit.id)
		if not squads.has(id) and int(unit.hp) >= int(unit.max) and not _occluded.has(id):
			continue
		var screen := _label_point(_unit_positions.get(id, Vector2(unit.x, unit.y)), 46 if squads.has(id) else 33)
		_bar(screen, 39 if squads.has(id) else 24, int(unit.hp), int(unit.max), faction_color(int(unit.owner)))


# 地区战的基地标记跟着个人据点节点走；淘汰后节点 owner=-1，回退到地图基地坐标。
func _region_base_point(owner: int) -> Vector2:
	for site in snapshot.get("nodes", []):
		if int(site.kind) == SnapshotParser.HOME_OUTPOST_KIND and int(site.owner) == owner:
			return Vector2(site.x, site.y)
	return bases[owner] if owner < bases.size() else Vector2(FIELD_W, FIELD_H) * 0.5


func _label_point(point: Vector2, height: float) -> Vector2:
	return world_to_screen(point) - Vector2(0.0, height * _scale * GROUND_Y)


func _label(center: Vector2, caption: String, color: Color, font_size: int) -> void:
	if not VIEW_RECT.has_point(center):
		return
	var width := font.get_string_size(caption, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size).x
	var origin := center - Vector2(width * 0.5, 0)
	draw_rect(Rect2(origin - Vector2(5, font_size), Vector2(width + 10, font_size + 5)), Color("#141b25e8"))
	draw_string(font, origin, caption, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size, color)


func _bar(center: Vector2, width: float, hp: int, maximum: int, color: Color) -> void:
	if not VIEW_RECT.has_point(center) or maximum <= 0:
		return
	var origin := center - Vector2(width * 0.5, 0)
	draw_rect(Rect2(origin - Vector2.ONE, Vector2(width + 2, 5)), Color("#111821ee"))
	draw_rect(Rect2(origin, Vector2(width * clampf(float(hp) / maximum, 0.0, 1.0), 3)), color)

func _detect_fx(next: Dictionary) -> void:
	var previous := snapshot
	if previous.is_empty():
		_prev_buildings.clear()
		_prev_towers.clear()
		_prev_base_hp.clear()
		return

	var old_units := {}
	for unit in previous.get("units", []):
		old_units[int(unit.id)] = int(unit.hp)
	for unit in next.get("units", []):
		var key := int(unit.id)
		if not old_units.has(key):
			continue
		if int(unit.hp) < int(old_units[key]):
			_spawn_fx(Vector2(unit.x, unit.y), 0.32, 0)

	for building in next.get("buildings", []):
		var bkey := "%d:%d:%d" % [int(building.owner), int(building.x), int(building.y)]
		var hp := int(building.hp)
		var progress := int(building.get("progress", 100))
		if _prev_buildings.has(bkey):
			var old: Dictionary = _prev_buildings[bkey]
			if hp < int(old.hp):
				_spawn_fx(Vector2(building.x, building.y), 0.35, 0)
			if int(old.progress) < 100 and progress >= 100:
				_spawn_fx(Vector2(building.x, building.y), 0.6, 1)
		_prev_buildings[bkey] = {"hp": hp, "progress": progress}

	for tower in next.get("towers", []):
		var tkey := "%d:%d" % [int(tower.owner), int(tower.id)]
		if _prev_towers.has(tkey) and int(tower.hp) < int(_prev_towers[tkey]):
			_spawn_fx(Vector2(tower.x, tower.y), 0.35, 0)
		_prev_towers[tkey] = int(tower.hp)

	var bases_next: Array = next.get("bases", [])
	for p in bases_next.size():
		var hp := int(bases_next[p])
		if _prev_base_hp.has(p) and hp < int(_prev_base_hp[p]) and p < bases.size():
			_spawn_fx(bases[p], 0.7, 2)
		_prev_base_hp[p] = hp


func _spawn_fx(pos: Vector2, life: float, kind: int) -> void:
	_fx.append({"pos": pos, "ttl": life, "max": life, "kind": kind})


func shake(amount: float) -> void:
	_shake = max(_shake, amount)


var placement_building := -1   # 正在放置的建筑类型（4 = 防御塔，用来画攻击范围）
var placement_tower_kind := 0  # 1 = 箭塔（新地区战唯一可建造塔）

func pick_structure(world_point: Vector2) -> Dictionary:
	return _battle.pick_structure(world_to_screen(world_point) - VIEW_RECT.position)


func set_placement(active: bool, kind: int, building: int = -1,
		radius: int = 0, spell: int = 0) -> void:
	placement_active = active
	selected_kind = kind
	placement_building = building if active else -1
	preview_radius = radius if active else 0
	preview_spell = spell if active else 0
	_ground_dirty = true


# 建筑能不能放在这个点：地形可建 + 不和已有建筑/塔/基地重叠
func placement_ok_at(point: Vector2) -> bool:
	if not FIELD_RECT.has_point(point) or cols <= 0 or rows <= 0 or tiles.size() < cols * rows:
		return false
	var is_tower := placement_building == 4
	if snapshot.get("region_battle", false):
		if is_tower:
			var check := RegionRules.can_build_arrow(snapshot, my_player, point, pending_tower_points)
			if not bool(check.get("ok", false)):
				return false
			for tower in snapshot.get("towers", []):
				if point.distance_squared_to(Vector2(tower.x, tower.y)) < 120.0 * 120.0:
					return false
		return _building_ok_at(point, true, false)
	if snapshot.has("prototype") and placement_support_kind >= 0:
		var base: Vector2 = bases[my_player]
		var site: Vector2 = snapshot.prototype.site
		var in_range := point.distance_squared_to(base) <= PLACE_RADIUS * PLACE_RADIUS
		if placement_support_kind == 1 and not in_range:
			for unit in snapshot.get("units", []):
				if int(unit.owner) == my_player and point.distance_squared_to(Vector2(unit.x, unit.y)) <= 270.0 * 270.0:
					in_range = true
					break
		return (in_range and point.distance_squared_to(site) >= 120.0 * 120.0 and
			_building_ok_at(point, false, false))
	if snapshot.has("prototype") and placement_building == 2:
		var site: Vector2 = snapshot.prototype.site
		var base: Vector2 = bases[my_player]
		return point.distance_squared_to(site) >= 120.0 * 120.0 \
			and point.distance_squared_to(base) <= PLACE_RADIUS * PLACE_RADIUS \
			and _building_ok_at(point, false, false)
	return _building_ok_at(point, is_tower, is_tower)


func set_territory_mask(bytes: PackedByteArray) -> void:
	territory_mask = bytes
	_ground_dirty = true


func _cell_owned(col: int, row: int) -> bool:
	if col < 0 or col >= MASK_COLS or row < 0 or row >= MASK_ROWS:
		return false
	var index := row * MASK_COLS + col
	if index >= territory_mask.size():
		return false
	return territory_mask[index] != 0


# 和服务器同一个算法：4×4 对齐块，整块合法才算能放
func footprint_origin(point: Vector2) -> Vector2i:
	var col := int(point.x / TILE) - (FOOTPRINT_TILES / 2 - 1)
	var row := int(point.y / TILE) - (FOOTPRINT_TILES / 2 - 1)
	return Vector2i(clampi(col, 0, cols - FOOTPRINT_TILES), clampi(row, 0, rows - FOOTPRINT_TILES))


func _block_of_structure(point: Vector2) -> Rect2i:
	var origin := footprint_origin(point)
	return Rect2i(origin.x, origin.y, FOOTPRINT_TILES, FOOTPRINT_TILES)


func _building_ok_at(point: Vector2, needs_territory: bool, check_cap: bool) -> bool:
	var origin := footprint_origin(point)
	var world_footprint := Rect2(Vector2(origin) * TILE, Vector2.ONE * FOOTPRINT_TILES * TILE)
	for wall in snapshot.get("prototype", {}).get("walls", []):
		if _wall_rect(wall.center, wall.vertical).intersects(world_footprint):
			return false
	# 1) 16 格地形都得能建
	for dr in FOOTPRINT_TILES:
		for dc in FOOTPRINT_TILES:
			if not _tile_buildable(origin.x + dc, origin.y + dr):
				return false
	# 2) 塔必须"这一块里至少 6 格是自己的"（掩码已经按这个规则烘过）
	if needs_territory:
		var cell_col := origin.x / FOOTPRINT_TILES
		var cell_row := origin.y / FOOTPRINT_TILES
		if not _cell_owned(cell_col, cell_row):
			return false
	# 3) 不与已有建筑/塔的块相交
	var mine := Rect2i(origin.x, origin.y, FOOTPRINT_TILES, FOOTPRINT_TILES)
	for building in snapshot.get("buildings", []):
		if mine.intersects(_block_of_structure(Vector2(building.x, building.y))):
			return false
	for tower in snapshot.get("towers", []):
		if mine.intersects(_block_of_structure(Vector2(tower.x, tower.y))):
			return false
	# 4) 基地留空（6×6 格）
	for base in bases:
		var base_origin := Vector2i(int((base as Vector2).x / TILE) - 3, int((base as Vector2).y / TILE) - 3)
		if mine.intersects(Rect2i(base_origin.x, base_origin.y, 6, 6)):
			return false
	# 5) 塔数量上限
	if check_cap:
		var tower_count := 0
		for tower in snapshot.get("towers", []):
			if int(tower.owner) == my_player:
				tower_count += 1
		if tower_count >= int(snapshot.get("tower_cap", 0)):
			return false
	return true


func _tile_buildable(col: int, row: int) -> bool:
	if col < 0 or col >= cols or row < 0 or row >= rows:
		return false
	var value: int = int(tiles[row * cols + col])
	# 0 平地 / 1 道路可建；森林、丘陵、水、岩石都不行（和服务器一致）
	return value == 0 or value == 1


func tile_info_at(point: Vector2) -> String:
	if cols <= 0 or rows <= 0 or tiles.size() < cols * rows:
		return ""
	var col := int(point.x / TILE)
	var row := int(point.y / TILE)
	if col < 0 or col >= cols or row < 0 or row >= rows:
		return ""
	const NAMES := [
		"平地 · 无影响",
		"道路 · 移速 +25%",
		"森林 · 移速 -30%",
		"高地 · 伤害 +25% / 移速 -15%",
		"水域 · 不可通行",
		"岩石 · 不可通行",
	]
	var tile := int(tiles[row * cols + col])
	return NAMES[tile] if tile < NAMES.size() else ""


func _unhandled_key_input(event: InputEvent) -> void:
	var key := event as InputEventKey
	if key == null or not key.pressed or key.echo:
		return
	match key.keycode:
		KEY_EQUAL, KEY_KP_ADD:
			zoom_by(1.2)
		KEY_MINUS, KEY_KP_SUBTRACT:
			zoom_by(0.83)
		KEY_0:
			reset_zoom()
		_:
			return
	get_viewport().set_input_as_handled()


func _draw_placement(canvas: Node2D) -> void:
	if not placement_active or not FIELD_RECT.has_point(hover):
		return

	# 法术（CardKind.Spell = 1）：按作用半径铺格子
	if selected_kind == 1:
		var spell_radius := maxf(float(preview_radius), 120.0)
		var color := Color("#ff8a5c")
		match preview_spell:
			2: color = Color("#6fe39a")
			3: color = Color("#6fd4ff")
			4: color = Color("#f0c05a")
			5: color = Color("#c9a227")
			6:
				if my_player >= bases.size():
					return
				var base: Vector2 = bases[my_player]
				var offset := hover - base
				var center := (hover / TILE).floor() * TILE + Vector2.ONE * TILE * 0.5
				var wall := _wall_rect(center, absf(offset.x) >= absf(offset.y))
				canvas.draw_rect(wall, Color("#8889a588"))
				canvas.draw_rect(wall, Color("#b4bed9"), false, 3.0)
				return
			7: color = Color("#9dbeff")
		canvas.draw_circle(hover, spell_radius, Color(color, 0.2))
		canvas.draw_arc(hover, spell_radius, 0.0, TAU, 64, Color(color.r, color.g, color.b, 0.8), 2.0, true)
		return

	# 建筑（CardKind.Building = 2）：固定 4×4 格方块，整块同色（绿=能放 / 红=不能放）
	if selected_kind == 2:
		var origin := footprint_origin(hover)
		var ok := placement_ok_at(hover)
		var fill := Color("#67e08a") if ok else Color("#ff6b6b")
		for dr in FOOTPRINT_TILES:
			for dc in FOOTPRINT_TILES:
				var rect := Rect2((origin.x + dc) * TILE, (origin.y + dr) * TILE, TILE - 1, TILE - 1)
				canvas.draw_rect(rect, Color(fill.r, fill.g, fill.b, 0.24), true)
				canvas.draw_rect(rect, Color(fill.r, fill.g, fill.b, 0.45), false, 1.0)
		# 整块外框加粗，形状一眼看出来是固定方块
		canvas.draw_rect(Rect2(origin.x * TILE, origin.y * TILE,
			FOOTPRINT_TILES * TILE, FOOTPRINT_TILES * TILE),
			Color(fill.r, fill.g, fill.b, 0.9), false, 2.0)
		if placement_building == 4:  # 防御塔：额外画射程
			var reach := TOWER_RANGE + (55.0 if placement_tower_kind == 1 else 0.0)
			if placement_support_kind == 2:
				reach += 55.0
			elif placement_support_kind == 3:
				reach -= 35.0
			canvas.draw_circle(hover, reach, Color(0.45, 0.85, 1.0, 0.07))
			canvas.draw_arc(hover, reach, 0.0, TAU, 64, Color(0.45, 0.85, 1.0, 0.55), 2.0, true)
		return

	# 单位：显示基地可投放半径
	if bases.size() > my_player:
		var base: Vector2 = bases[my_player]
		canvas.draw_circle(base, PLACE_RADIUS, Color(0.29, 0.62, 1.0, 0.08))
		canvas.draw_arc(base, PLACE_RADIUS, 0.0, TAU, 72, Color(0.29, 0.62, 1.0, 0.5), 3.0, true)
	if hover.x >= 0 and hover.y >= 0:
		canvas.draw_circle(hover, 26.0, Color(0.35, 1.0, 0.55, 0.15))
		canvas.draw_arc(hover, 26.0, 0.0, TAU, 32, Color(0.35, 1.0, 0.55, 0.8), 3.0, true)


func _draw_prototype_fog(canvas: Node2D) -> void:
	var mask: PackedByteArray = snapshot.get("prototype", {}).get("vision", PackedByteArray())
	var width := SnapshotParser.VISION_COLS
	var height := SnapshotParser.VISION_ROWS
	var cell := SnapshotParser.VISION_CELL
	if mask.size() != width * height:
		return
	for row in height:
		var start := -1
		for col in width + 1:
			var hidden := col < width and mask[row * width + col] == 0
			if hidden and start < 0:
				start = col
			elif not hidden and start >= 0:
				canvas.draw_rect(Rect2(start * cell, row * cell, (col - start) * cell, cell), Color("#131a2fcf"))
				start = -1


func _wall_rect(center: Vector2, vertical: bool) -> Rect2:
	var size := Vector2(TILE, TILE * 13.0) if vertical else Vector2(TILE * 13.0, TILE)
	return Rect2(center - size * 0.5, size)


func _draw_effects(canvas: Node2D) -> void:
	var effects: Array = snapshot.get("effects", [])
	for effect in effects:
		var color: Color
		match effect.kind:
			1: color = Color(1.0, 0.5, 0.15)
			2: color = Color(0.4, 1.0, 0.5)
			3: color = Color(0.45, 0.85, 1.0)
			4: color = Color(1.0, 0.9, 0.35)
			7: color = Color("#9dbeff")
			_: color = Color(1, 1, 1)
		var alpha := float(effect.ttl) / 12.0
		var pos := Vector2(effect.x, effect.y)
		canvas.draw_circle(pos, effect.radius, Color(color.r, color.g, color.b, 0.12 * alpha))
		canvas.draw_arc(pos, effect.radius, 0.0, TAU, 48, Color(color.r, color.g, color.b, 0.8 * alpha),
				4.0, true)


func _draw_fx(canvas: Node2D) -> void:
	for fx in _fx:
		var t: float = 1.0 - float(fx.ttl) / float(fx.max)
		var alpha: float = clampf(float(fx.ttl) / float(fx.max), 0.0, 1.0)
		var pos: Vector2 = fx.pos
		match int(fx.kind):
			0:
				var radius := lerpf(5.0, 20.0, t)
				canvas.draw_arc(pos, radius, 0.0, TAU, 18, Color(1.0, 0.92, 0.7, alpha * 0.9), 2.0, true)
			1:
				var radius1 := lerpf(10.0, 48.0, t)
				canvas.draw_arc(pos, radius1, 0.0, TAU, 32, Color(0.55, 0.95, 1.0, alpha), 3.0, true)
				canvas.draw_arc(pos, radius1 * 0.6, 0.0, TAU, 24, Color(0.85, 1.0, 1.0, alpha * 0.8), 2.0, true)
			2:
				var radius2 := lerpf(20.0, 120.0, t)
				canvas.draw_arc(pos, radius2, 0.0, TAU, 40, Color(1.0, 0.55, 0.25, alpha), 4.0, true)
				canvas.draw_circle(pos, lerpf(8.0, 30.0, t), Color(1.0, 0.7, 0.35, alpha * 0.25))
