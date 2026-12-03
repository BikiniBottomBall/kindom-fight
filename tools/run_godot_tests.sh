#!/usr/bin/env bash
# 客户端（Godot）测试。CI 与本机共用同一个入口。
#
#   GODOT_BIN=/path/to/godot ./tools/run_godot_tests.sh
#   HEX_RENDER_TEST=1 ...   # 额外跑真实 OpenGL 截图（需要带窗口的 Godot）
#
# 找不到 Godot 时不算失败：打印提示并 exit 0。跳过 ≠ 通过。
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

find_godot() {
    if [ -n "${GODOT_BIN:-}" ] && [ -x "${GODOT_BIN}" ]; then echo "$GODOT_BIN"; return 0; fi
    for name in godot godot4 Godot; do
        if command -v "$name" >/dev/null 2>&1; then command -v "$name"; return 0; fi
    done
    for candidate in \
        "/mnt/d/steam/steamapps/common/Godot Engine/godot.windows.opt.tools.64.exe" \
        "/d/steam/steamapps/common/Godot Engine/godot.windows.opt.tools.64.exe" \
        "D:/steam/steamapps/common/Godot Engine/godot.windows.opt.tools.64.exe"
    do
        if [ -x "$candidate" ]; then echo "$candidate"; return 0; fi
    done
    return 1
}

GODOT="$(find_godot)" || {
    echo '[skip] 没找到 Godot：客户端测试没跑（不是通过）'
    echo '       设 GODOT_BIN=/path/to/godot 或把 godot 加进 PATH 后重试'
    exit 0
}

echo "[godot] $GODOT"
"$GODOT" --version 2>/dev/null | tail -n 1

status=0
for suite in tests/test_decoder.gd tests/test_hex_coords.gd tests/test_hex_wire.gd tests/test_hex_main.gd tests/test_hex_terrain_assets.gd; do
    echo "--- $suite ---"
    if ! "$GODOT" --headless --path client/godot --script "res://$suite"; then
        echo "[fail] $suite 退出码非 0"
        status=1
    fi
done

if [ "${HEX_RENDER_TEST:-0}" = "1" ]; then
    echo "--- tests/test_hex_render.gd (OpenGL) ---"
    if ! "$GODOT" --path client/godot --script "res://tests/test_hex_render.gd"; then
        echo '[fail] OpenGL 渲染测试失败'
        status=1
    fi
fi

if [ "$status" -ne 0 ]; then
    echo '[godot] 客户端测试有失败'
    exit 1
fi
echo '[godot] 客户端测试全部通过'
