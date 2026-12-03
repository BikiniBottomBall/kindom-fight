# 六角地形首套模型：8 类可编辑低模 + GLB 导出 + 45° 预览。
#
# 用法（无窗口，不改用户场景）：
#   blender.exe --background --python art/terrain/generate_hex_terrain.py
#
# 坐标约定：Blender XY 平面 = Godot XZ；尖顶朝 ±Y（导出后 ±Z），
# 外接圆半径 1，原点在格中心，最低点 z=0（导出后 Godot y=0）。
import math
import os
import sys
import tempfile

import bmesh
import bpy
from mathutils import Euler, Vector

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
ASSET_DIR = os.path.join(ROOT, "client", "godot", "assets", "hex_terrain")
BLEND_PATH = os.path.join(HERE, "hex_terrain.blend")
PREVIEW_PATH = os.path.join(tempfile.gettempdir(), "hex_terrain_45_preview.png")
HEX_ANGLE0 = math.pi * 0.5  # 尖顶：顶点在 ±Y。


def srgb(hex_text):
    text = hex_text.lstrip("#")
    values = [int(text[i:i + 2], 16) / 255.0 for i in (0, 2, 4)]
    return tuple(v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4
                 for v in values) + (1.0,)


_MATERIALS = {}


def material(name, hex_text, roughness=0.88):
    if name in _MATERIALS:
        return _MATERIALS[name]
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    mat.use_backface_culling = False
    mat.roughness = roughness
    principled = mat.node_tree.nodes.get("Principled BSDF")
    principled.inputs["Base Color"].default_value = srgb(hex_text)
    principled.inputs["Roughness"].default_value = roughness
    principled.inputs["Metallic"].default_value = 0.0
    _MATERIALS[name] = mat
    return mat


class Builder:
    def __init__(self):
        self.vertices = []
        self.faces = []  # (indices, material)

    def vert(self, x, y, z):
        self.vertices.append((x, y, z))
        return len(self.vertices) - 1

    def face(self, indices, mat):
        self.faces.append((list(indices), mat))

    def add_prism(self, polygon, z0, z1, mat):
        bottom = [self.vert(x, y, z0) for x, y in polygon]
        top = [self.vert(x, y, z1) for x, y in polygon]
        self.face(list(reversed(bottom)), mat)
        self.face(top, mat)
        count = len(polygon)
        for i in range(count):
            j = (i + 1) % count
            self.face([bottom[i], bottom[j], top[j], top[i]], mat)

    def add_hex(self, radius, z0, z1, mat, cx=0.0, cy=0.0, angle=HEX_ANGLE0):
        points = [(cx + radius * math.cos(angle + math.pi / 3.0 * i),
                   cy + radius * math.sin(angle + math.pi / 3.0 * i)) for i in range(6)]
        self.add_prism(points, z0, z1, mat)

    def add_hex_ring(self, outer, inner, z0, z1, mat):
        outer_pts = [(outer * math.cos(HEX_ANGLE0 + math.pi / 3.0 * i),
                      outer * math.sin(HEX_ANGLE0 + math.pi / 3.0 * i)) for i in range(6)]
        inner_pts = [(inner * math.cos(HEX_ANGLE0 + math.pi / 3.0 * i),
                      inner * math.sin(HEX_ANGLE0 + math.pi / 3.0 * i)) for i in range(6)]
        ob = [self.vert(x, y, z0) for x, y in outer_pts]
        ot = [self.vert(x, y, z1) for x, y in outer_pts]
        ib = [self.vert(x, y, z0) for x, y in inner_pts]
        it = [self.vert(x, y, z1) for x, y in inner_pts]
        for i in range(6):
            j = (i + 1) % 6
            self.face([ot[i], ot[j], it[j], it[i]], mat)
            self.face([ob[j], ob[i], ib[i], ib[j]], mat)
            self.face([ob[i], ob[j], ot[j], ot[i]], mat)
            self.face([ib[j], ib[i], it[i], it[j]], mat)

    def add_cylinder(self, r0, r1, z0, z1, mat, cx=0.0, cy=0.0, sides=6, angle=0.0):
        bottom = []
        for i in range(sides):
            a = angle + math.tau * i / sides
            bottom.append(self.vert(cx + r0 * math.cos(a), cy + r0 * math.sin(a), z0))
        if r1 <= 0.0:
            apex = self.vert(cx, cy, z1)
            self.face(list(reversed(bottom)), mat)
            for i in range(sides):
                j = (i + 1) % sides
                self.face([bottom[i], bottom[j], apex], mat)
            return
        top = []
        for i in range(sides):
            a = angle + math.tau * i / sides
            top.append(self.vert(cx + r1 * math.cos(a), cy + r1 * math.sin(a), z1))
        if r0 > 0.0:
            self.face(list(reversed(bottom)), mat)
        self.face(top, mat)
        for i in range(sides):
            j = (i + 1) % sides
            self.face([bottom[i], bottom[j], top[j], top[i]], mat)

    def add_box(self, size, center, mat, rotation=(0.0, 0.0, 0.0)):
        cx, cy, cz = center
        sx, sy, sz = (size[0] * 0.5, size[1] * 0.5, size[2] * 0.5)
        basis = Euler(rotation, "XYZ").to_matrix()
        corners = []
        for xs, ys, zs in ((-1, -1, -1), (1, -1, -1), (1, 1, -1), (-1, 1, -1),
                           (-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)):
            local = basis @ Vector((xs * sx, ys * sy, zs * sz))
            corners.append(self.vert(cx + local.x, cy + local.y, cz + local.z))
        self.face([corners[3], corners[2], corners[1], corners[0]], mat)
        self.face([corners[4], corners[5], corners[6], corners[7]], mat)
        for a, b in ((0, 1), (1, 2), (2, 3), (3, 0)):
            self.face([corners[a], corners[b], corners[4 + b], corners[4 + a]], mat)

    def add_shard(self, cx, cy, radius, height, mat, lean=(0.0, 0.0), spin=0.0):
        sides = 5
        bottom = []
        top = []
        for i in range(sides):
            a = spin + math.tau * i / sides
            jitter = 1.0 + 0.18 * math.sin(i * 2.7 + radius * 11.0)
            bottom.append(self.vert(cx + radius * jitter * math.cos(a),
                                    cy + radius * jitter * math.sin(a), 0.0))
        for i in range(sides):
            a = spin + 0.35 + math.tau * i / sides
            top.append(self.vert(cx + lean[0] + radius * 0.46 * math.cos(a),
                                 cy + lean[1] + radius * 0.46 * math.sin(a), height))
        self.face(list(reversed(bottom)), mat)
        self.face(top, mat)
        for i in range(sides):
            j = (i + 1) % sides
            self.face([bottom[i], bottom[j], top[j], top[i]], mat)

    def build(self, name):
        mesh = bpy.data.meshes.new(name)
        bm = bmesh.new()
        verts = [bm.verts.new(co) for co in self.vertices]
        bm.verts.ensure_lookup_table()
        order = []
        index_of = {}
        for mat in [m for _, m in self.faces]:
            if mat.name not in index_of:
                index_of[mat.name] = len(order)
                order.append(mat)
        for indices, mat in self.faces:
            unique = []
            for index in indices:
                if index not in unique:
                    unique.append(index)
            if len(unique) < 3:
                continue
            try:
                face = bm.faces.new([verts[index] for index in unique])
            except ValueError:
                continue
            face.material_index = index_of[mat.name]
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
        bm.to_mesh(mesh)
        bm.free()
        for mat in order:
            mesh.materials.append(mat)
        for polygon in mesh.polygons:
            polygon.use_smooth = False
        mesh.validate()
        return mesh


def grass_base(b, top=0.06):
    b.add_hex(1.0, 0.0, 0.04, material("earth_dark", "#5b4a38"))
    b.add_hex(0.965, 0.04, top, material("grass", "#6f9257"))


def earth_base(b, top=0.06):
    b.add_hex(1.0, 0.0, 0.04, material("earth_dark", "#5b4a38"))
    b.add_hex(0.965, 0.04, top, material("earth", "#7a6248"))


def build_plain(b):
    grass_base(b, 0.07)
    stone = material("stone", "#8c9089")
    grass = material("grass_light", "#86a866")
    for x, y, r, h in ((-0.42, 0.34, 0.045, 0.12), (0.48, -0.22, 0.055, 0.08),
                       (0.18, 0.52, 0.035, 0.10)):
        b.add_shard(x, y, r, h, stone, spin=0.8)
    for x, y in ((-0.18, -0.42), (0.30, 0.38), (-0.52, -0.10), (0.56, 0.12)):
        b.add_cylinder(0.045, 0.0, 0.07, 0.20, grass, x, y, sides=4)


def build_forest(b):
    grass_base(b, 0.06)
    trunk = material("wood_dark", "#5f3f28")
    leaf_dark = material("leaf_dark", "#38623f")
    leaf = material("leaf", "#4f7f4a")
    leaf_light = material("leaf_light", "#6a9958")
    trees = [
        (-0.50, -0.34, 0.46, 0.20), (-0.20, 0.55, 0.36, 0.17),
        (0.28, 0.50, 0.58, 0.22), (0.56, -0.10, 0.42, 0.19),
        (0.12, -0.55, 0.30, 0.15), (-0.44, 0.28, 0.25, 0.14),
        (0.62, 0.30, 0.34, 0.16),
    ]
    for index, (x, y, trunk_h, crown) in enumerate(trees):
        b.add_cylinder(0.040, 0.028, 0.06, 0.06 + trunk_h, trunk, x, y, sides=5)
        base_z = 0.06 + trunk_h * 0.55
        top_z = 0.06 + trunk_h + crown * 2.2
        b.add_cylinder(crown, 0.0, base_z, top_z, leaf_dark if index % 2 else leaf,
                       x, y, sides=6)
        b.add_cylinder(crown * 0.66, 0.0, base_z + crown * 0.55,
                       top_z + crown * 0.75, leaf_light if index % 3 == 0 else leaf,
                       x, y, sides=5)


def build_highland(b):
    earth_base(b, 0.06)
    rock = material("rock", "#6f7774")
    rock_dark = material("rock_dark", "#565d5b")
    top = material("highland_grass", "#8a9a5b")
    b.add_hex(0.90, 0.04, 0.14, rock_dark)
    b.add_hex(0.72, 0.14, 0.30, rock)
    b.add_hex(0.50, 0.30, 0.44, top)
    b.add_hex(0.42, 0.44, 0.47, top)
    stone = material("stone", "#8c9089")
    for i in range(6):
        a = math.tau * i / 6.0 + 0.3
        x = 0.82 * math.cos(a)
        y = 0.82 * math.sin(a)
        b.add_box((0.10, 0.16, 0.05), (x, y, 0.10), stone, (0.0, 0.0, a))
    for x, y in ((-0.32, 0.30), (0.34, -0.28)):
        b.add_cylinder(0.05, 0.0, 0.47, 0.60, material("grass_light", "#86a866"),
                       x, y, sides=4)


def build_rock(b):
    earth_base(b, 0.05)
    rock = material("rock", "#6f7774")
    rock_dark = material("rock_dark", "#565d5b")
    stone = material("stone", "#8c9089")
    shards = [
        (-0.40, -0.18, 0.22, 0.82, (-0.08, 0.06)),
        (0.30, -0.34, 0.20, 0.62, (0.06, 0.04)),
        (0.44, 0.25, 0.17, 0.95, (0.04, -0.10)),
        (-0.18, 0.44, 0.15, 0.52, (-0.03, -0.04)),
        (-0.54, 0.30, 0.12, 0.38, (0.02, 0.02)),
        (0.05, 0.05, 0.13, 0.30, (0.0, 0.0)),
    ]
    for index, (x, y, radius, height, lean) in enumerate(shards):
        b.add_shard(x, y, radius, height, rock if index % 2 else rock_dark,
                    lean=lean, spin=index * 0.7)
    for x, y in ((-0.62, -0.34), (0.55, 0.48), (0.10, -0.58), (-0.28, 0.62)):
        b.add_shard(x, y, 0.075, 0.16, stone, spin=1.1)


def _river_banks(b, bank_top=0.16, water_top=0.09, water_half=0.24):
    earth_dark = material("earth_dark", "#5b4a38")
    earth = material("earth", "#7a6248")
    grass = material("grass", "#6f9257")
    water = material("water", "#4e9aa8")
    top_poly = [(-0.866, water_half), (-0.866, 0.5), (0.0, 1.0),
                (0.866, 0.5), (0.866, water_half)]
    bottom_poly = [(0.866, -water_half), (0.866, -0.5), (0.0, -1.0),
                   (-0.866, -0.5), (-0.866, -water_half)]
    for poly in (top_poly, bottom_poly):
        b.add_prism(poly, 0.0, bank_top - 0.04, earth)
        b.add_prism(poly, bank_top - 0.04, bank_top, grass)
    bed = [(-0.866, water_half), (0.866, water_half),
           (0.866, -water_half), (-0.866, -water_half)]
    b.add_prism(bed, 0.0, 0.02, earth_dark)
    b.add_prism(bed, 0.02, water_top, water)
    return water_top


def build_river(b):
    _river_banks(b, 0.16, 0.09, 0.24)
    water_light = material("water_light", "#8fd3cf")
    for y in (-0.10, 0.06):
        b.add_box((1.40, 0.035, 0.012), (0.0, y, 0.096), water_light, (0.0, 0.0, 0.0))
    stone = material("stone", "#8c9089")
    for x, y in ((-0.55, 0.40), (0.42, -0.42), (0.16, 0.46), (-0.30, -0.44)):
        b.add_shard(x, y, 0.06, 0.10, stone, spin=0.5)


def build_lake(b):
    sand = material("sand", "#c2ac7a")
    shallow = material("water_shallow", "#5fb0b8")
    deep = material("water_deep", "#2f6d8c")
    b.add_hex(1.0, 0.0, 0.05, material("earth_dark", "#5b4a38"))
    b.add_hex_ring(1.0, 0.80, 0.05, 0.16, sand)
    b.add_hex_ring(0.80, 0.46, 0.05, 0.12, shallow)
    b.add_hex(0.46, 0.05, 0.09, deep)
    b.add_hex(0.20, 0.05, 0.105, material("water_deep_light", "#3d86a6"))
    light = material("water_light", "#8fd3cf")
    for x, y, length in ((-0.34, 0.22, 0.26), (0.30, -0.18, 0.22), (0.02, 0.38, 0.18)):
        b.add_box((length, 0.022, 0.008), (x, y, 0.126), light, (0.0, 0.0, 0.4))


def build_bridge(b):
    _river_banks(b, 0.16, 0.075, 0.26)
    wood = material("wood", "#8a5a36")
    wood_dark = material("wood_dark", "#5f3f28")
    stone = material("stone", "#8c9089")
    for x in (-0.16, 0.16):
        b.add_box((0.055, 1.24, 0.06), (x, 0.0, 0.30), wood_dark)
    for index in range(9):
        y = -0.52 + index * 0.13
        b.add_box((0.30, 0.10, 0.035), (0.0, y, 0.345),
                  wood if index % 2 else material("wood_light", "#a06b42"))
    for x in (-0.19, 0.19):
        for y in (-0.55, 0.0, 0.55):
            b.add_box((0.045, 0.045, 0.30), (x, y, 0.50), wood_dark)
        b.add_box((0.035, 1.18, 0.035), (x, 0.0, 0.62), wood)
    for x in (-0.13, 0.13):
        for y in (-0.30, 0.30):
            b.add_cylinder(0.045, 0.045, 0.03, 0.30, stone, x, y, sides=6)
    b.add_box((0.20, 1.30, 0.035), (0.0, 0.0, 0.265), wood_dark)


def build_ford(b):
    _river_banks(b, 0.12, 0.065, 0.30)
    water_light = material("water_light", "#8fd3cf")
    b.add_prism([(-0.866, 0.14), (0.866, 0.14), (0.866, -0.14), (-0.866, -0.14)],
                0.065, 0.075, water_light)
    # 横跨水面的浅滩沙路，给渡河方向一条连续可读的路线。
    b.add_prism([(-0.11, -0.56), (0.11, -0.56), (0.11, 0.56), (-0.11, 0.56)],
                0.065, 0.079, material("sand_wet", "#b8a878"))
    stone = material("stone", "#8c9089")
    stone_light = material("stone_light", "#b9bcb1")
    for index, y in enumerate((-0.36, -0.18, 0.0, 0.18, 0.36)):
        x = 0.035 if index % 2 else -0.035
        b.add_cylinder(0.105, 0.088, 0.01, 0.105, stone, x, y, sides=6)
        b.add_cylinder(0.078, 0.064, 0.105, 0.130, stone_light, x, y, sides=5)


BUILDERS = [
    ("plain", build_plain),
    ("forest", build_forest),
    ("highland", build_highland),
    ("rock", build_rock),
    ("river", build_river),
    ("lake", build_lake),
    ("bridge", build_bridge),
    ("ford", build_ford),
]


def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def arrange_and_light(tiles):
    scene = bpy.context.scene
    columns = 4
    rows = 2
    spacing = 2.6
    for index, obj in enumerate(tiles):
        column = index % columns
        row = index // columns
        obj.location = (column * spacing, row * spacing, 0.0)
        obj.rotation_euler = (0.0, 0.0, 0.0)

    center = Vector(((columns - 1) * spacing * 0.5,
                     (rows - 1) * spacing * 0.5, 0.05))
    camera_data = bpy.data.cameras.new("PREVIEW_camera")
    camera_data.type = "ORTHO"
    camera_data.ortho_scale = 13.5
    camera = bpy.data.objects.new("PREVIEW_camera", camera_data)
    # 水平偏移长度 sqrt(7.6² + 7.6²) = 10.75，与竖直偏移相等 → 真 45° 俯角。
    camera.location = center + Vector((7.6, -7.6, 10.75))
    direction = center - camera.location
    camera.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()
    bpy.context.collection.objects.link(camera)
    scene.camera = camera

    sun_data = bpy.data.lights.new("PREVIEW_sun", type="SUN")
    sun_data.energy = 3.2
    sun_data.angle = 0.18
    sun = bpy.data.objects.new("PREVIEW_sun", sun_data)
    sun.rotation_euler = Euler((math.radians(42), 0.0, math.radians(-38)), "XYZ")
    bpy.context.collection.objects.link(sun)

    fill_data = bpy.data.lights.new("PREVIEW_fill", type="AREA")
    fill_data.energy = 350.0
    fill_data.size = 16.0
    fill = bpy.data.objects.new("PREVIEW_fill", fill_data)
    fill.location = center + Vector((-6.0, 6.0, 12.0))
    fill.rotation_euler = (math.radians(35), 0.0, math.radians(45))
    bpy.context.collection.objects.link(fill)

    ground_material = material("preview_ground", "#293239", 1.0)
    ground = bpy.data.meshes.new("PREVIEW_ground")
    plane = bpy.data.objects.new("PREVIEW_ground", ground)
    bpy.context.collection.objects.link(plane)
    half = 16.0
    ground.from_pydata([(-half, -half, -0.02), (half, -half, -0.02),
                        (half, half, -0.02), (-half, half, -0.02)],
                       [], [(0, 1, 2, 3)])
    ground.materials.append(ground_material)

    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 32
    scene.cycles.use_denoising = False
    scene.render.resolution_x = 1600
    scene.render.resolution_y = 900
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = False
    scene.render.image_settings.file_format = "PNG"
    scene.world = bpy.data.worlds.new("PREVIEW_world")
    scene.world.use_nodes = True
    background = scene.world.node_tree.nodes.get("Background")
    background.inputs["Color"].default_value = (0.035, 0.05, 0.065, 1.0)
    background.inputs["Strength"].default_value = 0.55


def export_tiles(tiles):
    os.makedirs(ASSET_DIR, exist_ok=True)
    supported = set(bpy.ops.export_scene.gltf.get_rna_type().properties.keys())
    for obj in tiles:
        saved_location = obj.location.copy()
        obj.location = (0.0, 0.0, 0.0)
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        target = os.path.join(ASSET_DIR, obj.name.replace("hex_", "") + ".glb")
        options = {
            "filepath": target,
            "export_format": "GLB",
            "use_selection": True,
            "export_yup": True,
            "export_apply": True,
            "export_materials": "EXPORT",
            "export_cameras": False,
            "export_lights": False,
        }
        options = {key: value for key, value in options.items() if key in supported}
        bpy.ops.export_scene.gltf(**options)
        obj.location = saved_location
        print("[terrain] GLB %s" % target)


def main():
    reset_scene()
    os.makedirs(ASSET_DIR, exist_ok=True)
    tiles = []
    collection = bpy.data.collections.new("HEX_TERRAIN")
    bpy.context.scene.collection.children.link(collection)
    for name, build in BUILDERS:
        builder = Builder()
        build(builder)
        mesh = builder.build("hex_" + name)
        obj = bpy.data.objects.new("hex_" + name, mesh)
        collection.objects.link(obj)
        tiles.append(obj)

    arrange_and_light(tiles)
    export_tiles(tiles)

    bpy.ops.wm.save_as_mainfile(filepath=BLEND_PATH)
    print("[terrain] BLEND %s" % BLEND_PATH)

    scene = bpy.context.scene
    scene.render.filepath = PREVIEW_PATH
    bpy.ops.render.render(write_still=True)
    print("[terrain] PREVIEW %s" % PREVIEW_PATH)
    print("[terrain] 8 tiles: %s" % ", ".join(obj.name for obj in tiles))


if __name__ == "__main__":
    main()
