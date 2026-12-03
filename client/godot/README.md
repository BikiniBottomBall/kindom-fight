# Godot 六角格地区争夺客户端

从仓库根目录双击 `run-demo.cmd` 启动当前服务端和客户端。Godot 编辑器的 F5 只启动客户端，需先有服务端在监听。

```powershell
.\build\bin\kingdom_fight_server.exe --port 9700
godot --path client/godot -- --port=9700
```

## 战场操作

- 点手牌或按 `1`–`3`，再选家园内的高亮格部署。
- 点己方兵团查看行动点、射程和攻击机会。绿色格可移动，红色敌方格可攻击。
- 选择「建造箭塔」后点高亮格。完成本方操作后点「结束回合」。
- 滚轮缩放，右键或中键拖动平移，「全图」恢复棋盘视野。

## 客户端结构

- `scripts/hex_main.gd` 管理连接、骰点与出手顺序、回合和操作界面。
- `scripts/hex_board.gd` 与 `hex_battlefield.gd` 绘制 45° 俯视的 3D 六角棋盘、棋子和标记。拾取使用同一套平面坐标换算。
- `scripts/hex_rules.gd` 提供 odd-r 六角坐标和卡牌展示信息。服务器返回可移动、可攻击、可部署和可建造的格子。
- `scripts/hex_wire.gd` 解码 mode 3 地图和快照，并按大端编码行动指令。它使用既有的 `kf_net.gd` 和 `kf_protocol.gd`。

## 测试

```powershell
bash tools/run_godot_tests.sh
godot --headless --path client/godot -- --uitest --port=9700
godot --path client/godot -- "--shot=D:\hex-match.png" "--shot-delay=10"
```

`--uitest` 需要真实服务端，建议以 `--no-ai` 启动，便于隔离玩家指令。可通过 `GODOT_BIN` 指定测试用的 Godot 可执行文件。
