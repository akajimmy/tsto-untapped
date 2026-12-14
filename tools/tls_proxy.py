"""tls_proxy.py [PORT] -- local https front end for testing the port's TLS without any real server.

Listens on 127.0.0.1:PORT (default 9443) with tlstest\\cert.pem (a self-signed test certificate for 127.0.0.1)
and forwards each connection's decrypted bytes to the local server on 127.0.0.1:9000. Loopback only: it
never connects anywhere else. Each connection is logged with the TLS version and cipher the client agreed,
which is the proof that the game's own (recompiled) OpenSSL completed a handshake.
"""
# This folder has its own re.py (the reverse-engineering helper). Started as a script, Python would put this
# folder first on its search path and that file would hide the standard re module, so the folder is taken off.
import os as _os, sys as _sys
_sys.path[:] = [p for p in _sys.path if _os.path.abspath(p or '.') != _os.path.dirname(_os.path.abspath(__file__))]
import os
import socket
import ssl
import sys
import threading

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # the project folder (this file is in tools)
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 9443
UPSTREAM = ("127.0.0.1", 9000)


def pump(src, dst):
    try:
        while True:
            data = src.recv(65536)
            if not data:
                break
            dst.sendall(data)
    except OSError:
        pass
    finally:
        for s in (src, dst):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


def handle(raw, addr, ctx):
    try:
        tls = ctx.wrap_socket(raw, server_side=True)
    except (ssl.SSLError, OSError) as e:
        print(f"[tls] {addr} handshake FAILED: {e}", flush=True)
        raw.close()
        return
    print(f"[tls] {addr} handshake ok: {tls.version()} {tls.cipher()[0]}", flush=True)
    up = socket.create_connection(UPSTREAM)
    threading.Thread(target=pump, args=(tls, up), daemon=True).start()
    pump(up, tls)


def main():
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(os.path.join(HERE, "tlstest", "cert.pem"), os.path.join(HERE, "tlstest", "key.pem"))
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", PORT))
    srv.listen(64)
    print(f"[tls] listening on 127.0.0.1:{PORT} -> {UPSTREAM[0]}:{UPSTREAM[1]}", flush=True)
    while True:
        raw, addr = srv.accept()
        threading.Thread(target=handle, args=(raw, addr, ctx), daemon=True).start()


if __name__ == "__main__":
    main()
