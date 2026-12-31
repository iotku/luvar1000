#!/usr/bin/env python3
"""A worker whose only component gets things from the web through the player, to test what tests/navidrome_driver.cpp answers to that.
A cover is found by asking for the address after the first word, which says how:

    get http://...     at once
    post http://...    with a body, "a=1"
    parts http://...   headers first, then More until the end
    leave http://...   as parts, but Close after the first
    drop http://...    Close before there is an answer

The "picture" is what came back: status, headers, problem and body, with a zero between them."""
import struct, sys

MAGIC = 0x3252564C
HELLO, QUIT, SET_PLAYER, FIND_ARTWORK, ANSWER, OK, ERROR, ARTWORK, QUESTION = 1, 9, 42, 48, 82, 100, 101, 112, 208 # Msg in src/bridge/protocol.h
CLOSE, WEB, MORE = 4, 6, 7                                                                                        # SourceQuestion::Kind
into, out = sys.stdin.buffer, sys.stdout.buffer


def text(b): return struct.pack("<I", len(b)) + b
def send(kind, number, body=b""): out.write(struct.pack("<4I", MAGIC, kind, number, len(body)) + body); out.flush()


def receive():
    head = into.read(16)
    if len(head) < 16: sys.exit()
    _, kind, number, size = struct.unpack("<4I", head)
    body = into.read(size)
    if kind == QUIT: sys.exit()
    return kind, number, body


class Reader:
    def __init__(self, b): self.b, self.at = b, 0
    def u32(self): self.at += 4; return struct.unpack_from("<I", self.b, self.at - 4)[0]
    def blob(self): n = self.u32(); self.at += n; return self.b[self.at - n:self.at]


count = 0
def ask(kind, path=b"", method=b"", headers=b"", body=b"", parts=0, source=0):
    global count
    count += 1
    send(QUESTION, 0, struct.pack("<3I", count, kind, source) + text(path) + struct.pack("<Id", 0, 0) + text(method) + text(headers) + text(body) + struct.pack("<I", parts))
    return count


def answer(number):
    """(status, headers, problem, body). Between them are an empty track and no sound"""
    while True:
        kind, _, b = receive()
        if kind == ANSWER and struct.unpack_from("<I", b)[0] == number: break
    r = Reader(b)
    r.u32()
    problem = r.blob()
    r.u32()
    r.blob()
    if r.u32() or r.u32(): raise SystemExit("a track, for a question to the web")
    if r.u32(): raise SystemExit("sound, for a question to the web")
    r.blob()
    status, headers, body = r.blob(), r.blob(), r.blob()
    if r.at != len(b): raise SystemExit("the answer is not as src/bridge/protocol.h says")
    return status, headers, problem, body


def fetch(how, url):
    if how == b"drop":
        ask(CLOSE, source=ask(WEB, url, b"GET"))
        return b"", b"", b"dropped", b""
    if how in (b"get", b"post"): return answer(ask(WEB, url, how.upper(), b"X-Mine: yes\r\nHost: elsewhere\r\nAccept-Encoding: gzip\r\n", b"a=1" if how == b"post" else b""))
    web = ask(WEB, url, b"GET", parts=1)
    status, headers, problem, early = answer(web)
    if early: problem = b"a body before it was asked for"
    body = b""
    while not problem:
        _, _, problem, more = answer(ask(MORE, source=web))
        if not more: break
        body += more
        if how == b"leave": ask(CLOSE, source=web); break
    return status, headers, problem, body


while True:
    kind, number, b = receive()
    if kind == HELLO: send(HELLO, number, b[:4] + struct.pack("<I", 64) + text(b"stand-in")) # of whatever version the player is
    elif kind == FIND_ARTWORK:
        r = Reader(b)
        r.blob()
        send(ARTWORK, number, text(b"\0".join(fetch(*r.blob().split(b" ", 1)))))
    elif kind not in (SET_PLAYER, ANSWER): send(ERROR, number, text(b"the stand-in knows only covers"))
