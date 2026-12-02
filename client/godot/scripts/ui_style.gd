extends RefCounted


static func panel(dark := true) -> StyleBoxFlat:
	var fill := Color("#121b26") if dark else Color("#233040")
	return surface(fill, Color("#425264"), 1, 7)


static func style_button(button: Button, accent := false) -> void:
	var edge := Color("#b58c48") if accent else Color("#587087")
	var fill := Color("#51402b") if accent else Color("#28394c")
	button.add_theme_stylebox_override("normal", surface(fill, edge, 1, 5))
	button.add_theme_stylebox_override("hover", surface(fill.lightened(0.15), edge.lightened(0.24), 1, 5))
	button.add_theme_stylebox_override("pressed", surface(fill.darkened(0.32), edge.lightened(0.16), 1, 5))
	button.add_theme_stylebox_override("disabled", surface(Color("#1e2834"), Color("#354356"), 1, 5))
	button.add_theme_stylebox_override("focus", surface(Color.TRANSPARENT, Color("#b2e5ff"), 2, 5))
	button.add_theme_color_override("font_color", Color("#e5edf4"))
	button.add_theme_color_override("font_hover_color", Color.WHITE)
	button.add_theme_color_override("font_pressed_color", Color.WHITE)
	button.add_theme_color_override("font_disabled_color", Color("#8494a5"))


static func surface(fill: Color, edge: Color, width: int, radius: int) -> StyleBoxFlat:
	var box := StyleBoxFlat.new()
	box.bg_color = fill
	box.border_color = edge
	box.set_border_width_all(width)
	box.set_corner_radius_all(radius)
	box.content_margin_left = 8
	box.content_margin_right = 8
	box.content_margin_top = 4
	box.content_margin_bottom = 4
	return box
