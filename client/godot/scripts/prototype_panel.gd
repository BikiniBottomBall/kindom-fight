extends Control

const SnapshotParser = preload("res://scripts/snapshot_parser.gd")
const UIStyle = preload("res://scripts/ui_style.gd")

signal barracks_requested
signal tower_requested
signal support_requested(kind: int)
signal talent_requested(branch: int)
signal card_requested(slot: int)
signal order_requested(order: int)
signal truce_requested(partner: int)
signal squad_requested(handle: int)

# 和 src/rts/types.h 对齐（kCardCount = 40）。服务器是权威，这里只决定按钮禁用态和提示文案。
const REGION_ARCHER_CARD := 41
const REGION_HERO_CARD := 44
const REGION_WALL_CARD := 45
const REGION_STORM_CARD := 46

const BUILD_NAMES := ["兵营", "前线塔", "战术所", "哨站", "箭塔", "寒霜塔"]

var barracks_button: Button
var tower_button: Button
var build_buttons: Array[Button] = []
var talent_buttons: Array[Button] = []
var card_buttons: Array[Button] = []
var order_buttons: Array[Button] = []
var truce_buttons: Array[Button] = []
var squad_buttons: Array[Button] = []
var capacity_label: Label


func _ready() -> void:
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	for index in BUILD_NAMES.size():
		var button := _button(BUILD_NAMES[index], Vector2(index * 116, 38), 108)
		match index:
			0: button.pressed.connect(func() -> void: barracks_requested.emit())
			1: button.pressed.connect(func() -> void: tower_requested.emit())
			_: button.pressed.connect(func() -> void: support_requested.emit(index - 2))
		build_buttons.append(button)
	barracks_button = build_buttons[0]
	tower_button = build_buttons[1]
	for branch in 2:
		var button := _button(["重装枪阵", "猎骑枪队"][branch], Vector2(711 + branch * 127, 38), 119)
		button.pressed.connect(func() -> void: talent_requested.emit(branch))
		talent_buttons.append(button)
	for slot in 7:
		var button := _button("", Vector2(slot * 220, 0), 212)
		button.pressed.connect(func() -> void: card_requested.emit(slot))
		card_buttons.append(button)
	for order in 3:
		var button := _button(["进攻 / 改道", "驻守", "撤回基地"][order], Vector2(980 + order * 127, 38), 119)
		button.pressed.connect(func() -> void: order_requested.emit(order))
		order_buttons.append(button)
	for index in 3:
		var button := _button("", Vector2(1090 + index * 147, 76), 139)
		button.pressed.connect(func() -> void: truce_requested.emit(int(button.get_meta("partner", -1))))
		truce_buttons.append(button)
	# 地区战：兵团栏（句柄和手牌槽位解耦，所以单独列出来选）。
	for index in 6:
		var button := _button("", Vector2(index * 116, 76), 108)
		button.visible = false
		button.pressed.connect(func() -> void: squad_requested.emit(int(button.get_meta("handle", -1))))
		squad_buttons.append(button)
	capacity_label = Label.new()
	capacity_label.position = Vector2(0, -53)
	capacity_label.size = Vector2(1080, 34)
	capacity_label.vertical_alignment = VERTICAL_ALIGNMENT_CENTER
	capacity_label.add_theme_font_size_override("font_size", 17)
	add_child(capacity_label)


func _button(label: String, offset: Vector2, width: float) -> Button:
	var button := Button.new()
	button.text = label
	button.position = offset
	button.size = Vector2(width, 34)
	UIStyle.style_button(button)
	button.add_theme_font_size_override("font_size", 15)
	add_child(button)
	return button


func refresh(snap: Dictionary, cards: Dictionary, my_player: int, selected_slot: int, squad_slot: int,
		base_max: int = 0) -> void:
	var state: Dictionary = snap.get("prototype", {})
	if state.is_empty():
		return
	var region := bool(snap.get("region_battle", false))
	var owned_buildings := {}
	var owned_towers := {}
	for building in snap.get("buildings", []):
		if int(building.owner) == my_player and int(building.hp) > 0:
			owned_buildings[int(building.type)] = int(building.progress) == 100
	for tower in snap.get("towers", []):
		if int(tower.owner) == my_player and int(tower.hp) > 0:
			owned_towers[int(tower.kind)] = int(tower.progress) == 100
	var barracks_online := bool(owned_buildings.get(2, false))
	var tactics_online := bool(owned_buildings.get(3, false))
	var tower_online := bool(owned_towers.get(0, false))
	var existing := [owned_buildings.has(2), owned_towers.has(0), owned_buildings.has(3),
		owned_buildings.has(5), owned_towers.has(1), owned_towers.has(2)]
	var build_left := int(state.build_left)
	var build_info := [
		"完工解锁弓兵团。",
		"金色塔位。完工后资源上限 +1，开放兵团进化。",
		"完工解锁英雄、石墙和风暴。",
		"完工后提供大范围视野。可在基地附近或己方兵团附近建造。",
		"较远射程，持续攻击来袭兵团。",
		"降低敌方兵团移速，便于护卫和其他塔集火。",
	]
	if region:
		build_info[1] = "在己方控制区自由选址。完工后行动点上限 +1。"
		build_info[3] = "在己方控制区建造，完工后提供大范围视野。"
	for index in build_buttons.size():
		var button := build_buttons[index]
		button.disabled = bool(existing[index]) or build_left > 0
		button.text = BUILD_NAMES[index] + (" · 已建" if existing[index] else (" · %ds" % build_left if build_left > 0 else ""))
		button.tooltip_text = build_info[index]

	var outpost_status := "未占领"
	for node in snap.get("nodes", []):
		if region and int(node.kind) != SnapshotParser.REGION_OBJECTIVE_KIND:
			continue
		if (int(node.flags) & 4) != 0:
			outpost_status = "争夺中"
		elif int(node.capturer) >= 0:
			outpost_status = "占领中 %d%%" % int(node.progress)
		elif int(node.owner) == my_player:
			outpost_status = "我方 · 行动点上限 +1" if region else "我方控制"
		elif int(node.owner) >= 0:
			if region:
				outpost_status = "%d 号 · 行动点上限 +1" % (int(node.owner) + 1)
			else:
				outpost_status = "%d 号控制" % (int(node.owner) + 1)
		elif region and int(node.core_hp) > 0:
			outpost_status = "地方守军"
		elif region:
			outpost_status = "中立"
	var storm_left := int(state.storm_left)
	var weather := "风暴 %ds · 灵能教团回资源更快" % storm_left if storm_left > 0 else "晴"
	var capacity := int(state.capacity)
	var resource := int(state.resource)
	capacity_label.text = "资源 %d/%d · %d 秒回 1    基地 %d    据点 %s    %s" % [
		resource, capacity, int(state.regen_seconds), int(snap.bases[my_player]), outpost_status, weather]
	if region:
		var my_base_hp := int(snap.bases[my_player])
		var base_status := "已摧毁"
		if my_base_hp > 0:
			if base_max > 0:
				base_status = "存活 %d/%d" % [my_base_hp, base_max]
			else:
				base_status = "存活 %d" % my_base_hp
		capacity_label.text = "行动点 %d/%d    牌堆 %d    基地核心 %s    中央 %s    %s" % [
			resource, capacity, int(state.get("deck_count", 0)), base_status, outpost_status, weather]
	var talent := int(state.talent)
	for branch in talent_buttons.size():
		talent_buttons[branch].disabled = not tower_online or talent != 0
		talent_buttons[branch].text = ["重装枪阵", "猎骑枪队"][branch] + (" ✓" if talent == branch + 1 else "")
		talent_buttons[branch].tooltip_text = "前线塔完工可研究。下一次部署长矛兵团时生效。"
	for button in truce_buttons:
		button.visible = not region
	if not region:
		_refresh_truces(snap, state, my_player)

	var deployed := {}
	for squad in state.squads.values():
		if int(squad.owner) == my_player:
			deployed[int(squad.slot)] = true
	for button in order_buttons:
		button.visible = deployed.has(squad_slot)

	# 地区战：兵团是独立的一栏，点它选中后再下令；手牌只管出牌。
	var handles := []
	for squad in state.squads.values():
		if int(squad.owner) == my_player:
			handles.append(int(squad.slot))
	handles.sort()
	for index in squad_buttons.size():
		var button := squad_buttons[index]
		button.visible = region and index < handles.size()
		if not button.visible:
			continue
		var handle: int = handles[index]
		button.set_meta("handle", handle)
		button.text = "兵团 %d%s" % [handle + 1, " ✓" if handle == squad_slot else ""]
		button.modulate = Color("#ffdc91") if handle == squad_slot else Color.WHITE

	var hand: Array = snap.get("hand", [])
	var card_hints := [
		"部署一支近战兵团。",
		"兵营完工后可部署。让弓兵在护卫或塔后输出。",
		"对可见范围内的敌兵和建筑造成伤害。",
		"禁锢可见区域的敌兵，并停止区域内敌塔开火。",
		"在基地或己方兵团附近入场，为附近友军鼓舞 12 秒。",
		"在可见地面竖起 26 秒的石墙，迫使兵团绕路。",
		"摧毁范围内的石墙，并使全图进入 24 秒风暴。",
	]
	if region:
		card_hints[5] = "在可见空地竖起石墙。石墙持续到战后或被风暴破除。"
	for slot in card_buttons.size():
		var button := card_buttons[slot]
		button.visible = slot < hand.size()
		if not button.visible:
			continue
		var card_id := int(hand[slot])
		var card: Dictionary = cards.get(card_id, {})
		var cost := int(card.get("costs", [0, 0, 0, 0])[2])
		if region:
			# 手牌槽位不再代表卡的身份：门槛按卡种、是否在场按兵团句柄判断。
			var required := ""
			if card_id == REGION_ARCHER_CARD and not barracks_online:
				required = "兵营"
			elif card_id in [REGION_HERO_CARD, REGION_WALL_CARD, REGION_STORM_CARD] and not tactics_online:
				required = "战术所"
			var caption := ""
			if not required.is_empty():
				caption = " · 需" + required
			elif capacity < cost:
				caption = " · 需上限 %d" % cost
			elif resource < cost:
				caption = " · 资源不足"
			if card_id < 0:
				button.text = "%d —" % (slot + 1)
				button.disabled = true
			else:
				button.text = "%d %s %d%s" % [slot + 1, card.get("name", ""), cost, caption]
				button.disabled = not required.is_empty() or resource < cost
			button.modulate = Color("#ffdc91") if slot == selected_slot else Color.WHITE
			button.tooltip_text = str(card.get("name", "")) + "：" + (
				"兵团卡，点地图部署。" if int(card.get("kind", 0)) == 0 else "战术卡，点地图释放。")
			if not required.is_empty():
				button.tooltip_text += " 需要" + required + "。"
			continue
		var required := ""
		if slot == 1 and not barracks_online:
			required = "兵营"
		elif slot >= 4 and not tactics_online:
			required = "战术所"
		var caption := ""
		if deployed.has(slot):
			caption = " · 在场"
		elif not required.is_empty():
			caption = " · 需" + required
		elif capacity < cost:
			caption = " · 需上限 %d" % cost
		elif resource < cost:
			caption = " · 资源不足"
		var key_label := "%d " % (slot + 1) if slot < 4 else ""
		button.text = "%s%s %d%s" % [key_label, card.get("name", ""), cost, caption]
		button.disabled = not deployed.has(slot) and (not required.is_empty() or resource < cost)
		button.modulate = Color("#ffdc91") if slot == selected_slot or slot == squad_slot else Color.WHITE
		button.tooltip_text = card_hints[slot]
		if deployed.has(slot):
			button.tooltip_text += " 点击指挥。"
		elif not required.is_empty():
			button.tooltip_text += " 科技未解锁 · 需要" + required


func _refresh_truces(snap: Dictionary, state: Dictionary, my_player: int) -> void:
	var mine: Dictionary = state.truces[my_player]
	var index := 0
	for partner in 4:
		if partner == my_player:
			continue
		var button := truce_buttons[index]
		index += 1
		button.set_meta("partner", partner)
		var allied := int(mine.partner) == partner
		button.text = "与 %d 号结盟" % (partner + 1)
		if allied:
			button.text = "盟友 %d 号 · %ds" % [partner + 1, int(mine.left)]
		button.disabled = (int(state.opening_left) > 0 or int(mine.partner) >= 0 or
			int(state.truces[partner].partner) >= 0 or int(snap.bases[partner]) <= 0)
		button.tooltip_text = "与该玩家停战 35 秒并共享视野。结束后双方需等待 25 秒才能再结盟。"
