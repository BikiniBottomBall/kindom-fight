# Hex 战场的 3D 表现：服务端地形 GLB、45° 正交相机、程序化单位模型。
#
# 服务端只给 odd-r 坐标与状态；这里把它们放到世界平面：
#   q 列 + 奇数行右移半格，行距 1.5*size，列距 sqrt(3)*size。
# 地形由八种 GLB 直接经 GLTFDocument 导入（不依赖 .godot 导入缓存），
# 每种地形只解析一次并缓存，按格用 MultiMesh 批渲染。
extends Node3D

const Models = preload("res://scripts/battle_models.gd")
const HexRules = preload("res://scripts/hex_rules.gd")
const PITCH := PI / 4.0
const CAMERA_HEIGHT := 2400.0
const HEX_SIZE := 96.0
const TILE_HEIGHT := 9.0
const TERRAIN_DIR := "res://assets/hex_terrain"
const TERRAIN_FILES := ["plain", "rock", "forest", "highland",
	"river", "lake", "bridge", "ford"]
# GLB 横向外接半径为 1（Blender 单位）；缩放到现有六角格真实半径。
const TERRAIN_HORIZONTAL_SCALE := 0.995
# 只压高度、不压横截面：保留 45° 立体轮廓，又不会让树冠高过兵团。
const TERRAIN_VERTICAL_SCALE := 0.5
# 可站立面高度（Blender 单位）：树冠/礁石顶部不参与托高，桥面取木桥面。
const TERRAIN_WALK_HEIGHT := [0.07, 0.95, 0.06, 0.47, 0.09, 0.105, 0.36, 0.13]
const TERRAIN_FALLBACK_COLORS := [
	Color("#6f9257"), Color("#6f7774"), Color("#38623f"), Color("#8a9a5b"),
	Color("#4e9aa8"), Color("#2f6d8c"), Color("#8a5a36"), Color("#b8a878"),
]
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
var _terrain_cache: Dictionary = {}
var _flat_mesh: ArrayMesh


func _ready() -> void:
	add_child(_terrain_root)
	add_child(_piece_root)
	add_child(_overlay_root)
	_build_camera_and_light()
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
	_terrain_material.roughness = 0.94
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

	_build_terrain()
	_sync_ownership({})
	_sync_highlights({})


## 内层尺寸必须避开 60° 旋转后的格间缝隙；同一 GLB 只解析一次。
func _build_terrain() -> void:
	var terrain: Array = _map_data.get("terrain", [])
	var buckets := {}
	for kind in range(8):
		buckets[kind] = []
	for row in _rows:
		for col in _cols:
			var index := row * _cols + col
			if index >= terrain.size():
				continue
			var kind := int(terrain[index])
			if kind < 0 or kind > 7:
				continue
			buckets[kind].append({"cell": Vector2i(col, row),
				"rotation": HexRules.terrain_rotation(_map_data, col, row)})
	for kind in range(8):
		var cells: Array = buckets[kind]
		if cells.is_empty():
			continue
		var mesh := _terrain_mesh(kind)
		if mesh == null:
			continue
		var batch := MultiMesh.new()
		batch.transform_format = MultiMesh.TRANSFORM_3D
		batch.mesh = mesh
		batch.instance_count = cells.size()
		for index in cells.size():
			var entry: Dictionary = cells[index]
			batch.set_instance_transform(index,
				terrain_instance_transform(entry.cell))
		var instance := MultiMeshInstance3D.new()
		instance.multimesh = batch
		instance.material_override = _terrain_material
		instance.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
		_terrain_root.add_child(instance)


## 格的 GLB 实例变换：横向按真实六角半径，纵向压高度，rotation 每步绕 +Y 60°。
func terrain_instance_transform(cell: Vector2i) -> Transform3D:
	var center := HexRules.hex_to_world(cell.x, cell.y, _hex_size)
	var rotation := HexRules.terrain_rotation(_map_data, cell.x, cell.y)
	var basis := Basis(Vector3.UP, float(rotation) * PI / 3.0).scaled(
		Vector3(_hex_size * TERRAIN_HORIZONTAL_SCALE,
			_hex_size * TERRAIN_VERTICAL_SCALE,
			_hex_size * TERRAIN_HORIZONTAL_SCALE))
	return Transform3D(basis, Vector3(center.x, 0.0, center.y))


func _terrain_mesh(kind: int) -> ArrayMesh:
	if _terrain_cache.has(kind):
		return _terrain_cache[kind]
	var mesh := _load_glb_terrain(kind)
	if mesh == null:
		push_warning("[hex] 地形 GLB 不可用，改用程序化色块：%s" % TERRAIN_FILES[kind])
		mesh = _fallback_terrain(kind)
	_terrain_cache[kind] = mesh
	return mesh


## 直接读 GLB，不经过编辑器导入缓存 —— 干净客户端的 .godot 为空时也能显示。
func _load_glb_terrain(kind: int) -> ArrayMesh:
	var path := "%s/%s.glb" % [TERRAIN_DIR, TERRAIN_FILES[kind]]
	var document := GLTFDocument.new()
	var state := GLTFState.new()
	var error := document.append_from_file(ProjectSettings.globalize_path(path), state)
	if error != OK:
		push_warning("[hex] GLTFDocument 读取 %s 失败：err=%d" % [path, error])
		return null
	var scene := document.generate_scene(state)
	if scene == null:
		return null
	var merged := _merge_terrain_scene(scene)
	scene.free()
	return merged


func _merge_terrain_scene(scene: Node) -> ArrayMesh:
	var vertices := []
	var normals := []
	var colors := []
	_collect_terrain_meshes(scene, Transform3D.IDENTITY, vertices, normals, colors)
	if vertices.is_empty():
		return null
	var arrays := []
	arrays.resize(Mesh.ARRAY_MAX)
	arrays[Mesh.ARRAY_VERTEX] = PackedVector3Array(vertices)
	arrays[Mesh.ARRAY_NORMAL] = PackedVector3Array(normals)
	arrays[Mesh.ARRAY_COLOR] = PackedColorArray(colors)
	var mesh := ArrayMesh.new()
	mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays)
	mesh.surface_set_material(0, _terrain_material)
	return mesh


func _collect_terrain_meshes(node: Node, parent: Transform3D,
		vertices: Array, normals: Array, colors: Array) -> void:
	var local := parent
	if node is Node3D:
		local = parent * (node as Node3D).transform
	if node is MeshInstance3D and node.mesh != null:
		var mesh: ArrayMesh = node.mesh
		var normal_basis := local.basis.inverse().transposed()
		for surface in mesh.get_surface_count():
			var arrays := mesh.surface_get_arrays(surface)
			var source_vertices: PackedVector3Array = arrays[Mesh.ARRAY_VERTEX]
			var source_normals = arrays[Mesh.ARRAY_NORMAL]
			var source_colors = arrays[Mesh.ARRAY_COLOR]
			var indices = arrays[Mesh.ARRAY_INDEX]
			var material := mesh.surface_get_material(surface)
			var tint := Color(0.7, 0.7, 0.7)
			if material is StandardMaterial3D:
				tint = (material as StandardMaterial3D).albedo_color
			# glTF 材质色是 sRGB；顶点色进着色器按线性值处理，必须转换，
			# 否则草地/水面会发荧光、和平地覆盖色混在一起。
			tint = tint.srgb_to_linear()
			var count := source_vertices.size()
			var has_color: bool = source_colors != null and source_colors.size() == count
			if indices == null or (indices as PackedInt32Array).is_empty():
				for index in count:
					var color := tint
					if has_color:
						color *= source_colors[index]
					vertices.append(local * source_vertices[index])
					var normal := Vector3.UP
					if source_normals != null and source_normals.size() == count:
						normal = (normal_basis * source_normals[index]).normalized()
					normals.append(normal)
					colors.append(color)
			else:
				for index in indices:
					var color := tint
					if has_color:
						color *= source_colors[index]
					vertices.append(local * source_vertices[index])
					var normal := Vector3.UP
					if source_normals != null and source_normals.size() == count:
						normal = (normal_basis * source_normals[index]).normalized()
					normals.append(normal)
					colors.append(color)
	for child in node.get_children():
		_collect_terrain_meshes(child, local, vertices, normals, colors)


func _fallback_terrain(kind: int) -> ArrayMesh:
	var st := SurfaceTool.new()
	st.begin(Mesh.PRIMITIVE_TRIANGLES)
	# 与 GLB 同一模型单位：半径 1、高度按可站立面；实例变换再统一缩放。
	var radius := 1.0
	var height := float(TERRAIN_WALK_HEIGHT[kind])
	var top: Array[Vector3] = []
	for i in 6:
		var angle := PI / 6.0 + PI / 3.0 * float(i)
		top.append(Vector3(cos(angle) * radius, height, sin(angle) * radius))
	var color := Color(TERRAIN_FALLBACK_COLORS[kind]).srgb_to_linear()
	for i in 6:
		st.set_color(color)
		st.set_normal(Vector3.UP)
		st.add_vertex(Vector3.ZERO)
		st.add_vertex(top[i])
		st.add_vertex(top[(i + 1) % 6])
	var mesh := st.commit()
	if mesh != null:
		mesh.surface_set_material(0, _terrain_material)
	return mesh


## 格子的可站立面高度：单位、建筑、格标、hover 与高亮都用它统一托高。
func surface_height_at(q: int, r: int) -> float:
	if _map_data.is_empty():
		return 0.0
	var kind := HexRules.terrain_at(_map_data, q, r)
	var index := clampi(kind, 0, TERRAIN_WALK_HEIGHT.size() - 1)
	return float(TERRAIN_WALK_HEIGHT[index]) * _hex_size * TERRAIN_VERTICAL_SCALE + 0.6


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
		var tower_kind := int(tower.get("kind", 0))
		var tower_cell := Vector2i(int(tower.q), int(tower.r))
		var model: MeshInstance3D
		if tower_kind == 5:
			# 家园/前线兵营用建筑模型；塔位也可以重建。
			model = _add_piece("building", 0, _owner_index(alliances, tower_owner),
				tower_cell, 1.5, true, tower_owner)
		else:
			model = _add_piece("tower", clampi(tower_kind, 0, 5),
				_owner_index(alliances, tower_owner), tower_cell, 1.7, true, tower_owner)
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
			var branch := HexRules.branch_for_card_form(int(unit.card), form)
			if not branch.is_empty():
				_add_form_disk(model, branch)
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
	instance.position = Vector3(point.x, surface_height_at(cell.x, cell.y), point.y)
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
		and HexRules.terrain_passable(_map_data, cell.x, cell.y)


func _find_map_site(site_id: int) -> Dictionary:
	for site in _map_data.get("sites", []):
		if int(site.id) == site_id:
			return site
	return {}


func set_overlays(data: Dictionary) -> void:
	var cells := {}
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
	for index in keys.size():
		var key: String = keys[index]
		var parts := key.split(":")
		var q := int(parts[0])
		var r := int(parts[1])
		var point := HexRules.hex_to_world(q, r, _hex_size)
		var height := surface_height_at(q, r) + (0.8 if ownership else 1.6)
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
