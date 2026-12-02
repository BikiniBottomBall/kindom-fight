extends Node3D

const Models = preload("res://scripts/battle_models.gd")
const SnapshotParser = preload("res://scripts/snapshot_parser.gd")
const PITCH := PI / 4.0
const CAMERA_HEIGHT := 1900.0
const STRUCTURES := 1
const FORMATION := [Vector2(-19, -17), Vector2(19, -17), Vector2(-19, 17), Vector2(19, 17)]
const GROUND_COLORS := [
	Color("#666d61"), Color("#847965"), Color("#49604c"),
	Color("#80745b"), Color("#2b5666"), Color("#59666a"),
]

var _models := Models.new()
var _factions: Array = []   # seat -> 颜色/阵营 id（S2C_Map 权威）
var _camera: Camera3D
var _terrain: MeshInstance3D
var _terrain_material := ShaderMaterial.new()
var _light: DirectionalLight3D
var _environment: Environment
var _props := Node3D.new()
var _prop_batches: Array = []
var _vision := PackedByteArray()
var _structures := {}
var _unit_groups := {}
var _shapes := {}
var _cover: Array[AABB] = []
var _outline: ShaderMaterial


func setup(field: Vector2, ground_marks: Texture2D) -> void:
	_camera = Camera3D.new()
	_camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	_camera.keep_aspect = Camera3D.KEEP_HEIGHT
	_camera.rotation.x = -PITCH
	_camera.near = 10.0
	_camera.far = 11000.0
	add_child(_camera)
	_camera.make_current()

	_environment = Environment.new()
	_environment.background_mode = Environment.BG_COLOR
	_environment.background_color = Color("#111820")
	_environment.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
	_environment.ambient_light_color = Color("#e0ebf7")
	_environment.ambient_light_energy = 0.58
	var sky := WorldEnvironment.new()
	sky.environment = _environment
	add_child(sky)

	_light = DirectionalLight3D.new()
	_light.rotation_degrees = Vector3(-57, -34, 0)
	_light.light_color = Color("#fff0d8")
	_light.light_energy = 0.84
	_light.shadow_enabled = true
	_light.directional_shadow_max_distance = 4400.0
	add_child(_light)

	var slab := BoxMesh.new()
	slab.size = Vector3(field.x, 54, field.y)
	var slab_material := StandardMaterial3D.new()
	slab_material.albedo_color = Color("#354048")
	slab.material = slab_material
	_mesh_instance(slab, Vector3(field.x * 0.5, -27.3, field.y * 0.5))

	var plane := PlaneMesh.new()
	plane.size = field
	_terrain = _mesh_instance(plane, Vector3(field.x * 0.5, 0, field.y * 0.5))
	var terrain_shader := Shader.new()
	terrain_shader.code = """
		shader_type spatial;
		render_mode diffuse_burley, specular_disabled;
		uniform sampler2D tile_colors : source_color, filter_nearest, repeat_disable;
		void fragment() {
			vec2 grain_cell = floor(UV * vec2(1500.0, 1000.0));
			float grain = fract(sin(dot(grain_cell, vec2(12.9898, 78.233))) * 43758.5453);
			vec3 base = texture(tile_colors, UV).rgb;
			ALBEDO = base * mix(0.975, 1.025, grain);
			ROUGHNESS = 1.0;
		}
	"""
	_terrain_material.shader = terrain_shader
	_terrain.material_override = _terrain_material
	var marks_material := StandardMaterial3D.new()
	marks_material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	marks_material.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	marks_material.texture_filter = BaseMaterial3D.TEXTURE_FILTER_LINEAR
	marks_material.albedo_texture = ground_marks
	var marks := _mesh_instance(plane, _terrain.position + Vector3(0, 0.6, 0))
	marks.material_override = marks_material
	marks.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	add_child(_props)

	var outline_shader := Shader.new()
	outline_shader.code = """
		shader_type spatial;
		render_mode unshaded, cull_front, depth_test_disabled, depth_draw_never;
		void vertex() { VERTEX += NORMAL * 1.35; }
		void fragment() {
			ALBEDO = vec3(0.22, 0.76, 1.0);
			ALPHA = mix(0.13, 0.75, pow(1.0 - abs(dot(NORMAL, VIEW)), 2.6));
		}
	"""
	_outline = ShaderMaterial.new()
	_outline.shader = outline_shader
	_outline.render_priority = 2


func set_factions(alliances: Array) -> void:
	_factions = alliances.duplicate()
	for key in _structures.keys().duplicate():
		var model: MeshInstance3D = _structures[key]
		model.queue_free()
		_structures.erase(key)
	for id in _unit_groups.keys().duplicate():
		_unit_groups[id].queue_free()
		_unit_groups.erase(id)


## 座位号只做命令/归属；实际颜色取 seat -> faction 映射。
func _faction_index(owner: int) -> int:
	if owner >= 0 and owner < _factions.size():
		return int(_factions[owner])
	return owner


func set_camera(focus: Vector2, height: float) -> void:
	_camera.position = Vector3(focus.x, CAMERA_HEIGHT, focus.y + CAMERA_HEIGHT)
	_camera.size = height


func project(point: Vector2, height := 0.0) -> Vector2:
	return _camera.unproject_position(Vector3(point.x, height, point.y))


func pick_structure(point: Vector2) -> Dictionary:
	var origin := _camera.project_ray_origin(point)
	var end := origin + _camera.project_ray_normal(point) * _camera.far
	var query := PhysicsRayQueryParameters3D.create(origin, end, STRUCTURES)
	query.hit_back_faces = false
	var hit := get_world_3d().direct_space_state.intersect_ray(query)
	return hit.collider.get_meta("target") if hit.has("collider") else {}


func set_map(cols: int, rows: int, tiles: PackedByteArray) -> void:
	var colors := Image.create_empty(cols, rows, false, Image.FORMAT_RGB8)
	for old in _props.get_children():
		_props.remove_child(old)
		old.queue_free()
	_prop_batches.clear()
	var instances := {2: [], 3: [], 5: []}
	for row in rows:
		for col in cols:
			var kind := int(tiles[row * cols + col])
			var seed := (col * 97 + row * 173 + col * row * 19) % 101
			var tint: Color = GROUND_COLORS[clampi(kind, 0, GROUND_COLORS.size() - 1)]
			colors.set_pixel(col, row, tint * (0.975 + seed * 0.0005))
			if not instances.has(kind) or seed > [0, 0, 33, 13, 0, 60][kind]:
				continue
			var basis := Basis(Vector3.UP, seed * 0.61).scaled(Vector3.ONE * (0.55 + seed % 12 * 0.055))
			var center := Vector3(col * 20 + 6 + seed % 8, 0.0, row * 20 + 6 + (seed * 3) % 8)
			instances[kind].append(Transform3D(basis, center))
	_terrain_material.set_shader_parameter("tile_colors", ImageTexture.create_from_image(colors))
	for kind in instances:
		var transforms: Array = instances[kind]
		var batch := MultiMesh.new()
		batch.transform_format = MultiMesh.TRANSFORM_3D
		batch.use_colors = true
		batch.mesh = _models.get_model("tree" if kind == 2 else "rock", kind)
		batch.instance_count = transforms.size()
		var cells := PackedInt32Array()
		cells.resize(transforms.size())
		for i in transforms.size():
			var prop_transform: Transform3D = transforms[i]
			batch.set_instance_transform(i, prop_transform)
			var vision_x := int(prop_transform.origin.x / SnapshotParser.VISION_CELL)
			var vision_y := int(prop_transform.origin.z / SnapshotParser.VISION_CELL)
			cells[i] = vision_y * SnapshotParser.VISION_COLS + vision_x
		_prop_batches.append({"meshes": batch, "cells": cells})
		var prop := MultiMeshInstance3D.new()
		prop.multimesh = batch
		prop.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
		_props.add_child(prop)
	_tint_props()


func _tint_props() -> void:
	for entry in _prop_batches:
		var meshes: MultiMesh = entry.meshes
		var cells: PackedInt32Array = entry.cells
		for i in cells.size():
			var hidden := cells[i] < _vision.size() and _vision[cells[i]] == 0
			meshes.set_instance_color(i, Color("#5b6871") if hidden else Color.WHITE)


func sync_structures(snapshot: Dictionary, bases: Array, player: int) -> void:
	var vision: PackedByteArray = snapshot.get("prototype", {}).get("vision", PackedByteArray())
	if vision != _vision:
		_vision = vision
		_tint_props()
	var seen := {}
	_cover.clear()
	var hp: Array = snapshot.get("bases", [])
	var region := bool(snapshot.get("region_battle", false))
	for owner in mini(bases.size(), hp.size()):
		var alive := int(hp[owner]) > 0
		if alive or region:
			# 地区战被摧毁的基地保留残骸，用中立色表示已失效。
			_structure(seen, "base/%d" % owner, "base", 0, owner if alive else -1, bases[owner])
	var building_index := 0
	for building in snapshot.get("buildings", []):
		var owner := int(building.owner)
		var point := Vector2(building.x, building.y)
		var target := {"kind": 0, "index": building_index} if owner == player else {}
		_structure(seen, "building/%d/%d/%d" % [owner, building.x, building.y],
			"building", int(building.type), owner, point, target, int(building.get("progress", 100)))
		if owner == player:
			building_index += 1
	for tower in snapshot.get("towers", []):
		if int(tower.hp) <= 0:
			continue
		var owner := int(tower.owner)
		var tower_id := int(tower.id)
		var target := {"kind": 1, "index": tower_id} if owner == player else {}
		_structure(seen, "tower/%d/%d" % [owner, tower_id], "tower", int(tower.get("kind", 0)),
			owner, Vector2(tower.x, tower.y), target, int(tower.get("progress", 100)))
	for site in snapshot.get("nodes", []):
		var kind := int(site.kind)
		var point := Vector2(site.x, site.y)
		# Home outposts share the same position as the faction base.
		if kind == SnapshotParser.HOME_OUTPOST_KIND:
			continue
		_structure(seen, "site/%d/%d" % [site.x, site.y], "node", kind, int(site.owner), point)
		if kind == 3 or kind == SnapshotParser.REGION_OBJECTIVE_KIND:
			if int(site.get("core_hp", 0)) > 0:
				for side in [-1, 1]:
					_structure(seen, "garrison/%d/%d/%d" % [site.x, site.y, side],
						"tower", 0, -1, point + Vector2(side * 92, -45))
	for wall in snapshot.get("prototype", {}).get("walls", []):
		var key := "wall/%d" % int(wall.owner)
		var model := _structure(seen, key, "wall", 0, int(wall.owner), wall.center)
		model.rotation.y = 0.0 if wall.vertical else PI * 0.5
	for key in _structures.keys():
		if not seen.has(key):
			var old: Node3D = _structures[key]
			old.queue_free()
			_structures.erase(key)
	for model in _structures.values():
		if model.get_child_count() > 0:
			_cover.append(model.transform * model.mesh.get_aabb())
	var is_night := int(snapshot.get("day_phase", 0)) >= 55
	var storm := int(snapshot.get("prototype", {}).get("storm_left", 0)) > 0
	_light.light_energy = 0.52 if is_night or storm else 0.84
	_light.light_color = Color("#b8c9fa") if is_night or storm else Color("#fff0d8")


func _structure(seen: Dictionary, key: String, category: String, kind: int, owner: int,
		point: Vector2, target := {}, progress := 100) -> MeshInstance3D:
	seen[key] = true
	var mesh := _models.get_model(category, kind, _faction_index(owner))
	var model := _structures.get(key) as MeshInstance3D
	if model == null:
		model = _mesh_instance(mesh, Vector3.ZERO)
		_structures[key] = model
		var solid := StaticBody3D.new()
		solid.collision_layer = STRUCTURES
		solid.collision_mask = 0
		solid.add_child(CollisionShape3D.new())
		model.add_child(solid)
	var body := model.get_child(0) as StaticBody3D
	var collision := body.get_child(0) as CollisionShape3D
	if model.mesh != mesh or collision.shape == null:
		model.mesh = mesh
		var mesh_id := mesh.get_instance_id()
		if not _shapes.has(mesh_id):
			_shapes[mesh_id] = mesh.create_trimesh_shape()
		collision.shape = _shapes[mesh_id]
	model.position = Vector3(point.x, 0.0, point.y)
	model.scale.y = lerpf(0.24, 1.0, clampf(progress / 100.0, 0.0, 1.0))
	body.set_meta("target", target)
	return model


func sync_units(units: Array, squads: Dictionary) -> void:
	var seen := {}
	for unit in units:
		var id := int(unit.id)
		seen[id] = true
		var total := clampi(int(squads.get(id, {}).get("members", 1)), 1, FORMATION.size())
		var alive := clampi(ceili(float(unit.hp) * total / maxf(1.0, float(unit.max))), 0, total)
		var group := _unit_groups.get(id) as Node3D
		if group == null:
			group = Node3D.new()
			add_child(group)
			_unit_groups[id] = group
		var mesh := _models.get_model("unit", int(unit.type), _faction_index(int(unit.owner)))
		while group.get_child_count() < total:
			var part := MeshInstance3D.new()
			part.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
			group.add_child(part)
		for i in group.get_child_count():
			var part := group.get_child(i) as MeshInstance3D
			part.mesh = mesh
			part.visible = i < alive
			var offset: Vector2 = Vector2.ZERO if total == 1 or i >= total else FORMATION[i]
			part.position = Vector3(offset.x, 0, offset.y)
	for id in _unit_groups.keys():
		if not seen.has(id):
			_unit_groups[id].queue_free()
			_unit_groups.erase(id)


func pose_unit(id: int, point: Vector2, movement: Vector2, own: bool) -> bool:
	var group := _unit_groups.get(id) as Node3D
	if group == null:
		return false
	group.position = Vector3(point.x, 0.0, point.y)
	if movement.length_squared() > 0.25:
		group.rotation.y = atan2(-movement.x, -movement.y)
	if not own:
		return false
	var obscured := false
	for part: MeshInstance3D in group.get_children():
		if not part.visible:
			continue
		var chest := part.global_position + Vector3(0, 15, 0)
		var blocked := false
		for bounds in _cover:
			if bounds.intersects_segment(chest, chest + Vector3(0, 110, 110)) != null:
				blocked = true
				break
		part.material_overlay = _outline if blocked else null
		obscured = obscured or blocked
	return obscured


func _mesh_instance(mesh: Mesh, at: Vector3) -> MeshInstance3D:
	var instance := MeshInstance3D.new()
	instance.mesh = mesh
	instance.position = at
	add_child(instance)
	return instance
