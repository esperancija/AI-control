import json
import os
import socket
import subprocess
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

ROOT = Path(os.environ.get("MUSIC_ROOT", "/mnt/es3c40p-music"))
ADDRESS = "00:13:EF:D2:CB:2C"
SINK_PREFIX = "bluez_output." + ADDRESS.replace(":", "_")
FORMATS = {".mp3", ".flac", ".wav", ".ogg", ".opus", ".m4a", ".aac", ".wma", ".alac"}
PAGE_SIZE = 6


class Player:
    def __init__(self, directory):
        self.socket = str(Path(directory) / "mpv.sock")
        self.playlist = Path(directory) / "music.m3u8"
        self.process = None
        self.lock = threading.Lock()
        self.tracks = []
        self.scan()

    def scan(self):
        if not ROOT.is_mount() and "MUSIC_ROOT" not in os.environ:
            raise OSError("NAS is not mounted")
        self.tracks = sorted(
            (path for path in ROOT.rglob("*")
             if path.suffix.casefold() in FORMATS and path.is_file()
             and not any(c in str(path) for c in "\r\n")),
            key=lambda path: str(path.relative_to(ROOT)).casefold(),
        )
        self.playlist.write_text("#EXTM3U\n" + "".join(f"{p}\n" for p in self.tracks), encoding="utf-8")

    def audio_output(self):
        listing = subprocess.check_output(["pactl", "--format=json", "list", "sinks"], timeout=4)
        return next((item for item in json.loads(listing)
                     if item["name"].startswith(SINK_PREFIX)), None)

    def sink(self):
        output = self.audio_output()
        sink = output["name"] if output else None
        if sink:
            return sink
        subprocess.run(["bluetoothctl", "--timeout", "8", "connect", ADDRESS],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
        for _ in range(8):
            output = self.audio_output()
            sink = output["name"] if output else None
            if sink:
                return sink
            time.sleep(.25)
        raise OSError("Connect xinrui Audio")

    def stop(self):
        if self.process is not None and self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=2)
        self.process = None

    def play(self, index):
        if not 0 <= index < len(self.tracks):
            raise ValueError("Invalid track")
        sink = self.sink()
        self.stop()
        Path(self.socket).unlink(missing_ok=True)
        self.process = subprocess.Popen([
            "mpv", "--no-config", "--no-video", "--really-quiet", "--ao=pulse",
            "--audio-device=pulse/" + sink, "--input-ipc-server=" + self.socket,
            "--playlist-start=" + str(index), "--playlist=" + str(self.playlist),
        ], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL)
        for _ in range(30):
            if self.process.poll() is not None:
                raise OSError("Playback failed")
            if Path(self.socket).exists():
                return
            time.sleep(.05)
        raise OSError("Player unavailable")

    def ipc(self, *commands):
        if self.process is None or self.process.poll() is not None:
            return []
        with socket.socket(socket.AF_UNIX) as connection:
            connection.settimeout(.75)
            connection.connect(self.socket)
            with connection.makefile("rb") as stream:
                result = []
                for number, command in enumerate(commands, 1):
                    connection.sendall(json.dumps({"command": command, "request_id": number}).encode() + b"\n")
                    for line in stream:
                        message = json.loads(line)
                        if message.get("request_id") == number:
                            result.append(message.get("data"))
                            break
                    else:
                        raise OSError("Player disconnected")
                return result

    @staticmethod
    def output_volume(output):
        return round(max(channel["value"] for channel in output["volume"].values()) * 100 / 65536)

    def change_volume(self, step):
        sink = self.sink()
        output = self.audio_output()
        if not output:
            raise OSError("Connect xinrui Audio")
        level = max(0, min(100, self.output_volume(output) + step))
        subprocess.run(["pactl", "set-sink-volume", sink, f"{level}%"], check=True, timeout=4)

    def action(self, action, index, position=-1):
        if action == "play":
            self.play(index)
        elif action == "stop":
            self.stop()
        elif action == "scan":
            self.stop()
            self.scan()
        elif action in ("volume_up", "volume_down"):
            self.change_volume(5 if action == "volume_up" else -5)
        elif action == "seek":
            if self.process is None or self.process.poll() is not None:
                raise ValueError("No track playing")
            self.ipc(("seek", position, "absolute"))
        elif action == "toggle":
            self.ipc(("cycle", "pause"))
        elif action in ("next", "previous"):
            self.ipc(("playlist-next" if action == "next" else "playlist-prev", "weak"))
        else:
            raise ValueError("Invalid action")

    def state(self, offset):
        index, paused, position, duration = -1, False, 0, 0
        try:
            values = self.ipc(*( ("get_property", key) for key in ("playlist-pos", "pause", "time-pos", "duration") ))
            if values:
                index, paused, position, duration = values
        except (OSError, ValueError):
            pass
        offset = min(max(0, offset), ((max(0, len(self.tracks)-1)) // PAGE_SIZE)*PAGE_SIZE)
        index = index if isinstance(index, int) and 0 <= index < len(self.tracks) else -1
        output = self.audio_output()
        volume = self.output_volume(output) if output else -1
        return {"volume": volume, "index": index, "paused": bool(paused), "position": int(position or 0),
                "duration": int(duration or 0), "offset": offset, "total": len(self.tracks),
                "title": self.tracks[index].stem[:90] if index >= 0 else "",
                "tracks": [p.stem[:90] for p in self.tracks[offset:offset+PAGE_SIZE]]}


class Handler(BaseHTTPRequestHandler):
    def send_json(self, status, data):
        body = json.dumps(data, ensure_ascii=False).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def serve(self, action=None, index=-1, position=-1):
        try:
            parts = urlsplit(self.path)
            if parts.path != "/music":
                self.send_json(404, {"error": "Not found"})
                return
            offset = int(parse_qs(parts.query).get("offset", ["0"])[0])
            with self.server.player.lock:
                if action:
                    self.server.player.action(action, index, position)
                result = self.server.player.state(offset)
            self.send_json(200, result)
        except (ValueError, TypeError):
            self.send_json(400, {"error": "Invalid request"})
        except (OSError, subprocess.SubprocessError) as error:
            self.send_json(503, {"error": str(error)[:100]})

    def do_GET(self):
        self.serve()

    def do_POST(self):
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if not 0 < length <= 256:
                raise ValueError
            request = json.loads(self.rfile.read(length))
            action = request["action"]
            if not isinstance(action, str):
                raise ValueError
            index = int(request.get("index", -1))
            position = request.get("position", -1)
            if action == "seek" and (type(position) is not int or not 0 <= position <= 86400):
                raise ValueError
        except (ValueError, TypeError, KeyError, AttributeError):
            self.send_json(400, {"error": "Invalid request"})
            return
        self.serve(action, index, position)

    def setup(self):
        super().setup()
        self.connection.settimeout(4)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="music-") as directory:
        player = Player(directory)
        with ThreadingHTTPServer(
            (os.getenv("MUSIC_BIND", "192.168.254.117"), int(os.getenv("MUSIC_PORT", "8091"))), Handler
        ) as server:
            server.player = player
            server.serve_forever()
