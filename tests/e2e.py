#!/usr/bin/env python3
"""End-to-end checks that drive the demo through the command line tool."""

from __future__ import annotations

import json
import os
import subprocess
import sys
import time
import uuid
from pathlib import Path

from PIL import Image


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


class Run:
    def __init__(self, demo: Path, cli: Path, evidence: Path) -> None:
        self.demo_path = demo
        self.cli_path = cli
        self.root = evidence / f"e2e-{time.strftime('%Y%m%d-%H%M%S')}-{uuid.uuid4().hex[:6]}"
        self.registry = self.root / "registry"
        self.artifacts = self.root / "artifacts"
        self.registry.mkdir(parents=True, exist_ok=True)
        self.artifacts.mkdir(parents=True, exist_ok=True)
        self.env = os.environ.copy()
        self.env["GUIPROBE_REGISTRY_DIR"] = str(self.registry)
        self.env["GUIPROBE_ARTIFACT_ROOT"] = str(self.artifacts)
        self.processes: list[subprocess.Popen[bytes]] = []
        self.logs: list[object] = []
        self.last_frame: dict[str, int] = {}

    def start_demo(self) -> subprocess.Popen[bytes]:
        log = open(self.root / f"demo-{len(self.processes)}.log", "wb")
        self.logs.append(log)
        process = subprocess.Popen(
            [str(self.demo_path), "--offscreen", "--ipc"],
            env=self.env,
            stdout=log,
            stderr=subprocess.STDOUT,
        )
        self.processes.append(process)
        return process

    def cli(self, *args: str, timeout: float = 40.0) -> tuple[dict[str, object], int, subprocess.CompletedProcess[str]]:
        result = subprocess.run(
            [str(self.cli_path), *args],
            env=self.env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        payload: dict[str, object] = {}
        text = result.stdout.strip()
        if text:
            try:
                parsed = json.loads(text.splitlines()[-1])
                if isinstance(parsed, dict):
                    payload = parsed
            except json.JSONDecodeError:
                payload = {}
        if not payload:
            raise AssertionError(
                f"CLI returned no JSON for {args!r}: exit={result.returncode} stdout={result.stdout!r} stderr={result.stderr!r}"
            )
        return payload, result.returncode, result

    def wait_instance(self, application: str, process: subprocess.Popen[bytes], timeout: float = 15.0) -> str:
        deadline = time.time() + timeout
        while time.time() < deadline:
            payload, code, _ = self.cli("list", "--json")
            if code == 0:
                for item in payload.get("instances", []):
                    if item.get("application") == application and item.get("pid") == process.pid:
                        return str(item["session_id"])
            if process.poll() is not None:
                raise AssertionError(f"demo exited early with code {process.returncode}")
            time.sleep(0.1)
        raise AssertionError(f"instance {application!r} with pid {process.pid} was not listed")

    def read_png(self, payload: dict[str, object]) -> Image.Image:
        image = payload["image"]
        require(isinstance(image, dict), "image metadata must be an object")
        path = self.artifacts / image["path"]
        require(path.is_file(), f"frame file does not exist: {path}")
        with Image.open(path) as opened:
            opened.load()
            require(opened.mode == "RGBA", f"unexpected PNG mode: {opened.mode}")
            return opened.copy()

    def expect_ok(self, payload: dict[str, object], context: str) -> None:
        require(payload.get("ok") is True, f"{context}: {payload}")

    def expect_error(self, payload: dict[str, object], code: str, exit_code: int, context: str) -> None:
        require(payload.get("ok") is False, f"{context} should fail: {payload}")
        require(exit_code != 0, f"{context} should return a non-zero exit code")
        error = payload.get("error")
        require(isinstance(error, dict) and error.get("code") == code, f"{context}: expected {code}, got {payload}")

    def capture(self, session: str, *extra: str) -> tuple[dict[str, object], Image.Image]:
        payload, code, result = self.cli("--session", session, "capture", *extra, "--json")
        if payload.get("ok") is not True:
            raise AssertionError(f"capture failed: {payload} stderr={result.stderr!r}")
        require(code == 0, "capture should exit with zero")
        return payload, self.read_png(payload)

    @staticmethod
    def check_pixel(image: Image.Image, x: int, y: int, color: tuple[int, int, int], context: str) -> None:
        value = image.getpixel((x, y))
        require(len(value) == 4 and value[3] == 255, f"{context}: unexpected alpha at ({x},{y}): {value}")
        for channel, (actual, expected) in enumerate(zip(value[:3], color)):
            require(abs(actual - expected) <= 1, f"{context}: pixel ({x},{y}) channel {channel} is {actual}, expected {expected}")

    def stop(self) -> None:
        for process in self.processes:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    process.kill()
        for log in self.logs:
            log.close()


def background() -> tuple[int, int, int]:
    return (16, 24, 32)


def button_color() -> tuple[int, int, int]:
    return (48, 96, 192)


def indicator(active: bool) -> tuple[int, int, int]:
    return (32, 192, 80) if active else (192, 48, 32)


def main(argv: list[str]) -> int:
    if len(argv) != 4:
        print("usage: e2e.py <guiprobe_demo> <guiprobe> <evidence-dir>", file=sys.stderr)
        return 2
    run = Run(Path(argv[1]), Path(argv[2]), Path(argv[3]))
    try:
        first = run.start_demo()
        session = run.wait_instance("GuiProbeDemo", first)
        hello, code, _ = run.cli("--session", session, "hello", "--json")
        run.expect_ok(hello, "hello")
        require(code == 0, "hello should exit with zero")
        require(hello["surface"] == "main", f"unexpected surface: {hello}")
        require(hello["client_size"] == [800, 600], f"unexpected initial size: {hello}")
        require(
            set(hello["actions"]) >= {"hello", "resize", "click", "capture", "shutdown"},
            f"missing declared actions: {hello}",
        )

        first_capture, image = run.capture(session)
        require(first_capture["client_size"] == [800, 600], "initial capture size")
        require(first_capture["state"]["toggle"] is False, "initial toggle state")
        require(first_capture["state"]["toggle_rect"] == [640, 32, 128, 64], "initial toggle rect")
        require(first_capture["last_applied_command_id"] == 0, "initial progress")
        first_frame = int(first_capture["frame_id"])
        require(first_frame >= 1, "frame ids start at one")
        run.check_pixel(image, 704, 64, button_color(), "initial button")
        run.check_pixel(image, 48, 552, indicator(False), "initial indicator")
        run.check_pixel(image, 48, 48, background(), "initial background")
        first_time = str(first_capture["image"]["path"])

        resized, code, _ = run.cli("--session", session, "resize", "640", "360", "--json")
        run.expect_ok(resized, "resize")
        require(code == 0 and resized["command_id"] == 1, f"resize command: {resized}")
        require(resized["client_size"] == [640, 360], "resize client size")

        invalid, code, _ = run.cli("--session", session, "click", "704", "64", "--json")
        run.expect_error(invalid, "invalid_argument", code, "click outside resized surface")

        missed, code, _ = run.cli("--session", session, "click", "479", "64", "--json")
        run.expect_ok(missed, "miss click")
        require(code == 0 and missed["command_id"] == 2, f"miss command: {missed}")
        require(missed["hit"] is False and missed["hit_reported"] is True, "miss hit result")
        require(missed["target"] is None, "miss target")

        hit, code, _ = run.cli("--session", session, "click", "480", "64", "--json")
        run.expect_ok(hit, "hit click")
        require(code == 0 and hit["command_id"] == 3, f"hit command: {hit}")
        require(hit["hit"] is True and hit["target"] == "main/toggle", "hit result")

        second_capture, image = run.capture(
            session,
            "--after-command",
            "3",
            "--until-size",
            "640",
            "360",
            "--until-layout-ready",
        )
        require(second_capture["frame_id"] > first_frame, "capture must render a new frame")
        require(second_capture["client_size"] == [640, 360], "capture after resize")
        require(second_capture["last_applied_command_id"] == 3, "capture progress")
        require(second_capture["state"]["toggle"] is True, "toggle should be on")
        require(second_capture["state"]["toggle_rect"] == [480, 32, 128, 64], "toggle rect after resize")
        run.check_pixel(image, 544, 64, button_color(), "resized button")
        run.check_pixel(image, 48, 312, indicator(True), "indicator on")
        run.check_pixel(image, 48, 48, background(), "background after resize")
        second_time = str(second_capture["image"]["path"])
        require(second_time != first_time, "snapshot path must be new")

        right_miss, code, _ = run.cli("--session", session, "click", "608", "64", "--json")
        run.expect_ok(right_miss, "right boundary click")
        require(code == 0 and right_miss["command_id"] == 4 and right_miss["hit"] is False, "right boundary miss")

        center_hit, code, _ = run.cli("--session", session, "click", "544", "64", "--json")
        run.expect_ok(center_hit, "center click")
        require(code == 0 and center_hit["command_id"] == 5 and center_hit["hit"] is True, "second toggle")

        third_capture, image = run.capture(session, "--after-command", "5")
        require(third_capture["state"]["toggle"] is False, "second click should turn the toggle off")
        require(third_capture["last_applied_command_id"] == 5, "final progress")
        run.check_pixel(image, 48, 312, indicator(False), "indicator off")
        third_time = str(third_capture["image"]["path"])
        require(third_time not in (first_time, second_time), "each capture has a unique path")
        previous_snapshot = json.loads((run.artifacts / second_capture["metadata"]["path"]).read_text(encoding="utf-8"))
        require(previous_snapshot["state"]["toggle"] is True, "old snapshot must stay unchanged")

        future, code, _ = run.cli("--session", session, "capture", "--after-command", "6", "--json")
        run.expect_error(future, "unknown_command", code, "future after_command")

        timeout_payload, code, _ = run.cli(
            "--session", session, "capture", "--until-size", "641", "360", "--timeout", "250", "--json"
        )
        run.expect_error(timeout_payload, "timeout", code, "unmet capture size")
        details = timeout_payload["error"]["details"]
        require("client_size" in details["unmet"], "timeout details should report the unmet condition")
        require(details["last_applied_command_id"] == 5, "timeout progress")

        after_timeout, image = run.capture(session)
        require(after_timeout["last_applied_command_id"] == 5, "timeout must not roll back progress")

        second_process = run.start_demo()
        second_session = run.wait_instance("GuiProbeDemo", second_process)
        require(second_session != session, "instances need distinct sessions")
        other_hello, code, _ = run.cli("--session", second_session, "hello", "--json")
        run.expect_ok(other_hello, "second hello")
        other_capture, _ = run.capture(second_session)
        require(other_capture["state"]["toggle"] is False, "second instance state must be isolated")
        require(other_capture["client_size"] == [800, 600], "second instance size must be isolated")
        other_shutdown, code, _ = run.cli("--session", second_session, "shutdown", "--json")
        run.expect_ok(other_shutdown, "second shutdown")
        require(second_process.wait(timeout=8) == 0, "second demo should exit cleanly")

        stale, code, _ = run.cli("--session", second_session, "hello", "--json")
        run.expect_error(stale, "io_error", code, "stale session")

        still_hello, code, _ = run.cli("--session", session, "hello", "--json")
        run.expect_ok(still_hello, "first instance after second shutdown")
        shutdown, code, _ = run.cli("--session", session, "shutdown", "--json")
        run.expect_ok(shutdown, "first shutdown")
        require(first.wait(timeout=8) == 0, "first demo should exit cleanly")
        empty, code, _ = run.cli("list", "--json")
        require(code == 0 and empty["instances"] == [], "instances should be removed on exit")

        print(f"e2e checks passed; evidence: {run.root}")
        return 0
    except Exception as error:  # noqa: BLE001
        print(f"e2e failed: {error}", file=sys.stderr)
        print(f"evidence: {run.root}", file=sys.stderr)
        return 1
    finally:
        run.stop()


if __name__ == "__main__":
    sys.exit(main(sys.argv))
