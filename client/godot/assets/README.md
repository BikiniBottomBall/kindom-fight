# 客户端美术与音效

3D 战场在运行时生成。地形与摆件在 [battlefield_3d.gd](../scripts/battlefield_3d.gd)，兵团、建筑和据点低模在 [battle_models.gd](../scripts/battle_models.gd)。

卡面由 [card_view.gd](../scripts/card_view.gd) 绘制，2D 面板和按钮样式在 [ui_style.gd](../scripts/ui_style.gd)。

`sfx/` 保存 8 个 WAV 音效。替换时沿用文件名，或用 `python tools/gen_sfx.py` 重新生成。用 Godot 打开项目或运行 `godot --headless --editor --import --path client/godot` 导入音效。
