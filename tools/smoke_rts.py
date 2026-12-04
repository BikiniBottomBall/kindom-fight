#!/usr/bin/env python3
"""Drive a real hex-region match through the framed TCP protocol.

Default smoke: welcome/map/snapshot contract, deployment delay, weighted moves.
Pass --economy against a --no-ai server to capture a guarded site, verify
resource tower income, dismantle it, and research an evolution at a new tower.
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
DEPLOY, START, END_TURN, MOVE, ATTACK, STRUCTURE = 105, 132, 141, 142, 143, 145
BUILD, DEMOLISH, EVOLVE = 1, 3, 5
RESOURCE_TOWER, EVOLUTION_TOWER, BARRACKS = 1, 2, 5
GUARD_OWNER = -1
ARCHER_RANGE = 2
SMALL_GUARDS, LARGE_GUARDS = 1, 2
EXPECTED_RULES = {
    "attack_cost": 1,
    "capture_checks": 2,
    "evolution_cost": 3,
    "tower_cost": 2,
    "barracks_cost": 4,
    "core_hp": 45,
    "structure_hp": 12,
    "defense_damage": 2,
    "hero_quota": 1,
    "terrain_costs": [1, 0, 2, 1, 0, 0, 1, 2],
}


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
    require(board["cols"] == 33 and board["rows"] == 25, "地图必须是 33x25")
    require(len(board["terrain"]) == board["cols"] * board["rows"], "地图格数不一致")
    require(all(0 <= value <= 7 for value in board["terrain"]), "地图地形值越界")
    require(len(board.get("terrain_rotation", [])) == len(board["terrain"]),
            "terrain_rotation 必须与地形同长")
    require(all(0 <= value <= 5 for value in board["terrain_rotation"]),
            "terrain_rotation 越界")
    require(set(board["terrain"]) >= {0, 1, 2, 3, 4, 5, 6, 7},
            "地图必须实铺八类地形")
    rules = board["rules"]
    require(all(rules.get(key) == value for key, value in EXPECTED_RULES.items()),
            f"地图 rules 契约不正确: {rules}")
    require({card["kind"] for card in board["cards"]} == {"unit", "spell", "hero", "trap", "event"},
            "卡表应覆盖五种牌")
    require(len(board["bases"]) == 4 and len(board["sites"]) == 9,
            "基地或据点数量不正确")
    sizes = [point["size"] for point in board["sites"]]
    incomes = [point["income"] for point in board["sites"]]
    require(sizes == ["small"] * 4 + ["large"] * 5, f"大小资源点分布不正确: {sizes}")
    require(incomes == [1] * 9,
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
    require(state["hand"] == [SPEAR, ARCHER, SPEAR] and state["deck_count"] == 3,
            "初始牌组未正确发牌")
    spear = state["hand_details"][0]
    require((spear["damage"], spear["hp"], spear["cost"], spear["ap"]) == (4, 15, 1, 4),
            "起手长矛的牌面或青林军行动点加成不正确")
    require(any(tower["kind"] == BARRACKS and tower["owner"] == 0 and tower["ready"]
                for tower in state["towers"]), "开局缺少已完工的己方兵营")
    require(len(state["effects"]["event_cells"]) == 4, "地图应有四个公开事件格")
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


def move_once(client, squad_id, target):
    unit = client.squad(squad_id)
    moves = unit["moves"]
    require(bool(moves), "兵团没有合法移动选项")
    best = min(moves, key=lambda option: (
        hex_distance(option[:2], target), option[2], option[0], option[1]
    ))
    before = hex_distance(cell(unit), target)
    client.action(MOVE, struct.pack(">Hhh", squad_id, *best[:2]))
    after = hex_distance(cell(client.squad(squad_id)), target)
    return before, after


def approach(client, squad_id, target, stop_distance, max_turns=30):
    """Move toward target via the server's legal move list until stop_distance.

    stop_distance=2 keeps a ranged attacker just outside a melee guard's region;
    never overshoot below it in one move.
    """
    for _ in range(max_turns * 4):
        unit = client.squad(squad_id)
        current = hex_distance(cell(unit), target)
        if current <= stop_distance:
            return
        if not unit["moves"]:
            client.next_turn()
            continue
        candidates = []
        for option in unit["moves"]:
            distance = hex_distance(option[:2], target)
            if distance >= current:
                continue
            if stop_distance > 0 and distance < stop_distance:
                continue
            candidates.append((distance, option[2], option[0], option[1], option))
        if not candidates:
            # 只存在越过安全距离的走法时，宁可结束回合也不送进守军区域。
            client.next_turn()
            continue
        _, _, _, _, best = min(candidates)
        client.action(MOVE, struct.pack(">Hhh", squad_id, *best[:2]))
    raise ValueError("兵团无法接近目标")


def shoot_guard(client, squad_id, site, max_turns=12):
    """Attack the site guard from range until guards_remaining hits zero."""
    site_id = site["id"]
    for _ in range(max_turns):
        state = client.state
        point = next(item for item in state["sites"] if item["id"] == site_id)
        if point["guards_remaining"] == 0:
            return
        unit = client.squad(squad_id)
        if unit["ap"] < 1:
            client.next_turn()
            continue
        guards = [other for other in state["units"]
                  if other["owner"] == GUARD_OWNER
                  and hex_distance(cell(other), cell(site)) <= 1]
        require(bool(guards), "守军仍在但快照找不到守军单位")
        target = min(guards, key=lambda guard: (
            hex_distance(cell(unit), cell(guard)), guard["id"]
        ))
        require(hex_distance(cell(unit), cell(target)) <= unit["range"],
                "弓手不在守军射程内")
        require(unit["can_attack"], "本回合已经攻击过")
        ap_before = unit["ap"]
        hp_before = target["hp"]
        client.action(ATTACK, struct.pack(">Hhh", squad_id, *cell(target)))
        after = client.squad(squad_id)
        require(after["ap"] == ap_before - 1, "攻击应只扣 1 AP")
        survivor = next((item for item in client.state["units"]
                         if item["id"] == target["id"]), None)
        if survivor is not None:
            require(survivor["hp"] < hp_before, "攻击没有造成伤害")
        client.next_turn()
    raise ValueError("未能清掉资源点守军")


def capture(client, squad_id, site, max_turns=10):
    """Walk into the region and wait for two own-turn capture checks."""
    site_id = site["id"]
    center = cell(site)
    for _ in range(max_turns):
        point = next(item for item in client.state["sites"] if item["id"] == site_id)
        if point["owner"] == 0:
            return point
        unit = client.squad(squad_id)
        if not in_region(client, unit, site):
            approach(client, squad_id, center, 0, max_turns=4)
        client.next_turn()
    point = next(item for item in client.state["sites"] if item["id"] == site_id)
    require(point["owner"] == 0, "两次占领检查后仍未取得资源点")
    return point


def in_region(client, unit, site):
    return hex_distance(cell(unit), cell(site)) <= 1


def clear_and_capture(client, squad_id, site, expected_territory, max_turns=30):
    center = cell(site)
    print(f"[smoke] site {site['id']} approach")
    approach(client, squad_id, center, ARCHER_RANGE, max_turns=max_turns)
    print(f"[smoke] site {site['id']} shoot guards")
    shoot_guard(client, squad_id, site)
    print(f"[smoke] site {site['id']} enter region")
    approach(client, squad_id, center, 0, max_turns=max_turns)
    print(f"[smoke] site {site['id']} capture")
    point = capture(client, squad_id, site, max_turns=max_turns)
    require(client.player()["territory"] == expected_territory,
            f"占点后领地应为 {expected_territory}")
    return point


def build_tower(client, kind, site):
    center = cell(site)
    positions = [pos for pos in client.state["build"] if hex_distance(center, pos) <= 1]
    require(bool(positions), "己方据点没有合法塔位")
    client.action(STRUCTURE, struct.pack(">BBhh", BUILD, kind, *positions[0]))
    return next(tower for tower in client.state["towers"]
                if tower["owner"] == 0 and tower["kind"] == kind
                and hex_distance(center, cell(tower)) <= 1)


def frozen_hand_stats(client):
    fields = ("id", "form", "cost", "hp", "damage", "ap")
    return [tuple(card[field] for field in fields) if card else None
            for card in client.state["hand_details"]]


def run(client, economy):
    board = open_match(client)
    base = cell(board["bases"][0])
    sites = board["sites"]
    small_sites = [site for site in sites if site["size"] == "small"]
    require(len(small_sites) == 4, "小点数量不正确")
    first_site = min(small_sites, key=lambda entry: hex_distance(base, cell(entry)))

    spot = min(client.state["deploy"],
               key=lambda pos: hex_distance(pos, cell(first_site)))
    spear = deploy(client, 0, spot)
    require(client.player()["resources"] == 1, "长矛出牌应花 1 资源")
    empty_neighbor = next(pos for pos in client.state["deploy"]
                          if hex_distance(spot, pos) == 1)
    client.action(MOVE, struct.pack(">Hhh", spear["id"], *empty_neighbor), accepted=False)
    client.next_turn()

    first = client.squad(spear["id"])
    require(first["ap"] == 4 and first["ready"], "长矛未在本方下回合获得 4 AP")
    require(client.player()["resources"] == 2, "家园收入应为 1")
    archer = deploy(client, client.state["hand"].index(ARCHER), client.state["deploy"][0])
    next_hex = min((move for move in first["moves"] if move[2] == 1),
                   key=lambda move: hex_distance(move[:2], cell(first_site)))
    client.action(MOVE, struct.pack(">Hhh", first["id"], *next_hex[:2]))
    require(client.squad(first["id"])["ap"] == 3 and client.squad(archer["id"])["ap"] == 0,
            "移动扣减了错误兵团的行动点")
    require(client.player()["resources"] == 0, "行军改变了资源余额")

    if economy:
        # 用弓手在守军射程外清点，再走进据点占领。
        clear_and_capture(client, archer["id"], first_site, expected_territory=2)
        require(client.player()["earned"] >= 1,
                "成功夺点当回合就应该结算该点收入")

        resources = client.player()["resources"]
        resource_tower = build_tower(client, RESOURCE_TOWER, first_site)
        require(not resource_tower["ready"], "资源塔应在下个本方回合完工")
        require(client.player()["resources"] == resources - board["rules"]["tower_cost"],
                "建塔费用不正确")
        before_income = client.player()["resources"]
        client.next_turn()
        require(client.player()["resources"] == before_income + 3,
                "核心、据点和完工资源塔应各收入 1 点")
        before_refund = client.player()["resources"]
        client.action(STRUCTURE, struct.pack(">BH", DEMOLISH, resource_tower["id"]))
        require(client.player()["resources"] == before_refund + 1, "拆塔应返还 1 点资源")
        evolution = build_tower(client, EVOLUTION_TOWER, first_site)
        client.next_turn()
        before_research = client.player()["resources"]
        old_cards = frozen_hand_stats(client)
        client.action(STRUCTURE, struct.pack(">BHB", EVOLVE, evolution["id"], 3))
        require(client.player()["resources"] == before_research - board["rules"]["evolution_cost"],
                "进化费用不正确")
        require(client.player()["archer_form"] == 0, "研究应在下个本方回合完成")
        client.next_turn()
        require(client.player()["archer_form"] == 2, "弓手未进入速射分支")
        require(frozen_hand_stats(client) == old_cards, "进化改变了已有手牌")
        print("[smoke] 占点、资源塔收入、拆塔返还、进化塔与既有手牌数值通过")
    print("[smoke] 六角地图、开局骰子、初始牌组、轮流行动、延后出兵和独立 AP 通过")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=9700)
    parser.add_argument("--seconds", type=float, default=90.0, help="整套检查的超时秒数")
    parser.add_argument("--economy", action="store_true",
                        help="在 --no-ai 服务端检查占点、资源塔和进化塔")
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
