#!/usr/bin/env python3
"""双人 30 秒人机、直接人机、匹配中转人机、多人练习局与房间人机管理测试。"""
import sys
import time
from pathlib import Path

import ws_game_integration as game
from ws_protocol_integration import free_port, launch_server, stop_server


def test_duel_bot_and_cancel(port):
    print("== 双人 30 秒无人进入 Bot ==", flush=True)
    client, _, _ = game.user(port, "q", "等待Bot")
    client.send("MATCH", mode="DUEL")
    status = client.wait_for("MATCH_STATUS")
    game.expect(status.get("mode") == "DUEL" and status.get("deadline_ms", 0) > 0,
                "双人匹配下发 30 秒 deadline")
    game.expect(abs(status.get("server_time_ms", 0) - int(time.time() * 1000)) < 5000,
                "MATCH_STATUS 携带服务器时间")
    began = time.monotonic()
    start = client.wait_for("GAME_START", timeout=35)
    elapsed = time.monotonic() - began
    game.expect(28 <= elapsed <= 34, f"双人等满约 30 秒才进入 Bot ({elapsed:.2f}s)")
    game.expect(len(start["players"]) == 2 and
                any(p["pid"] == 0 and p["is_bot"] for p in start["players"]) and
                sum(not p["is_bot"] for p in start["players"]) == 1,
                "双人 Bot 局仅一名真人且 pid=0")
    client.wait_for("ROUND_START")
    client.send("ACTION", act="RELOAD")
    client.wait_for("ACTION_ACK")
    bot_began = time.monotonic()
    result = client.wait_for("ROUND_RESULT", timeout=5)
    game.expect(1 <= time.monotonic() - bot_began <= 4 and
                any(action["pid"] == 0 and action["act"] == "RELOAD" for action in result["actions"]),
                "Bot 首轮 1-3 秒合法提交且结算前才揭示")
    client.close()

    cancel, _, _ = game.user(port, "r", "取消匹配")
    cancel.send("MATCH", mode="DUEL")
    cancel.wait_for("MATCH_STATUS")
    cancel.send("MATCH_CANCEL", mode="DUEL")
    game.expect(cancel.wait_for("MATCH_CANCEL_ACK").get("ok") is True, "双人匹配可取消")
    cancel.send("MATCH", mode="MULTI")
    error = cancel.wait_for("ERROR")
    game.expect(error.get("code") == "BAD_MODE", "多人随机匹配已下线并返回 BAD_MODE")
    cancel.close()


def test_duel_direct_bot(port):
    print("== 双人直接人机 ==", flush=True)
    client, _, _ = game.user(port, "db", "直接人机")
    began = time.monotonic()
    client.send("MATCH", mode="DUEL", bot=True)
    start = client.wait_for("GAME_START", timeout=3)
    game.expect(time.monotonic() - began < 3, "直接人机立即开局，不等待 30 秒")
    players = start["players"]
    game.expect(len(players) == 2 and
                any(p["pid"] == 0 and p["is_bot"] and p["name"] == "人机" for p in players) and
                sum(not p["is_bot"] for p in players) == 1,
                "直接人机为 1 真人 + pid=0 人机")
    client.wait_for("ROUND_START")
    client.send("ACTION", act="RELOAD")
    client.wait_for("ACTION_ACK")
    client.wait_for("ROUND_RESULT", timeout=6)
    client.close()


def test_duel_match_to_bot(port):
    print("== 双人匹配中转人机 ==", flush=True)
    client, _, _ = game.user(port, "mb", "等待转人机")
    client.send("MATCH", mode="DUEL")
    client.wait_for("MATCH_STATUS")
    time.sleep(1)
    began = time.monotonic()
    client.send("MATCH", mode="DUEL", bot=True)
    start = client.wait_for("GAME_START", timeout=3)
    game.expect(time.monotonic() - began < 3, "匹配中点击转人机立即开局")
    game.expect(any(p["pid"] == 0 and p["is_bot"] for p in start["players"]) and
                len(start["players"]) == 2, "转人机后仍是 1 真人 + pid=0 人机")
    client.close()

    # 队列已被清空：随后两名真人匹配仍应立即开局，不残留旧计时器。
    first, _, _ = game.user(port, "mc", "匹配甲")
    second, _, _ = game.user(port, "md", "匹配乙")
    first.send("MATCH", mode="DUEL")
    first.wait_for("MATCH_STATUS")
    second.send("MATCH", mode="DUEL")
    began = time.monotonic()
    pair = [first.wait_for("GAME_START", timeout=3), second.wait_for("GAME_START", timeout=3)]
    game.expect(time.monotonic() - began < 3 and
                all(all(not p["is_bot"] for p in message["players"]) for message in pair),
                "转人机未污染双人真人匹配队列")
    first.close()
    second.close()


def test_multi_practice(port):
    print("== 多人一键练习局（缺省 3 人 / 指定 6 人） ==", flush=True)
    client, _, _ = game.user(port, "pm", "练习局")
    client.send("CREATE_ROOM", mode="MULTI", practice=True)
    ack = client.wait_for("CREATE_ROOM_ACK")
    game.expect(ack.get("ok") is True and ack.get("practice") is True, "练习局建房成功")
    start = client.wait_for("GAME_START", timeout=3)
    players = start["players"]
    bots = [player for player in players if player["is_bot"]]
    game.expect(len(players) == 3 and len(bots) == 2 and
                all(player["pid"] < 0 for player in bots),
                "不传人数时练习局默认 3 人（1 真人 + 2 人机）")
    game.expect(sorted(player["name"] for player in bots) == ["人机1", "人机2"],
                "练习局人机昵称为 人机1 / 人机2")
    client.wait_for("ROUND_START")
    client.send("ACTION", act="RELOAD")
    client.wait_for("ACTION_ACK")
    result = client.wait_for("ROUND_RESULT", timeout=8)
    game.expect(len(result["actions"]) == 3 and not result["deaths"], "练习局三人同轮结算")
    client.close()

    six, _, _ = game.user(port, "p6", "六人练习局")
    six.send("CREATE_ROOM", mode="MULTI", practice=True, max_players=6)
    ack = six.wait_for("CREATE_ROOM_ACK")
    game.expect(ack.get("ok") is True and ack.get("practice") is True, "六人练习局建房成功")
    start = six.wait_for("GAME_START", timeout=3)
    players = start["players"]
    bots = [player for player in players if player["is_bot"]]
    game.expect(len(players) == 6 and len(bots) == 5 and
                all(player["pid"] < 0 for player in bots),
                "指定 6 人时补 5 个人机")
    game.expect(sorted(player["name"] for player in bots) ==
                ["人机1", "人机2", "人机3", "人机4", "人机5"],
                "六人练习局人机昵称连续")
    six.wait_for("ROUND_START")
    six.send("ACTION", act="RELOAD")
    six.wait_for("ACTION_ACK")
    result = six.wait_for("ROUND_RESULT", timeout=8)
    game.expect(len(result["actions"]) == 6 and not result["deaths"], "练习局六人同轮结算")
    six.close()


def test_multi_human_shoots_bot(port):
    print("== 练习局真人瞄准负数 pid 人机 ==", flush=True)
    client, _, pid = game.user(port, "hb", "打人机")
    client.send("CREATE_ROOM", mode="MULTI", practice=True)
    ack = client.wait_for("CREATE_ROOM_ACK")
    game.expect(ack.get("ok") is True and ack.get("practice") is True, "练习局建房成功")
    start = client.wait_for("GAME_START", timeout=3)
    bot = next(player for player in start["players"] if player["is_bot"])
    bot_pid = bot["pid"]
    game.expect(bot_pid < 0, "练习局人机 pid 为负数")

    client.wait_for("ROUND_START")
    client.send("ACTION", act="RELOAD")
    game.expect(client.wait_for("ACTION_ACK").get("effective_act") == "RELOAD", "首轮装弹")
    client.wait_for("ROUND_RESULT", timeout=8)

    client.wait_for("ROUND_START", timeout=10)
    client.send("ACTION", act="GUN", target=bot_pid)
    ack = client.wait_for("ACTION_ACK")
    game.expect(ack.get("ok") is True and ack.get("effective_act") == "GUN" and
                "warning" not in ack, "真人 GUN 瞄准负数 pid 人机生效（不降级为防御）")
    result = client.wait_for("ROUND_RESULT", timeout=8)
    action = next(item for item in result["actions"] if item["pid"] == pid)
    game.expect(action.get("act") == "GUN" and action.get("target") == bot_pid,
                "ROUND_RESULT 揭示带负数人机目标")
    me = next(item for item in result["players"] if item["pid"] == pid)
    game.expect(me["ammo"] == 0, "开枪后弹药扣 1（装弹 1 → 0）")
    client.close()


def test_room_bot_management(port):
    print("== 房间人机增删与权限 ==", flush=True)
    host, _, _ = game.user(port, "rh", "人机房主")
    code = game.create_room(host, "MULTI", 3)

    host.send("ROOM_BOT", op="ADD")
    game.expect(host.wait_for("ROOM_BOT_ACK").get("ok") is True, "房主添加人机")
    info = host.wait_for("ROOM_INFO", predicate=lambda m: len(m["room"]["players"]) == 2)
    first_bot = next(player for player in info["room"]["players"] if player["is_bot"])
    game.expect(first_bot["pid"] < 0 and first_bot["name"] == "人机1",
                "首个房间人机为 人机1（负数编号）")

    host.send("ROOM_BOT", op="ADD")
    host.wait_for("ROOM_BOT_ACK")
    host.wait_for("ROOM_INFO", predicate=lambda m: len(m["room"]["players"]) == 3)

    host.send("ROOM_BOT", op="ADD")
    game.expect(host.wait_for("ROOM_BOT_ACK").get("ok") is False, "满员不能再添加人机")

    host.send("ROOM_BOT", op="REMOVE", pid=first_bot["pid"])
    game.expect(host.wait_for("ROOM_BOT_ACK").get("ok") is True, "房主移除人机")
    info = host.wait_for("ROOM_INFO", predicate=lambda m: len(m["room"]["players"]) == 2)
    game.expect(all(not player["is_bot"] or player["name"] == "人机2"
                    for player in info["room"]["players"]),
                "移除指定人机后剩余成员正确")

    guest, _, _ = game.user(port, "rg", "人机房客")
    game.join_room(guest, code, 3)
    guest.send("ROOM_BOT", op="ADD")
    ack = guest.wait_for("ROOM_BOT_ACK")
    game.expect(ack.get("ok") is False and "房主" in ack.get("msg", ""), "非房主不能管理人机")


def test_full_room_replaces_bot(port):
    print("== 满房替换人机与僵尸房间 ==", flush=True)
    host, _, host_pid = game.user(port, "fh", "满房房主")
    code = game.create_room(host, "MULTI", 3)
    host.send("ROOM_BOT", op="ADD")
    host.wait_for("ROOM_BOT_ACK")
    host.send("ROOM_BOT", op="ADD")
    host.wait_for("ROOM_BOT_ACK")
    host.wait_for("ROOM_INFO", predicate=lambda m: len(m["room"]["players"]) == 3)

    guest, _, guest_pid = game.user(port, "fg", "满房真人")
    guest.send("JOIN_ROOM", room_code=code)
    game.expect(guest.wait_for("JOIN_ACK").get("ok") is True, "满房有人机时真人可加入")
    info = guest.wait_for("ROOM_INFO", predicate=lambda m: any(
        player["pid"] == guest_pid for player in m["room"]["players"]))
    players = info["room"]["players"]
    bots = [player for player in players if player["is_bot"]]
    game.expect(len(players) == 3 and len(bots) == 1 and
                any(player["pid"] == host_pid for player in players),
                "新真人替换掉最早的人机")
    game.expect(bots[0]["name"] == "人机2", "保留的是较晚加入的人机")

    third, _, third_pid = game.user(port, "fz", "满房第三人")
    third.send("JOIN_ROOM", room_code=code)
    game.expect(third.wait_for("JOIN_ACK").get("ok") is True, "第二个真人替换剩余人机")
    filled = host.wait_for("ROOM_INFO", predicate=lambda m: len(m["room"]["players"]) == 3 and
                           all(not player["is_bot"] for player in m["room"]["players"]))
    game.expect(all(not player["is_bot"] for player in filled["room"]["players"]),
                "满房全部为真人")

    fourth, _, _ = game.user(port, "fx", "满房第四人")
    fourth.send("JOIN_ROOM", room_code=code)
    ack = fourth.wait_for("JOIN_ACK")
    game.expect(ack.get("ok") is False and "满" in ack.get("msg", ""), "全真人满员拒绝加入")

    zombie_host, _, _ = game.user(port, "zh", "僵尸房主")
    zombie_code = game.create_room(zombie_host, "MULTI", 3)
    zombie_host.send("ROOM_BOT", op="ADD")
    zombie_host.wait_for("ROOM_BOT_ACK")
    zombie_host.send("ROOM_BOT", op="ADD")
    zombie_host.wait_for("ROOM_BOT_ACK")
    zombie_host.wait_for("ROOM_INFO", predicate=lambda m: len(m["room"]["players"]) == 3)
    zombie_host.send("LEAVE_ROOM")
    game.expect(zombie_host.wait_for("LEAVE_ROOM_ACK").get("ok") is True, "只剩人机时房主离开")
    probe, _, _ = game.user(port, "zp", "查房")
    probe.send("ROOM_QUERY", room_code=zombie_code)
    preview = probe.wait_for("ROOM_PREVIEW")
    game.expect(preview.get("ok") is False, "无真人后房间自动销毁")


def main():
    if len(sys.argv) != 3:
        return 2
    server, project = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    process = log = None
    try:
        port = free_port()
        process, log, ready = launch_server(server, project, port)
        ready.close()
        test_duel_bot_and_cancel(port)
        test_duel_direct_bot(port)
        test_duel_match_to_bot(port)
        test_multi_practice(port)
        test_multi_human_shoots_bot(port)
        test_room_bot_management(port)
        test_full_room_replaces_bot(port)
        game.expect(stop_server(process) == 0, "匹配压测后优雅退出")
        process = None
        print(f"ws_match_integration assertions={game.ASSERTIONS} failures=0")
        return 0
    except Exception as error:
        print(f"[FAIL] {error!r}", file=sys.stderr)
        if log is not None:
            log.seek(0)
            print(log.read()[-10000:], file=sys.stderr)
        return 1
    finally:
        for client in game.CLIENTS:
            client.close()
        if process is not None:
            stop_server(process)
        if log is not None:
            log.close()


if __name__ == "__main__":
    sys.exit(main())