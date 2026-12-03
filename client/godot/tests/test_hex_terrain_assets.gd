# 地形 GLB 资产回归：8 类模型都能解析、有真实网格/材质，并满足
# 尖顶六边形（Godot XZ、半径 1、格心原点、底部贴 y=0）的导入约定。
# 另外验证战场层每种 GLB 只解析一次、按地形批渲染，rotation 0..5 进入实例变换。
extends SceneTree

const GLB_DIR := "res://assets/hex_terrain"
const MODELS := ["plain", "forest", "highland", "rock", "river", "lake", "bridge", "ford"]
const MIN_HEIGHT := {
	"plain": 0.02, "forest": 0.55, "highland": 0.30, "rock": 0.45,
	"river": 0.03, "lake": 0.04, "bridge": 0.20, "ford": 0.02,
}
const Battlefield = preload("res://scripts/hex_battlefield.gd")
const HexWire = preload("res://scripts/hex_wire.gd")
const HexRules = preload("res://scripts/hex_rules.gd")
const Fixture = preload("res://tests/hex_fixture.gd")

var _passed := 0
var _failed := 0


func _initialize() -> void:
	print("运行 hex 地形 GLB 资产测试")
	_run()
	print("\n%d 通过 / %d 失败" % [_passed, _failed])
	quit(1 if _failed > 0 else 0)


func _run() -> void:
	for name in MODELS:
		_check_model(name)
	_check_battlefield()


func _check_battlefield() -> void:
	var parsed := HexWire.parse_map(Fixture.map_bytes())
	_ok(bool(parsed.ok), "战场夹具地图可解析")
	var battle = Battlefield.new()
	root.add_child(battle)
	battle.set_map(parsed)
	_eq(battle._terrain_cache.size(), 8, "八种地形各解析一次并缓存")
	var first := {}
	for kind in range(8):
		var mesh: ArrayMesh = battle._terrain_mesh(kind)
		_ok(mesh != null, "地形 %d 合并出网格" % kind)
		if mesh == null:
			continue
		_eq(mesh.get_surface_count(), 1, "地形 %d 合并为单表面批渲染" % kind)
		_ok(mesh.surface_get_arrays(0)[Mesh.ARRAY_VERTEX].size() > 60,
			"地形 %d 顶点来自 GLB" % kind)
		first[kind] = mesh
	for kind in range(8):
		_ok(battle._terrain_mesh(kind) == first[kind], "地形 %d 复用缓存" % kind)
	var batches := []
	for child in battle._terrain_root.get_children():
		if child is MultiMeshInstance3D:
			batches.append(child)
	_eq(batches.size(), 8, "每种地形一个 MultiMesh 批次")
	var total := 0
	for batch: MultiMeshInstance3D in batches:
		total += batch.multimesh.instance_count
	_eq(total, 33 * 25, "825 格全部进入地形批渲染")
	var bridge_basis := battle.terrain_instance_transform(Vector2i(12, 18)).basis
	var ford_basis := battle.terrain_instance_transform(Vector2i(13, 18)).basis
	_ok(bridge_basis.x.x > 0.0,
		"桥 rotation 0 保持默认朝向（x=%.2f）" % bridge_basis.x.x)
	_ok(ford_basis.x.x < 0.0,
		"浅滩 rotation 3 绕 +Y 旋转 180°（x=%.2f）" % ford_basis.x.x)
	_ok(battle.surface_height_at(9, 18) > battle.surface_height_at(6, 18),
		"高地可站立面高于平地")
	_ok(battle.surface_height_at(12, 18) > battle.surface_height_at(6, 18),
		"桥面高于平地")
	var fallback: ArrayMesh = battle._fallback_terrain(3)
	var box: AABB = fallback.get_aabb()
	_ok(is_equal_approx(box.size.x, sqrt(3.0)) and absf(box.size.x - sqrt(3.0)) < 0.01,
		"fallback 网格按模型单位半径 1，不再二次缩放（x=%.3f）" % box.size.x)
	_ok(absf(box.size.y - 0.47) < 0.01,
		"fallback 高度沿用模型单位（y=%.3f）" % box.size.y)
	battle.free()


func _check_model(name: String) -> void:
	var path := "%s/%s.glb" % [GLB_DIR, name]
	var absolute := ProjectSettings.globalize_path(path)
	_ok(FileAccess.file_exists(absolute), "%s.glb 存在" % name)
	if not FileAccess.file_exists(absolute):
		return
	var document := GLTFDocument.new()
	var state := GLTFState.new()
	var error := document.append_from_file(absolute, state)
	_ok(error == OK, "%s.glb 由 Godot GLTF 解析成功（err=%d）" % [name, error])
	if error != OK:
		return
	var scene := document.generate_scene(state)
	_ok(scene != null, "%s.glb 生成场景" % name)
	if scene == null:
		return
	var mesh_count := 0
	var vertex_count := 0
	var material_count := 0
	for node in _meshes(scene):
		mesh_count += 1
		var mesh: ArrayMesh = node.mesh
		for surface in mesh.get_surface_count():
			vertex_count += mesh.surface_get_arrays(surface)[Mesh.ARRAY_VERTEX].size()
			if mesh.surface_get_material(surface) != null:
				material_count += 1
	_ok(mesh_count > 0, "%s 有 MeshInstance3D" % name)
	_ok(vertex_count > 60, "%s 是实际低模网格（%d 顶点）" % [name, vertex_count])
	_ok(material_count > 0, "%s 带材质（%d 个表面材质）" % [name, material_count])

	var box := _bounds(scene)
	_ok(box.size.y > float(MIN_HEIGHT[name]),
		"%s 有体积高度 %.3f" % [name, box.size.y])
	_ok(box.position.y > -0.03 and box.position.y < 0.10,
		"%s 底部对齐 y=0（min=%.3f）" % [name, box.position.y])
	_ok(absf(box.get_center().x) < 0.08 and absf(box.get_center().z) < 0.08,
		"%s 原点在格心（center=%s）" % [name, str(box.get_center())])
	_ok(box.size.z > 1.70 and box.size.z > box.size.x,
		"%s 尖顶六边形朝 Z（z=%.3f > x=%.3f）" % [name, box.size.z, box.size.x])
	_ok(box.size.x < 2.05 and box.size.z < 2.20,
		"%s 外接半径不超过 1（x=%.3f z=%.3f）" % [name, box.size.x, box.size.z])
	scene.free()


func _meshes(node: Node) -> Array:
	var out := []
	if node is MeshInstance3D and node.mesh != null:
		out.append(node)
	for child in node.get_children():
		out.append_array(_meshes(child))
	return out


func _bounds(root: Node) -> AABB:
	# _accumulate 用数组传可变状态。
	var result: Array = [AABB(), false]
	_accumulate(root, Transform3D.IDENTITY, result)
	return result[0] if bool(result[1]) else AABB()


func _accumulate(node: Node, xform: Transform3D, state: Array) -> void:
	var local := xform
	if node is Node3D:
		local = xform * (node as Node3D).transform
	if node is MeshInstance3D and node.mesh != null:
		var transformed: AABB = local * node.mesh.get_aabb()
		if bool(state[1]):
			state[0] = (state[0] as AABB).merge(transformed)
		else:
			state[0] = transformed
			state[1] = true
	for child in node.get_children():
		_accumulate(child, local, state)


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
