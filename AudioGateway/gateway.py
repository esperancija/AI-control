import hmac
import json
import logging
import os
import re
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from functools import cache
from math import gcd
from threading import Lock

import numpy as np
from faster_whisper import WhisperModel
from scipy.signal import resample_poly
from tiny_voca_ru import Synthesizer
from tiny_voca_ru.frontend.stress import FullStress

ROOT = Path(__file__).resolve().parent
SAMPLE_RATE = 16000
ASR_NAME = "large-v3-turbo"
TTS_NAME = "egnch/tiny-voca-ru"
ASR_LIMIT = 30 * SAMPLE_RATE * 2
LOCK = Lock()
LOGGER = logging.getLogger("audio-gateway")
HERMES_URL = "http://127.0.0.1:8642/v1/chat/completions"
HERMES_KEY = os.getenv("HERMES_API_KEY", "")
DEVICE_KEY = os.getenv("HERMES_DEVICE_KEY", "")
SESSION_PATTERN = re.compile(r"es3c40p-[0-9a-f]{24}")


@cache
def stress_model():
    return FullStress(ROOT / "models" / "tiny-voca" / "onnx" / "omograph.onnx")


def synthesize(synth, text):
    result = synth.synthesize(text, voice="F", stress=stress_model())
    rate = result.sample_rate
    divider = gcd(SAMPLE_RATE, rate)
    resized = resample_poly(result.audio, SAMPLE_RATE // divider, rate // divider)
    return np.clip(np.rint(resized * 32767), -32768, 32767).astype("<i2").tobytes()


def level_utterance(audio):
    """Raise quiet speech locally instead of scaling from the loudest word."""
    frame_size = SAMPLE_RATE // 50
    padded = np.pad(audio, (0, (-len(audio)) % frame_size))
    frames = padded.reshape(-1, frame_size)
    rms = np.sqrt(np.mean(frames * frames, axis=1))
    padded_rms = np.pad(rms, (2, 2), mode="edge")
    envelope = np.maximum.reduce([padded_rms[i:i + len(rms)] for i in range(5)])
    gain = np.clip(0.085 / np.maximum(envelope, 0.001), 0.5, 16.0)
    # Interpolate between block centres to avoid audible gain discontinuities.
    positions = np.arange(len(gain)) * frame_size + frame_size / 2
    per_sample = np.interp(np.arange(len(audio)), positions, gain).astype(np.float32)
    return np.clip(audio * per_sample, -0.98, 0.98)


def transcribe(asr, pcm):
    normalized = np.frombuffer(pcm, dtype="<i2").astype(np.float32) / 32768
    if np.max(np.abs(normalized)) < 0.001:
        return ""
    # Push-to-talk already bounds the utterance. Keep quiet speech at the edges.
    normalized = np.pad(level_utterance(normalized), (SAMPLE_RATE * 350 // 1000, SAMPLE_RATE * 200 // 1000))
    segments, _ = asr.transcribe(
        normalized, language="ru", beam_size=5, vad_filter=False,
        condition_on_previous_text=False,
    )
    return " ".join(segment.text.strip() for segment in segments).strip()


class RequestHandler(BaseHTTPRequestHandler):
    def setup(self):
        super().setup()
        self.connection.settimeout(15)

    def send_body(self, status, content_type, payload):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(payload)

    def send_json(self, status, payload):
        self.send_body(status, "application/json; charset=utf-8",
                       json.dumps(payload, ensure_ascii=False).encode("utf-8"))

    def do_GET(self):
        if self.path == "/health":
            self.send_json(200, {
                "ok": True, "asr": ASR_NAME, "tts": TTS_NAME, "voice": "F",
                "sample_rate": SAMPLE_RATE, "format": "pcm_s16le", "channels": 1,
                "agent": bool(HERMES_KEY and DEVICE_KEY),
            })
        else:
            self.send_json(404, {"error": "Not found"})

    def stream_agent(self, body):
        if not (HERMES_KEY and DEVICE_KEY):
            self.send_json(503, {"error": "Agent backend unavailable"})
            return
        expected = ("Bearer " + DEVICE_KEY).encode()
        provided = self.headers.get("Authorization", "").encode()
        if not hmac.compare_digest(expected, provided):
            self.send_json(401, {"error": "Agent device key required"})
            return
        session = self.headers.get("X-Hermes-Session-Id", "")
        try:
            request = json.loads(body)
            question = request["question"].strip()
            if not SESSION_PATTERN.fullmatch(session) or not 1 <= len(question) <= 1600:
                raise ValueError
        except (ValueError, KeyError, TypeError, AttributeError):
            self.send_json(400, {"error": "Invalid question or session"})
            return

        payload = {
            "model": "hermes-agent",
            "stream": True,
            "messages": [
                {"role": "system", "content": "Отвечай кратко по-русски, до 80 слов. Ответ будет озвучен. Используй обычный текст без Markdown."},
                {"role": "user", "content": question},
            ],
        }
        upstream = urllib.request.Request(
            HERMES_URL, data=json.dumps(payload).encode(),
            headers={
                "Content-Type": "application/json",
                "Accept": "text/event-stream",
                "Authorization": "Bearer " + HERMES_KEY,
                "X-Hermes-Session-Id": session,
            },
        )
        try:
            response = urllib.request.urlopen(upstream, timeout=100)
        except (urllib.error.URLError, TimeoutError, OSError) as exc:
            LOGGER.warning("Hermes API unavailable: %s", getattr(exc, "code", type(exc).__name__))
            self.send_json(502, {"error": "Hermes API unavailable"})
            return
        with response:
            if response.headers.get_content_type() != "text/event-stream":
                self.send_json(502, {"error": "Expected a Hermes event stream"})
                return
            self.protocol_version = "HTTP/1.1"
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Transfer-Encoding", "chunked")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Connection", "close")
            self.end_headers()
            self.close_connection = True
            try:
                for line in response:
                    self.wfile.write(f"{len(line):x}\r\n".encode() + line + b"\r\n")
                    self.wfile.flush()
                    if line.strip() == b"data: [DONE]":
                        self.wfile.write(b"0\r\n\r\n")
                        self.wfile.flush()
                        return
            except (TimeoutError, OSError):
                LOGGER.info("Hermes stream disconnected")

    def do_POST(self):
        if self.path not in ("/asr", "/tts", "/agent"):
            self.send_json(404, {"error": "Not found"})
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            length = 0
        limit = ASR_LIMIT if self.path == "/asr" else 8192
        if not 0 < length <= limit or (self.path == "/asr" and length % 2):
            self.send_json(400, {"error": "Invalid PCM or JSON body length"})
            return
        body = self.rfile.read(length)
        if len(body) != length:
            self.send_json(400, {"error": "Truncated body"})
            return
        if self.path == "/agent":
            self.stream_agent(body)
            return
        if self.path == "/tts":
            try:
                request = json.loads(body)
                phrase = request.get("text", "").strip()
                if not 1 <= len(phrase) <= 1200:
                    raise ValueError
            except (ValueError, AttributeError):
                self.send_json(400, {"error": "text must contain 1–1200 characters"})
                return
        try:
            with LOCK:
                if self.path == "/asr":
                    payload = {"text": transcribe(self.server.asr, body)}
                else:
                    payload = synthesize(self.server.tts, phrase)
        except Exception:
            LOGGER.exception("Inference failed for %s", self.path)
            self.send_json(500, {"error": "Audio inference failed"})
            return
        if self.path == "/asr":
            self.send_json(200, payload)
        else:
            self.send_body(200, "application/octet-stream", payload)


def main():
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(message)s")
    LOGGER.info("Loading Whisper %s and %s", ASR_NAME, TTS_NAME)
    asr = WhisperModel(str(ROOT / "models" / "whisper"), device="cpu",
                       compute_type="int8", cpu_threads=6)
    tts = Synthesizer(str(ROOT / "models" / "tiny-voca"), backend="onnx")
    synthesized = synthesize(tts, "Проверка работы голосового шлюза.")
    assert len(synthesized) > SAMPLE_RATE // 2, "TTS warmup did not return speech"
    host = os.environ.get("AUDIO_BIND", "192.168.254.117")
    port = int(os.environ.get("AUDIO_PORT", "8090"))
    with ThreadingHTTPServer((host, port), RequestHandler) as server:
        server.asr, server.tts = asr, tts
        LOGGER.info("Audio gateway ready at http://%s:%s", host, port)
        server.serve_forever()


if __name__ == "__main__":
    main()
