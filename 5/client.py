#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Клиент TCP-чата с временным хранением сообщений (вариант 4)."""

import json
import queue
import socket
import sys
import threading

HOST = "localhost"
PORT = 8888
REQUEST_TIMEOUT = 5  # секунд ожидания ответа сервера


class ChatClient:
    def __init__(self, host=HOST, port=PORT, on_message=None):
        self.host, self.port = host, port
        self.sock = None
        self.responses = queue.Queue()   # ответы на команды
        self.inbox = []                  # сообщения, пришедшие онлайн
        self.on_message = on_message
        self.user = None
        self.alive = False

    # ------------------------------------------------------------ сеть
    def connect(self):
        try:
            self.sock = socket.create_connection((self.host, self.port), timeout=REQUEST_TIMEOUT)
        except ConnectionRefusedError:
            raise ConnectionError(f"Сервер {self.host}:{self.port} недоступен")
        except socket.timeout:
            raise ConnectionError("Превышено время подключения")
        self.sock.settimeout(None)
        self.alive = True
        threading.Thread(target=self._reader, daemon=True).start()

    def _reader(self):
        try:
            f = self.sock.makefile("r", encoding="utf-8", newline="\n")
            for line in f:
                try:
                    obj = json.loads(line)
                except ValueError:
                    continue
                if obj.get("type") == "message":
                    self.inbox.append(obj)
                    if self.on_message:
                        self.on_message(obj)
                else:
                    self.responses.put(obj)
        except OSError:
            pass
        finally:
            self.alive = False
            self.responses.put({"type": "response", "status": "error",
                                "code": "DISCONNECTED", "text": "Соединение разорвано"})

    def request(self, req):
        if not self.alive:
            return {"status": "error", "code": "DISCONNECTED", "text": "Нет соединения"}
        try:
            self.sock.sendall((json.dumps(req, ensure_ascii=False) + "\n").encode("utf-8"))
            return self.responses.get(timeout=REQUEST_TIMEOUT)
        except queue.Empty:
            return {"status": "error", "code": "TIMEOUT", "text": "Сервер не ответил вовремя"}
        except OSError as e:
            return {"status": "error", "code": "NETWORK", "text": f"Ошибка сети: {e}"}

    def disconnect(self):
        """Обрыв соединения без LOGOUT (имитация отключения)."""
        self.alive = False
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        try:
            self.sock.close()
        except OSError:
            pass

    # ---------------------------------------------------------- команды
    def login(self, user):
        r = self.request({"cmd": "LOGIN", "user": user})
        if r.get("status") == "ok":
            self.user = user
        return r

    def send(self, to, text):
        return self.request({"cmd": "SEND", "to": to, "text": text})

    def get_pending(self):
        return self.request({"cmd": "GET_PENDING"})

    def ack(self, ids):
        return self.request({"cmd": "ACK", "ids": list(ids)})

    def logout(self):
        r = self.request({"cmd": "LOGOUT"})
        self.disconnect()
        return r

    def fetch_and_ack(self, messages):
        """Принять список сообщений и подтвердить их получение."""
        if messages:
            self.ack([m["id"] for m in messages])


# ------------------------------------------------------ интерактивный режим
def show_messages(messages):
    for m in messages:
        print(f"  [#{m['id']}] {m['from']}: {m['text']}")


def main():
    host, port = HOST, PORT
    if len(sys.argv) > 1:
        host = sys.argv[1]
    if len(sys.argv) > 2:
        port = int(sys.argv[2])

    def incoming(m):
        print(f"\n  >> новое сообщение [#{m['id']}] {m['from']}: {m['text']}")

    client = ChatClient(host, port, on_message=incoming)
    try:
        client.connect()
    except ConnectionError as e:
        print(f"Ошибка: {e}")
        return

    print("Команды: LOGIN <имя> | SEND <кому> <текст> | GET_PENDING | LOGOUT | EXIT")
    while True:
        try:
            line = input("> ").strip()
        except (EOFError, KeyboardInterrupt):
            line = "EXIT"
        if not line:
            continue
        parts = line.split(maxsplit=2)
        cmd = parts[0].upper()

        if cmd == "LOGIN" and len(parts) >= 2:
            r = client.login(parts[1])
            if r["status"] == "ok":
                print(f"Вход выполнен. Сохранённых сообщений: {r['count']}")
                show_messages(r["pending"])
                client.fetch_and_ack(r["pending"])
            else:
                print(f"Ошибка [{r.get('code')}]: {r.get('text')}")
        elif cmd == "SEND" and len(parts) == 3:
            r = client.send(parts[1], parts[2])
            if r["status"] == "ok":
                print("Доставлено" if r["delivered"] else
                      f"Получатель не в сети, сообщение сохранено (в очереди: {r['queued']})")
            else:
                print(f"Ошибка [{r.get('code')}]: {r.get('text')}")
        elif cmd == "GET_PENDING":
            r = client.get_pending()
            if r["status"] == "ok":
                print(f"Непрочитанных: {r['count']}")
                show_messages(r["pending"])
                client.fetch_and_ack(r["pending"])
            else:
                print(f"Ошибка [{r.get('code')}]: {r.get('text')}")
        elif cmd == "LOGOUT":
            r = client.logout()
            print(r.get("text", ""))
            break
        elif cmd == "EXIT":
            client.disconnect()
            break
        else:
            print("Неверная команда или параметры")


if __name__ == "__main__":
    main()
