extends ColorRect
## Cinderwatch 风格后处理层（2D）。
##
## 用法：在 main.gd 里 _build_board() 之后 add_child 一个本节点即可。
## 它会被插在 board 之后、HUD 之前 —— 所以只处理战场，中文 HUD 保持清晰。
##
## 运行时：
##   F8  开关整个效果（A/B 对比）
##   F9  显示/隐藏调参面板
## 命令行：
##   --nofx    完全不挂这个层
##   --fxtune  启动就显示调参面板
##   --fxpreset=NAME  启动时用指定预设
##
## 参数存 user://post_fx.cfg，下次启动自动恢复。

const SHADER_PATH := "res://shaders/post_fx.gdshader"
const CFG_PATH := "user://post_fx.cfg"

# 预设与 tools/style_preview.py 的 PRESETS 一一对应。
# 调整数值时同步更新离线预览工具。
const PRESETS := {
	"off": {
		"exposure": 1.0, "contrast": 1.0, "saturation": 1.0,
		"shadow_mul": Color(1, 1, 1), "highlight_mul": Color(1, 1, 1),
		"shadow_reach": 0.35, "hl_start": 0.45, "lift": Color(0, 0, 0),
		"vignette": 0.0, "dof_px": 0.0, "focus_y": 0.5, "focus_band": 0.2,
		"grain": 0.0, "grain_post": 0.0, "levels": 255.0, "pixel": 1.0,
	},
	"retro_crisp": {
		"exposure": 1.02, "contrast": 1.10, "saturation": 0.95,
		"shadow_mul": Color(0.86, 0.94, 1.14), "highlight_mul": Color(1.12, 1.02, 0.88),
		"shadow_reach": 0.40, "hl_start": 0.50, "lift": Color(0.010, 0.016, 0.030),
		"vignette": 0.35, "dof_px": 0.0, "focus_y": 0.5, "focus_band": 0.20,
		"grain": 0.012, "grain_post": 0.008, "levels": 32.0, "pixel": 1.0,
	},
	"cinematic": {
		"exposure": 0.94, "contrast": 1.22, "saturation": 0.88,
		"shadow_mul": Color(0.78, 0.90, 1.22), "highlight_mul": Color(1.20, 1.04, 0.82),
		"shadow_reach": 0.45, "hl_start": 0.42, "lift": Color(0.016, 0.024, 0.042),
		"vignette": 0.55, "dof_px": 0.0, "focus_y": 0.5, "focus_band": 0.22,
		"grain": 0.022, "grain_post": 0.014, "levels": 24.0, "pixel": 1.0,
	},
	"cinderwatch": {
		"exposure": 0.86, "contrast": 1.34, "saturation": 0.80,
		"shadow_mul": Color(0.70, 0.86, 1.30), "highlight_mul": Color(1.28, 1.06, 0.76),
		"shadow_reach": 0.50, "hl_start": 0.38, "lift": Color(0.022, 0.032, 0.055),
		"vignette": 0.70, "dof_px": 0.0, "focus_y": 0.5, "focus_band": 0.18,
		"grain": 0.032, "grain_post": 0.020, "levels": 18.0, "pixel": 1.0,
	},
}

# 默认用中性档：RTS 要保证边缘单位和地面细节可读。
# 想要更狠的观感，F9 面板里点 cinematic / cinderwatch，或用 --fxpreset=。
const DEFAULT_PRESET := "retro_crisp"

# 面板里能调的参数：(键, 显示名, 最小, 最大, 步长)
const SLIDERS := [
	["exposure", "exposure", 0.5, 1.6, 0.01],
	["contrast", "contrast", 0.6, 2.0, 0.01],
	["saturation", "saturation", 0.0, 1.6, 0.01],
	["shadow_reach", "shadow reach", 0.0, 1.0, 0.01],
	["hl_start", "highlight start", 0.0, 1.0, 0.01],
	["vignette", "vignette", 0.0, 1.0, 0.01],
	["dof_px", "tilt-shift px", 0.0, 12.0, 0.1],
	["focus_band", "focus band", 0.0, 0.5, 0.01],
	["grain", "grain", 0.0, 0.10, 0.001],
	["grain_post", "grain (post)", 0.0, 0.10, 0.001],
	["levels", "color levels", 2.0, 255.0, 1.0],
	["pixel", "pixelate", 1.0, 6.0, 0.1],
]

const COLORS := [
	["shadow_mul", "shadow tint"],
	["highlight_mul", "highlight tint"],
	["lift", "shadow lift"],
]

var mat: ShaderMaterial
var params := {}
var panel_layer: CanvasLayer
var panel: PanelContainer
var _slider_map := {}
var _color_map := {}
var _time := 0.0


func _ready() -> void:
	set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	color = Color(1, 1, 1, 1)

	var shader := load(SHADER_PATH) as Shader
	if shader == null:
		push_error("[post_fx] 着色器加载失败：%s" % SHADER_PATH)
		hide()
		set_process(false)
		set_process_unhandled_input(false)
		return
	mat = ShaderMaterial.new()
	mat.shader = shader
	material = mat

	# 命令行 --fxpreset=NAME 可以临时换一档，方便 A/B 对比。
	var args := OS.get_cmdline_user_args()
	var preset := ""
	for arg in args:
		if arg.begins_with("--fxpreset="):
			var wanted := arg.trim_prefix("--fxpreset=")
			if PRESETS.has(wanted):
				preset = wanted
	_apply_preset(DEFAULT_PRESET if preset.is_empty() else preset, false)
	if preset.is_empty():
		_load_cfg()

	_build_panel()
	panel.visible = args.has("--fxtune")


func _process(delta: float) -> void:
	_time += delta
	mat.set_shader_parameter("seed", fmod(_time * 137.0, 1000.0))


func _unhandled_input(event: InputEvent) -> void:
	if not (event is InputEventKey) or not event.pressed or event.echo:
		return
	match event.keycode:
		KEY_F8:
			visible = not visible
			get_viewport().set_input_as_handled()
		KEY_F9:
			panel.visible = not panel.visible
			get_viewport().set_input_as_handled()


# ------------------------------------------------------------------ 参数

func _apply_preset(preset_name: String, do_save := true) -> void:
	if not PRESETS.has(preset_name):
		push_warning("[post_fx] 未知预设：%s" % preset_name)
		return
	for key in PRESETS[preset_name]:
		_set_param(key, PRESETS[preset_name][key])
	if do_save:
		_save_cfg()


func _set_param(key: String, value: Variant) -> void:
	params[key] = value
	if mat != null:
		mat.set_shader_parameter(key, value)
	_sync_widget(key)


func _sync_widget(key: String) -> void:
	if _slider_map.has(key):
		var slider: HSlider = _slider_map[key].slider
		var value_label: Label = _slider_map[key].label
		var value := float(params[key])
		slider.set_value_no_signal(value)
		var format := "%.3f" if slider.step < 0.01 else "%.2f"
		value_label.text = format % value
	if _color_map.has(key):
		var picker: ColorPickerButton = _color_map[key]
		if picker.color != params[key]:
			picker.color = params[key]


func _save_cfg() -> void:
	var cfg := ConfigFile.new()
	for key in params:
		cfg.set_value("post_fx", key, params[key])
	cfg.save(CFG_PATH)


func _load_cfg() -> void:
	var cfg := ConfigFile.new()
	if cfg.load(CFG_PATH) != OK or not cfg.has_section("post_fx"):
		return
	for key in params:
		var value: Variant = cfg.get_value("post_fx", key, params[key])
		if params[key] is Color and value is Color:
			_set_param(key, value)
		elif params[key] is float and (value is float or value is int):
			var number := float(value)
			if _is_cfg_number_in_range(key, number):
				_set_param(key, number)


func _is_cfg_number_in_range(key: String, value: float) -> bool:
	if key == "focus_y":
		return value >= 0.0 and value <= 1.0
	for entry in SLIDERS:
		if entry[0] == key:
			return value >= entry[2] and value <= entry[3]
	return false


func reset_to_default() -> void:
	_apply_preset(DEFAULT_PRESET)


# ------------------------------------------------------------------ 面板

func _build_panel() -> void:
	panel_layer = CanvasLayer.new()
	panel_layer.name = "PostFXLane"
	panel_layer.layer = 100
	add_child(panel_layer)

	panel = PanelContainer.new()
	panel.position = Vector2(12, 12)
	panel.custom_minimum_size = Vector2(330, 0)
	panel_layer.add_child(panel)

	var style := StyleBoxFlat.new()
	style.bg_color = Color(0.06, 0.07, 0.10, 0.94)
	style.border_color = Color(0.32, 0.50, 0.72, 0.85)
	style.set_border_width_all(1)
	style.set_corner_radius_all(4)
	style.set_content_margin_all(10)
	panel.add_theme_stylebox_override("panel", style)

	var scroll := ScrollContainer.new()
	scroll.custom_minimum_size = Vector2(310, 640)
	scroll.horizontal_scroll_mode = ScrollContainer.SCROLL_MODE_DISABLED
	panel.add_child(scroll)

	var box := VBoxContainer.new()
	box.custom_minimum_size = Vector2(300, 0)
	box.add_theme_constant_override("separation", 4)
	scroll.add_child(box)

	box.add_child(_mk_label("post fx — F8 on/off", Color(0.62, 0.78, 0.98), 15))
	box.add_child(_mk_label("F9 toggles this panel", Color(0.55, 0.58, 0.64), 11))
	box.add_child(HSeparator.new())

	# 预设按钮
	var preset_row := HBoxContainer.new()
	preset_row.add_theme_constant_override("separation", 3)
	box.add_child(preset_row)
	for preset_name in PRESETS:
		var b := Button.new()
		b.text = preset_name.substr(0, 5)
		b.tooltip_text = preset_name
		b.add_theme_font_size_override("font_size", 11)
		b.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		b.pressed.connect(_apply_preset.bind(preset_name))
		preset_row.add_child(b)

	box.add_child(HSeparator.new())

	for entry in SLIDERS:
		_add_slider(box, entry[0], entry[1], entry[2], entry[3], entry[4])

	box.add_child(HSeparator.new())
	for entry in COLORS:
		_add_color(box, entry[0], entry[1])

	box.add_child(HSeparator.new())
	var save_button := Button.new()
	save_button.text = "save to user://post_fx.cfg"
	save_button.add_theme_font_size_override("font_size", 11)
	save_button.pressed.connect(_save_cfg)
	box.add_child(save_button)


func _mk_label(text: String, col: Color, size: int) -> Label:
	var l := Label.new()
	l.text = text
	l.add_theme_color_override("font_color", col)
	l.add_theme_font_size_override("font_size", size)
	return l


func _add_slider(parent: VBoxContainer, key: String, label_text: String,
		minv: float, maxv: float, stepv: float) -> void:
	var row := HBoxContainer.new()
	row.add_theme_constant_override("separation", 6)
	var name_label := _mk_label(label_text, Color(0.78, 0.80, 0.86), 11)
	name_label.custom_minimum_size = Vector2(112, 0)
	row.add_child(name_label)

	var slider := HSlider.new()
	slider.min_value = minv
	slider.max_value = maxv
	slider.step = stepv
	slider.custom_minimum_size = Vector2(140, 16)
	slider.size_flags_vertical = Control.SIZE_SHRINK_CENTER
	slider.value_changed.connect(func(v: float) -> void: _set_param(key, v))
	row.add_child(slider)

	var value_label := _mk_label("", Color(0.98, 0.82, 0.45), 11)
	value_label.custom_minimum_size = Vector2(46, 0)
	row.add_child(value_label)

	parent.add_child(row)
	_slider_map[key] = {"slider": slider, "label": value_label}
	_sync_widget(key)


func _add_color(parent: VBoxContainer, key: String, label_text: String) -> void:
	var row := HBoxContainer.new()
	row.add_theme_constant_override("separation", 6)
	var name_label := _mk_label(label_text, Color(0.78, 0.80, 0.86), 11)
	name_label.custom_minimum_size = Vector2(112, 0)
	row.add_child(name_label)

	var picker := ColorPickerButton.new()
	picker.custom_minimum_size = Vector2(180, 20)
	picker.edit_alpha = false
	picker.color = params.get(key, Color(1, 1, 1))
	picker.color_changed.connect(func(col: Color) -> void: _set_param(key, col))
	row.add_child(picker)

	parent.add_child(row)
	_color_map[key] = picker
