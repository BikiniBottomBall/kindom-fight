# 牌面用节点信息和图形绘制，手牌收起时仍露出名称。
extends Control

signal pressed(slot: int)
signal right_clicked(slot: int)

const UIStyle = preload("res://scripts/ui_style.gd")

const CARD_SIZE := Vector2(132, 184)
const KIND_COLORS := [Color("#f0b45a"), Color("#63a8ff"), Color("#8be08b")]
const KIND_NAMES := ["部队", "战术", "建筑"]
const COST_COLORS := [Color("#7fd8ff"), Color("#f0b45a"), Color("#8be0c0"), Color("#c792ea")]
const COST_NAMES := ["人", "物", "能", "科"]

var slot := 0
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
	var kind := clampi(int(card.get("kind", 2)), 0, KIND_COLORS.size() - 1)
	var tint: Color = KIND_COLORS[kind]
	draw_style_box(_shadow, Rect2(rect.position + Vector2(3, 5), rect.size))
	var border := tint.lightened(0.4) if selected or hovered else tint.darkened(0.24)
	var fill := Color("#263950") if selected else Color("#192635")
	draw_style_box(UIStyle.surface(fill, border, 2 if selected or hovered else 1, 7), rect)

	if card.is_empty():
		return

	var font := get_theme_default_font()
	draw_rect(Rect2(10, 10, 3, 40), tint)
	draw_string(font, Vector2(19, 24), KIND_NAMES[kind], HORIZONTAL_ALIGNMENT_LEFT, -1, 13, tint)
	var name_text := str(card.get("name", "?"))
	draw_string(font, Vector2(19, 47), name_text, HORIZONTAL_ALIGNMENT_LEFT, 106, 16, Color("#f1f6fa"))
	draw_line(Vector2(10, 58), Vector2(size.x - 10, 58), Color(tint, 0.45))
	_draw_symbol(kind, Vector2(size.x * 0.5, 103), tint)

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

	# 费用：底部一行，色点 + 数字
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


func _draw_symbol(kind: int, center: Vector2, tint: Color) -> void:
	draw_arc(center, 31, 0, TAU, 48, Color(tint, 0.26), 1.5, true)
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
