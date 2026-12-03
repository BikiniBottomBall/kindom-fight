#!/usr/bin/env python3
"""Drive a real hex-region match through the framed TCP protocol.

Run the default smoke against a regular server. Pass --economy with a --no-ai
server to advance through capture, construction and both evolution thresholds.
"""

import argparse
from collections import deque
import json
import socket
import struct
import sys
import time

HEADER = struct.Struct(">HBHII")
MAGIC = 0x4B46
PROTOCOL_VERSION = 1
SPEAR, ARCHER = 40, 41
WELCOME, SNAPSHOT, ERROR, MAP, ACK = 101, 106, 108, 111, 144
DEPLOY, EVOLVE, BUILD, START, END_TURN, MOVE, ATTACK = 105, 116, 123, 132, 141, 142, 143
GUARD_OWNER = -1
SPEAR_DAMAGE = 160
SMALL_INCOME, LARGE_INCOME = 1, 2
SMALL_GUARDS, LARGE_GUARDS = 1, 2


def require(condition, details):
    if not condition:
        raise ValueError(details)


def hex_distance(a, b):
    aq, ar = a
    bq, br = b
    dq = (aq - ar // 2) - (bq - br // 2)
    dr = ar - br
    return max(abs(dq), abs(dr), abs(dq + dr))


def cell(item):
    return item["q"], item["r"]


class Client:
    def __init__(self, connection, seconds):
        self.connection = connection
        self.deadline = time.monotonic() + seconds
        self.buffer = bytearray()
        self.frames = deque()
        self.sequence = 0
        self.state = None

    def send(self, command, payload=b""):
        self.sequence += 1
        self.connection.sendall(HEADER.pack(
            MAGIC, PROTOCOL_VERSION, command, self.sequence, len(payload)
        ) + payload)

    def receive(self, expected, predicate=lambda _: True):
        while time.monotonic() < self.deadline:
            if not self.frames:
                self.read_frames()
                continue
            command, payload = self.frames.popleft()
            if command == ERROR:
                raise ValueError("server error: " + payload[2:].decode("utf-8"))
            if command == SNAPSHOT:
                self.state = json.loads(payload)
                require(self.state["version"] == 1, "unexpected state version")
                payload = self.state
            if command == expected and predicate(payload):
                return payload
        raise TimeoutError(f"等待消息 {expected} 超时")

    def read_frames(self):
        try:
            data = self.connection.recv(65536)
        except socket.timeout:
            return
        require(data, "服务端提前断开")
        self.buffer.extend(data)
        while len(self.buffer) >= HEADER.size:
            magic, version, cmd, _, size = HEADER.unpack_from(self.buffer)
            require((magic, version) == (MAGIC, PROTOCOL_VERSION), "帧头不正确")
            require(size <= 64 * 1024, f"帧过长: {size}")
            end = HEADER.size + size
            if end > len(self.buffer):
                return
            self.frames.append((cmd, bytes(self.buffer[HEADER.size:end])))
            del self.buffer[:end]

    def action(self, command, payload=b"", *, accepted=True):
        before = self.state["revision"]
        self.send(command, payload)
        reply = json.loads(self.receive(ACK))
        require(reply["command"] == command, f"指令回执不匹配: {reply}")
        require((reply["result"] == 0) == accepted, f"指令 {command} 回执异常: {reply}")
        if accepted and self.state["revision"] <= before:
            self.receive(SNAPSHOT, lambda state: state["revision"] > before)
        return self.state

    def next_turn(self):
        previous_round = self.state["round"]
        self.action(END_TURN)
        if self.state["active"] != 0:
            self.receive(SNAPSHOT, lambda state: state["active"] == 0 or state["winner"] != -2)
        require(self.state["winner"] == -2, "烟雾测试中对局提前结束")
        require(self.state["round"] == previous_round + 1, "本方连续两个回合的轮数不连续")
        return self.state

    def squad(self, squad_id):
        return next(unit for unit in self.state["units"] if unit["id"] == squad_id)

    def player(self):
        return self.state["players"][0]


def open_match(client):
    welcome = client.receive(WELCOME)
    require(len(welcome) >= 10, "欢迎消息过短")
    require(welcome[0] == 0 and list(welcome[3:7]) == [4, 6, 3, 2],
            "欢迎消息的座位、牌组或卡池不正确")
    stamp_size = struct.unpack_from(">H", welcome, 7)[0]
    stamp_end = 9 + stamp_size
    require(welcome[stamp_end:] == bytes([3]), "该服务端未运行六角格回合制")
    print("[smoke]", welcome[9:stamp_end].decode("utf-8"))

    client.send(START, bytes([2]))
    board = json.loads(client.receive(MAP))
    require(board["version"] == 1 and board["layout"] == "odd-r", "地图版本不正确")
    require(len(board["terrain"]) == board["cols"] * board["rows"], "地图格数不一致")
    require(len(board["bases"]) == 4 and len(board["sites"]) == 9, "基地或据点数量不正确")
    sizes = [point["size"] for point in board["sites"]]
    incomes = [point["income"] for point in board["sites"]]
    require(sizes == ["small"] * 4 + ["large"] * 5, f"大小资源点分布不正确: {sizes}")
    require(incomes == [SMALL_INCOME] * 4 + [LARGE_INCOME] * 5,
            f"资源点收入契约不正确: {incomes}")
    require(board["alliances"][0] == 2 and sorted(board["alliances"]) == [0, 1, 2, 3],
            "选择的阵营颜色映射不正确")
    state = client.receive(SNAPSHOT, lambda state: state["active"] == 0)
    guards = [unit for unit in state["units"] if unit["owner"] == GUARD_OWNER]
    require(len(guards) == 14, f"初始守军数量不正确: {len(guards)}")
    require([point["guards_remaining"] for point in state["sites"]]
            == [SMALL_GUARDS] * 4 + [LARGE_GUARDS] * 5,
            "快照里的守军剩余数不正确")
    require(sorted(state["order"]) == [0, 1, 2, 3], "先手顺序必须覆盖四家")
    require(len(state["rolls"]) >= 4 and all(
        1 <= roll["a"] <= 20 and 1 <= roll["b"] <= 20
        and roll["total"] == roll["a"] + roll["b"] for roll in state["rolls"]
    ), "掷骰记录不符合 2D20")
    opening_totals = {}
    for roll in state["rolls"]:
        opening_totals.setdefault(roll["player"], roll["total"])
    ranked_totals = [opening_totals[seat] for seat in state["order"]]
    require(ranked_totals == sorted(ranked_totals, reverse=True), "初次骰点不同的阵营顺序错误")
    require(state["hand"] == [SPEAR, ARCHER, SPEAR] and state["deck_count"] == 3,
            "固定牌组未正确发牌")
    require(client.player()["resources"] == 2 and client.player()["territory"] == 1,
            "人类开局资源或领地不正确")
    return board


def deploy(client, slot, position):
    before = {unit["id"] for unit in client.state["units"]}
    state = client.action(DEPLOY, struct.pack(">Bhh", slot, *position))
    spawned = [unit for unit in state["units"] if unit["id"] not in before]
    require(len(spawned) == 1 and spawned[0]["owner"] == 0, "部署未产生己方兵团")
    require(not spawned[0]["ready"] and spawned[0]["ap"] == 0, "刚部署的兵团已获得行动力")
    return spawned[0]


def test_capture_and_evolution(client, site, spear):
    # Starting point belongs to the opponent or is neutral until our capture succeeds.
    def state_of_site():
        return next(point for point in client.state["sites"] if point["id"] == site["id"])

    def guards_at_site():
        return [unit for unit in client.state["units"]
                if unit["owner"] == GUARD_OWNER
                and hex_distance(cell(unit), cell(site)) <= 1]

    # 守军站在中心，先走到中心邻格（射程内）；中心格被守军占住，无法踏入。
    for _ in range(8):
        unit = client.squad(spear["id"])
        if hex_distance(cell(unit), cell(site)) <= 1:
            break
        moves = sorted(unit["moves"], key=lambda option: (
            hex_distance(option[:2], cell(site)), option[2]
        ))
        require(moves and hex_distance(moves[0][:2], cell(site)) < hex_distance(cell(unit), cell(site)),
                "测试兵团无法接近资源点")
        client.action(MOVE, struct.pack(">Hhh", unit["id"], *moves[0][:2]))
        if hex_distance(cell(client.squad(unit["id"])), cell(site)) > 1:
            client.next_turn()
    else:
        raise ValueError("测试兵团未能抵达守军射程")

    unit = client.squad(spear["id"])
    require(hex_distance(cell(unit), cell(site)) <= 1, "测试兵团不在守军射程内")
    require(unit["can_attack"], "抵达守军身边后本回合应该还能攻击")
    blocked = state_of_site()
    require(blocked["guards_remaining"] == 1,
            f"小点中心应有一队中立长矛守军: {blocked}")
    # 守军存活时区域受保护：不能开始占领。
    require(blocked["capturer"] == -1 and blocked["progress"] == 0,
            f"守军存活时不应开始占领: {blocked}")

    # 600 血的守军需要 4 次普通攻击击败，每次伤害 160。守军只在本方结束回合时反击。
    attacks = 0
    for _ in range(12):
        unit = client.squad(spear["id"])
        guards = guards_at_site()
        if not guards:
            break
        require(unit["can_attack"], "守军还活着但本回合不能攻击")
        target = min(guards, key=lambda guard: (
            hex_distance(cell(unit), cell(guard)), guard["id"]
        ))
        require(hex_distance(cell(unit), cell(target)) <= unit["range"], "守军不在射程内")
        hp_before = target["hp"]
        client.action(ATTACK, struct.pack(">Hhh", spear["id"], *cell(target)))
        attacks += 1
        survivors = [unit_state for unit_state in client.state["units"]
                     if unit_state["id"] == target["id"]]
        if survivors:
            require(survivors[0]["hp"] == hp_before - SPEAR_DAMAGE,
                    "守军没有走普通兵团伤害路径")
        client.next_turn()

    require(attacks >= 1, "没有对守军发起攻击")
    require(not guards_at_site(), "守军未被清空")
    require(state_of_site()["guards_remaining"] == 0, "快照未反映守军已清空")

    # 清空当回合结束即开始原占领；下一次自己回合应看到进度 1。
    staged = state_of_site()
    require(staged["capturer"] == 0 and staged["progress"] == 1 and staged["owner"] != 0,
            f"清掉守军后第一个占领检查不正确: {staged}")
    client.next_turn()
    require(state_of_site()["owner"] == 0 and client.player()["territory"] == 2,
            "连续两次占领检查后未获得领地")
    require(client.player()["earned"] == 0, "夺点当回合发放了据点收入")

    arrow_cell = next(pos for pos in client.state["build"] if hex_distance(pos, cell(site)) <= 1)
    client.action(BUILD, struct.pack(">hh", *arrow_cell))
    require(any(cell(tower) == tuple(arrow_cell) and not tower["ready"]
                for tower in client.state["towers"]), "箭塔跳过了施工回合")
    client.next_turn()
    require(any(cell(tower) == tuple(arrow_cell) and tower["ready"]
                for tower in client.state["towers"]), "箭塔未在下回合完工")

    for earned in range(1, 8):
        require(client.player()["earned"] == earned, "据点资源应每回合增加 1")
        require(client.player()["passive_unlocked"] == (earned >= 3), "被动门槛不正确")
        require(client.player()["evolution_unlocked"] == (earned >= 7), "进化门槛不正确")
        if earned < 7:
            client.next_turn()

    old_resources = client.player()["resources"]
    old_cards = client.state["hand"]
    client.action(EVOLVE, bytes([0]))
    require(client.player()["spear_form"] == 1 and client.player()["resources"] == old_resources - 7,
            "长矛进化未使用原牌身份与 7 资源费用")
    require(client.state["hand"] == old_cards, "进化改变了牌组中的原始种类 ID")
    require(client.squad(spear["id"])["max_hp"] == spear["max_hp"],
            "进化改变了已经部署的兵团")
    new_spear = deploy(client, old_cards.index(SPEAR), client.state["deploy"][0])
    require(new_spear["form"] == 1 and new_spear["max_hp"] > spear["max_hp"],
            "后续部署未得到进化形态")
    print("[smoke] 两回合攻占、箭塔完工、据点收入、两级解锁和原卡进化通过")


def run(client, economy):
    board = open_match(client)
    base = cell(board["bases"][0])
    site = min(board["sites"], key=lambda entry: hex_distance(base, cell(entry)))
    spot = min(client.state["deploy"], key=lambda pos: hex_distance(pos, cell(site)))
    spear = deploy(client, 0, spot)
    require(client.player()["resources"] == 1, "长矛出牌应花 1 资源")
    empty_neighbor = next(pos for pos in client.state["deploy"] if hex_distance(spot, pos) == 1)
    client.action(MOVE, struct.pack(">Hhh", spear["id"], *empty_neighbor), accepted=False)
    client.next_turn()

    first = client.squad(spear["id"])
    require(first["ap"] == 3 and first["ready"], "长矛未在本方下回合获得 3 AP")
    require(client.player()["resources"] == 2, "家园收入应为 1")
    archer = deploy(client, client.state["hand"].index(ARCHER), client.state["deploy"][0])
    next_hex = min((move for move in first["moves"] if move[2] == 1),
                   key=lambda move: hex_distance(move[:2], cell(site)))
    client.action(MOVE, struct.pack(">Hhh", first["id"], *next_hex[:2]))
    require(client.squad(first["id"])["ap"] == 2 and client.squad(archer["id"])["ap"] == 0,
            "移动扣减了错误兵团的行动点")
    require(client.player()["resources"] == 0, "行军改变了资源余额")

    if economy:
        test_capture_and_evolution(client, site, spear)
    print("[smoke] 六角地图、开局骰子、固定手牌、轮流行动、延后出兵和独立 AP 通过")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=9700)
    parser.add_argument("--seconds", type=float, default=20.0, help="整套检查的超时秒数")
    parser.add_argument("--economy", action="store_true", help="在 --no-ai 服务端检查占领与进化")
    args = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    try:
        connection = socket.create_connection((args.host, args.port), timeout=5)
    except OSError as err:
        print(f"[smoke] 连接失败: {err}")
        return 2
    with connection:
        connection.settimeout(0.1)
        try:
            run(Client(connection, args.seconds), args.economy)
        except (ValueError, KeyError, StopIteration, OSError) as err:
            print(f"[smoke] 验证失败: {type(err).__name__}: {err}")
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
