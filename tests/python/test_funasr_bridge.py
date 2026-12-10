#!/usr/bin/env python3
"""Unit tests for scripts/funasr_bridge.py -- no TTS engine, no speaker, no network.

Run: python3 -m unittest discover -s tests/python -v

The bridge is the only Python code a caller imports (`from funasr_bridge import
speak`), yet before 2026-12-11 it had no automated test: a drift in the worker
frame parser or the listen-mode filename counter would break users silently.
These cases bind every assertion to a failure mode in tests/README.md (FM-P1..P7)
and run against a fake worker process and a loopback HTTP server only.
"""
import importlib.util
import os
import subprocess
import sys
import tempfile
import threading
import unittest
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BRIDGE = ROOT / "scripts" / "funasr_bridge.py"
spec = importlib.util.spec_from_file_location("funasr_bridge_under_test", BRIDGE)
bridge = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bridge)


class TestHelpers(unittest.TestCase):
    def test_player_command_placeholder_and_quoting(self):
        """FM-P1: a player command with {} must quote the path, not splice it."""
        cmd = bridge.player_command("aplay -q {}", "/tmp/a b.wav")
        self.assertEqual(cmd, "aplay -q '/tmp/a b.wav'")
        cmd2 = bridge.player_command("aplay", "/tmp/a b.wav")
        self.assertEqual(cmd2, "aplay '/tmp/a b.wav'")

    def test_resolve_player_explicit_wins(self):
        """FM-P1: explicit --play must not be replaced by autodetection."""
        self.assertEqual(bridge.resolve_player("my-player"), "my-player")

    def test_speak_rejects_empty_text(self):
        """FM-P2: empty input must fail before any HTTP request is made."""
        with self.assertRaises(ValueError):
            bridge.speak("   ", save="/tmp/none.wav")


class TestWorkerClient(unittest.TestCase):
    def test_frame_parsing_and_status_command(self):
        """FM-P3: status frames decode to JSON, audio frames stay bytes."""
        class FakeProc:
            def __init__(self):
                import io
                self.stdin = io.BytesIO()
                p1 = bytes.fromhex('454b48390000000c') + b'{"ok":true}\n'
                p2 = bytes.fromhex('454b483100000003') + b'abc'
                self.stdout = io.BytesIO(p1 + p2)

        c = bridge.WorkerClient.__new__(bridge.WorkerClient)
        c.proc = FakeProc()
        c._closed = False
        self.assertEqual(c.command("ping"), {"ok": True})
        self.assertEqual(c.speak("hello"), b"abc")
        with self.assertRaises(ValueError):
            c.speak("   ")

    def test_error_frame_raises_worker_error(self):
        """FM-P4: EKH0 frames must raise, not be returned as audio."""
        class FakeProc:
            def __init__(self):
                import io
                self.stdin = io.BytesIO()
                self.stdout = io.BytesIO(bytes.fromhex('454b483000000005') + b'boom!')

        c = bridge.WorkerClient.__new__(bridge.WorkerClient)
        c.proc = FakeProc()
        c._closed = False
        with self.assertRaises(bridge.WorkerError):
            c.speak("hello")

    def test_closed_client_refuses_to_send(self):
        """FM-P5: a closed worker must not accept another utterance."""
        c = bridge.WorkerClient.__new__(bridge.WorkerClient)
        c._closed = True
        with self.assertRaises(bridge.WorkerError):
            c.speak("hello")


class TestFetchWait(unittest.TestCase):
    def test_fetch_wait_posts_text_and_returns_wav(self):
        """FM-P6: the HTTP client sends UTF-8 text and returns the whole WAV."""
        got = {}

        from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

        class Handler(BaseHTTPRequestHandler):
            def do_POST(self):
                n = int(self.headers.get("Content-Length") or 0)
                got["body"] = self.rfile.read(n)
                got["path"] = self.path
                data = b"RIFFxxxxWAVE"
                self.send_response(200)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def log_message(self, *a):
                pass

        srv = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        t = threading.Thread(target=srv.serve_forever, daemon=True)
        t.start()
        try:
            out = bridge.fetch_wait("http://127.0.0.1:%d" % srv.server_address[1],
                                    "你好")
            self.assertEqual(out, b"RIFFxxxxWAVE")
            self.assertEqual(got["body"], "你好".encode("utf-8"))
            self.assertEqual(got["path"], "/tts?wait=1")
        finally:
            srv.shutdown()
            srv.server_close()
            t.join(timeout=5)


class TestListenSaveNaming(unittest.TestCase):
    def test_two_posts_get_distinct_files(self):
        """FM-P7: two POSTs in one second must not overwrite each other."""
        from http.server import ThreadingHTTPServer

        with tempfile.TemporaryDirectory() as d:
            class FakeWorker:
                def speak(self, text):
                    return ("wav:" + text).encode()

            base = bridge.ListenHandler.upstream
            save = bridge.ListenHandler.save_dir
            worker = bridge.ListenHandler.worker
            seq = bridge.ListenHandler._saveSeq
            try:
                bridge.ListenHandler.upstream = "http://127.0.0.1:1"
                bridge.ListenHandler.save_dir = d
                bridge.ListenHandler.worker = FakeWorker()
                bridge.ListenHandler._saveSeq = 0
                srv = ThreadingHTTPServer(("127.0.0.1", 0), bridge.ListenHandler)
                t = threading.Thread(target=srv.serve_forever, daemon=True)
                t.start()
                try:
                    url = "http://127.0.0.1:%d/" % srv.server_address[1]
                    for text in ("one", "two"):
                        req = urllib.request.Request(url, data=text.encode(),
                                                     method="POST")
                        with urllib.request.urlopen(req, timeout=5) as resp:
                            self.assertEqual(resp.status, 200)
                    files = sorted(os.listdir(d))
                    self.assertEqual(len(files), 2)
                    bodies = [Path(d, f).read_bytes() for f in files]
                    self.assertIn(b"wav:one", bodies)
                    self.assertIn(b"wav:two", bodies)
                finally:
                    srv.shutdown()
                    srv.server_close()
                    t.join(timeout=5)
            finally:
                bridge.ListenHandler.upstream = base
                bridge.ListenHandler.save_dir = save
                bridge.ListenHandler.worker = worker
                bridge.ListenHandler._saveSeq = seq


if __name__ == "__main__":
    unittest.main(verbosity=2)
