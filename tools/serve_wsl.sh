#!/usr/bin/env bash
# 编译并启动 RTS 服务端（Linux / WSL）。
#
#   ./tools/serve_wsl.sh [port] [easy|normal|hard] [server flags...]
#
# Windows 默认直接启动本机服务端，demo.ps1 -Wsl 可用这个入口验 epoll。
set -euo pipefail

PORT="${1:-9700}"
AI_LEVEL="${2:-normal}"
cd "$(dirname "${BASH_SOURCE[0]}")/.."

OUT="build/server"
mkdir -p "$OUT"
BIN="$OUT/kingdom_fight_server"

SOURCE_MANIFEST="$(find src/rts src/net src/common tools/rts_server.cpp tools/serve_wsl.sh -type f -print0 |
    sort -z | xargs -0 sha256sum)"
STAMP="$BIN.sources"

if [[ ! -x "$BIN" || ! -f "$STAMP" ||
      "$(cat "$STAMP")" != "$(sha256sum "$BIN")"$'\n'"$SOURCE_MANIFEST" ]]; then
    echo "[serve] 编译服务端…"
    g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Wshadow -I src \
        src/rts/*.cpp \
        src/net/protocol.cpp src/net/decoder.cpp src/net/socket.cpp \
        src/net/poller.cpp src/net/poller_select.cpp src/net/poller_epoll.cpp src/net/channel.cpp \
        tools/rts_server.cpp -o "$BIN"
    { sha256sum "$BIN"; printf '%s\n' "$SOURCE_MANIFEST"; } > "$STAMP"
else
    echo "[serve] 二进制是最新的，跳过编译"
fi

echo "[serve] 启动 0.0.0.0:${PORT}"
exec "$BIN" --port "$PORT" --ai-level "$AI_LEVEL" "${@:3}"
