# Godot 客户端（45° 3D 战场与 2D 界面）

> 这个工程只做三件事：**把服务端下发的地图与快照渲染成画面、把玩家的点击打包成指令、播结算界面。**
> 规则判定 / 随机数 / 状态权威 / 胜负计算——一行都没有（ADR 0002 护栏二）。
>
> 判断标准：把这个目录整个删掉，服务端是否仍然完全正确？**是**。

## 在编辑器里为什么看不到画面

`Main.tscn` 包含根 `Control` 和一张编辑器占位图。地区争夺的战场、开始页、进化面板和结算页由
`main.gd` 在运行时创建。在 Godot 里运行项目后可查看 3D 战场和界面。

为了让编辑器里不至于两眼一抹黑，场景里放了一个 `EditorPlaceholder`（深色底 + 一行说明），
运行时 `main.gd` 的第一件事就是把它 `queue_free()` 掉。

**要看到真正的画面**：先起服务端（卡池/地图都是服务端下发的，没有它会停在「未连接服务端」），
再运行客户端；或者直接在仓库根目录双击 `run-demo.cmd`（服务端 + 客户端一起起）。

```powershell
# 从仓库根目录分别启动服务端和客户端
.\build\bin\kingdom_fight_server.exe --port 9700
godot --path client/godot -- --port=9700
```

## 渲染约定

- 服务端用 `S2C_Map` 发送 **240×160** 格地形和四个降落点，世界尺寸为 **4800×3200**。客户端将平面坐标映射到 3D 场景的 X/Z 轴。
- `battlefield_3d.gd` 使用固定朝向的 45° 正交镜头。右键或中键拖动平移，滚轮围绕光标缩放，「全图」回到全局视图。
- `board.gd` 将部署、建造和兵团下令的点击转换为平面坐标。
- 领地、占领圈和放置预览贴地绘制。生命值、占领进度和据点名称保持朝向屏幕，卡牌和工具栏使用 2D 控件。

## 操作

| 操作 | 说明 |
|---|---|
| 点手牌或按 `1`–`3` | 选卡，然后点基地附近部署 |
| 点兵团 | 选择进攻、驻守或撤回 |
| 点「建造箭塔」 | 选择己方领地内的建造位置 |
| `Esc` | 取消当前选择或打开暂停菜单 |

## 目录

```
client/godot/
├── project.godot          1600×900，canvas_items 拉伸
├── scenes/Main.tscn       只有一根骨架节点，界面全部由 main.gd 建出来
├── scripts/
│   ├── kf_protocol.gd     帧编解码（纯函数，不碰 socket）
│   ├── kf_net.gd          StreamPeerTCP 轮询 + 喂字节 + 派发消息
│   ├── board.gd           镜头交互、坐标换算、战术标记与标签
│   ├── battlefield_3d.gd  正交相机、地形、模型摆放与建筑拾取
│   ├── battle_models.gd   低模兵种、建筑、基地和据点
│   ├── snapshot_parser.gd 地图对局快照与地区扩展解码
│   ├── region_rules.gd    卡牌、进化状态和领地放置预检
│   └── main.gd            连接、阵营选择、对局和结算的状态机
└── tests/
    ├── golden_frames.txt  协议契约向量（C++ 侧读同一份）
    ├── test_decoder.gd    脱网协议测试
    ├── test_snapshot.gd   快照解析测试
    ├── test_region_wire.gd 地区争夺快照与规则显示测试
    ├── test_region_hud.gd  地区争夺界面夹具测试
    └── test_board_projection.gd  投影、缩放锚点与建筑拾取测试
```

## 调试参数（`--` 之后的都是自定义参数）

```powershell
godot --headless --path client/godot -- --uitest --port=9700
godot --path client/godot -- "--shot=D:\region.png" "--shot-delay=20"
godot --path client/godot -- --server=127.0.0.1 --port=9701
```

`--uitest` 连接真实服务端，自动检查选阵营、部署、兵团下令、造塔和进化面板的解锁提示。可用
`--no-ai` 启动服务端来隔离此测试。

## 三条规矩（详见 docs/adr/0002-godot-client.md）

1. **解码器是纯函数，不碰 socket。** `StreamPeerTCP` 只负责 `poll()` + `get_partial_data()`。
2. **大端读取只有 `KFProtocol._be16/_be32` 两个入口。** 禁止 `PackedByteArray.decode_u16/u32/u64`
   —— Godot 的 `decode_*` 默认小端，和协议相反。CI 有 grep 检查。
3. **golden 向量是唯一契约。** 改帧格式 = 同时改 `src/net/protocol.h`、`kf_protocol.gd`、
   `tests/golden_frames.txt` 三处。

## 客户端测试

```powershell
bash tools/run_godot_tests.sh
```

测试覆盖协议编解码、地区争夺快照与界面、镜头投影和建筑拾取。可用 `GODOT_BIN` 指定 Godot 可执行文件。
