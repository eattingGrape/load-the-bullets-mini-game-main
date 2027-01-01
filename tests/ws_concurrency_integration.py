#!/usr/bin/env python3
"""四个双人房同时运行完整 BO3，检查多房间 strand 隔离与重复结算。"""
import sys
from pathlib import Path

import ws_game_integration as game
from ws_protocol_integration import free_port, launch_server, stop_server


def main():
    if len(sys.argv) != 3:
        return 2
    server, project = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    process = log = None
    try:
        port = free_port()
        process, log, ready = launch_server(server, project, port)
        ready.close()
        users = [game.user(port, f"c{i}", f"并发玩家{i}")[0] for i in range(8)]
        rooms = []
        for index in range(4):
            host, guest = users[index * 2:index * 2 + 2]
            code = game.create_room(host)
            game.join_room(guest, code, 2)
            game.begin_room(host, [host, guest], "DUEL")
            rooms.append((host, guest))

        for set_no in (1, 2):
            # 每个房间的第一轮同时装弹。
            for host, guest in rooms:
                host.send("ACTION", act="RELOAD")
                guest.send("ACTION", act="RELOAD")
            for host, guest in rooms:
                game.expect(host.wait_for("ACTION_ACK").get("ok") and
                            guest.wait_for("ACTION_ACK").get("ok"),
                            f"set {set_no} 多房间首轮提交")
            first_results = []
            for host, guest in rooms:
                first_results.append((host.wait_for("ROUND_RESULT", timeout=8),
                                      guest.wait_for("ROUND_RESULT", timeout=8)))
            game.expect(all(pair[0]["round_no"] == 1 and pair[0]["set_no"] == set_no and
                            not pair[0]["deaths"] and pair[0] == pair[1]
                            for pair in first_results),
                        f"set {set_no} 四房间首轮一致且无重复结算")
            for host, guest in rooms:
                game.wait_round([host, guest], 2, set_no)

            # 第二轮各房主开枪，四个房间应独立得到相同阶段结果。
            for host, guest in rooms:
                host.send("ACTION", act="GUN")
                guest.send("ACTION", act="RELOAD")
            for host, guest in rooms:
                host.wait_for("ACTION_ACK")
                guest.wait_for("ACTION_ACK")
            second_results = []
            for host, guest in rooms:
                second_results.append((host.wait_for("ROUND_RESULT", timeout=8),
                                       guest.wait_for("ROUND_RESULT", timeout=8)))
            game.expect(all(pair[0]["set_over"] and
                            pair[0]["match_over"] == (set_no == 2) and pair[0] == pair[1]
                            for pair in second_results),
                        f"set {set_no} 四房间独立结算")
            if set_no == 1:
                for host, guest in rooms:
                    game.wait_round([host, guest], 1, 2)

        for host, guest in rooms:
            overs = [host.wait_for("GAME_OVER"), guest.wait_for("GAME_OVER")]
            game.expect(overs[0] == overs[1] and overs[0]["reason"] == "NORMAL",
                        "多房间 GAME_OVER 不串消息")
            game.return_lobby(host)
            game.return_lobby(guest)
        game.expect(stop_server(process) == 0, "多房间压力后优雅退出")
        process = None
        print(f"ws_concurrency_integration assertions={game.ASSERTIONS} failures=0")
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
