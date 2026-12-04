# 牌面用节点信息和图形绘制，手牌收起时仍露出名称。
extends Control

signal pressed(slot: int)
signal right_clicked(slot: int)

const UIStyle = preload("res://scripts/ui_style.gd")

const CARD_SIZE := Vector2(132, 184)
const KIND_COLORS := [Color("#f0b45a"), Color("#63a8ff"), Color("#8be08b")]
const KIND_NAMES := ["部队", "战术", "建筑"]
const KIND_TINTS := {
	"unit": Color("#f0b45a"), "spell": Color("#63a8ff"), "hero": Color("#c792ea"),
	"trap": Color("#8be08b"), "event": Color("#ffd479"),
}
const COST_COLORS := [Color("#7fd8ff"), Color("#f0b45a"), Color("#8be0c0"), Color("#c792ea")]
const COST_NAMES := ["人", "物", "能", "科"]

var slot := 0
var slot_key := 0
var card: Dictionary = {}
var selected := false
var hovered := false
var lift_amount := 12.0   # 选中时向上抬多少（构筑界面里设成 0）
var base_position := Vector2.ZERO  # 布局给的原始位置；选中抬手不能把它冲掉
# 动画全部交给 main.gd 的"飞行残影"系统：CardView 只负责画一张静止的牌。

var _shadow := StyleBoxFlat.new()
var copies := 0   # 构筑界面里"这张带了几张"（手牌不设置，所以不显示角标）


func _init() -> void:
	size = CARD_SIZE
	mouse_filter = Control.MOUSE_FILTER_STOP
	_shadow.bg_color = Color(0, 0, 0, 0.35)
	_shadow.set_corner_radius_all(10)


func _ready() -> void:
	mouse_entered.connect(func() -> void:
		hovered = true
		queue_redraw())
	mouse_exited.connect(func() -> void:
		hovered = false
		queue_redraw())


func set_card(value: Dictionary) -> void:
	card = value
	queue_redraw()


func set_selected(value: bool) -> void:
	selected = value
	# 只改 y 会把手牌/构筑界面的布局位置冲掉（旧版就是这样，点一下牌就跳到第一行）。
	# 现在统一按 base_position 重算：选中 = 原位置向上抬 lift_amount。
	if lift_amount > 0.0:
		position = base_position + (Vector2(0, -lift_amount) if selected else Vector2.ZERO)
	queue_redraw()


func _gui_input(event: InputEvent) -> void:
	var mouse := event as InputEventMouseButton
	if mouse == null or not mouse.pressed:
		return
	if mouse.button_index == MOUSE_BUTTON_LEFT:
		pressed.emit(slot)
	elif mouse.button_index == MOUSE_BUTTON_RIGHT:
		right_clicked.emit(slot)
	accept_event()


func set_copies(value: int) -> void:
	copies = value
	queue_redraw()


func _draw() -> void:
	var rect := Rect2(Vector2.ZERO, size)
	var kind_value = card.get("kind", 2)
	var kind_index := 2
	if typeof(kind_value) == TYPE_INT or typeof(kind_value) == TYPE_FLOAT:
		kind_index = clampi(int(kind_value), 0, KIND_COLORS.size() - 1)
	elif typeof(kind_value) == TYPE_STRING:
		kind_index = 0 if str(kind_value) == "unit" else (1 if str(kind_value) == "event" \
			else 2)
	var tint: Color = KIND_COLORS[kind_index]
	if typeof(kind_value) == TYPE_STRING and KIND_TINTS.has(str(kind_value)):
		tint = KIND_TINTS[str(kind_value)]
	draw_style_box(_shadow, Rect2(rect.position + Vector2(3, 5), rect.size))
	var border := tint.lightened(0.4) if selected or hovered else tint.darkened(0.24)
	var fill := Color("#263950") if selected else Color("#192635")
	draw_style_box(UIStyle.surface(fill, border, 2 if selected or hovered else 1, 7), rect)

	if card.is_empty():
		return

	var font := get_theme_default_font()
	var variant := str(card.get("variant", ""))
	var branch := int(card.get("branch", -1))
	var tone := Color(str(card.get("tint", ""))) if str(card.get("tint", "")) != "" else tint
	var kind_label := str(card.get("kind_label", ""))
	if kind_label == "":
		kind_label = KIND_NAMES[kind_index]
	draw_rect(Rect2(10, 10, 3, 40), tone)
	draw_string(font, Vector2(19, 24), ("兵团 · 进化" if variant != "" else kind_label),
		HORIZONTAL_ALIGNMENT_LEFT, -1, 13, tone)
	var name_text := str(card.get("name", "?"))
	draw_string(font, Vector2(19, 47), name_text, HORIZONTAL_ALIGNMENT_LEFT, 106, 16,
		Color("#f1f6fa"))
	draw_line(Vector2(10, 58), Vector2(size.x - 10, 58), Color(tone, 0.45))
	var requires_target := bool(card.get("requires_target", true))
	if card.has("requires_target"):
		draw_string(font, Vector2(9, 71), "需目标" if requires_target else "直接使用",
			HORIZONTAL_ALIGNMENT_LEFT, -1, 9,
			Color("#ffd479") if requires_target else Color("#8ce3c4"))
	_draw_symbol(kind_index, Vector2(size.x * 0.5, 101), tone, branch)

	# 服务端 hand_details 的精确攻/生/AP/射；旧卡表没有时自然为空。
	var stats := []
	var damage := int(card.get("damage", 0))
	var hp := int(card.get("hp", 0))
	var ap := int(card.get("ap", 0))
	var reach := int(card.get("range", 0))
	if damage > 0:
		stats.append("攻 %d" % damage)
	if hp > 0:
		stats.append("生 %d" % hp)
	if ap > 0:
		stats.append("AP %d" % ap)
	if reach > 0:
		stats.append("射 %d" % reach)
	if not stats.is_empty():
		draw_string(font, Vector2(9, 142), " · ".join(stats),
			HORIZONTAL_ALIGNMENT_LEFT, int(size.x - 18), 10, Color("#cfe6ff"))

	var modifier := str(card.get("modifier", ""))
	if modifier != "":
		draw_multiline_string(font, Vector2(9, 153), modifier,
			HORIZONTAL_ALIGNMENT_LEFT, size.x - 18, 8, 1, tone.lightened(0.2))

	var description := str(card.get("description", card.get("desc", "")))
	if description == "":
		description = str(card.get("variant_desc", ""))
	if description != "":
		draw_multiline_string(font, Vector2(9, 164), description,
			HORIZONTAL_ALIGNMENT_LEFT, size.x - 18, 8, 2, Color(0.78, 0.86, 0.96, 0.92))

	# 构筑界面：这张带了几张（x1 白、x2 金，选了就看得见）
	if copies > 0:
		var full := copies >= 2
		var badge := StyleBoxFlat.new()
		badge.bg_color = Color(0.10, 0.14, 0.20, 0.95)
		badge.border_color = Color(1.0, 0.8, 0.35) if full else Color(0.55, 0.7, 0.95, 0.9)
		badge.set_border_width_all(2 if full else 1)
		badge.set_corner_radius_all(9)
		draw_style_box(badge, Rect2(size.x - 42, 6, 36, 22))
		draw_string(font, Vector2(size.x - 36, 22), "x%d" % copies,
			HORIZONTAL_ALIGNMENT_LEFT, -1, 14,
			Color(1.0, 0.85, 0.35) if full else Color(0.9, 0.96, 1.0))

	if slot_key > 0:
		draw_string(font, Vector2(size.x - 36, size.y - 7), "槽%d" % slot_key,
			HORIZONTAL_ALIGNMENT_LEFT, -1, 11, Color(0.68, 0.78, 0.9, 0.9))

	# 资源费用（含 0 费即时事件卡）；旧夹具路径仍保留 AP 徽章。
	var resource_cost := int(card.get("resource_cost", 0))
	var ap_cost := int(card.get("ap", 0))
	if resource_cost > 0 or (typeof(kind_value) == TYPE_STRING and card.has("kind")):
		var badge := StyleBoxFlat.new()
		badge.bg_color = Color(0.08, 0.13, 0.2, 0.96)
		badge.border_color = tone
		badge.set_border_width_all(1)
		badge.set_corner_radius_all(8)
		draw_style_box(badge, Rect2(size.x - 54, 8, 46, 24))
		draw_string(font, Vector2(size.x - 50, 25),
			"%d 资源" % resource_cost if resource_cost > 0 else "免费",
			HORIZONTAL_ALIGNMENT_LEFT, -1, 11, Color("#c9f0ff"))
		return
	if ap_cost > 0:
		var badge := StyleBoxFlat.new()
		badge.bg_color = Color(0.08, 0.13, 0.2, 0.96)
		badge.border_color = tone
		badge.set_border_width_all(1)
		badge.set_corner_radius_all(8)
		draw_style_box(badge, Rect2(size.x - 48, 8, 40, 24))
		draw_string(font, Vector2(size.x - 44, 25), "%d AP" % ap_cost,
			HORIZONTAL_ALIGNMENT_LEFT, -1, 12, Color("#c9f0ff"))
		return

	# 旧卡表费用：底部一行，色点 + 数字
	var costs: Array = card.get("costs", [])
	var parts := []
	for i in costs.size():
		if int(costs[i]) <= 0:
			continue
		parts.append({"index": i, "amount": int(costs[i])})
	if parts.is_empty():
		return
	var total_width := 0.0
	var widths := []
	for part in parts:
		var text := "%d%s" % [int(part.amount), COST_NAMES[int(part.index)]]
		var w := font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, 13).x + 12.0
		widths.append(w)
		total_width += w
	var x := (size.x - total_width) * 0.5
	var y := size.y - 18
	for i in parts.size():
		var part: Dictionary = parts[i]
		draw_circle(Vector2(x + 4, y - 5), 4.0, COST_COLORS[int(part.index)])
		var text := "%d%s" % [int(part.amount), COST_NAMES[int(part.index)]]
		draw_string(font, Vector2(x + 12, y), text, HORIZONTAL_ALIGNMENT_LEFT, -1, 13,
			Color(0.86, 0.92, 1.0))
		x += float(widths[i])


func _draw_symbol(kind: int, center: Vector2, tint: Color, branch: int = -1) -> void:
	draw_arc(center, 31, 0, TAU, 48, Color(tint, 0.26), 1.5, true)
	match branch:
		0:
			# 守卫：盾牌
			draw_colored_polygon(PackedVector2Array([center + Vector2(-17, -20),
				center + Vector2(17, -20), center + Vector2(15, 9), center,
				center + Vector2(-15, 9)]), Color(tint, 0.82))
			draw_rect(Rect2(center + Vector2(-4, -12), Vector2(8, 20)), Color("#1a2634"))
			return
		1:
			# 突击：交叉双矛
			for dir in [-1, 1]:
				draw_line(center + Vector2(-18, 17) * Vector2(dir, 1),
					center + Vector2(18, -18) * Vector2(dir, 1), tint, 3.0)
				draw_colored_polygon(PackedVector2Array([
					center + Vector2(18, -18) * Vector2(dir, 1),
					center + Vector2(10, -13) * Vector2(dir, 1),
					center + Vector2(14, -8) * Vector2(dir, 1)]), tint)
			return
		2:
			# 长射：拉满的弓 + 长箭
			draw_arc(center + Vector2(8, 0), 22, PI * 0.55, PI * 1.45, 28, tint, 2.5, true)
			draw_line(center + Vector2(-14, 0), center + Vector2(22, 0), tint, 2.0)
			draw_colored_polygon(PackedVector2Array([center + Vector2(25, 0),
				center + Vector2(17, -5), center + Vector2(17, 5)]), tint)
			return
		3:
			# 速射：三支短箭
			for offset in [-9, 0, 9]:
				draw_line(center + Vector2(-16, offset), center + Vector2(16, offset), tint, 2.0)
				draw_colored_polygon(PackedVector2Array([center + Vector2(20, offset),
					center + Vector2(13, offset - 4), center + Vector2(13, offset + 4)]), tint)
			return
	match kind:
		0:
			for side in [-1, 0, 1]:
				var peak := center + Vector2(side * 11, -10 + abs(side) * 8)
				draw_colored_polygon(PackedVector2Array([peak, peak + Vector2(5, 19),
					peak + Vector2(0, 15), peak + Vector2(-5, 19)]), tint)
		1:
			draw_arc(center, 18, 0, TAU, 36, tint, 2.0, true)
			draw_line(center - Vector2(24, 0), center + Vector2(24, 0), tint, 2.0)
			draw_line(center - Vector2(0, 24), center + Vector2(0, 24), tint, 2.0)
		2:
			draw_rect(Rect2(center - Vector2(17, 13), Vector2(34, 27)), tint, false, 2.0)
			draw_rect(Rect2(center - Vector2(5, 2), Vector2(10, 16)), tint)
