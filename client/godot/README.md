# Godot 客户端（45° 3D 战场与 2D 界面）

> 这个工程只做三件事：**把服务端下发的地图与快照渲染成画面、把玩家的点击打包成指令、播结算界面。**
> 规则判定 / 随机数 / 状态权威 / 胜负计算——一行都没有（ADR 0002 护栏二）。
>
> 判断标准：把这个目录整个删掉，服务端是否仍然完全正确？**是**。

## 在编辑器里为什么看不到画面

`Main.tscn` 只有一个 `Control` + 脚本，**没有任何可见子节点** —— 战场、HUD、开始页、构筑界面
全部是 `main.gd` 在运行时用代码创建/绘制的，而编辑器**不执行 `_ready()`、也不跑 `_draw()`**。
在 Godot 里运行项目后可查看 3D 战场和界面。

为了让编辑器里不至于两眼一抹黑，场景里放了一个 `EditorPlaceholder`（深色底 + 一行说明），
运行时 `main.gd` 的第一件事就是把它 `queue_free()` 掉。

**要看到真正的画面**：先起服务端（卡池/地图都是服务端下发的，没有它会停在「未连接服务端」），
再运行客户端；或者直接在仓库根目录双击 `run-demo.cmd`（服务端 + 客户端一起起）。

```powershell
# 服务端（WSL）
wsl bash -lc "cd /mnt/d/Code/DSH/*Game* && ./tools/serve_wsl.sh 9700"
# 客户端
godot --path client/godot
```

## 渲染约定

- 服务端用 `S2C_Map` 发送 **240×160** 格地形和四个降落点，世界尺寸为 **4800×3200**。客户端将平面坐标映射到 3D 场景的 X/Z 轴。
- `battlefield_3d.gd` 使用固定朝向的 45° 正交镜头。右键或中键拖动平移，滚轮围绕光标缩放，「全图」回到全局视图。
- `board.gd` 将部署、建造、施法和下令的点击转换为平面坐标。查看、修复或拆除建筑时，点击可见模型。
- 领地、占领圈和放置预览贴地绘制。生命值、占领进度和据点名称保持朝向屏幕，卡牌和工具栏使用 2D 控件。

## 跑起来

```powershell
# 先起服务端（在仓库根目录）
.\demo.ps1

# 或者分开：WSL 起服务端 + 单独开客户端
godot --path client/godot
```

## 操作

| 操作 | 说明 |
|---|---|
| 点手牌 / 按 `1`–`4` | 选卡 |
| 点战场 | 选择建筑或确认当前指令的落点 |
| `Esc` | 取消 |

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
│   └── main.gd            连接 / 构筑 / 对局 / 结算 的状态机
└── tests/
    ├── golden_frames.txt  协议契约向量（C++ 侧读同一份）
    ├── test_decoder.gd    脱网协议测试
    ├── test_snapshot.gd   快照解析测试
    └── test_board_projection.gd  投影、缩放锚点与建筑拾取测试
```

## 调试参数（`--` 之后的都是自定义参数）

```powershell
godot --path client/godot -- --autodeck          # 自动选前 6 张，跳过构筑
godot --path client/godot -- --autodeck --bot    # 再让客户端自己出牌（演示/录屏）
godot --path client/godot -- --autodeck --selftest   # 合成一次鼠标点击，验证"选牌→点战场→回执"
godot --path client/godot -- "--shot=D:\a.png" "--shot-delay=20"   # 20 秒后截图并退出
godot --path client/godot -- "--server=172.27.72.9"               # 连别的地址
```

`--selftest` 不是摆设：它抓出过一个真 bug——根 `Control` 默认 `MOUSE_FILTER_STOP`，
会把整屏鼠标事件吃掉，导致"能选牌、点战场没反应"。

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

测试覆盖协议编解码、快照解析、镜头投影和建筑拾取。可用 `GODOT_BIN` 指定 Godot 可执行文件。
