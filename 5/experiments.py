#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Автоматические эксперименты для варианта 4 (запускает сервер сам)."""

import socket
import subprocess
import sys
import time

from client import ChatClient

PORT = 8899
results = []


def check(name, cond):
    results.append((name, cond))
    print(f"    [{'OK' if cond else 'FAIL'}] {name}")


def new_client(user):
    c = ChatClient("localhost", PORT)
    c.connect()
    r = c.login(user)
    assert r["status"] == "ok", r
    return c, r


def bob_leaves(bob):
    r = bob.logout()
    print(f"  bob: LOGOUT -> {r['status']}")


def exp_n(n):
    print(f"\n=== Эксперимент: {n} сообщений во время отключения bob ===")
    alice, _ = new_client("alice")
    carol, _ = new_client("carol")
    bob, _ = new_client("bob")
    bob_leaves(bob)
    sent = []
    for i in range(1, n + 1):
        sender = alice if i % 2 else carol
        text = f"msg{i:02d} от {sender.user}"
        r = sender.send("bob", text)
        assert r["status"] == "ok" and not r["delivered"], r
        sent.append(text)
    print(f"  отправлено {n} сообщений (alice и carol поочерёдно), все сохранены")
    bob, r = new_client("bob")
    got = [m["text"] for m in r["pending"]]
    ids = [m["id"] for m in r["pending"]]
    print(f"  bob: LOGIN -> выдано {r['count']}; первое: «{got[0]}», последнее: «{got[-1]}»")
    check(f"выдано ровно {n} сообщений", len(got) == n)
    check("порядок поступления сохранён", got == sent)
    check("идентификаторы строго возрастают", ids == sorted(ids))
    bob.ack(ids)
    r = bob.get_pending()
    check("после ACK GET_PENDING возвращает 0 сообщений", r["count"] == 0)
    bob.disconnect(); time.sleep(0.2)
    bob, r = new_client("bob")
    check("после повторного LOGIN подтверждённые не выдаются повторно", r["count"] == 0)
    for c in (alice, carol, bob):
        c.disconnect()
    time.sleep(0.2)


def exp_overflow():
    print("\n=== Эксперимент: переполнение очереди (лимит 20) ===")
    alice, _ = new_client("alice")
    carol, _ = new_client("carol")
    dave, _ = new_client("dave")
    dave.logout()
    sent = []
    for i in range(1, 21):
        r = alice.send("dave", f"msg{i:02d}")
        assert r["status"] == "ok", r
        sent.append(f"msg{i:02d}")
    print("  alice: 20 сообщений сохранено")
    r21 = carol.send("dave", "msg21 лишнее")
    r22 = alice.send("dave", "msg22 лишнее")
    print(f"  carol: 21-е -> {r21['status']} [{r21.get('code')}] {r21.get('text')}")
    print(f"  alice: 22-е -> {r22['status']} [{r22.get('code')}]")
    check("21-е сообщение отклонено с кодом QUEUE_FULL", r21.get("code") == "QUEUE_FULL")
    check("отправитель уведомлён об отклонении (22-е)", r22.get("code") == "QUEUE_FULL")
    dave, r = new_client("dave")
    got = [m["text"] for m in r["pending"]]
    print(f"  dave: LOGIN -> выдано {r['count']}")
    check("выдано 20 сообщений, отклонённые не сохранены", got == sent)
    # частичное подтверждение: подтверждены первые 10
    dave.ack([m["id"] for m in r["pending"][:10]])
    dave.disconnect(); time.sleep(0.2)
    dave, r = new_client("dave")
    got2 = [m["text"] for m in r["pending"]]
    print(f"  dave: подтвердил 10, повторный LOGIN -> выдано {r['count']} ({got2[0]}..{got2[-1]})")
    check("повторно выдаются только неподтверждённые (11-20) в том же порядке", got2 == sent[10:])
    # после освобождения места новые сообщения принимаются
    dave.disconnect(); time.sleep(0.2)
    r = alice.send("dave", "msg23 после освобождения")
    check("после подтверждения очередь снова принимает сообщения", r["status"] == "ok" and r["queued"] == 11)
    for c in (alice, carol, dave):
        c.disconnect()
    time.sleep(0.2)


def exp_misc():
    print("\n=== Дополнительные проверки ===")
    alice, _ = new_client("alice")
    r = alice.send("nobody", "hi")
    check("SEND несуществующему пользователю -> UNKNOWN_USER", r.get("code") == "UNKNOWN_USER")
    c = ChatClient("localhost", PORT); c.connect()
    r = c.send("alice", "hi")
    check("SEND без LOGIN -> NOT_LOGGED", r.get("code") == "NOT_LOGGED")
    r = c.login("alice")
    check("повторный LOGIN занятого имени -> USER_ONLINE", r.get("code") == "USER_ONLINE")
    c.disconnect()
    bob, _ = new_client("bob")
    got = []
    bob.on_message = got.append
    r = alice.send("bob", "онлайн-сообщение")
    time.sleep(0.2)
    check("получателю в сети сообщение доставляется сразу", r.get("delivered") is True and len(got) == 1)
    s = socket.create_connection(("localhost", PORT))
    s.sendall(b"{not json}\n")
    check("некорректный JSON -> BAD_JSON", b"BAD_JSON" in s.recv(1024))
    s.close()
    alice.disconnect(); bob.disconnect()


if __name__ == "__main__":
    srv = subprocess.Popen([sys.executable, "-u", "server.py", str(PORT)],
                           stdout=open("server_log.txt", "w", encoding="utf-8"),
                           stderr=subprocess.STDOUT)
    time.sleep(0.7)
    try:
        exp_n(5)
        exp_n(20)
        exp_overflow()
        exp_misc()
    finally:
        srv.terminate()
    bad = [n for n, ok in results if not ok]
    print(f"\nИтого: {len(results) - len(bad)}/{len(results)} проверок пройдено")
    sys.exit(1 if bad else 0)
