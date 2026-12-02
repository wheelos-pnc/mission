#!/usr/bin/env python3
"""Socket-level checks for the isolated mission simulation service."""

import base64
import http.client
import json
import os
import socket
import sqlite3
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.request
import xml.etree.ElementTree as ET


def connect(port, origin, host="127.0.0.1"):
    sock = socket.create_connection((host, port), timeout=3)
    key = base64.b64encode(os.urandom(16)).decode("ascii")
    request = (
        "GET /mission HTTP/1.1\r\n"
        f"Host: {host}:{port}\r\n"
        "Upgrade: websocket\r\nConnection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n"
        f"Origin: {origin}\r\n\r\n"
    )
    sock.sendall(request.encode("ascii"))
    header = b""
    while b"\r\n\r\n" not in header:
        chunk = sock.recv(4096)
        if not chunk:
            break
        header += chunk
    return sock, header


def read_exact(sock, size):
    result = b""
    while len(result) < size:
        chunk = sock.recv(size - len(result))
        if not chunk:
            raise RuntimeError("WebSocket closed")
        result += chunk
    return result


def send(sock, message):
    payload = json.dumps(message).encode()
    length = len(payload)
    if length < 126:
        header = bytes([0x80 | length])
    elif length < 65536:
        header = bytes([0x80 | 126]) + struct.pack("!H", length)
    else:
        header = bytes([0x80 | 127]) + struct.pack("!Q", length)
    mask = os.urandom(4)
    masked = bytes(value ^ mask[i % 4] for i, value in enumerate(payload))
    sock.sendall(b"\x81" + header + mask + masked)


def receive(sock):
    _, length = read_exact(sock, 2)
    length &= 127
    if length == 126:
        length = struct.unpack("!H", read_exact(sock, 2))[0]
    elif length == 127:
        length = struct.unpack("!Q", read_exact(sock, 8))[0]
    return json.loads(read_exact(sock, length))


def response(sock, request_id):
    for _ in range(20):
        message = receive(sock)
        if message.get("id") == request_id:
            return message
    raise AssertionError("Missing request response")


class SimulationWebTest(unittest.TestCase):
    def test_configurable_bind_and_same_origin(self):
        tree_directory = tempfile.TemporaryDirectory(prefix="mission-web-bind-")
        self.addCleanup(tree_directory.cleanup)
        tree_path = os.path.join(tree_directory.name, "task.xml")
        with open(tree_path, "w", encoding="utf-8") as tree:
            tree.write(
                '<root BTCPP_format="4"><BehaviorTree ID="Immediate">'
                '<AlwaysSuccess/></BehaviorTree></root>'
            )
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.2", 0))
            port = reservation.getsockname()[1]
        server_log = tempfile.TemporaryFile(mode="w+t", encoding="utf-8")
        self.addCleanup(server_log.close)
        server = subprocess.Popen(
            [
                sys.argv[1],
                "--bind",
                "127.0.0.2",
                "--port",
                str(port),
                "--editor",
                sys.argv[3],
                "--tree-dir",
                tree_directory.name,
            ],
            stdout=server_log,
            stderr=subprocess.STDOUT,
            text=True,
        )
        self.addCleanup(self.stop_server, server)
        for _ in range(100):
            try:
                client, header = connect(
                    port, f"http://127.0.0.2:{port}", host="127.0.0.2"
                )
                break
            except ConnectionRefusedError:
                if server.poll() is not None:
                    server_log.seek(0)
                    self.fail(f"Server exited {server.returncode}: {server_log.read()}")
                time.sleep(0.1)
        else:
            self.fail("Server did not start on the configured address")
        self.addCleanup(client.close)
        self.assertIn(b"101 Switching", header)
        send(client, {"id": "tasks", "type": "tasks"})
        self.assertIn("Immediate", response(client, "tasks")["tasks"])
        bad, header = connect(port, "http://untrusted.example", host="127.0.0.2")
        bad.close()
        self.assertNotIn(b"101 Switching", header)
        connection = http.client.HTTPConnection("127.0.0.2", port, timeout=3)
        self.addCleanup(connection.close)
        connection.request("GET", "/mission-editor")
        self.assertEqual(connection.getresponse().status, 200)

    def test_invalid_listener_options_are_rejected(self):
        for args in (
            ["--bind", "127.0.0.1,0.0.0.0"],
            ["--port", "9877,0.0.0.0:1234"],
            ["--port", "0"],
        ):
            with self.subTest(args=args):
                result = subprocess.run(
                    [sys.argv[1], *args], capture_output=True, text=True, timeout=5
                )
                self.assertEqual(result.returncode, 2)

    def test_isolated_simulation_roundtrip(self):
        tree_directory = tempfile.TemporaryDirectory(prefix="mission-web-trees-")
        self.addCleanup(tree_directory.cleanup)
        tree_path = os.path.join(tree_directory.name, "task.xml")
        with open(tree_path, "w", encoding="utf-8") as tree:
            tree.write(
                '<root BTCPP_format="4"><BehaviorTree ID="MissionTest"><Sequence>'
                '<SimAgriPermit permit="true"/><MoveTo goal="{Goal}"/>'
                '</Sequence></BehaviorTree><BehaviorTree ID="TwoMoves">'
                '<Parallel success_count="2" failure_count="1">'
                '<MoveTo goal="{Goal}"/><MoveTo goal="{Goal}"/>'
                '</Parallel></BehaviorTree><BehaviorTree ID="Immediate">'
                '<AlwaysSuccess/></BehaviorTree></root>'
            )
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        server_log = tempfile.TemporaryFile(mode="w+t", encoding="utf-8")
        self.addCleanup(server_log.close)
        server = subprocess.Popen(
            [
                sys.argv[1],
                "--port",
                str(port),
                "--origin",
                "http://localhost:8888",
                "--plugin",
                sys.argv[2],
                "--editor",
                sys.argv[3],
                "--tree-dir",
                tree_directory.name,
            ],
            stdout=server_log,
            stderr=subprocess.STDOUT,
            text=True,
        )
        self.addCleanup(self.stop_server, server)
        for _ in range(100):
            try:
                bad, header = connect(port, "http://untrusted.example")
                bad.close()
                break
            except ConnectionRefusedError:
                if server.poll() is not None:
                    server_log.seek(0)
                    self.fail(f"Server exited {server.returncode}: {server_log.read()}")
                time.sleep(0.1)
        else:
            self.fail("Server did not start")
        with urllib.request.urlopen(f"http://127.0.0.1:{port}/mission-editor") as page:
            self.assertIn(b"mock", page.read())
        self.assertNotIn(b"101 Switching", header)
        client, header = connect(port, "http://localhost:8888")
        self.addCleanup(client.close)
        self.assertIn(b"101 Switching", header)
        send(client, {"id": "model", "type": "model"})
        model = response(client, "model")
        self.assertTrue(model["ok"])
        self.assertIn("MoveTo", model["xml"])
        self.assertIn("ParkIn", model["xml"])
        self.assertIn("CheckBattery", model["xml"])
        self.assertIn("StationWait", model["xml"])
        self.assertIn("RequestCommitted", model["xml"])
        self.assertIn("RequestAccepted", model["xml"])
        self.assertIn("SimAgriPermit", model["xml"])
        self.assertIn("TreeNodesModel", model["xml"])
        model_xml = ET.fromstring(model["xml"])
        self.assertEqual(model_xml.attrib.get("BTCPP_format"), "4")
        self.assertIsNotNone(model_xml.find("TreeNodesModel"))

        send(client, {"id": "tasks", "type": "tasks"})
        self.assertIn("MissionTest", response(client, "tasks")["tasks"])
        send(client, {"id": "bad-xml", "type": "load", "xml": "<root/>"})
        self.assertFalse(response(client, "bad-xml")["ok"])
        mission = {
            "missionId": "mission-web",
            "taskName": "MissionTest",
            "waypoints": [{"name": "Goal", "pose": {"x": 1.0, "y": 2.0}}],
        }
        send(client, {"id": "load", "type": "load", "mission": mission})
        loaded = response(client, "load")
        self.assertTrue(loaded["ok"])
        self.assertEqual(loaded["snapshot"]["revision"], 1)
        self.assertTrue(loaded["snapshot"]["can_load"])
        self.assertFalse(loaded["snapshot"]["recovery_required"])
        runtime_xml = ET.fromstring(loaded["snapshot"]["xml"])
        self.assertEqual(runtime_xml.attrib.get("BTCPP_format"), "4")
        xml_uids = {
            int(node.attrib["_uid"])
            for node in runtime_xml.iter()
            if "_uid" in node.attrib
        }
        self.assertEqual(
            xml_uids, {node["uid"] for node in loaded["snapshot"]["nodes"]}
        )
        unknown = dict(mission, taskName="Unknown")
        send(client, {"id": "unknown", "type": "load", "mission": unknown})
        self.assertFalse(response(client, "unknown")["ok"])
        send(client, {"id": "unchanged", "type": "snapshot"})
        self.assertEqual(response(client, "unchanged")["snapshot"]["revision"], 1)
        send(client, {"id": "tick", "type": "tick"})
        self.assertTrue(response(client, "tick")["ok"])
        for _ in range(10):
            update = receive(client)
            if update.get("transitions"):
                break
        self.assertTrue(
            any(x["current"] == "RUNNING" for x in update["transitions"])
        )

        def operation_until(phase):
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                send(client, {"id": "operation", "type": "snapshot"})
                snapshot = response(client, "operation")["snapshot"]
                operation = snapshot["operation"]
                if operation and operation["phase"] == phase:
                    return operation
                if operation and operation["phase"] == "error":
                    self.fail(operation["error"])
                time.sleep(0.05)
            self.fail(f"Operation did not reach {phase}: {operation}")

        def confirm(operation, outcome, request_id):
            send(
                client,
                {
                    "id": request_id,
                    "type": "confirm",
                    "revision": operation["revision"],
                    "uid": operation["uid"],
                    "command_id": operation["command_id"],
                    "outcome": outcome,
                },
            )
            return response(client, request_id)

        operation = operation_until("ready")
        self.assertIn(operation["uid"], xml_uids)
        stale = dict(operation, revision=operation["revision"] + 1)
        self.assertFalse(confirm(stale, "completed", "stale")["ok"])
        state_paths = []
        for descriptor in os.listdir(f"/proc/{server.pid}/fd"):
            try:
                target = os.readlink(f"/proc/{server.pid}/fd/{descriptor}")
            except FileNotFoundError:
                continue
            if target.endswith("/state.db"):
                state_paths.append(target)
        self.assertTrue(state_paths, "Could not locate isolated state database")
        with sqlite3.connect(state_paths[0], timeout=5) as lock:
            lock.execute("BEGIN IMMEDIATE")
            self.assertTrue(confirm(operation, "completed", "complete")["ok"])
            self.assertFalse(confirm(operation, "completed", "duplicate")["ok"])
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                busy = operation_until("result_submitting")
                if "locked" in busy["error"]:
                    break
                time.sleep(0.05)
            else:
                self.fail("Expected visible SQLite lock contention")
        operation_until("applied")
        client.close()
        client, header = connect(port, "http://localhost:8888")
        self.addCleanup(client.close)
        self.assertIn(b"101 Switching", header)
        send(client, {"id": "snapshot", "type": "snapshot"})
        snapshot = response(client, "snapshot")["snapshot"]
        self.assertEqual(snapshot["revision"], 1)
        self.assertEqual(snapshot["tree_status"], "RUNNING")
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            send(client, {"id": "finish", "type": "tick"})
            self.assertTrue(response(client, "finish")["ok"])
            send(client, {"id": "result", "type": "snapshot"})
            if response(client, "result")["snapshot"]["tree_status"] == "SUCCESS":
                break
            time.sleep(0.05)
        else:
            self.fail("Mission did not consume the completed planning feedback")

        two_moves = dict(mission, missionId="two-moves", taskName="TwoMoves")
        send(client, {"id": "load-two", "type": "load", "mission": two_moves})
        self.assertTrue(response(client, "load-two")["ok"])
        send(client, {"id": "run-two", "type": "run"})
        self.assertTrue(response(client, "run-two")["ok"])
        first = operation_until("ready")
        send(client, {"id": "parallel-state", "type": "snapshot"})
        parallel = response(client, "parallel-state")["snapshot"]
        self.assertFalse(parallel["can_load"])
        running_moves = [
            node for node in parallel["nodes"]
            if node["command_id"] and node["status"] == "RUNNING"
        ]
        self.assertEqual(len(running_moves), 2)
        self.assertIn(first["uid"], [node["uid"] for node in running_moves])
        self.assertTrue(confirm(first, "completed", "first-move")["ok"])
        second = operation_until("ready")
        self.assertNotEqual(first["uid"], second["uid"])
        self.assertNotEqual(first["command_id"], second["command_id"])
        self.assertFalse(confirm(first, "failed", "expired-move")["ok"])
        self.assertTrue(confirm(second, "completed", "second-move")["ok"])
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            send(client, {"id": "two-result", "type": "snapshot"})
            if response(client, "two-result")["snapshot"]["tree_status"] == "SUCCESS":
                break
            time.sleep(0.05)
        else:
            self.fail("The two-move task did not complete")

        immediate = {"missionId": "immediate-web", "taskName": "Immediate"}
        send(client, {"id": "load-immediate", "type": "load", "mission": immediate})
        self.assertTrue(response(client, "load-immediate")["ok"])
        send(client, {"id": "run", "type": "run"})
        self.assertTrue(response(client, "run")["ok"])
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            send(client, {"id": "automatic", "type": "snapshot"})
            if response(client, "automatic")["snapshot"]["tree_status"] == "SUCCESS":
                break
            time.sleep(0.05)
        else:
            self.fail("Automatic Mission ticking did not complete")

        mission["missionId"] = "mission-cancel"
        send(client, {"id": "load-cancel", "type": "load", "mission": mission})
        self.assertTrue(response(client, "load-cancel")["ok"])
        send(client, {"id": "start-cancel", "type": "tick"})
        self.assertTrue(response(client, "start-cancel")["ok"])
        send(client, {"id": "stop", "type": "stop"})
        self.assertTrue(response(client, "stop")["ok"])
        operation_until("cancelled")
        send(client, {"id": "cancel-capability", "type": "snapshot"})
        self.assertTrue(response(client, "cancel-capability")["snapshot"]["can_load"])
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            send(client, {"id": "after-cancel", "type": "load", "mission": immediate})
            if response(client, "after-cancel")["ok"]:
                break
            time.sleep(0.05)
        else:
            self.fail("Cancelled Mission was not retired")

        mission["missionId"] = "mission-fail"
        send(client, {"id": "load-failure", "type": "load", "mission": mission})
        self.assertTrue(response(client, "load-failure")["ok"])
        send(client, {"id": "start-failure", "type": "tick"})
        self.assertTrue(response(client, "start-failure")["ok"])
        operation = operation_until("ready")
        self.assertTrue(confirm(operation, "failed", "fail")["ok"])
        operation_until("applied")
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            send(client, {"id": "failure-tick", "type": "tick"})
            self.assertTrue(response(client, "failure-tick")["ok"])
            send(client, {"id": "failure-result", "type": "snapshot"})
            result = response(client, "failure-result")
            if result["snapshot"]["tree_status"] == "FAILURE":
                self.assertTrue(result["snapshot"]["recovery_required"])
                self.assertFalse(result["snapshot"]["can_load"])
                break
            time.sleep(0.05)
        else:
            self.fail("Mission did not consume failed planning feedback")

    @staticmethod
    def stop_server(server):
        server.terminate()
        try:
            server.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            server.kill()
            server.communicate(timeout=5)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        raise SystemExit(
            "usage: mission_sim_web_test.py SERVER PLUGIN EDITOR"
        )
    unittest.main(argv=[sys.argv[0]])
