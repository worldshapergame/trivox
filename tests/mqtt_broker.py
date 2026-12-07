#!/usr/bin/env python3
"""A minimal MQTT 3.1.1 broker (QoS 0, exact topics) for the multiplayer test: two game runs meet through it
the way players meet through the public brokers. Usage: mqtt_broker.py [port] [--tls CERT.pem KEY.pem]"""
import asyncio
import ssl
import sys

subs = {}  # topic -> set of writers


def enc_len(n):
    out = bytearray()
    while True:
        d = n % 128
        n //= 128
        if n:
            d |= 128
        out.append(d)
        if not n:
            return bytes(out)


async def read_packet(reader):
    h = await reader.readexactly(1)
    mul, n = 1, 0
    while True:
        b = (await reader.readexactly(1))[0]
        n += (b & 127) * mul
        mul *= 128
        if not b & 128:
            break
    body = await reader.readexactly(n) if n else b""
    return h[0], body


async def client(reader, writer):
    mine = set()
    try:
        while True:
            h, body = await read_packet(reader)
            t = h & 0xF0
            if t == 0x10:  # CONNECT
                writer.write(bytes([0x20, 2, 0, 0]))
            elif t == 0x80:  # SUBSCRIBE
                pid = body[:2]
                i, codes = 2, bytearray()
                while i < len(body):
                    tl = body[i] << 8 | body[i + 1]
                    topic = body[i + 2:i + 2 + tl].decode()
                    i += 2 + tl + 1
                    subs.setdefault(topic, set()).add(writer)
                    mine.add(topic)
                    codes.append(0)
                writer.write(bytes([0x90]) + enc_len(2 + len(codes)) + pid + bytes(codes))
            elif t == 0x30:  # PUBLISH (QoS 0)
                tl = body[0] << 8 | body[1]
                topic = body[2:2 + tl].decode()
                pkt = bytes([0x30]) + enc_len(len(body)) + body
                for w in list(subs.get(topic, ())):
                    w.write(pkt)
            elif t == 0xC0:  # PINGREQ
                writer.write(bytes([0xD0, 0]))
            elif t == 0xE0:  # DISCONNECT
                break
            await writer.drain()
    except (asyncio.IncompleteReadError, ConnectionError, ssl.SSLError):
        pass
    finally:
        for topic in mine:
            subs.get(topic, set()).discard(writer)
        writer.close()


async def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 18830
    ctx = None
    if "--tls" in sys.argv:
        i = sys.argv.index("--tls")
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(sys.argv[i + 1], sys.argv[i + 2])
    server = await asyncio.start_server(client, "127.0.0.1", port, ssl=ctx)
    print(f"broker on {port}" + (" (TLS)" if ctx else ""), flush=True)
    async with server:
        await server.serve_forever()


asyncio.run(main())
