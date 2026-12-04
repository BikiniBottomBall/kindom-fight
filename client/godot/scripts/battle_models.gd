extends RefCounted

const ALLOY := Color("#71848d")
const ARMOR := Color("#344653")
const STEEL := Color("#b0bdc3")
const LIGHT := Color("#c9f7fd")
const FACTIONS := [Color("#489dff"), Color("#ff665d"), Color("#5ee29a"), Color("#ffbe52")]
const NEUTRAL := Color("#c1a1ee")
const GUARD := Color("#d8d2c4")
const GUARD_INDEX := 4

var _models := {}
var _builder: SurfaceTool
var _material := StandardMaterial3D.new()


func _init() -> void:
	_material.vertex_color_use_as_albedo = true
	_material.roughness = 0.88


static func faction(owner: int) -> Color:
	if owner == GUARD_INDEX:
		return GUARD
	return FACTIONS[owner] if owner >= 0 and owner < FACTIONS.size() else NEUTRAL


func get_model(category: String, kind: int = 0, owner: int = -1) -> ArrayMesh:
	var id := Vector3i(["unit", "base", "building", "tower", "node", "tree", "rock", "wall"].find(category), kind, owner)
	if _models.has(id):
		return _models[id]
	_builder = SurfaceTool.new()
	_builder.begin(Mesh.PRIMITIVE_TRIANGLES)
	var accent := faction(owner)
	match category:
		"unit": _unit(kind, accent)
		"base": _base(accent)
		"building": _building(kind, accent)
		"tower": _tower(kind, accent)
		"node": _site(kind, accent)
		"tree": _tree()
		"rock": _rock(kind)
		"wall":
			_box(Vector3(18, 8, 259), Vector3(0, 4, 0), ARMOR)
			for i in range(-6, 7):
				_box(Vector3(16, 26, 18), Vector3(0, 13, i * 20), ALLOY)
				_box(Vector3(18, 4, 18), Vector3(0, 26, i * 20), accent)
	_builder.set_material(_material)
	var mesh := _builder.commit()
	_models[id] = mesh
	return mesh


func _part(mesh: PrimitiveMesh, at: Vector3, color: Color, rotation := Vector3.ZERO) -> void:
	var arrays := mesh.get_mesh_arrays()
	var vertices: PackedVector3Array = arrays[Mesh.ARRAY_VERTEX]
	var normals: PackedVector3Array = arrays[Mesh.ARRAY_NORMAL]
	var basis := Basis.from_euler(rotation)
	for index in arrays[Mesh.ARRAY_INDEX]:
		_builder.set_normal(basis * normals[index])
		_builder.set_color(color)
		_builder.add_vertex(basis * vertices[index] + at)


func _box(size: Vector3, at: Vector3, color: Color, rotation := Vector3.ZERO) -> void:
	var mesh := BoxMesh.new()
	mesh.size = size
	_part(mesh, at, color, rotation)


func _cylinder(bottom: float, top: float, height: float, at: Vector3, color: Color,
		sides := 6, rotation := Vector3.ZERO) -> void:
	var mesh := CylinderMesh.new()
	mesh.bottom_radius = bottom
	mesh.top_radius = top
	mesh.height = height
	mesh.radial_segments = sides
	mesh.rings = 0
	_part(mesh, at, color, rotation)


func _unit(kind: int, accent: Color) -> void:
	match kind:
		3:
			_box(Vector3(18, 9, 29), Vector3(0, 10, 3), ARMOR, Vector3(-0.18, 0, 0))
			for side in [-1, 1]:
				_box(Vector3(5, 6, 23), Vector3(9 * side, 7, 3), ALLOY)
			_box(Vector3(13, 12, 14), Vector3(0, 19, 2), accent)
			_cylinder(5, 4, 7, Vector3(0, 28, 0), STEEL)
			_box(Vector3(3, 3, 30), Vector3(9, 18, -9), LIGHT)
		5, 6, 8, 9, 10, 11:
			for side in [-1, 1]:
				_box(Vector3(7, 10, 28), Vector3(11 * side, 6, 0), ARMOR)
			_box(Vector3(22, 10, 23), Vector3(0, 14, 0), accent)
			if kind == 8:
				_box(Vector3(21, 13, 8), Vector3(0, 13, -13), STEEL, Vector3(0.3, 0, 0))
			elif kind == 9 or kind == 10:
				_box(Vector3(24, 3, 5), Vector3(0, 20, -9), STEEL)
				_box(Vector3(4, 5, 25), Vector3(0, 20, -5), ALLOY)
			else:
				_cylinder(4, 4, 22, Vector3(0, 20, -8), STEEL, 6, Vector3(PI / 2, 0, 0))
		_:
			_box(Vector3(13, 13, 9), Vector3(0, 16, 0), accent)
			for side in [-1, 1]:
				_box(Vector3(4, 10, 5), Vector3(4 * side, 6, 0), ARMOR)
			_cylinder(5, 4, 6, Vector3(0, 25, 0), STEEL)
			match kind:
				1:
					_box(Vector3(2.4, 24, 2.4), Vector3(8, 15, -4), ALLOY, Vector3(0.5, 0, 0))
					_cylinder(2.5, 0, 8, Vector3(8, 29, 3), LIGHT)
				2:
					_box(Vector3(14, 15, 4), Vector3(-8, 13, -8), accent.lightened(0.36), Vector3(0, 0.24, 0))
				4:
					_box(Vector3(19, 2.6, 4), Vector3(0, 17, -9), LIGHT)
					_box(Vector3(3, 3, 14), Vector3(0, 18, -8), ARMOR)
				7:
					_box(Vector3(16, 8, 5), Vector3(0, 17, 7), Color("#eabb5b"))
				_:
					_box(Vector3(4, 4, 14), Vector3(8, 16, -4), STEEL)


func _base(accent: Color) -> void:
	_cylinder(65, 60, 9, Vector3(0, 4.5, 0), ARMOR, 8)
	_cylinder(50, 39, 24, Vector3(0, 20, 0), ALLOY, 8)
	_cylinder(37, 37, 7, Vector3(0, 35, 0), accent, 8)
	_cylinder(24, 16, 28, Vector3(0, 51, 0), STEEL, 8)
	_cylinder(16, 8, 7, Vector3(0, 68, 0), accent.lightened(0.5), 8)
	for x in [-34, 34]:
		_box(Vector3(18, 26, 32), Vector3(x, 17, 28), ARMOR)
		_box(Vector3(15, 3, 26), Vector3(x, 31, 28), accent)


func _building(kind: int, accent: Color) -> void:
	_box(Vector3(70, 5, 64), Vector3(0, 2.5, 0), ARMOR)
	_box(Vector3(62, 4, 51), Vector3(0, 7, 0), accent)
	match kind:
		0:
			for x in [-17, 17]:
				_box(Vector3(27, 23, 40), Vector3(x, 16, 0), Color("#bf8b55"))
				_box(Vector3(22, 4, 35), Vector3(x, 30, 0), STEEL)
		1:
			_cylinder(21, 16, 29, Vector3(0, 20, 0), ALLOY, 8)
			_cylinder(15, 10, 14, Vector3(0, 39, 0), Color("#6bdeed"))
		2:
			_box(Vector3(49, 23, 45), Vector3(0, 16, 0), ALLOY)
			_box(Vector3(50, 7, 45), Vector3(0, 30, 0), accent)
			_box(Vector3(21, 16, 4), Vector3(0, 13, 23), ARMOR)
		3:
			_box(Vector3(43, 23, 43), Vector3(0, 16, 0), STEEL)
			_cylinder(13, 4, 25, Vector3(0, 37, 0), Color("#b992ee"))
		_:
			_box(Vector3(48, 20, 36), Vector3(0, 14, 0), ALLOY)
			_box(Vector3(9, 21, 9), Vector3(14, 27, -8), Color("#c5ae69"))


func _tower(kind: int, accent: Color) -> void:
	_box(Vector3(47, 6, 47), Vector3(0, 3, 0), ARMOR)
	_cylinder(19, 13, 37, Vector3(0, 22, 0), ALLOY)
	_cylinder(16, 16, 5, Vector3(0, 41, 0), accent)
	var caps := [STEEL, Color("#ffc675"), Color("#9ee5ff"), Color("#c792ea"),
		Color("#ff9c91"), Color("#c5ae69")]
	var cap: Color = caps[clampi(kind, 0, caps.size() - 1)]
	_box(Vector3(25, 12, 24), Vector3(0, 49, 0), cap)
	_box(Vector3(7, 7, 27), Vector3(0, 48, -13), ARMOR)
	match kind:
		1:
			# 资源塔：金色顶饰
			_cylinder(7, 0, 14, Vector3(0, 59, 0), Color("#ffe2a7"), 4)
		2, 4:
			# 进化/英雄塔：更高尖顶
			_cylinder(9, 0, 18, Vector3(0, 61, 0), cap.lightened(0.3), 6)
		3:
			# 法师塔：悬浮法球
			_cylinder(6, 3, 4, Vector3(0, 60, 0), Color("#e4d2ff"), 6)
			_cylinder(4, 0, 12, Vector3(0, 66, 0), Color("#c792ea"), 4)


func _site(kind: int, accent: Color) -> void:
	if kind == 1:
		_large_site(accent)
		return
	# 小资源点：矮而宽的基座 + 三根短碑，45° 下是扁平的簇状轮廓。
	_cylinder(30, 27, 5, Vector3(0, 2.5, 0), ARMOR, 8)
	_cylinder(21, 18, 4, Vector3(0, 7, 0), accent.darkened(0.28), 6)
	var heights: Array[float] = [12.0, 18.0, 10.0]
	for index in 3:
		var angle := PI * 0.5 + TAU * float(index) / 3.0
		var height := heights[index]
		var at := Vector3(cos(angle) * 12.0, 9.0 + height * 0.5, sin(angle) * 12.0)
		_cylinder(5.4, 4.4, 2.0, at - Vector3(0, height * 0.5 - 1.0, 0), STEEL, 4)
		_cylinder(4.0, 1.4, height, at, accent.lightened(0.18), 4)
	_cylinder(3.2, 0.0, 7, Vector3(0, 18.5, 0), LIGHT, 4)


# 大资源点：宽台基、四根立柱和一柄高塔冠，轮廓比小点高一倍以上。
func _large_site(accent: Color) -> void:
	_cylinder(43, 39, 5, Vector3(0, 2.5, 0), ARMOR, 8)
	_cylinder(34, 29, 7, Vector3(0, 8.5, 0), ALLOY, 8)
	for index in 4:
		var angle := TAU * float(index) / 4.0 + PI * 0.25
		var at := Vector3(cos(angle) * 23.0, 15.0, sin(angle) * 23.0)
		_box(Vector3(7, 28, 7), at, STEEL, Vector3(0, -angle, 0))
		_box(Vector3(8.5, 3, 8.5), at + Vector3(0, 15, 0), accent, Vector3(0, -angle, 0))
	_cylinder(15, 11, 52, Vector3(0, 36, 0), ALLOY, 6)
	_cylinder(12, 8, 24, Vector3(0, 74, 0), accent, 6)
	_cylinder(18, 13, 3.4, Vector3(0, 88, 0), accent.lightened(0.25), 6)
	_cylinder(6.5, 0.0, 14, Vector3(0, 96, 0), LIGHT, 4)


func _tree() -> void:
	_cylinder(2.2, 1.4, 15, Vector3(0, 7.5, 0), Color("#63513f"), 4)
	_cylinder(10, 0.6, 18, Vector3(0, 17, 0), Color("#355d48"), 5)
	_cylinder(7.7, 0, 16, Vector3(0, 24, 0), Color("#588469"), 5)


func _rock(kind: int) -> void:
	var hill := kind == 3
	var color := Color("#686253") if hill else Color("#65757c")
	_cylinder(13, 7, 9 if hill else 16, Vector3(0, 4, 0), color, 5, Vector3(0.24, 0, 0.18))
