# 脱网 UI 夹具：没有 C++ 服务端也能让 main.gd 走完 WELCOME→Map→MatchStart→Snapshot。
# 它只复制协议字节形状，权威规则不在客户端，所以夹具只用来抓 HUD 运行期错误。
extends RefCounted

const Rules = preload("res://scripts/region_rules.gd")

const MAP_COLS := 30
const MAP_ROWS := 20
const BASES := [
	Vector2(600, 400), Vector2(4200, 400), Vector2(600, 2800), Vector2(4200, 2800)
]
const ALLIANCES := [2, 0, 1, 3]


static func _u8(out: PackedByteArray, value: int) -> void:
	out.append(value & 0xFF)


static func _u16(out: PackedByteArray, value: int) -> void:
	out.append((value >> 8) & 0xFF)
	out.append(value & 0xFF)


static func _i16(out: PackedByteArray, value: int) -> void:
	_u16(out, value & 0xFFFF)


static func _u32(out: PackedByteArray, value: int) -> void:
	out.append((value >> 24) & 0xFF)
	out.append((value >> 16) & 0xFF)
	out.append((value >> 8) & 0xFF)
	out.append(value & 0xFF)


static func _text(out: PackedByteArray, value: String) -> void:
	var data := value.to_utf8_buffer()
	_u16(out, data.size())
	out.append_array(data)


static func _node(out: PackedByteArray, kind: int, point: Vector2, owner: int,
		progress: int, capturer: int, flags: int, radius: int) -> void:
	_u8(out, kind)
	_i16(out, int(point.x))
	_i16(out, int(point.y))
	_u8(out, owner + 1)
	_u8(out, progress)
	_u8(out, capturer + 1)
	_u8(out, flags)
	_u16(out, radius)
	_u16(out, 0)
	_u16(out, 0)


static func welcome() -> PackedByteArray:
	var out := PackedByteArray()
	_u8(out, 0)             # player/seat
	_u8(out, 3)             # ai
	_u8(out, 1)             # human
	_u8(out, 4)             # players
	_u8(out, Rules.DECK_SIZE)
	_u8(out, Rules.HAND_SIZE)
	_u8(out, 2)             # card pool
	_text(out, "fixture-region-v1")
	_u8(out, 2)             # region mode
	return out


static func card_pool() -> PackedByteArray:
	var out := PackedByteArray()
	_u16(out, 2)
	for id in [Rules.SPEAR_ID, Rules.ARCHER_ID]:
		_u16(out, id)
		_u8(out, 0)
		_u8(out, 0)
		for i in 4:
			_u16(out, 0)
		_u16(out, 0)
		_u8(out, 255)
		_u8(out, 0)
		_text(out, Rules.species_basic_name(id))
	return out


static func map() -> PackedByteArray:
	var out := PackedByteArray()
	_u16(out, MAP_COLS)
	_u16(out, MAP_ROWS)
	_u16(out, 160)
	for i in 4:
		_u16(out, 5200)
	for point in BASES:
		_i16(out, int(point.x))
		_i16(out, int(point.y))
	for alliance in ALLIANCES:
		_u8(out, alliance)
	out.resize(out.size() + MAP_COLS * MAP_ROWS)  # 全平地
	return out


static func match_start() -> PackedByteArray:
	var out := PackedByteArray()
	_u8(out, 0)
	_u16(out, 360)
	_u16(out, 0)
	return out


static func snapshot() -> PackedByteArray:
	var out := PackedByteArray()
	_u32(out, 400)
	for value in [2, 3, 4, 5, 6, 2]:
		_u16(out, value)
	_u8(out, 3)
	for id in [Rules.SPEAR_ID, Rules.ARCHER_ID, Rules.SPEAR_ID]:
		_u16(out, id)
	for i in 4:
		_u16(out, 5200)
	_u8(out, 1)               # 1 座友方箭塔
	_u8(out, 0)
	_u16(out, 7)
	_u8(out, 60)
	_i16(out, int(BASES[0].x + 200))
	_i16(out, int(BASES[0].y))
	_u16(out, 300)
	_u16(out, 600)
	_u16(out, 0)              # units
	_u8(out, 0)               # buildings
	_u8(out, 0)               # effects
	_u8(out, 1)
	_u16(out, 360)
	_u8(out, 4)
	_u8(out, 0)
	_u8(out, 50)
	_u8(out, 0)
	_u8(out, 0)
	_u16(out, 0)
	_u8(out, 13)
	_node(out, Rules.KIND_CENTER, Vector2(2400, 1600), -1, 0, -1, 0, 240)
	for i in 8:
		_node(out, Rules.KIND_RESOURCE, Vector2(800 + i * 400, 1100 + (i % 2) * 700),
			0 if i < 2 else -1, 40 if i < 2 else 0, 0 if i < 2 else -1, 0, 180)
	for p in 4:
		_node(out, Rules.KIND_HOME, BASES[p], p, 0, -1, 1, 320)
	_u8(out, 0)
	_u8(out, 2)
	_u8(out, 1)
	_i16(out, 0)
	_i16(out, 0)
	_u8(out, 4)               # AP cap
	_u8(out, 0)
	_u8(out, 0)
	_u8(out, 0)
	_u8(out, 3)               # AP resource
	_u8(out, 0)               # squads
	_u8(out, 1)               # tower details
	_u16(out, 7)
	_u8(out, 1)               # Arrow
	_u8(out, 0)
	_u8(out, 0)               # walls
	_u8(out, 0)
	_u8(out, 4)
	for p in 4:
		_u8(out, 0)
		_u8(out, 0)
	out.resize(out.size() + 600)  # vision
	_u8(out, 3)               # deck count
	_u8(out, 1)               # region extension v1
	_u8(out, 2)               # territory
	_u16(out, 7)              # spendable evolution resource
	_u16(out, 8)              # lifetime earned
	_u8(out, 3)               # both unlocks
	_u8(out, Rules.FORM_FIRST | (Rules.FORM_SECOND << 2))
	return out


static func match_over() -> PackedByteArray:
	var out := PackedByteArray()
	_u8(out, 255)             # draw
	_u8(out, 3)               # overtime draw
	for hp in [5200, 800, 0, 0]:
		_u16(out, hp)
	return out
