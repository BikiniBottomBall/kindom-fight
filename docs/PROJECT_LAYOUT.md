# 项目结构与维护指南

正常入口为六角格回合制地区争夺。C++ 服务端计算骰点、命令合法性、占领、进化和胜负。Godot 使用服务端发来的状态绘制 45° 战场，并发送玩家命令。

| 想改的东西 | 位置 |
|---|---|
| 六角地图、移动、攻击、回合、经济和进化 | `src/rts/hex_match.cpp` 和 `hex_match.h` |
| 对手行动 | `src/rts/hex_ai.cpp` |
| 六角对局消息 | `src/rts/hex_wire.cpp` 和 `client/godot/scripts/hex_wire.gd` |
| 服务端入口、桌位与消息分发 | `tools/rts_server.cpp` |
| 帧格式、拆包、socket 和 poller | `src/net/` |
| 客户端入口与界面 | `client/godot/project.godot` 中指定的主场景及脚本 |
| 帧解码与连接 | `client/godot/scripts/kf_protocol.gd` 和 `kf_net.gd` |
| 低模、卡牌和通用面板样式 | `client/godot/scripts/battle_models.gd`、`card_view.gd` 和 `ui_style.gd` |
| 音效 | `client/godot/scripts/audio.gd` 与 `client/godot/assets/sfx/` |
| 测试 | `tests/`、`client/godot/tests/` 与 `tools/smoke_rts.py` |

坐标用列和行表示。棋盘采用尖顶正六边形，奇数行向右偏移半格。服务端按整数格坐标计算六邻居、可达范围和射程。客户端在 X/Z 平面绘制六边形与棋子，显示服务端提供的合法落点。开局骰点可以用固定种子复现。

`src/rts/sim.cpp`、`region.cpp` 和 `tools/rts_bench.cpp` 提供旧实时规则的回归与跑分。早期回合制战略原型位于 `src/logic/`。

## 常用命令

```powershell
# 一键启动六角格地区争夺
.\run-demo.cmd
.\run-demo.cmd 9701

# C++ 单测
powershell -ExecutionPolicy Bypass -File build.ps1 test

# 真实 TCP 占点与进化验收，在另一个终端运行脚本
.\build\bin\kingdom_fight_server.exe --port 9799 --no-ai
python tools/smoke_rts.py --port 9799 --economy

# 客户端协议、对局与投影
bash tools/run_godot_tests.sh

# WSL 下启动服务端
powershell -ExecutionPolicy Bypass -File demo.ps1 -Wsl
```

生成的音效和战场美术见 [美术与音效文件说明](../client/godot/assets/README.md)。
