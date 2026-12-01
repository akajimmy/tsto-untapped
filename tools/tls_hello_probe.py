"""tls_hello_probe.py [PORT] -- what does the game's TLS ClientHello carry? (2026-12-01)

Listens on 127.0.0.1:PORT (default 9444), reads the first TLS record of each connection, prints the TLS version,
the server name (SNI) if any, the cipher suite count and the extension list, then closes the connection. Local
only: point the game at https://localhost:PORT with ARC_SERVER (and allow "localhost"). Used to find why Project
Springfield answered the game's handshake with "tlsv1 alert internal error".
"""
import socket
import struct
import sys

EXT_NAMES = {0: "server_name", 5: "status_request", 10: "supported_groups", 11: "ec_point_formats",
             13: "signature_algorithms", 16: "alpn", 22: "encrypt_then_mac", 23: "extended_master_secret",
             35: "session_ticket", 43: "supported_versions", 45: "psk_key_exchange_modes", 51: "key_share",
             65281: "renegotiation_info", 21: "padding", 49: "post_handshake_auth", 27: "compress_certificate"}


def parse(rec):
    out = []
    if len(rec) < 5 or rec[0] != 0x16:
        return ["not a TLS handshake record: %r" % rec[:16]]
    out.append("record version %02x%02x, length %d" % (rec[1], rec[2], struct.unpack(">H", rec[3:5])[0]))
    h = rec[5:]
    if h[0] != 1:
        return out + ["not a ClientHello (type %d)" % h[0]]
    p = 4
    out.append("client version %02x%02x" % (h[p], h[p + 1]))
    p += 2 + 32
    sid = h[p]
    p += 1 + sid
    cs = struct.unpack(">H", h[p:p + 2])[0]
    out.append("%d cipher suites" % (cs // 2))
    p += 2 + cs
    comp = h[p]
    p += 1 + comp
    if p + 2 > len(h):
        return out + ["no extensions"]
    ext_len = struct.unpack(">H", h[p:p + 2])[0]
    p += 2
    end = p + ext_len
    exts = []
    sni = None
    while p + 4 <= end and p + 4 <= len(h):
        t, l = struct.unpack(">HH", h[p:p + 4])
        body = h[p + 4:p + 4 + l]
        exts.append("%s(%d)" % (EXT_NAMES.get(t, t), l))
        if t == 0 and len(body) > 5:
            n = struct.unpack(">H", body[3:5])[0]
            sni = body[5:5 + n].decode("ascii", "replace")
        if t == 16:
            exts[-1] += "=" + repr(body[2:])
        p += 4 + l
    out.append("SNI: %s" % (sni if sni else "NONE"))
    out.append("extensions: " + ", ".join(exts))
    return out


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 9444
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", port))
    s.listen(8)
    print("listening on 127.0.0.1:%d" % port, flush=True)
    while True:
        c, a = s.accept()
        c.settimeout(5)
        try:
            data = b""
            while len(data) < 5 or len(data) < 5 + struct.unpack(">H", data[3:5])[0]:
                chunk = c.recv(65536)
                if not chunk:
                    break
                data += chunk
            print("connection from %s:%d" % a, flush=True)
            for line in parse(data):
                print("   " + line, flush=True)
        except Exception as e:
            print("   error: %s" % e, flush=True)
        finally:
            c.close()


if __name__ == "__main__":
    main()
