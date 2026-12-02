# 项目结构与维护指南

这份文档面向"接手的人"（也包括三个月后的我）。先看这张图，再决定去哪个目录改东西。

```
Cpp_Game_ Work/
├─ src/                     服务端 + 模拟内核（纯 C++20，无第三方依赖）
│  ├─ rts/                  实时对局：模拟、卡牌、地形、AI、协议
│  │  ├─ types.h            单位、建筑、资源点等模拟类型
│  │  ├─ region.cpp/.h      地区争夺的占领、行动点、牌库和进化
│  │  ├─ sim.cpp/.h         权威模拟、移动、战斗和建造
│  │  ├─ cards.cpp          卡牌与单位基础数值
│  │  ├─ terrain.cpp/.h     地图生成（秘密森林 / 双河 / 火山口）+ 连通性保证
│  │  ├─ ai.cpp             内置 AI（占点、出兵、建造、进化、攻打敌方核心）
│  │  └─ wire.cpp/.h        二进制协议编解码
│  ├─ net/                  socket / poller / 拆包
│  └─ (旧回合制代码，可忽略)
├─ tools/                   开发与运维脚本
│  ├─ rts_server.cpp        地区争夺服务端入口（--port / --no-ai / --region-seconds）
│  ├─ rts_bench.cpp         批量对局跑分（平衡性/节奏回归）
│  ├─ serve_wsl.sh          WSL 里编译 + 启动
│  ├─ gen_sfx.py            生成客户端 WAV 音效
│  ├─ tick_probe.py         量服务端 tick 速率（排查"游戏变快"）
│  ├─ speed_probe.cpp       量单位真实移速（排查速度和表里不一致）
│  └─ smoke_rts.py          协议级冒烟测试
├─ client/godot/            Godot 4 表现层（只负责画和发意图，不含规则）
│  ├─ scripts/board.gd      镜头交互、坐标换算、战术标记与标签
│  ├─ scripts/battlefield_3d.gd   45° 正交相机、地形、模型与建筑拾取
│  ├─ scripts/battle_models.gd   低模兵种、建筑、基地和据点
│  ├─ scripts/region_rules.gd    地区争夺显示和放置预检
│  ├─ scripts/snapshot_parser.gd  对局快照解码
│  ├─ scripts/card_view.gd  卡牌自绘控件 + 抽牌/出牌动画
│  ├─ scripts/ui_style.gd   2D 界面面板和按钮样式
│  ├─ scripts/kf_net.gd     网络（收发帧、断线重连）
│  ├─ assets/sfx/           客户端音效
│  └─ tests/                协议、快照与战场投影测试
├─ tests/                   C++ 单测（包含模拟、协议、地形与地区战）
├─ docs/                    设计文档 + ADR + 截图
├─ build*/                  编译产物（已 gitignore）
└─ run-demo.cmd / demo.ps1  一键启动地区争夺（本机服务端 + Godot 客户端）
```

## 我要改 X，该动哪里？

| 想改的东西 | 位置 |
|---|---|
| 单位血量/伤害/速度/造价 | `src/rts/cards.cpp` 的 `kUnitStats` |
| 据点经济、固定牌库和进化条件 | `src/rts/region.cpp` 与 `src/rts/region.h` |
| 地区争夺卡牌显示与进化说明 | `client/godot/scripts/region_rules.gd` |
| 地图形状/森林密度 | `src/rts/terrain.cpp`（`variant == 0` 是「秘密森林」） |
| AI 行为 | `src/rts/ai.cpp`（占领、造塔、进化和攻打核心） |
| 界面布局 | `client/godot/scenes/Main.tscn` 及该场景加载的脚本 |
| 镜头输入和战术标记 | `client/godot/scripts/board.gd` |
| 音效/音乐 | 见下面「音频」一节 |
| 地形色彩与摆件 | `client/godot/scripts/battlefield_3d.gd` |
| 兵种和建筑低模 | `client/godot/scripts/battle_models.gd` |
| 卡面和界面样式 | `client/godot/scripts/card_view.gd` 与 `client/godot/scripts/ui_style.gd` |

## 战场美术

低模由分件网格组成，尺寸以服务端世界坐标为单位。修改模型后，用常用缩放检查兵种轮廓、建筑拾取和放置预览。服务端继续用原来的地图格子计算玩法。

## 音频

音效位于 `client/godot/assets/sfx/`，由 `client/godot/scripts/audio.gd` 加载。[音效文件说明](../client/godot/assets/README.md)

## 常用命令

```powershell
# 一键启动地区争夺
.\run-demo.cmd
.\run-demo.cmd 9701

# 单跑客户端
godot --path client/godot

# C++ 单测
powershell -ExecutionPolicy Bypass -File build.ps1 test        # Windows（MSYS2 g++，不需要 WSL）
wsl bash -lc "cd /mnt/d/Code/DSH/*Game* && ./build.sh test"    # WSL / Linux

# 服务端端到端（真实 TCP，不需要 Godot）
wsl bash -lc "cd /mnt/d/Code/DSH/*Game* && ./build.sh smoke"

# 客户端协议、快照与战场投影测试
bash tools/run_godot_tests.sh

# 平衡/节奏跑分（12 局，出厂节奏 + 门禁；加 --watch 看每局收官状态）
.\build\bin\kingdom_fight_bench.exe --matches 12 --shipping
wsl bash -lc "cd /mnt/d/Code/DSH/*Game* && ./build.sh bench 12"

# 量 tick 速率（排查"游戏像加速"）
wsl bash -lc "cd /mnt/d/Code/DSH/*Game* && python3 tools/tick_probe.py --port 9700"
```

## 约定

- **服务端权威**：客户端不跑任何规则，只发"我要出第几张牌、放在哪、拆哪个、升哪项"。
- **确定性**：模拟里不允许浮点/随机数，全部整数 + 固定种子（同输入必得同结果）。
- **数值集中**：新加常量请放进 `types.h` 或 `cards.cpp` 顶部，不要散落在函数里。
- **一次一功能**：每个功能一个 commit + CHANGELOG 一行，方便回溯。
