"""Authenticated local control client for the native AI for Music application."""
from __future__ import annotations
import json
import os
import socket
import time
import uuid
from pathlib import Path

DEFAULT_ENDPOINT = Path(__file__).resolve().parents[1] / ".runtime" / "session.json"

class HostClient:
    def __init__(self, endpoint: str | Path | None = None):
        self.endpoint = Path(endpoint or os.environ.get("AI_FOR_MUSIC_ENDPOINT", DEFAULT_ENDPOINT))
        self.trace_timing = os.environ.get("AFM_CLIENT_TIMING") == "1"

    def request(self, method: str, params: dict | None = None, *,
                expected_revision: int | None = None, request_id: str | None = None) -> dict:
        started = time.perf_counter_ns() if self.trace_timing else 0
        config = json.loads(self.endpoint.read_text(encoding="utf-8-sig"))
        configured = time.perf_counter_ns() if self.trace_timing else 0
        if config.get("host") != "127.0.0.1" or config.get("protocol") != 1:
            raise RuntimeError("Unsupported local control endpoint")
        envelope = {"id": request_id or str(uuid.uuid4()), "method": method,
                    "params": params or {}, "token": config["token"]}
        if expected_revision is not None:
            envelope["expectedRevision"] = expected_revision
        data = json.dumps(envelope, ensure_ascii=False, separators=(",", ":")).encode("utf-8") + b"\n"
        if len(data) > 2 * 1024 * 1024:
            raise ValueError("Request exceeds the native host size limit")
        prepared = time.perf_counter_ns() if self.trace_timing else 0
        with socket.create_connection((config["host"], int(config["port"])), timeout=35) as connection:
            connected = time.perf_counter_ns() if self.trace_timing else 0
            connection.sendall(data)
            received = bytearray()
            while True:
                block = connection.recv(65536)
                if not block:
                    raise ConnectionError("Host closed the connection without a result")
                received.extend(block)
                if b"\n" in block:
                    break
                if len(received) > 8 * 1024 * 1024:
                    raise RuntimeError("Host response exceeds the client size limit")
        received_at = time.perf_counter_ns() if self.trace_timing else 0
        result = json.loads(bytes(received).split(b"\n", 1)[0])
        if self.trace_timing:
            result["clientTiming"] = {"endpointReadMicros": (configured-started)/1000,
                "prepareMicros": (prepared-configured)/1000, "connectMicros": (connected-prepared)/1000,
                "exchangeMicros": (received_at-connected)/1000,
                "totalMicros": (time.perf_counter_ns()-started)/1000}
        return result

    def call(self, method: str, params: dict | None = None, *, expected_revision: int | None = None) -> dict:
        result = self.request(method, params, expected_revision=expected_revision)
        if not result.get("ok"):
            raise RuntimeError(result.get("error", "Native host request failed"))
        return result
