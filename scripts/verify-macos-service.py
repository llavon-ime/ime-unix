#!/usr/bin/env python3
"""Smoke-test a macOS prediction service with the installed GGUF model."""

from __future__ import annotations

import argparse
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def receive_frame(connection: socket.socket) -> bytes:
    header = connection.recv(4)
    if len(header) != 4:
        raise RuntimeError("prediction service returned a short frame header")
    size = struct.unpack("<I", header)[0]
    body = bytearray()
    while len(body) < size:
        chunk = connection.recv(size - len(body))
        if not chunk:
            raise RuntimeError("prediction service returned a short frame body")
        body.extend(chunk)
    return bytes(body)


def exchange(socket_path: Path, payload: bytes, timeout: float) -> bytes:
    with socket.socket(socket.AF_UNIX) as connection:
        connection.settimeout(timeout)
        connection.connect(str(socket_path))
        connection.sendall(struct.pack("<I", len(payload)) + payload)
        return receive_frame(connection)


def wait_for_socket(process: subprocess.Popen[bytes], socket_path: Path, timeout: float) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if socket_path.exists():
            return
        return_code = process.poll()
        if return_code is not None:
            raise RuntimeError(f"prediction service exited during startup with status {return_code}")
        time.sleep(0.05)
    raise RuntimeError("prediction service did not create its socket")


def protocol_error(response: bytes) -> str:
    if len(response) < 38:
        return response.hex()
    message_size = struct.unpack_from("<I", response, 34)[0]
    return response[38 : 38 + message_size].decode("utf-8", errors="replace")


def decode_runtime_info(response: bytes) -> dict[str, object]:
    if len(response) < 19 or response[:2] != bytes([10, 1]):
        raise RuntimeError(f"RuntimeInfo returned an unexpected frame: {response.hex()}")
    offset = 2 + 16  # type, kind, service_epoch
    model_loaded = response[offset] != 0
    offset += 1

    def read_utf8() -> str:
        nonlocal offset
        (length,) = struct.unpack_from("<I", response, offset)
        offset += 4
        text = response[offset : offset + length].decode("utf-8", errors="replace")
        offset += length
        return text

    configured_provider = read_utf8()
    active_provider = read_utf8()
    active_backend = read_utf8()
    active_device = read_utf8()
    gpu_offload = response[offset] != 0
    gpu_fallback = response[offset + 1] != 0
    offset += 2
    fallback_reason = read_utf8()
    last_error = read_utf8()
    return {
        "model_loaded": model_loaded,
        "configured_provider": configured_provider,
        "active_provider": active_provider,
        "active_backend": active_backend,
        "active_device": active_device,
        "gpu_offload": gpu_offload,
        "gpu_fallback": gpu_fallback,
        "fallback_reason": fallback_reason,
        "last_error": last_error,
    }


def top_candidates(prediction: bytes) -> str:
    """First candidate of every segment of a Prediction frame."""
    offset = 1 + 16 + 8 + 8  # type, session id, request id, buffer revision
    (segments,) = struct.unpack_from("<I", prediction, offset)
    offset += 4
    text = ""
    for _ in range(segments):
        (count,) = struct.unpack_from("<I", prediction, offset)
        offset += 4
        if count == 0:
            raise RuntimeError("Predict returned a segment without candidates")
        text += chr(struct.unpack_from("<I", prediction, offset)[0])
        offset += 4 * count
    return text


def verify_embedded_metallib(log_path: Path) -> None:
    """Fail if llama.cpp compiled Metal shaders at runtime instead of using the
    precompiled variants embedded by the ggml Metal backend."""
    details = log_path.read_text(errors="replace")
    if "ggml_metal_device_init" not in details:
        return  # Metal is unavailable in this environment (for example a headless VM).
    if not re.search(
        r"ggml_metal_library_init: using embedded metal library \((baseline|bf16|tensor)\)",
        details,
    ):
        raise RuntimeError(
            "Metal backend did not use a precompiled embedded metallib variant"
        )
    loads = re.findall(r"ggml_metal_library_init: loaded in ([0-9.]+) sec", details)
    if not loads:
        raise RuntimeError("Metal backend did not report its metallib load time")
    slow = [value for value in loads if float(value) >= 1.0]
    if slow:
        raise RuntimeError(f"Metal metallib was not precompiled: load times {slow} sec")


def run_case(
    service: Path,
    model: Path,
    tables: Path,
    provider: str,
    gpu_layers: str,
    check_llama_metallib: bool,
) -> dict[str, object]:
    with tempfile.TemporaryDirectory(prefix="llavon-ime-service-smoke-") as directory:
        socket_path = Path(directory) / "ime.sock"
        log_path = Path(directory) / "service.log"
        command = [
            str(service),
            "--socket",
            str(socket_path),
            "--model",
            str(model),
            "--tables",
            str(tables),
            "--inference-provider",
            provider,
            "--context-length",
            "324",
            "--threads",
            "2",
            "--gpu-layers",
            gpu_layers,
            "--idle-timeout",
            "60",
        ]
        with log_path.open("wb") as log:
            process = subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT)
            try:
                wait_for_socket(process, socket_path, 30)

                opened = exchange(socket_path, bytes.fromhex("0100"), 10)
                if len(opened) < 18 or opened[:2] != bytes.fromhex("0101"):
                    raise RuntimeError(f"OpenSession failed: {opened.hex()}")
                session_id = opened[2:18]

                # Several syllables, checked by content: broken CPU logits once
                # still answered a single syllable, only with the wrong character.
                readings = ("ㄋㄧˇ", "ㄏㄠˇ")
                predict = (
                    bytes([2])
                    + session_id
                    + struct.pack("<QQI", 1, 1, 0)
                    + struct.pack("<I", len(readings))
                    + b"".join(
                        bytes([0]) + struct.pack("<I", len(reading)) + reading.encode("utf-16le")
                        for reading in readings
                    )
                )
                prediction = exchange(socket_path, predict, 180)
                if not prediction or prediction[0] != 3:
                    if prediction and prediction[0] == 7:
                        raise RuntimeError(f"Predict failed: {protocol_error(prediction)}")
                    raise RuntimeError(f"Predict returned an unexpected frame: {prediction.hex()}")
                top = top_candidates(prediction)
                if top != "你好":
                    raise RuntimeError(
                        f"Predict ({provider}, gpu-layers={gpu_layers}) returned {top!r} "
                        "for ㄋㄧˇ ㄏㄠˇ instead of '你好'"
                    )

                status = exchange(socket_path, bytes.fromhex("050000"), 10)
                if len(status) < 29 or status[:2] != bytes.fromhex("0501"):
                    raise RuntimeError(f"Status failed: {status.hex()}")
                if not status[19]:
                    raise RuntimeError("Predict succeeded but the service reports model_loaded=false")

                runtime_frame = exchange(socket_path, bytes([10, 0]), 10)
                runtime = decode_runtime_info(runtime_frame)
                if not runtime["model_loaded"]:
                    raise RuntimeError("RuntimeInfo reports model_loaded=false after Predict")
                if runtime["last_error"]:
                    raise RuntimeError(f"RuntimeInfo reported an error: {runtime['last_error']}")

                details = log_path.read_text(errors="replace")
                if "Failed to load the default metallib" in details or "metallib" in str(runtime["fallback_reason"]):
                    raise RuntimeError(
                        f"MLX failed to load mlx.metallib (fallback_reason={runtime['fallback_reason']!r})"
                    )
                if provider == "auto" and runtime["fallback_reason"]:
                    raise RuntimeError(
                        f"auto provider unexpectedly fell back from MLX: {runtime['fallback_reason']}"
                    )

                if check_llama_metallib:
                    verify_embedded_metallib(log_path)

                closed = exchange(socket_path, bytes([4, 0]) + session_id, 10)
                if len(closed) < 19 or closed[0] != 4 or not closed[-1]:
                    raise RuntimeError(f"CloseSession failed: {closed.hex()}")
                return runtime
            except Exception:
                process.terminate()
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
                log.flush()
                details = log_path.read_text(errors="replace").strip()
                if details:
                    print(f"prediction service log ({provider}, gpu-layers={gpu_layers}):", file=sys.stderr)
                    print(details, file=sys.stderr)
                raise
            else:
                process.terminate()
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


def verify(service: Path, model: Path, tables: Path, require_colocated_metallib: bool) -> None:
    for path, description in ((service, "service"), (model, "model"), (tables, "tables")):
        if not path.exists():
            raise RuntimeError(f"{description} path does not exist: {path}")

    if require_colocated_metallib:
        metallib = service.parent / "mlx.metallib"
        if not metallib.is_file() or metallib.stat().st_size == 0:
            raise RuntimeError(f"colocated MLX metallib is missing next to service: {metallib}")

    # Exercise all three real user paths: default auto/GPU (MLX), llama.cpp/GPU
    # (precompiled embedded Metal library), and CPU fallback.
    auto_gpu = run_case(service, model, tables, provider="auto", gpu_layers="auto", check_llama_metallib=False)
    llama_gpu = run_case(service, model, tables, provider="llama_cpp", gpu_layers="auto", check_llama_metallib=True)
    auto_cpu = run_case(service, model, tables, provider="auto", gpu_layers="0", check_llama_metallib=False)
    print(
        "macOS prediction service smoke test passed: "
        f"auto/gpu={auto_gpu['active_provider']}/{auto_gpu['active_backend']} "
        f"llama/gpu={llama_gpu['active_provider']}/{llama_gpu['active_backend']} "
        f"auto/cpu={auto_cpu['active_provider']}/{auto_cpu['active_backend']}."
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--service", required=True, type=Path)
    parser.add_argument("--model", required=True, type=Path)
    parser.add_argument("--tables", required=True, type=Path)
    parser.add_argument(
        "--require-colocated-metallib",
        action="store_true",
        help="Require mlx.metallib to be installed next to the service executable.",
    )
    arguments = parser.parse_args()
    try:
        verify(
            arguments.service,
            arguments.model,
            arguments.tables,
            arguments.require_colocated_metallib,
        )
    except Exception as error:
        print(f"macOS prediction service smoke test failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
