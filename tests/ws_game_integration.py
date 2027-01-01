#!/usr/bin/env python3
"""账号、房间、双人 BO3、多人、观战和 AI 的真实 WebSocket 集成验收。"""
import secrets
import sys
import time
from pathlib import Path

from ws_protocol_integration import free_port, launch_server, stop_server
from ws_test_client import TestClient

HOST = "127.0.0.1"
PASSWORD = "secret123"
CLIENTS = []
ASSERTIONS = 0


def expect(condition, label):
    global ASSERTIONS
    ASSERTIONS += 1
    if not condition:
        raise AssertionError(label)
    print(f"[OK] {label}", flush=True)


def user(port, tag, name=None):
    client = TestClient(HOST, port)
    CLIENTS.append(client)
    client.hello()
    username = (tag + secrets.token_hex(6))[:20]
    registered = client.register(username, PASSWORD, name or username)
    expect(registered.get("ok") is True and registered.get("pid", 0) > 0, f"注册 {tag}")
    if not CLIENTS[:-1]:
        client.send("RENAME", name="未登录")
        expect(client.wait_for("ERROR").get("code") == "UNAUTHORIZED", "注册后不自动登录")
    logged = client.login(username, PASSWORD)
    expect(logged.get("ok") is True and logged.get("pid") == registered.get("pid"), f"登录 {tag}")
    return client, username, registered["pid"]


def create_room(host, mode="DUEL", maximum=2):
    host.send("CREATE_ROOM", mode=mode, max_players=maximum)
    ack = host.wait_for("CREATE_ROOM_ACK")
    expect(ack.get("ok") is True, f"创建 {mode} 房")
    code = ack["room"]["code"]
    expect(isinstance(code, str) and len(code) == 4 and code.isdigit(), "房间码为 4 位字符串")
    host.wait_for("ROOM_INFO", predicate=lambda m: m["room"]["code"] == code)
    return code


def join_room(client, code, expected_count):
    client.send("JOIN_ROOM", room_code=code)
    ack = client.wait_for("JOIN_ACK")
    expect(ack.get("ok") is True, f"加入房间 {code}")
    client.wait_for("ROOM_INFO", predicate=lambda m: m["room"]["code"] == code and
                    len(m["room"]["players"]) == expected_count)


def begin_room(host, everyone, mode):
    host.send("START_GAME")
    for client in everyone:
        start = client.wait_for("GAME_START")
        expect(start.get("mode") == mode, f"{mode} GAME_START")
    return wait_round(everyone, 1, 1 if mode == "DUEL" else None)


def wait_round(everyone, round_no, set_no=None, timeout=15):
    messages = []
    for client in everyone:
        message = client.wait_for("ROUND_START", timeout=timeout,
                                  predicate=lambda m: m.get("round_no") == round_no and
                                  (set_no is None or m.get("set_no") == set_no))
        messages.append(message)
    return messages


def submit(client, specification):
    client.send("ACTION", **specification)
    return client.wait_for("ACTION_ACK")


def play_round(everyone, specifications, timeout=15):
    for client, specification in zip(everyone, specifications):
        client.send("ACTION", **specification)
    acknowledgements = [client.wait_for("ACTION_ACK") for client in everyone]
    results = [client.wait_for("ROUND_RESULT", timeout=timeout) for client in everyone]
    for result in results:
        for message in results[1:]:
            expect(message.get("round_no") == result.get("round_no") and
                   message.get("deaths") == result.get("deaths"), "各客户端回合结果一致")
    return acknowledgements, results


def return_lobby(client):
    client.send("BACK_TO_LOBBY")
    expect(client.wait_for("BACK_TO_LOBBY_ACK").get("ok") is True, "结算后返回大厅")


def test_accounts_rooms_duel(port):
    print("== 账号、大厅、房间与双人 BO3 ==", flush=True)
    a, a_username, a_pid = user(port, "a", "牛仔A")
    b, b_username, b_pid = user(port, "b", "牛仔B")

    probe = TestClient(HOST, port)
    CLIENTS.append(probe)
    probe.hello()
    expect(probe.register(a_username, PASSWORD).get("ok") is False, "用户名唯一")
    expect(probe.login(a_username, "wrong-password").get("ok") is False, "错误密码被拒绝")

    # 同账号在新网页重新登录：新连接接管，旧连接被断开，账号不再被旧会话永久占用。
    takeover_name = ("tk" + secrets.token_hex(6))[:20]
    old_client = TestClient(HOST, port)
    CLIENTS.append(old_client)
    old_client.hello()
    expect(old_client.register(takeover_name, PASSWORD).get("ok") is True, "准备顶号测试账号")
    expect(old_client.login(takeover_name, PASSWORD).get("ok") is True, "顶号测试账号首次登录")
    new_client = TestClient(HOST, port)
    CLIENTS.append(new_client)
    new_client.hello()
    expect(new_client.login(takeover_name, PASSWORD).get("ok") is True, "新连接登录顶掉旧连接")
    deadline = time.monotonic() + 3
    while not old_client.closed and time.monotonic() < deadline:
        time.sleep(0.05)
    expect(old_client.closed, "旧连接被服务器断开")
    new_client.send("RENAME", name="顶号成功")
    expect(new_client.wait_for("RENAME_ACK").get("name") == "顶号成功", "顶号后新连接可正常操作")
    new_client.close()
    old_client.close()

    a.send("RENAME", name="荒野镖客")
    expect(a.wait_for("RENAME_ACK").get("name") == "荒野镖客", "大厅改名")
    for mode in ("DUEL", "MULTI"):
        for period in ("DAILY", "TOTAL"):
            a.send("GET_LEADERBOARD", mode=mode, period=period)
            board = a.wait_for("LEADERBOARD", predicate=lambda m: m.get("mode") == mode and
                               m.get("period") == period)
            expect(board.get("ok") is True and isinstance(board.get("entries"), list),
                   f"四榜查询 {mode}/{period}")

    a.send("CREATE_ROOM", mode="DUEL", max_players=4294967298)
    expect(a.wait_for("CREATE_ROOM_ACK").get("ok") is False, "超大 max_players 不发生整数截断")

    relogin_name = ("re" + secrets.token_hex(6))[:20]
    relogin = TestClient(HOST, port)
    CLIENTS.append(relogin)
    relogin.hello()
    expect(relogin.register(relogin_name, PASSWORD).get("ok") is True, "准备关闭重登账号")
    expect(relogin.login(relogin_name, PASSWORD).get("ok") is True, "关闭重登账号首次登录")
    relogin.close()
    replacement = TestClient(HOST, port)
    CLIENTS.append(replacement)
    replacement.hello()
    expect(replacement.login(relogin_name, PASSWORD).get("ok") is True, "旧连接关闭后可立即重新登录")
    replacement.close()

    transfer_code = create_room(a)
    a.send("RENAME", name="房间内改名")
    expect(a.wait_for("RENAME_ACK").get("ok") is False, "仅大厅空闲可改名")
    join_room(b, transfer_code, 2)
    a.send("LEAVE_ROOM")
    expect(a.wait_for("LEAVE_ROOM_ACK").get("ok") is True, "房主等待阶段退出")
    transferred = b.wait_for("ROOM_INFO", predicate=lambda m: len(m["room"]["players"]) == 1)
    expect(transferred["room"]["host"] == b_pid, "等待阶段房主转移")
    b.send("LEAVE_ROOM")
    expect(b.wait_for("LEAVE_ROOM_ACK").get("ok") is True, "剩余成员退出并销毁房间")

    c, _, _ = user(port, "c", "牛仔C")
    code = create_room(a)
    b.send("ROOM_QUERY", room_code=code)
    preview = b.wait_for("ROOM_PREVIEW")
    expect(preview.get("ok") is True and preview.get("code") == code and
           preview.get("host_name") == "荒野镖客", "加入前房间预览")
    join_room(b, code, 2)
    a.wait_for("ROOM_INFO", predicate=lambda m: len(m["room"]["players"]) == 2)
    c.send("JOIN_ROOM", room_code=code)
    expect(c.wait_for("JOIN_ACK").get("ok") is False, "满员拒绝加入")
    b.send("START_GAME")
    expect(b.wait_for("ERROR").get("code") == "START_REJECTED", "非房主不能开始")

    wait_round_messages = begin_room(a, [a, b], "DUEL")
    expect(wait_round_messages[0]["players"][0]["ammo"] == 0, "BO3 初始弹药为 0")

    low = submit(a, {"act": "GUN"})
    expect(low.get("ok") is True and low.get("effective_act") == "RELOAD" and
           low.get("warning") == "LOW_AMMO_RELOAD", "低弹开枪兜底 RELOAD 并告警")
    expect(submit(a, {"act": "GUN"}).get("ok") is False, "首次提交锁定，重复提交拒绝")
    results = [a.wait_for("ROUND_RESULT", timeout=13), b.wait_for("ROUND_RESULT", timeout=13)]
    expect(all(result.get("round_no") == 1 and not result.get("deaths") for result in results),
           "未提交玩家 10 秒超时默认 RELOAD")
    expect(all(p["ammo"] == 1 for p in results[0]["players"]), "超时/兜底后双方各得 1 弹")
    expect(all(isinstance(result.get("events"), list) for result in results),
           "ROUND_RESULT 带 events[]")
    low_action = next(action for action in results[0]["actions"] if action["pid"] == a_pid)
    other_action = next(action for action in results[0]["actions"] if action["pid"] == b_pid)
    expect(low_action.get("act") == "RELOAD" and low_action.get("requested_act") == "GUN" and
           low_action.get("warning") == "LOW_AMMO_RELOAD" and
           "requested_act" not in other_action and "warning" not in other_action,
           "actions[] 仅兜底时公开 requested_act 与 warning")
    expect(results[0]["events"] == [], "首轮无有效攻击时 events 为空")

    result_at = time.monotonic()
    wait_round([a, b], 2, 1)
    normal_reveal_elapsed = time.monotonic() - result_at
    expect(5.0 <= normal_reveal_elapsed <= 9.0,
           f"普通轮揭示约 6 秒后才开始下一轮 ({normal_reveal_elapsed:.2f}s)")
    _, results = play_round([a, b], [{"act": "GUN"}, {"act": "RELOAD"}])
    expect(results[0]["scores"][str(a_pid)] == 1 and results[0].get("set_over") is True and
           results[0].get("match_over") is False, "BO3 第一局获胜计 1 分")
    expect(results[0].get("events") == [{"attack": "GUN", "attacker": a_pid, "target": b_pid,
                                         "verdict": "KILL"}],
           "events 记录开枪命中判定")

    set_over_at = time.monotonic()
    reset = wait_round([a, b], 1, 2)
    set_break_elapsed = time.monotonic() - set_over_at
    expect(2.5 <= set_break_elapsed <= 6.0,
           f"局间停顿约 3 秒后才开始下一局 ({set_break_elapsed:.2f}s)")
    expect(all(p["ammo"] == 0 and p["alive"] for p in reset[0]["players"]),
           "新 set 双方恢复存活且弹药清零")
    play_round([a, b], [{"act": "RELOAD"}, {"act": "RELOAD"}])
    wait_round([a, b], 2, 2)
    _, results = play_round([a, b], [{"act": "GUN"}, {"act": "RELOAD"}])
    expect(results[0].get("match_over") is True and results[0]["scores"][str(a_pid)] == 2,
           "BO3 先胜 2 局结束")
    for client in (a, b):
        over = client.wait_for("GAME_OVER")
        expect(over.get("winner") == a_pid and over.get("reason") == "NORMAL" and
               "kill_ranking" not in over, "双人结算无击杀榜")
        return_lobby(client)
    a.send("ROOM_QUERY", room_code=code)
    expect(a.wait_for("ROOM_PREVIEW").get("ok") is False, "结算并回大厅后房间销毁")

    return a, b, c


def test_duel_random_double_death(port, pair):
    print("== 双人立即匹配、双亡重打和断线 ==", flush=True)
    c, d = pair
    started = time.monotonic()
    c.send("MATCH", mode="DUEL")
    c.wait_for("MATCH_STATUS")
    d.send("MATCH", mode="DUEL")
    starts = [c.wait_for("GAME_START", timeout=3), d.wait_for("GAME_START", timeout=3)]
    expect(time.monotonic() - started < 3 and all("room_code" not in s for s in starts),
           "双人找到真人立即开局且无房间码")
    players = [c, d]
    opening = wait_round(players, 1, 1)
    pid_c, pid_d = [p["pid"] for p in opening[0]["players"]]
    for round_no in range(1, 6):
        _, results = play_round(players, [{"act": "RELOAD"}, {"act": "RELOAD"}])
        expect(not results[0]["deaths"], f"双方装弹第 {round_no} 轮双活")
        wait_round(players, round_no + 1, 1)
    _, results = play_round(players, [{"act": "GUN"}, {"act": "BOMB"}])
    result = results[0]
    expect(result.get("double_death") is True and len(result["deaths"]) == 2 and
           result.get("set_over") is False and result.get("match_over") is False and
           result["set_no"] == 1, "GUN↔BOMB 双亡不计分重打")
    expect(any(event.get("attack") == "GUN" and event.get("attacker") == pid_c and
               event.get("target") == pid_d and event.get("verdict") == "BOTH"
               for event in result.get("events", [])) and
           any(event.get("attack") == "BOMB" and event.get("attacker") == pid_d and
               event.get("target") == pid_c and event.get("verdict") == "KILL"
               for event in result.get("events", [])),
           "同归于尽 events 含 GUN BOTH 与反向 BOMB KILL")
    replay = wait_round(players, 7, 1)
    expect(all(p["ammo"] == 0 and p["alive"] for p in replay[0]["players"]),
           "双亡重打保持 set_no、round_no 增加且弹药清零")
    d.close()
    over = c.wait_for("GAME_OVER", timeout=4)
    expect(over.get("reason") == "DISCONNECT" and over.get("winner") not in (None, 0),
           "双人断线剩余真人立即获胜")
    return_lobby(c)


def make_multi_room(port, tag_prefix):
    players = [user(port, f"{tag_prefix}{i}", f"{tag_prefix}玩家{i}")[0] for i in range(3)]
    code = create_room(players[0], "MULTI", 3)
    join_room(players[1], code, 2)
    join_room(players[2], code, 3)
    players[0].wait_for("ROOM_INFO", predicate=lambda m: len(m["room"]["players"]) == 3)
    begin_room(players[0], players, "MULTI")
    return players, code


def test_multi_cycle_and_spectate(port):
    print("== 多人非法目标、三人环、观战和计榜 ==", flush=True)
    players, code = make_multi_room(port, "m")
    _, results = play_round(players, [{"act": "RELOAD"}] * 3)
    expect(not results[0]["deaths"], "多人首轮装弹")
    wait_round(players, 2)
    acknowledgements, results = play_round(
        players, [{"act": "GUN"}, {"act": "RELOAD"}, {"act": "RELOAD"}])
    expect(acknowledgements[0]["effective_act"] == "SHIELD" and
           acknowledgements[0]["warning"] == "INVALID_TARGET_SHIELD",
           "多人 GUN 缺目标兜底 SHIELD 并告警")
    expect(any(action.get("act") == "SHIELD" and action.get("requested_act") == "GUN" and
               action.get("warning") == "INVALID_TARGET_SHIELD"
               for action in results[0]["actions"]),
           "ROUND_RESULT.actions 公开非法目标兜底")
    expect(results[0]["events"] == [], "全员无有效攻击时 events 为空")
    wait_round(players, 3)
    _, results = play_round(players, [
        {"act": "GUN", "target": results[0]["players"][1]["pid"]},
        {"act": "GUN", "target": results[0]["players"][2]["pid"]},
        {"act": "GUN", "target": results[0]["players"][0]["pid"]},
    ])
    result = results[0]
    expect(len(result["deaths"]) == 3 and result.get("match_over") is True,
           "三人 GUN 环同时全灭")
    expect(len(result.get("events", [])) == 3 and
           all(event.get("attack") == "GUN" and event.get("verdict") == "KILL"
               for event in result.get("events", [])), "三人环 events 逐条 KILL")
    overs = [client.wait_for("GAME_OVER") for client in players]
    expect(all(over.get("winner") is None and over.get("reason") == "ALL_DEAD" for over in overs),
           "多人全灭无胜者")
    expect(all(entry["rank"] == 1 and entry["kills"] == 1 for entry in overs[0]["kill_ranking"]),
           "环击杀归属与同击杀并列名次正确")
    for client in players:
        return_lobby(client)

    spectators, _ = make_multi_room(port, "s")
    play_round(spectators, [{"act": "RELOAD"}] * 3)
    start = wait_round(spectators, 2)[0]
    pid_h, pid_i, pid_j = [p["pid"] for p in start["players"]]
    _, results = play_round(spectators, [
        {"act": "GUN", "target": pid_i}, {"act": "SHIELD_BOMB"}, {"act": "SHIELD"}])
    expect(results[0]["deaths"] == [pid_i], "SHIELD_BOMB 不挡子弹，死者进入观战")
    spectators[1].send("EXIT_SPECTATE")
    expect(spectators[1].wait_for("EXIT_SPECTATE_ACK").get("ok") is True, "死者退出观战")
    active = [spectators[0], spectators[2]]
    next_start = wait_round(active, 3)[0]
    left = next(p for p in next_start["players"] if p["pid"] == pid_i)
    expect(left["left"] is True and left["alive"] is False, "退出观战者保留在玩家快照")
    _, results = play_round(active, [{"act": "RELOAD"}, {"act": "GUN", "target": pid_h}])
    expect(results[0].get("match_over") is True, "多人唯一存活者结束对局")
    over_h = spectators[0].wait_for("GAME_OVER")
    over_j = spectators[2].wait_for("GAME_OVER")
    expect(over_h.get("winner") == pid_j and over_j.get("winner") == pid_j and
           over_j.get("reason") == "NORMAL", "在线真人最后存活获胜")
    ranking = over_j["kill_ranking"]
    expect(len(ranking) == 3 and any(entry["pid"] == pid_i and entry.get("left") for entry in ranking),
           "最终击杀榜包含退出观战者")
    expect(not spectators[1].has_message("GAME_OVER"), "退出观战后不再接收该局广播")
    return_lobby(spectators[0])
    return_lobby(spectators[2])
    spectators[2].send("GET_LEADERBOARD", mode="MULTI", period="TOTAL")
    board = spectators[2].wait_for("LEADERBOARD")
    expect(board.get("ok") is True and any(entry["wins"] >= 1 for entry in board["entries"]),
           "多人真人胜场持久化可查询")


def test_offline_ai(port):
    print("== 多人断线 AI 接管和 AI_LAST ==", flush=True)
    players, _ = make_multi_room(port, "x")
    offline_pid = None
    # 第一轮断线：本轮超时 RELOAD，下一轮起 AI 在 1-3 秒内提交。
    players[0].close()
    offline = players[1].wait_for("PLAYER_OFFLINE")
    offline_pid = offline["pid"]
    players[2].wait_for("PLAYER_OFFLINE")
    expect(offline.get("ai_takeover") is True, "多人断线广播 AI 接管")
    active = players[1:]
    active[0].send("ACTION", act="RELOAD")
    active[1].send("ACTION", act="RELOAD")
    active[0].wait_for("ACTION_ACK")
    active[1].wait_for("ACTION_ACK")
    result = active[0].wait_for("ROUND_RESULT", timeout=13)
    active[1].wait_for("ROUND_RESULT", timeout=13)
    expect(any(action["pid"] == offline_pid and action["act"] == "RELOAD" for action in result["actions"]),
           "断线当轮未提交按超时装弹")
    start = wait_round(active, 2)[0]
    expect(next(p for p in start["players"] if p["pid"] == offline_pid)["offline"] is True,
           "下轮快照标记离线")
    active[0].send("ACTION", act="RELOAD")
    active[1].send("ACTION", act="RELOAD")
    active[0].wait_for("ACTION_ACK")
    active[1].wait_for("ACTION_ACK")
    began = time.monotonic()
    result = active[0].wait_for("ROUND_RESULT", timeout=5)
    active[1].wait_for("ROUND_RESULT", timeout=5)
    expect(1 <= time.monotonic() - began <= 4 and
           any(action["pid"] == offline_pid for action in result["actions"]),
           "AI 每轮 1-3 秒通过同一回合路径提交")
    for client in active:
        client.close()

    players, _ = make_multi_room(port, "z")
    wait_round_messages = None
    for round_no in range(1, 6):
        play_round(players, [{"act": "RELOAD"}] * 3)
        wait_round_messages = wait_round(players, round_no + 1)
    pids = [p["pid"] for p in wait_round_messages[0]["players"]]
    shield_ack = submit(players[0], {"act": "SHIELD_BOMB"})
    expect(shield_ack.get("ok") is True, "AI_LAST 用例离线前提交防炸弹")
    players[0].close()
    players[1].wait_for("PLAYER_OFFLINE")
    players[2].wait_for("PLAYER_OFFLINE")
    active = players[1:]
    _, results = play_round(active, [{"act": "GUN", "target": pids[2]}, {"act": "BOMB"}])
    expect(set(results[0]["deaths"]) == {pids[1], pids[2]}, "GUN↔BOMB 双亡且防炸弹角色存活")
    overs = [client.wait_for("GAME_OVER") for client in active]
    expect(all(over.get("winner") is None and over.get("reason") == "AI_LAST" for over in overs),
           "离线 AI 最后存活无胜者且不计榜")
    expect(all(len(over["kill_ranking"]) == 3 and
               any(entry["pid"] == pids[0] and entry["offline"] for entry in over["kill_ranking"])
               for over in overs), "AI_LAST 击杀榜仍含离线角色")
    for client in active:
        return_lobby(client)


def main():
    if len(sys.argv) != 3:
        print("usage: ws_game_integration.py SERVER PROJECT", file=sys.stderr)
        return 2
    server, project = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    process = log = None
    try:
        port = free_port()
        process, log, ready = launch_server(server, project, port)
        ready.close()

        a, b, c = test_accounts_rooms_duel(port)
        d, _, _ = user(port, "d", "牛仔D")
        test_duel_random_double_death(port, [c, d])
        test_multi_cycle_and_spectate(port)
        test_offline_ai(port)
        a.close()
        b.close()
        expect(stop_server(process) == 0, "完整对局后服务器优雅退出")
        process = None
        print(f"ws_game_integration assertions={ASSERTIONS} failures=0")
        return 0
    except Exception as error:
        print(f"[FAIL] {error!r}", file=sys.stderr)
        if log is not None:
            log.seek(0)
            print(log.read()[-10000:], file=sys.stderr)
        return 1
    finally:
        for client in CLIENTS:
            client.close()
        if process is not None:
            stop_server(process)
        if log is not None:
            log.close()


if __name__ == "__main__":
    sys.exit(main())
