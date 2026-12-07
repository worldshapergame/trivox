#!/usr/bin/env python3
"""Stand-ins for what sits between a device and the internet, for testing Trivox's network check and port
mapping on one machine:

  stun MODE PORT     STUN servers on 127.0.0.1:PORT and 127.0.0.2:PORT (two server addresses, as a real
                     probe asks). MODE says what they report as the outside address:
                       open      the sender's own address (no NAT)
                       moderate  203.0.113.7 with the sender's port, the same from both servers
                       strict    203.0.113.7 with a different port from each server
  natpmp             a NAT-PMP gateway on 127.0.0.1:5351 whose outside address is 203.0.113.8
  upnp PORT          a UPnP router (IGD) at http://127.0.0.1:PORT/rootDesc.xml whose outside address is 203.0.113.9

Each logs what it was asked ("mapped UDP 40000 -> 40000", "unmapped UDP 40000"). Ports are on loopback only.
usage: tests/fake_nat.py stun moderate 34780 | natpmp | upnp 34790      (Ctrl-C to stop)
"""
import socket
import struct
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

MAGIC = 0x2112A442


def log(*a):
    print(*a, flush=True)


# ------------------------------------------------------------------ STUN (RFC 5389 binding requests)
def stun_answer(req, sender, mode, index):
    if len(req) < 20:
        return None
    kind, length, magic = struct.unpack("!HHI", req[:8])
    if kind != 0x0001 or magic != MAGIC:
        return None
    txid = req[8:20]
    ip, port = sender[0], sender[1]
    if mode == "moderate":
        ip = "203.0.113.7"
    elif mode == "strict":
        ip, port = "203.0.113.7", 20000 + (port + 977 * index) % 40000
    xport = port ^ (MAGIC >> 16)
    xip = struct.unpack("!I", socket.inet_aton(ip))[0] ^ MAGIC
    attr = struct.pack("!HHBBHI", 0x0020, 8, 0, 1, xport, xip)  # XOR-MAPPED-ADDRESS, IPv4
    return struct.pack("!HHI", 0x0101, len(attr), MAGIC) + txid + attr


def stun(mode, port):
    def serve(addr, index):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.bind((addr, port))
        while True:
            d, sender = s.recvfrom(2048)
            out = stun_answer(d, sender, mode, index)
            if out:
                s.sendto(out, sender)
                log(f"stun {addr}: answered {sender[0]}:{sender[1]}")
    for i, a in enumerate(["127.0.0.1", "127.0.0.2"]):
        threading.Thread(target=serve, args=(a, i), daemon=True).start()
    log(f"stun ({mode}) on 127.0.0.1:{port} and 127.0.0.2:{port}")


# ------------------------------------------------------------------ NAT-PMP (RFC 6886)
def natpmp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 5351))
    start = time.time()
    log("natpmp on 127.0.0.1:5351")

    def serve():
        while True:
            d, sender = s.recvfrom(64)
            if len(d) < 2 or d[0] != 0:
                continue
            epoch = int(time.time() - start)
            op = d[1]
            if op == 0 and len(d) == 2:
                s.sendto(struct.pack("!BBHI", 0, 128, 0, epoch) + socket.inet_aton("203.0.113.8"), sender)
                log("natpmp: told the outside address")
            elif op in (1, 2) and len(d) == 12:
                inner, suggested, life = struct.unpack("!HHI", d[4:12])
                outer = 0 if life == 0 else (suggested or inner)
                s.sendto(struct.pack("!BBHIHHI", 0, 128 + op, 0, epoch, inner, outer, life), sender)
                proto = "UDP" if op == 1 else "TCP"
                log(f"natpmp: unmapped {proto} {inner}" if life == 0 else f"natpmp: mapped {proto} {inner} -> {outer}")
    threading.Thread(target=serve, daemon=True).start()


# ------------------------------------------------------------------ UPnP IGD (WANIPConnection over SOAP)
SERVICE = "urn:schemas-upnp-org:service:WANIPConnection:1"
DESC = f"""<?xml version="1.0"?>
<root xmlns="urn:schemas-upnp-org:device-1-0">
<specVersion><major>1</major><minor>0</minor></specVersion>
<device>
<deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType>
<friendlyName>Test router</friendlyName>
<deviceList><device>
<deviceType>urn:schemas-upnp-org:device:WANDevice:1</deviceType>
<serviceList><service>
<serviceType>urn:schemas-upnp-org:service:WANCommonInterfaceConfig:1</serviceType>
<serviceId>urn:upnp-org:serviceId:WANCommonIFC1</serviceId>
<controlURL>/ctl/CmnIfCfg</controlURL><eventSubURL>/evt/CmnIfCfg</eventSubURL><SCPDURL>/WANCfg.xml</SCPDURL>
</service></serviceList>
<deviceList><device>
<deviceType>urn:schemas-upnp-org:device:WANConnectionDevice:1</deviceType>
<serviceList><service>
<serviceType>{SERVICE}</serviceType>
<serviceId>urn:upnp-org:serviceId:WANIPConn1</serviceId>
<controlURL>/ctl/IPConn</controlURL><eventSubURL>/evt/IPConn</eventSubURL><SCPDURL>/WANIPCn.xml</SCPDURL>
</service></serviceList>
</device></deviceList>
</device></deviceList>
</device>
</root>
"""


def soap(action, body=""):
    return (f'<?xml version="1.0"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" '
            f's:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><s:Body>'
            f'<u:{action}Response xmlns:u="{SERVICE}">{body}</u:{action}Response></s:Body></s:Envelope>')


def field(xml, name):
    a = xml.find(f"<{name}>")
    b = xml.find(f"</{name}>")
    return xml[a + len(name) + 2:b] if a >= 0 and b > a else ""


class Upnp(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def reply(self, text, kind="text/xml"):
        data = text.encode()
        self.send_response(200)
        self.send_header("Content-Type", kind + '; charset="utf-8"')
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path == "/rootDesc.xml":
            self.reply(DESC)
            log("upnp: sent the description")
        else:
            self.send_error(404)

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", "0"))).decode(errors="replace")
        action = self.headers.get("SOAPAction", "").strip('"').split("#")[-1]
        if action == "GetExternalIPAddress":
            self.reply(soap(action, "<NewExternalIPAddress>203.0.113.9</NewExternalIPAddress>"))
            log("upnp: told the outside address")
        elif action == "AddPortMapping":
            self.reply(soap(action))
            log(f"upnp: mapped {field(body, 'NewProtocol')} {field(body, 'NewInternalPort')} -> "
                f"{field(body, 'NewExternalPort')} for {field(body, 'NewInternalClient')}")
        elif action == "DeletePortMapping":
            self.reply(soap(action))
            log(f"upnp: unmapped {field(body, 'NewProtocol')} {field(body, 'NewExternalPort')}")
        else:
            self.reply(soap(action))
            log(f"upnp: {action}")

    def log_message(self, *a):
        pass


def upnp(port):
    srv = ThreadingHTTPServer(("127.0.0.1", port), Upnp)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    log(f"upnp at http://127.0.0.1:{port}/rootDesc.xml")


if __name__ == "__main__":
    a = sys.argv[1:]
    if not a:
        sys.exit(__doc__)
    if a[0] == "stun":
        stun(a[1], int(a[2]))
    elif a[0] == "natpmp":
        natpmp()
    elif a[0] == "upnp":
        upnp(int(a[1]))
    else:
        sys.exit(__doc__)
    try:
        while True:
            time.sleep(3600)
    except KeyboardInterrupt:
        pass
