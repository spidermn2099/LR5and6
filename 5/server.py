#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Сервер TCP-чата с временным хранением сообщений (вариант 4).

Протокол: TCP, каждое сообщение — одна JSON-строка, оканчивающаяся '\n'.

Команды клиента:
  LOGIN        {"cmd":"LOGIN","user":"alice"}
  SEND         {"cmd":"SEND","to":"bob","text":"..."}
  GET_PENDING  {"cmd":"GET_PENDING"}
  LOGOUT       {"cmd":"LOGOUT"}
  ACK          {"cmd":"ACK","ids":[1,2,3]}   (подтверждение получения)

Ответы сервера:   {"type":"response","status":"ok"|"error",...}
Доставка онлайн:  {"type":"message","id":N,"from":"alice","text":"..."}

Правило при переполнении очереди (заранее определённое):
новое сообщение отклоняется, отправитель получает уведомление QUEUE_FULL.
"""

import json
import socket
import sys
import threading
from collections import deque
from datetime import datetime

HOST = "localhost"
PORT = 8888
MAX_PENDING = 20          # максимум непрочитанных сообщений на пользователя
MAX_TEXT_LENGTH = 500     # максимальная длина текста сообщения
MAX_LINE_LENGTH = 4096    # максимальная длина строки запроса
IDLE_TIMEOUT = 300        # секунд без активности -> соединение закрывается

lock = threading.RLock()  # защищает все структуры ниже
pending = {}              # user -> deque сообщений, ожидающих подтверждения
online = {}               # user -> Connection
next_id = 1               # сквозной номер сообщения (определяет порядок)


def log(text):
    print(f"[{datetime.now().strftime('%H:%M:%S.%f')[:-3]}] {text}", flush=True)


class Connection:
    """Соединение с одним клиентом."""

    def __init__(self, sock, addr):
        self.sock = sock
        self.addr = addr
        self.user = None
        self.send_lock = threading.Lock()
        self.reader = sock.makefile("r", encoding="utf-8", newline="\n")

    def send(self, obj):
        data = (json.dumps(obj, ensure_ascii=False) + "\n").encode("utf-8")
        with self.send_lock:
            self.sock.sendall(data)

    def close(self):
        try:
            self.reader.close()
        except OSError:
            pass
        try:
            self.sock.close()
        except OSError:
            pass


def ok(**kw):
    return {"type": "response", "status": "ok", **kw}


def err(code, text, **kw):
    return {"type": "response", "status": "error", "code": code, "text": text, **kw}


def public(msg):
    return {"id": msg["id"], "from": msg["from"], "text": msg["text"]}


# ---------------------------------------------------------------- команды

def cmd_login(conn, req):
    user = str(req.get("user", "")).strip()
    if not user or len(user) > 32 or not user.replace("_", "").isalnum():
        return err("BAD_USER", "Имя: 1-32 символа, буквы/цифры/_")
    if conn.user:
        return err("ALREADY_LOGGED", f"Вы уже вошли как {conn.user}")
    with lock:
        if user in online:
            return err("USER_ONLINE", f"Пользователь {user} уже в сети")
        online[user] = conn
        conn.user = user
        queue = pending.setdefault(user, deque())
        backlog = [public(m) for m in queue]   # в порядке поступления
    log(f"LOGIN {user}, сохранённых сообщений: {len(backlog)}")
    return ok(user=user, pending=backlog, count=len(backlog))


def cmd_send(conn, req):
    if not conn.user:
        return err("NOT_LOGGED", "Сначала выполните LOGIN")
    to = str(req.get("to", "")).strip()
    text = req.get("text", "")
    if not isinstance(text, str) or not text.strip():
        return err("EMPTY", "Пустое сообщение")
    if len(text) > MAX_TEXT_LENGTH:
        return err("TOO_LONG", f"Максимум {MAX_TEXT_LENGTH} символов")
    global next_id
    with lock:
        if to not in pending:
            return err("UNKNOWN_USER", f"Пользователь {to} не зарегистрирован")
        target = online.get(to)
        msg = {"id": next_id, "from": conn.user, "text": text}
        if target is not None:
            next_id += 1
            # получатель в сети: доставляем сразу
            try:
                target.send({"type": "message", **public(msg)})
                log(f"SEND {conn.user}->{to} id={msg['id']} (доставлено онлайн)")
                return ok(id=msg["id"], delivered=True)
            except OSError:
                online.pop(to, None)   # соединение оказалось оборвано
        queue = pending[to]
        if len(queue) >= MAX_PENDING:
            log(f"SEND {conn.user}->{to} ОТКЛОНЕНО: очередь переполнена ({len(queue)})")
            return err("QUEUE_FULL",
                       f"Очередь {to} переполнена (лимит {MAX_PENDING}), сообщение отклонено")
        next_id += 1
        queue.append(msg)
        log(f"SEND {conn.user}->{to} id={msg['id']} (сохранено, в очереди {len(queue)})")
        return ok(id=msg["id"], delivered=False, queued=len(queue))


def cmd_get_pending(conn, req):
    if not conn.user:
        return err("NOT_LOGGED", "Сначала выполните LOGIN")
    with lock:
        backlog = [public(m) for m in pending[conn.user]]
    log(f"GET_PENDING {conn.user}: выдано {len(backlog)}")
    return ok(pending=backlog, count=len(backlog))


def cmd_ack(conn, req):
    if not conn.user:
        return err("NOT_LOGGED", "Сначала выполните LOGIN")
    ids = req.get("ids", [])
    if not isinstance(ids, list) or not all(isinstance(i, int) for i in ids):
        return err("BAD_REQUEST", "ids должен быть списком чисел")
    ids = set(ids)
    with lock:
        queue = pending[conn.user]
        before = len(queue)
        pending[conn.user] = deque(m for m in queue if m["id"] not in ids)
        removed = before - len(pending[conn.user])
        left = len(pending[conn.user])
    log(f"ACK {conn.user}: подтверждено {removed}, осталось {left}")
    return ok(removed=removed, left=left)


def cmd_logout(conn, req):
    if not conn.user:
        return err("NOT_LOGGED", "Вы не выполняли LOGIN")
    user = conn.user
    release(conn)
    log(f"LOGOUT {user}")
    return ok(text="До свидания")


HANDLERS = {"LOGIN": cmd_login, "SEND": cmd_send, "GET_PENDING": cmd_get_pending,
            "ACK": cmd_ack, "LOGOUT": cmd_logout}


def release(conn):
    """Помечает пользователя как отключённого (сообщения остаются в очереди)."""
    with lock:
        if conn.user and online.get(conn.user) is conn:
            del online[conn.user]
        conn.user = None


# ----------------------------------------------------- обслуживание клиента

def handle_client(conn):
    log(f"Подключен клиент {conn.addr}")
    conn.sock.settimeout(IDLE_TIMEOUT)
    try:
        while True:
            line = conn.reader.readline(MAX_LINE_LENGTH + 1)
            if not line:
                break                                   # клиент закрыл соединение
            if len(line) > MAX_LINE_LENGTH:
                conn.send(err("TOO_LARGE", "Слишком длинный запрос"))
                break
            try:
                req = json.loads(line)
                if not isinstance(req, dict):
                    raise ValueError
            except ValueError:
                conn.send(err("BAD_JSON", "Неверный формат JSON"))
                continue
            handler = HANDLERS.get(str(req.get("cmd", "")).upper())
            if handler is None:
                conn.send(err("UNKNOWN_CMD", f"Неизвестная команда: {req.get('cmd')}"))
                continue
            conn.send(handler(conn, req))
            if handler is cmd_logout:
                break
    except socket.timeout:
        log(f"Таймаут клиента {conn.addr}")
    except (ConnectionError, OSError) as e:
        log(f"Ошибка соединения {conn.addr}: {e}")
    finally:
        user = conn.user
        release(conn)
        conn.close()
        log(f"Соединение закрыто {conn.addr}" + (f" (пользователь {user} отключён)" if user else ""))


def start_server(host=HOST, port=PORT):
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((host, port))
    srv.listen(10)
    log(f"Сервер запущен на {host}:{port}, лимит очереди {MAX_PENDING}")
    try:
        while True:
            sock, addr = srv.accept()
            conn = Connection(sock, addr)
            threading.Thread(target=handle_client, args=(conn,), daemon=True).start()
    except KeyboardInterrupt:
        log("Остановка сервера (Ctrl+C)")
    finally:
        srv.close()


if __name__ == "__main__":
    port = PORT
    if len(sys.argv) > 1:
        try:
            port = int(sys.argv[1])
        except ValueError:
            print("Ошибка: порт должен быть числом")
            sys.exit(1)
    start_server(port=port)
