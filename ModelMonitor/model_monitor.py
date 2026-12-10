import json
import os
import re
import selectors
import signal
import subprocess
import threading
import time
from urllib.request import urlopen
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

MONITOR = os.path.expanduser("~/seeMemory.sh")
FRAME_END = b"\x1b[25;1H"
ROW = re.compile(rb"\x1b\[(\d+);1H\x1b\[2K([^\x1b]*)")
CLEAR = b"\x1b[H\x1b[2J"


class Monitor:
    def __init__(self):
        self.lock = threading.Lock()
        self.thread = None
        self.last_request = 0
        self.frame = None

    def snapshot(self):
        with self.lock:
            self.last_request = time.monotonic()
            if self.thread is None:
                self.thread = threading.Thread(target=self.collect, daemon=True)
                self.thread.start()
            return self.frame

    def collect(self):
        child = None
        try:
            child = subprocess.Popen(
                ["/usr/bin/bash", MONITOR], stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE, start_new_session=True,
            )
            rows = [""] * 23
            buffer = b""
            with selectors.DefaultSelector() as selector:
                selector.register(child.stdout, selectors.EVENT_READ)
                while time.monotonic() - self.last_request < 15:
                    if not selector.select(1):
                        continue
                    data = os.read(child.stdout.fileno(), 4096)
                    if not data:
                        break
                    buffer += data
                    while FRAME_END in buffer:
                        frame, buffer = buffer.split(FRAME_END, 1)
                        if CLEAR in frame:
                            rows = [""] * 23
                        for number, line in ROW.findall(frame):
                            index = int(number) - 1
                            if 0 <= index < len(rows):
                                rows[index] = line.decode("utf-8", "replace")
                        with self.lock:
                            self.frame = rows.copy()
                    if len(buffer) > 32768:
                        buffer = b""
        finally:
            if child is not None:
                try:
                    os.killpg(child.pid, signal.SIGTERM)
                except ProcessLookupError:
                    pass
                try:
                    child.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    os.killpg(child.pid, signal.SIGKILL)
                    child.wait()
                child.stdout.close()
            with self.lock:
                self.frame = None
                self.thread = None


def model_occupancy():
    try:
        with urlopen("http://127.0.0.1:8081/slots", timeout=1) as response:
            slots = json.load(response)
        processing = [slot["is_processing"] for slot in slots]
        if processing and all(isinstance(value, bool) for value in processing):
            return "busy" if all(processing) else "ready"
    except (OSError, ValueError, TypeError, KeyError):
        pass
    return "unknown"


monitor = Monitor()
allowed_clients = set(os.environ.get("MONITOR_CLIENTS", "192.168.254.250,192.168.254.240").split(","))


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.client_address[0] not in allowed_clients:
            self.send_error(403)
            return
        if self.path == "/model-status":
            data = {"rows": monitor.snapshot()}
        elif self.path == "/model-occupancy":
            data = {"model": model_occupancy()}
        else:
            self.send_error(404)
            return
        payload = json.dumps(data).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def log_message(self, fmt, *args):
        pass


if __name__ == "__main__":
    with ThreadingHTTPServer(("192.168.254.240", 8092), Handler) as server:
        server.serve_forever()
