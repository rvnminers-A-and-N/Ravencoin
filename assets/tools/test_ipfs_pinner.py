#!/usr/bin/env python3
"""Test the IPFS calls of ipfs_pinner.py against a local stand-in for the node's HTTP API."""

import importlib.util
import json
import os
import sys
import tempfile
import threading
import types
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

CONTENT = b"meta\r\ndata\x00\xff"


class Node(BaseHTTPRequestHandler):
    calls = []

    def do_GET(self):
        self.send_error(405)  # as the real API does

    def do_POST(self):
        url = urlsplit(self.path)
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        query = {k: v[0] for k, v in parse_qs(url.query).items()}
        self.calls.append((url.path, query, body, self.headers.get("Content-Type")))
        answers = {
            "/api/v0/files/stat": json.dumps({"CumulativeSize": 42}).encode(),
            "/api/v0/add": json.dumps({"Hash": "QmAdded"}).encode(),
            "/api/v0/cat": CONTENT,
            "/api/v0/pin/add": json.dumps({"Pins": ["QmPin"]}).encode(),
            "/api/v0/pin/ls": json.dumps({"Keys": {}}).encode(),
            "/api/v0/repo/stat": json.dumps({"RepoSize": 99}).encode(),
        }
        if url.path not in answers or query.get("arg") == "QmMissing":
            self.send_error(500)
            return
        self.send_response(200)
        self.end_headers()
        self.wfile.write(answers[url.path])

    def log_message(self, *args):
        pass


class IpfsPinnerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = HTTPServer(("127.0.0.1", 0), Node)
        threading.Thread(target=cls.server.serve_forever, daemon=True).start()

        # Packages the script needs for the node itself
        authproxy = types.ModuleType("bitcoinrpc.authproxy")
        authproxy.AuthServiceProxy = lambda connection: None
        authproxy.JSONRPCException = RuntimeError
        for name, module in [("zmq", types.ModuleType("zmq")), ("bitcoinrpc", types.ModuleType("bitcoinrpc")), ("bitcoinrpc.authproxy", authproxy)]:
            sys.modules.setdefault(name, module)

        spec = importlib.util.spec_from_file_location("ipfs_pinner", Path(__file__).with_name("ipfs_pinner.py"))
        cls.pinner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cls.pinner)
        cls.pinner.args = types.SimpleNamespace(debug=False)
        cls.pinner.IPFS_API_URL = "http://127.0.0.1:%d" % cls.server.server_port

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()

    def setUp(self):
        Node.calls.clear()

    def last(self):
        return Node.calls[-1]

    def test_size(self):
        self.assertEqual(self.pinner.check_ipfs_file_size("QmSize"), 42)
        self.assertEqual(self.last()[:2], ("/api/v0/files/stat", {"arg": "/ipfs/QmSize"}))

    def test_get(self):
        with tempfile.TemporaryDirectory() as folder:
            before = os.getcwd()
            os.chdir(folder)
            try:
                self.pinner.ipfs_get("QmGet")
                self.assertEqual(Path("QmGet").read_bytes(), CONTENT)
            finally:
                os.chdir(before)
        self.assertEqual(self.last()[:2], ("/api/v0/cat", {"arg": "QmGet"}))

    def test_add(self):
        with tempfile.NamedTemporaryFile() as file:
            file.write(CONTENT)
            file.flush()
            self.assertEqual(self.pinner.ipfs_add(file.name), "QmAdded")
        path, _, body, content_type = self.last()
        self.assertEqual(path, "/api/v0/add")
        boundary = content_type.split("boundary=")[1].encode()
        part = body.split(b"--" + boundary)[1]
        self.assertEqual(part.split(b"\r\n\r\n", 1)[1], CONTENT + b"\r\n")
        self.assertTrue(body.endswith(b"--" + boundary + b"--\r\n"))

    def test_pins_and_repo(self):
        self.assertEqual(self.pinner.ipfs_pin_add("QmPin"), {"Pins": ["QmPin"]})
        self.assertEqual(self.last()[:2], ("/api/v0/pin/add", {"arg": "QmPin"}))
        self.assertEqual(self.pinner.ipfs_pin_ls(), {"Keys": {}})
        self.assertEqual(self.pinner.ipfs_repo_stat(), {"RepoSize": 99})

    def test_error(self):
        with self.assertRaises(Exception):
            self.pinner.ipfs_cat("QmMissing")


if __name__ == "__main__":
    unittest.main()
