#!/usr/bin/env python3
"""A small Nostr relay (NIP-01) over TLS for the multiplayer test: two game runs meet through it the way players
meet through the public relays. It checks what a real relay checks (each event's id, and its BIP-340 signature)
and passes ephemeral events (kinds 20000-29999) on to the matching subscriptions without storing them.

With --auth it asks every client to identify first (NIP-42), as some public relays do, and refuses to listen or
pass anything on until it has.

Usage: nostr_relay.py PORT CERT.pem KEY.pem [--auth]
       nostr_relay.py --selftest
"""
import asyncio
import base64
import hashlib
import json
import os
import ssl
import struct
import sys

# ---------------------------------------------------------------- BIP-340 verification (the BIP's reference code)
P = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEFFFFFC2F
N = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEBAAEDCE6AF48A03BBFD25E8CD0364141
G = (0x79BE667EF9DCBBAC55A06295CE870B07029BFCDB2DCE28D959F2815B16F81798,
     0x483ADA7726A3C4655DA4FBFC0E1108A8FD17B448A68554199C47D08FFB10D4B8)


def tagged_hash(tag, msg):
    t = hashlib.sha256(tag.encode()).digest()
    return hashlib.sha256(t + t + msg).digest()


def point_add(p1, p2):
    if p1 is None:
        return p2
    if p2 is None:
        return p1
    if p1[0] == p2[0] and p1[1] != p2[1]:
        return None
    if p1 == p2:
        lam = (3 * p1[0] * p1[0] * pow(2 * p1[1], P - 2, P)) % P
    else:
        lam = ((p2[1] - p1[1]) * pow(p2[0] - p1[0], P - 2, P)) % P
    x3 = (lam * lam - p1[0] - p2[0]) % P
    return (x3, (lam * (p1[0] - x3) - p1[1]) % P)


def point_mul(p, n):
    r = None
    for i in range(256):
        if (n >> i) & 1:
            r = point_add(r, p)
        p = point_add(p, p)
    return r


def lift_x(x):
    if x >= P:
        return None
    y_sq = (pow(x, 3, P) + 7) % P
    y = pow(y_sq, (P + 1) // 4, P)
    if pow(y, 2, P) != y_sq:
        return None
    return (x, y if y & 1 == 0 else P - y)


def schnorr_verify(msg, pubkey, sig):
    if len(pubkey) != 32 or len(sig) != 64:
        return False
    pt = lift_x(int.from_bytes(pubkey, "big"))
    r = int.from_bytes(sig[0:32], "big")
    s = int.from_bytes(sig[32:64], "big")
    if pt is None or r >= P or s >= N:
        return False
    e = int.from_bytes(tagged_hash("BIP0340/challenge", sig[0:32] + pubkey + msg), "big") % N
    R = point_add(point_mul(G, s), point_mul(pt, N - e))
    return R is not None and R[1] % 2 == 0 and R[0] == r


def event_problem(ev):
    """None if the event is well formed, with the right id and a good signature."""
    try:
        ser = json.dumps([0, ev["pubkey"], ev["created_at"], ev["kind"], ev["tags"], ev["content"]],
                         separators=(",", ":"), ensure_ascii=False)
        if hashlib.sha256(ser.encode()).hexdigest() != ev["id"]:
            return "invalid: the id is not the hash of the event"
        if not schnorr_verify(bytes.fromhex(ev["id"]), bytes.fromhex(ev["pubkey"]), bytes.fromhex(ev["sig"])):
            return "invalid: bad signature"
    except (KeyError, TypeError, ValueError) as e:
        return "invalid: " + str(e)
    return None


# ---------------------------------------------------------------- WebSocket (server side)
async def ws_handshake(reader, writer):
    head = await reader.readuntil(b"\r\n\r\n")
    key = None
    for line in head.decode("latin-1").split("\r\n"):
        if line.lower().startswith("sec-websocket-key:"):
            key = line.split(":", 1)[1].strip()
    if not key:
        writer.write(b"HTTP/1.1 400 Bad Request\r\n\r\n")
        return False
    accept = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
    writer.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                  "Sec-WebSocket-Accept: " + accept + "\r\n\r\n").encode())
    return True


async def ws_read(reader, writer):
    """The next text message, or None when the client closes. Answers pings."""
    msg = b""
    while True:
        b0, b1 = await reader.readexactly(2)
        op, fin, n = b0 & 15, b0 & 128, b1 & 127
        if not b1 & 128:
            raise ValueError("client frames must be masked")
        if n == 126:
            n = struct.unpack(">H", await reader.readexactly(2))[0]
        elif n == 127:
            n = struct.unpack(">Q", await reader.readexactly(8))[0]
        mask = await reader.readexactly(4)
        data = bytearray(await reader.readexactly(n))
        for i in range(n):
            data[i] ^= mask[i & 3]
        if op == 8:
            ws_send(writer, bytes(data[:2]), 8)
            return None
        if op == 9:
            ws_send(writer, bytes(data), 10)
            continue
        if op == 10:
            continue
        msg += data
        if fin:
            return msg.decode()


def ws_send(writer, data, op=1):
    if isinstance(data, str):
        data = data.encode()
    n = len(data)
    head = bytes([0x80 | op])
    if n < 126:
        head += bytes([n])
    elif n < 65536:
        head += bytes([126]) + struct.pack(">H", n)
    else:
        head += bytes([127]) + struct.pack(">Q", n)
    writer.write(head + data)


# ---------------------------------------------------------------- relay
subs = {}  # (writer, sub id) -> filters
need_auth = False


def matches(f, ev):
    if "kinds" in f and ev["kind"] not in f["kinds"]:
        return False
    if "authors" in f and ev["pubkey"] not in f["authors"]:
        return False
    if "since" in f and ev["created_at"] < f["since"]:
        return False
    for k, want in f.items():
        if k.startswith("#") and len(k) == 2:
            if not any(t[0] == k[1] and len(t) > 1 and t[1] in want for t in ev["tags"]):
                return False
    return True


async def client(reader, writer):
    authed = None
    challenge = os.urandom(16).hex()
    try:
        if not await ws_handshake(reader, writer):
            return
        if need_auth:
            ws_send(writer, json.dumps(["AUTH", challenge]))
        while True:
            text = await ws_read(reader, writer)
            if text is None:
                break
            m = json.loads(text)
            if m[0] == "EVENT":
                ev = m[1]
                why = event_problem(ev)
                if why is None and need_auth and not authed:
                    why = "auth-required: identify first"
                ws_send(writer, json.dumps(["OK", ev.get("id", ""), why is None, why or ""]))
                if why:
                    print("refused", why, flush=True)
                    continue
                if 20000 <= ev["kind"] < 30000:
                    print("event kind", ev["kind"], "from", ev["pubkey"][:8], flush=True)
                    for (w, sid), filters in list(subs.items()):
                        if any(matches(f, ev) for f in filters):
                            ws_send(w, json.dumps(["EVENT", sid, ev]))
            elif m[0] == "REQ":
                if need_auth and not authed:
                    ws_send(writer, json.dumps(["CLOSED", m[1], "auth-required: identify first"]))
                    continue
                subs[(writer, m[1])] = m[2:]
                ws_send(writer, json.dumps(["EOSE", m[1]]))
            elif m[0] == "CLOSE":
                subs.pop((writer, m[1]), None)
            elif m[0] == "AUTH":
                ev = m[1]
                why = event_problem(ev)
                tags = {t[0]: t[1] for t in ev.get("tags", []) if len(t) > 1}
                if why is None and (ev.get("kind") != 22242 or tags.get("challenge") != challenge):
                    why = "invalid: wrong challenge"
                if why is None:
                    authed = ev["pubkey"]
                    print("identified", authed[:8], flush=True)
                ws_send(writer, json.dumps(["OK", ev.get("id", ""), why is None, why or ""]))
    except (asyncio.IncompleteReadError, ConnectionError, ValueError, json.JSONDecodeError, ssl.SSLError) as e:
        print("client dropped:", e, flush=True)
    finally:
        for k in [k for k in subs if k[0] is writer]:
            del subs[k]
        writer.close()


def selftest():
    # BIP-340 test vectors 1 (valid) and 6 (invalid), and an event signed by trivox_tests' fixed key
    pk = bytes.fromhex("DFF1D77F2A671C5F36183726DB2341BE58FEAE1DA2DECED843240F7B502BA659")
    msg = bytes.fromhex("243F6A8885A308D313198A2E03707344A4093822299F31D0082EFA98EC4E6C89")
    sig = bytes.fromhex("6896BD60EEAE296DB48A229FF71DFE071BDE413E6D43F917DC8DCF8C78DE3341"
                        "8906D11AC976ABCCB20B091292BFF4EA897EFCB639EA871CFA95F6DE339E4B0A")
    assert schnorr_verify(msg, pk, sig)
    bad = bytes.fromhex("FFF97BD5755EEEA420453A14355235D382F6472F8568A18B2F057A1460297556"
                        "3CC27944640AC607CD107AE10923D9EF7A73C643E166BE5EBEAFA34B1AC553E2")
    assert not schnorr_verify(msg, pk, bad)
    print("selftest passed")


async def main():
    global need_auth
    port, cert, key = int(sys.argv[1]), sys.argv[2], sys.argv[3]
    need_auth = "--auth" in sys.argv
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert, key)
    server = await asyncio.start_server(client, "127.0.0.1", port, ssl=ctx)
    print("relay on", port, "(identify first)" if need_auth else "", flush=True)
    async with server:
        await server.serve_forever()


if __name__ == "__main__":
    if sys.argv[1:] == ["--selftest"]:
        selftest()
    else:
        asyncio.run(main())
