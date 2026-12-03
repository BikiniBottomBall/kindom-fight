# Hex 战场的 3D 表现：真正的尖顶六边形地块、45° 正交相机、程序化模型。
#
# 服务端只给 odd-r 坐标与状态；这里把它们放到世界平面：
#   q 列 + 奇数行右移半格，行距 1.5*size，列距 sqrt(3)*size。
# 点击拾取用 Camera3D 的射线打到 y=0 平面，再走同一套 world_to_hex ——
# 所以画出来的格子和点到的格子不会漂移。
extends Node3D

const Models = preload("res://scripts/battle_models.gd")
const HexRules = preload("res://scripts/hex_rules.gd")
const PITCH := PI / 4.0
const CAMERA_HEIGHT := 2400.0
const HEX_SIZE := 96.0
const TILE_HEIGHT := 9.0

const TERRACE_COLOR := Color("#4d6158")
const TERRACE_COLOR_ALT := Color("#566b60")
const IMPASSABLE_COLOR := Color("#343b44")
const CONTEST_COLOR := Color("#ffad42")

var _camera: Camera3D
var _light: DirectionalLight3D
var _terrain_root := Node3D.new()
var _piece_root := Node3D.new()
var _overlay_root := Node3D.new()
var _map_data: Dictionary = {}
var _cols := 0
var _rows := 0
var _hex_size := HEX_SIZE
var _bounds := Rect2()
var _map_center := Vector2.ZERO
var _ownership_multimesh: MultiMeshInstance3D
var _highlight_multimesh: MultiMeshInstance3D
var _ownership_key := ""
var _highlight_key := ""
var _terrain_material: StandardMaterial3D
var _overlay_material: StandardMaterial3D
var _hex_mesh: ArrayMesh
var _flat_mesh: ArrayMesh


func _ready() -> void:
	add_child(_terrain_root)
	add_child(_piece_root)
	add_child(_overlay_root)
	_build_camera_and_light()
	_hex_mesh = _make_hex_prism(_hex_size * 0.94, TILE_HEIGHT)
	_flat_mesh = _make_flat_hex(_hex_size * 0.86)


func _build_camera_and_light() -> void:
	_camera = Camera3D.new()
	_camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	_camera.keep_aspect = Camera3D.KEEP_HEIGHT
	_camera.rotation.x = -PITCH
	_camera.near = 10.0
	_camera.far = 14000.0
	add_child(_camera)
	_camera.make_current()

	var environment := Environment.new()
	environment.background_mode = Environment.BG_COLOR
	environment.background_color = Color("#0b1118")
	environment.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
	environment.ambient_light_color = Color("#dce8f4")
	environment.ambient_light_energy = 0.62
	var world := WorldEnvironment.new()
	world.environment = environment
	add_child(world)

	_light = DirectionalLight3D.new()
	_light.rotation_degrees = Vector3(-58, -32, 0)
	_light.light_color = Color("#fff0d8")
	_light.light_energy = 0.9
	_light.shadow_enabled = true
	_light.directional_shadow_max_distance = 6000.0
	add_child(_light)

	_terrain_material = StandardMaterial3D.new()
	_terrain_material.vertex_color_use_as_albedo = true
	_terrain_material.roughness = 0.95
	_terrain_material.cull_mode = BaseMaterial3D.CULL_DISABLED
	_terrain_material.shading_mode = BaseMaterial3D.SHADING_MODE_PER_PIXEL

	_overlay_material = StandardMaterial3D.new()
	_overlay_material.vertex_color_use_as_albedo = true
	_overlay_material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	_overlay_material.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	_overlay_material.cull_mode = BaseMaterial3D.CULL_DISABLED
	_overlay_material.depth_draw_mode = BaseMaterial3D.DEPTH_DRAW_DISABLED
	_overlay_material.no_depth_test = false
	_overlay_material.render_priority = 2


func set_map(map_data: Dictionary) -> void:
	_map_data = map_data
	_cols = int(map_data.get("cols", 0))
	_rows = int(map_data.get("rows", 0))
	_hex_size = HEX_SIZE
	_clear_root(_terrain_root)
	_clear_root(_piece_root)
	_clear_root(_overlay_root)
	_ownership_multimesh = null
	_highlight_multimesh = null
	_ownership_key = ""
	_highlight_key = ""
	_map_center = Vector2.ZERO
	_bounds = Rect2()
	if _cols <= 0 or _rows <= 0:
		return

	_hex_mesh = _make_hex_prism(_hex_size * 0.94, TILE_HEIGHT)
	_flat_mesh = _make_flat_hex(_hex_size * 0.86)

	var min_x := -_hex_size * sqrt(3.0) * 0.5
	var max_x := _hex_size * sqrt(3.0) * (float(_cols - 1) + 0.5) \
		+ _hex_size * sqrt(3.0) * 0.5
	var min_z := -_hex_size
	var max_z := _hex_size * 1.5 * float(_rows - 1) + _hex_size
	_bounds = Rect2(Vector2(min_x, min_z), Vector2(max_x - min_x, max_z - min_z))
	_map_center = _bounds.get_center()

	var slab := BoxMesh.new()
	slab.size = Vector3(_bounds.size.x + _hex_size * 1.2, 22.0, _bounds.size.y + _hex_size * 1.2)
	var slab_material := StandardMaterial3D.new()
	slab_material.albedo_color = Color("#1a232b")
	slab_material.roughness = 1.0
	slab.material = slab_material
	var slab_instance := MeshInstance3D.new()
	slab_instance.mesh = slab
	slab_instance.position = Vector3(_map_center.x, -TILE_HEIGHT - 12.0, _map_center.y)
	slab_instance.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	_terrain_root.add_child(slab_instance)

	var terrain: Array = _map_data.get("terrain", [])
	var batch := MultiMesh.new()
	batch.transform_format = MultiMesh.TRANSFORM_3D
	batch.use_colors = true
	batch.mesh = _hex_mesh
	batch.instance_count = _cols * _rows
	for row in _rows:
		for col in _cols:
			var index := row * _cols + col
			var center := HexRules.hex_to_world(col, row, _hex_size)
			var blocked := int(terrain[index]) != 0
			var top := 14.0 if blocked else 0.0
			var basis := Basis().scaled(Vector3(1.0, 1.45 if blocked else 1.0, 1.0))
			batch.set_instance_transform(index, Transform3D(
				basis, Vector3(center.x, top, center.y)))
			var color := _terrain_tint(col, row, blocked)
			batch.set_instance_color(index, color)
	var terrain_instance := MultiMeshInstance3D.new()
	terrain_instance.multimesh = batch
	terrain_instance.material_override = _terrain_material
	terrain_instance.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	_terrain_root.add_child(terrain_instance)

	_sync_ownership({})
	_sync_highlights({})


func _terrain_tint(col: int, row: int, blocked: bool) -> Color:
	if blocked:
		return IMPASSABLE_COLOR * (0.9 + float((col * 13 + row * 7) % 11) * 0.014)
	var mix_value := float((col * 29 + row * 47 + col * row * 3) % 17) / 17.0
	var color := TERRACE_COLOR.lerp(TERRACE_COLOR_ALT, mix_value)
	return color * (0.94 + mix_value * 0.08)


func set_snapshot(snap: Dictionary) -> void:
	_sync_ownership(snap)
	_rebuild_pieces(snap)


func _rebuild_pieces(snap: Dictionary) -> void:
	_clear_root(_piece_root)
	var map_bases: Array = _map_data.get("bases", [])
	var map_sites: Array = _map_data.get("sites", [])
	var alliances: Array = _map_data.get("alliances", [])
	var occupied := {}
	for unit in snap.get("units", []):
		occupied[Vector2i(int(unit.q), int(unit.r))] = true
	for base in map_bases:
		var base_owner := int(base.owner)
		_add_piece("base", base_owner, _owner_index(alliances, base_owner),
			Vector2i(int(base.q), int(base.r)), 1.35, true, base_owner)
	for site in map_sites:
		var site_state := HexRules.site_state(snap, int(site.id))
		var owner := int(site_state.get("owner", -1))
		var kind := site_model_kind(site)
		var cell := Vector2i(int(site.q), int(site.r))
		var marker := _add_piece("node", kind, _owner_index(alliances, owner),
			cell, 1.45, true, owner)
		if occupied.has(cell):
			# 同一格有兵团时据点标记缩小并偏向镜头远侧，避免高塔冠遮住单位。
			var shrink := 0.50 if kind == 1 else 0.75
			var far := 50.0 if kind == 1 else 28.0
			marker.scale *= shrink
			marker.position.z -= far
	for tower in snap.get("towers", []):
		var ready := bool(tower.ready)
		var tower_owner := int(tower.owner)
		var model := _add_piece("tower", 1, _owner_index(alliances, tower_owner),
			Vector2i(int(tower.q), int(tower.r)), 1.7, true, tower_owner)
		if not ready:
			model.scale = Vector3(1.0, 0.52, 1.0)
	for unit in snap.get("units", []):
		var kind := 2 if int(unit.card) == HexRules.CARD_ARCHER else 1
		var owner := int(unit.owner)
		var color_index := Models.GUARD_INDEX if owner < 0 else _owner_index(alliances, owner)
		var model := _add_piece("unit", kind, color_index,
			Vector2i(int(unit.q), int(unit.r)), 2.1, false, owner)
		if owner < 0:
			# 中立守军：骨色模型 + 脚下一圈骨色，和淡紫据点/四色阵营区分。
			_add_color_disk(model, HexRules.GUARD_COLOR)
		else:
			# 已部署兵团保留自己的养成形态：脚下一圈分支色，便于和卡面区分。
			var form := int(unit.form)
			if form > 0:
				_add_form_disk(model, HexRules.branch_by_id(form))
		# 站点/塔/核心共用格心时把兵团抬高一点，避免模型互相穿模。
		if _has_structure_at(Vector2i(int(unit.q), int(unit.r))):
			model.position.y += 16.0


## 0 = 小资源点（矮宽簇），1 = 大资源点（高塔冠）。缺省旧协议按小点。
func site_model_kind(map_site: Dictionary) -> int:
	return 1 if HexRules.site_size(map_site) == "large" else 0


func _add_form_disk(parent: Node3D, branch: Dictionary) -> void:
	_add_color_disk(parent, Color(str(branch.get("tint", "#ffffff"))))


func _add_color_disk(parent: Node3D, tint: Color) -> void:
	var mesh := CylinderMesh.new()
	mesh.top_radius = 30.0
	mesh.bottom_radius = 30.0
	mesh.height = 2.0
	mesh.radial_segments = 16
	var material := StandardMaterial3D.new()
	material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	material.albedo_color = Color(tint, 0.62)
	material.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	mesh.material = material
	var disk := MeshInstance3D.new()
	disk.mesh = mesh
	disk.position.y = 1.2
	disk.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	parent.add_child(disk)


func _has_structure_at(cell: Vector2i) -> bool:
	for base in _map_data.get("bases", []):
		if int(base.q) == cell.x and int(base.r) == cell.y:
			return true
	for site in _map_data.get("sites", []):
		if int(site.q) == cell.x and int(site.r) == cell.y:
			return true
	return false


func _add_piece(category: String, kind: int, color_index: int,
		cell: Vector2i, model_scale: float, shadows: bool, seat := -1) -> MeshInstance3D:
	var instance := MeshInstance3D.new()
	instance.mesh = _model(category, kind, color_index)
	instance.set_meta("category", category)
	instance.set_meta("owner", seat)
	instance.set_meta("cell", cell)
	var point := HexRules.hex_to_world(cell.x, cell.y, _hex_size)
	instance.position = Vector3(point.x, 0.0, point.y)
	instance.scale = Vector3.ONE * model_scale
	instance.rotation.y = PI
	instance.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_ON if shadows \
		else GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	_piece_root.add_child(instance)
	return instance


## 座位 → 模型用的 FACTION_COLORS 下标；中立（-1）保留中性色。
## alliances 本身就是席位→阵营下标，直接取值；席位/阵营越界回退 0（旧行为）。
func _owner_index(alliances: Array, seat: int) -> int:
	if seat < 0:
		return -1
	if seat < alliances.size():
		var faction := int(alliances[seat])
		if faction >= 0 and faction < HexRules.FACTION_COLORS.size():
			return faction
	return 0


var _models: RefCounted


func _model(category: String, kind: int, owner_index: int) -> ArrayMesh:
	if _models == null:
		_models = Models.new()
	return _models.get_model(category, kind, owner_index)


func _color_for_seat(alliances: Array, seat: int) -> Color:
	if seat >= 0 and seat < alliances.size():
		return HexRules.faction_color(int(alliances[seat]))
	return HexRules.NEUTRAL_COLOR


# ---------------------------------------------------------------- 领地/高亮

func _sync_ownership(snap: Dictionary) -> void:
	var cells := {}
	var alliances: Array = _map_data.get("alliances", [])
	var players: Array = snap.get("players", [])
	for base in _map_data.get("bases", []):
		var owner := int(base.owner)
		var alive := true
		if owner < players.size():
			var player: Dictionary = players[owner]
			alive = int(player.get("hp", 0)) > 0
		var color := _color_for_seat(alliances, owner)
		color.a = 0.26 if alive else 0.10
		for cell in HexRules.cells_within(int(base.q), int(base.r),
				int(_map_data.get("home_radius", 2))):
			if _walkable(cell):
				cells[HexRules.key(cell.x, cell.y)] = color
	for site in snap.get("sites", []):
		var map_site := _find_map_site(int(site.id))
		if map_site.is_empty():
			continue
		var center := Vector2i(int(map_site.q), int(map_site.r))
		var owner := int(site.get("owner", -1))
		var capturer := int(site.get("capturer", -1))
		var progress := int(site.get("progress", 0))
		var contested := bool(site.get("contested", false))
		var color := Color(0, 0, 0, 0)
		if contested:
			color = CONTEST_COLOR
			color.a = 0.30
		elif capturer >= 0 and progress > 0:
			color = _color_for_seat(alliances, capturer)
			color.a = 0.26
		elif owner >= 0:
			color = _color_for_seat(alliances, owner)
			color.a = 0.32
		if color.a <= 0.0:
			continue
		for cell in HexRules.cells_within(center.x, center.y,
				int(_map_data.get("site_radius", 1))):
			if _walkable(cell):
				cells[HexRules.key(cell.x, cell.y)] = color
	_rebuild_flat_multimesh(cells, true)


func _walkable(cell: Vector2i) -> bool:
	return HexRules.in_bounds(_map_data, cell.x, cell.y) \
		and HexRules.terrain_at(_map_data, cell.x, cell.y) == 0


func _find_map_site(site_id: int) -> Dictionary:
	for site in _map_data.get("sites", []):
		if int(site.id) == site_id:
			return site
	return {}


func set_overlays(data: Dictionary) -> void:
	var cells := {}
	var range_cells: Array = data.get("range", [])
	for cell: Vector2i in range_cells:
		cells[HexRules.key(cell.x, cell.y)] = Color(1.0, 0.7, 0.25, 0.16)
	for cell: Vector2i in data.get("deploy", []):
		cells[HexRules.key(cell.x, cell.y)] = Color(0.24, 1.0, 0.55, 0.32)
	for cell: Vector2i in data.get("build", []):
		cells[HexRules.key(cell.x, cell.y)] = Color(0.38, 1.0, 0.32, 0.38)
	for cell: Vector2i in data.get("moves", []):
		cells[HexRules.key(cell.x, cell.y)] = Color(0.24, 1.0, 0.55, 0.60)
	for cell: Vector2i in data.get("targets", []):
		cells[HexRules.key(cell.x, cell.y)] = Color(1.0, 0.28, 0.24, 0.68)
	for cell: Vector2i in data.get("selected", []):
		cells[HexRules.key(cell.x, cell.y)] = Color(1.0, 0.88, 0.35, 0.82)
	_sync_highlights(cells)


func _sync_highlights(cells: Dictionary) -> void:
	_rebuild_flat_multimesh(cells, false)


func _rebuild_flat_multimesh(cells: Dictionary, ownership: bool) -> void:
	var signature := _cells_signature(cells)
	if ownership:
		if signature == _ownership_key:
			return
		_ownership_key = signature
	else:
		if signature == _highlight_key:
			return
		_highlight_key = signature

	var mesh := _flat_mesh
	var instance: MultiMeshInstance3D
	if ownership:
		if _ownership_multimesh == null:
			_ownership_multimesh = MultiMeshInstance3D.new()
			_ownership_multimesh.multimesh = MultiMesh.new()
			_ownership_multimesh.multimesh.transform_format = MultiMesh.TRANSFORM_3D
			_ownership_multimesh.multimesh.use_colors = true
			_ownership_multimesh.multimesh.mesh = mesh
			_ownership_multimesh.material_override = _overlay_material
			_ownership_multimesh.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
			_overlay_root.add_child(_ownership_multimesh)
		instance = _ownership_multimesh
	else:
		if _highlight_multimesh == null:
			_highlight_multimesh = MultiMeshInstance3D.new()
			_highlight_multimesh.multimesh = MultiMesh.new()
			_highlight_multimesh.multimesh.transform_format = MultiMesh.TRANSFORM_3D
			_highlight_multimesh.multimesh.use_colors = true
			_highlight_multimesh.multimesh.mesh = mesh
			_highlight_multimesh.material_override = _overlay_material
			_highlight_multimesh.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
			_overlay_root.add_child(_highlight_multimesh)
		instance = _highlight_multimesh

	var keys := cells.keys()
	keys.sort()
	var batch := instance.multimesh
	batch.instance_count = keys.size()
	var height := 1.2 if ownership else 2.4
	for index in keys.size():
		var key: String = keys[index]
		var parts := key.split(":")
		var q := int(parts[0])
		var r := int(parts[1])
		var point := HexRules.hex_to_world(q, r, _hex_size)
		batch.set_instance_transform(index,
			Transform3D(Basis(), Vector3(point.x, height, point.y)))
		batch.set_instance_color(index, cells[key])


func _cells_signature(cells: Dictionary) -> String:
	var keys := cells.keys()
	keys.sort()
	var builder := PackedStringArray()
	for key in keys:
		var color: Color = cells[key]
		builder.append("%s=%s" % [key, color.to_html(true)])
	return "|".join(builder)


# ---------------------------------------------------------------- 相机/拾取

func set_camera(focus: Vector2, size: float) -> void:
	_camera.position = Vector3(focus.x, CAMERA_HEIGHT, focus.y + CAMERA_HEIGHT)
	_camera.size = maxf(1.0, size)


func project(point: Vector2, height := 0.0) -> Vector2:
	return _camera.unproject_position(Vector3(point.x, height, point.y))


## 屏幕坐标（相对本 3D 视口）→ 地面 y=0 的世界点。没有命中返回 INF。
func pick_ground(screen_point: Vector2) -> Vector2:
	var origin := _camera.project_ray_origin(screen_point)
	var direction := _camera.project_ray_normal(screen_point)
	if absf(direction.y) < 0.00001:
		return Vector2(INF, INF)
	var t := -origin.y / direction.y
	if t <= 0.0:
		return Vector2(INF, INF)
	var hit := origin + direction * t
	return Vector2(hit.x, hit.z)


func map_center() -> Vector2:
	return _map_center


func map_bounds() -> Rect2:
	return _bounds


func fit_size(view_size: Vector2) -> float:
	if _bounds.size.x <= 0.0:
		return 900.0
	var aspect := maxf(0.1, view_size.x / maxf(1.0, view_size.y))
	var projected_height := _bounds.size.y * cos(PITCH) + 220.0
	var fit := maxf(_bounds.size.x / aspect, projected_height)
	return fit * 1.10


# ---------------------------------------------------------------- 网格

func _make_hex_prism(radius: float, height: float) -> ArrayMesh:
	var st := SurfaceTool.new()
	st.begin(Mesh.PRIMITIVE_TRIANGLES)
	var top: Array[Vector3] = []
	for i in 6:
		var angle := PI / 6.0 + PI / 3.0 * float(i)
		top.append(Vector3(cos(angle) * radius, 0.0, sin(angle) * radius))
	var bottom: Array[Vector3] = []
	for vertex in top:
		bottom.append(vertex + Vector3(0.0, -height, 0.0))
	var center_top := Vector3.ZERO
	var center_bottom := Vector3(0.0, -height, 0.0)
	for i in 6:
		_add_triangle(st, center_top, top[i], top[(i + 1) % 6], Vector3.UP)
		var mid_angle := PI / 6.0 + PI / 3.0 * (float(i) + 0.5)
		var normal := Vector3(cos(mid_angle), 0.0, sin(mid_angle))
		_add_triangle(st, top[i], bottom[i], top[(i + 1) % 6], normal)
		_add_triangle(st, top[(i + 1) % 6], bottom[i], bottom[(i + 1) % 6], normal)
		_add_triangle(st, center_bottom, bottom[(i + 1) % 6], bottom[i], Vector3.DOWN)
	return st.commit()


func _make_flat_hex(radius: float) -> ArrayMesh:
	var st := SurfaceTool.new()
	st.begin(Mesh.PRIMITIVE_TRIANGLES)
	var top: Array[Vector3] = []
	for i in 6:
		var angle := PI / 6.0 + PI / 3.0 * float(i)
		top.append(Vector3(cos(angle) * radius, 0.0, sin(angle) * radius))
	for i in 6:
		_add_triangle(st, Vector3.ZERO, top[i], top[(i + 1) % 6], Vector3.UP)
	return st.commit()


func _add_triangle(st: SurfaceTool, a: Vector3, b: Vector3, c: Vector3,
		normal: Vector3) -> void:
	st.set_normal(normal)
	st.add_vertex(a)
	st.set_normal(normal)
	st.add_vertex(b)
	st.set_normal(normal)
	st.add_vertex(c)


func _clear_root(root: Node3D) -> void:
	for child in root.get_children():
		root.remove_child(child)
		child.queue_free()
