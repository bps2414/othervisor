#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tries the signed updates on a console without publishing anything.

A test service is built that takes its updates from this computer and trusts keys made for the occasion, so
the real keys are never needed. Build the libraries and the app first (docs/BUILDING.md).

    python3 tools/update_test.py build --pc PC_ADDRESS                  Linux/WSL: keys, certificate,
                                                                        test service and lists
    uv run --no-project python tools/update_test.py send --host PS5      starts the test service
    uv run --no-project python tools/update_test.py serve CASE           answers the console; Ctrl+C ends

Then press Check now and Update on the page of the PS5. CASE:

    valid, reserve     signed by the main or the reserve key: installs
    changed, unsigned, wrongkey, extra      the page says the download is not right and nothing changes

After an update that installed, the console runs the released service again (the one in dist/): send the test
one again for the next case. Restarting the console also brings the released one back.
"""

import argparse
import hashlib
import os
import socket
import ssl
import subprocess
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "build/update-test"
PORT = 8443
CASES = ("valid", "reserve", "changed", "unsigned", "wrongkey", "extra")
# One patch above the version built, so that the console takes it.
NUMBERS = (ROOT / "VERSION").read_text().strip().split(".")
OFFERED = ".".join([*NUMBERS[:-1], str(int(NUMBERS[-1]) + 1)])


def openssl(*args):
    subprocess.run(["openssl", *map(str, args)], check=True, stderr=subprocess.DEVNULL)


def key(name):
    openssl("ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", OUT / f"{name}.pem")


def build(address):
    sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "ps5/service")]
    import package
    from build import update_keys

    OUT.mkdir(parents=True, exist_ok=True)
    for name in ("main", "reserve", "other", "ca", "server"):
        key(name)
    public = ""
    for name in ("main", "reserve"):
        openssl("ec", "-in", OUT / f"{name}.pem", "-pubout", "-out", OUT / f"{name}.pub")
        public += (OUT / f"{name}.pub").read_text()
    (OUT / "both.pub").write_text(public)

    openssl("req", "-x509", "-new", "-key", OUT / "ca.pem", "-subj", "/CN=Othervisor update test", "-days", "7",
            "-out", OUT / "ca.crt")
    openssl("req", "-new", "-key", OUT / "server.pem", "-subj", f"/CN={address}", "-out", OUT / "server.csr")
    (OUT / "server.ext").write_text(f"subjectAltName=IP:{address}\nextendedKeyUsage=serverAuth\n")
    openssl("x509", "-req", "-in", OUT / "server.csr", "-CA", OUT / "ca.crt", "-CAkey", OUT / "ca.pem",
            "-CAcreateserial", "-days", "7", "-extfile", OUT / "server.ext", "-out", OUT / "server.crt")

    subprocess.run([sys.executable, str(ROOT / "ps5/service/build.py"), "--update-test", f"{address}:{PORT}",
                    str(OUT / "ca.crt")], check=True,
                   env=os.environ | {"OTHERVISOR_UPDATE_KEYS": str(OUT / "both.pub")})

    text = f"version={OFFERED}\n"
    for name in package.BUILT:
        path = ROOT / "dist" / name
        if not path.exists():
            raise SystemExit(f"{path}: not built")
        text += f"{name}={hashlib.sha256(path.read_bytes()).hexdigest()} {path.stat().st_size}\n"
    text = text.encode()
    keys = update_keys(OUT / "both.pub")
    valid = package.sign(text, OUT / "main.pem", keys)
    openssl("ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", OUT / "other.pem")
    (OUT / "list.txt").write_bytes(text)
    openssl("dgst", "-sha256", "-sign", OUT / "other.pem", "-out", OUT / "other.sig", OUT / "list.txt")
    lists = {
        "valid": valid,
        "reserve": package.sign(text, OUT / "reserve.pem", keys),
        "changed": valid.replace(f"version={OFFERED}".encode(), f"version={OFFERED}1".encode()),
        "unsigned": text,
        "wrongkey": text + f"signature={(OUT / 'other.sig').read_bytes().hex()}\n".encode(),
        "extra": valid + b"version=99.0.0\n",
    }
    for case, data in lists.items():
        (OUT / f"{case}.txt").write_bytes(data)
    print(f"{OUT}: test service and lists for {OFFERED}; next: send, then serve")


def send(host):
    with socket.create_connection((host, 9021), timeout=10) as loader:
        loader.sendall((OUT / "othervisor.elf").read_bytes())
    print("test service sent to the payload loader")


def serve(case):
    listed = (OUT / f"{case}.txt").read_bytes()

    class Answer(BaseHTTPRequestHandler):
        def do_GET(self):
            name = self.path.rsplit("/", 1)[-1]
            # Only a name found in the folder: on Windows "..\\" and "C:\\" would leave it.
            file = next((f for f in (ROOT / "dist").iterdir() if f.name == name and f.is_file()), None)
            if self.path == "/update.txt":
                data = listed
            elif self.path == f"/v{OFFERED}/{name}" and file:
                data = file.read_bytes()
            else:
                return self.send_error(404)
            self.send_response(200)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    server = ThreadingHTTPServer(("0.0.0.0", PORT), Answer)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(OUT / "server.crt", OUT / "server.pem")
    server.socket = context.wrap_socket(server.socket, server_side=True)
    print(f"serving the list '{case}' on port {PORT}; Ctrl+C ends")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("build").add_argument("--pc", required=True, help="address of this computer on the network")
    commands.add_parser("send").add_argument("--host", required=True, help="address of the PS5")
    commands.add_parser("serve").add_argument("case", choices=CASES)
    args = parser.parse_args()
    if args.command == "build":
        build(args.pc)
    elif args.command == "send":
        send(args.host)
    else:
        serve(args.case)


if __name__ == "__main__":
    main()
