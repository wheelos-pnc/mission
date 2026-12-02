#!/usr/bin/env python3
"""Standalone real-Chrome UI regression; no pip or Node dependencies."""

import base64
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import tempfile
import time
import unittest
import urllib.request


class DevTools:
    def __init__(self, url):
        from urllib.parse import urlsplit

        parts = urlsplit(url)
        self.socket = socket.create_connection((parts.hostname, parts.port), 5)
        key = base64.b64encode(os.urandom(16)).decode()
        self.socket.sendall(
            (f"GET {parts.path} HTTP/1.1\r\nHost: {parts.netloc}\r\n"
             "Upgrade: websocket\r\nConnection: Upgrade\r\n"
             f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n"
             ).encode()
        )
        header = b""
        while not header.endswith(b"\r\n\r\n"):
            chunk = self.socket.recv(1)
            if not chunk:
                self.socket.close()
                raise RuntimeError("DevTools closed during handshake")
            header += chunk
        if not header.startswith(b"HTTP/1.1 101 "):
            self.socket.close()
            raise RuntimeError(header.decode())
        self.serial = 0
        self.errors = []

    def read(self, size):
        data = b""
        while len(data) < size:
            chunk = self.socket.recv(size - len(data))
            if not chunk:
                raise RuntimeError("DevTools closed")
            data += chunk
        return data

    def send(self, method, params=None):
        self.serial += 1
        data = json.dumps(
            {"id": self.serial, "method": method, "params": params or {}}
        ).encode()
        size = len(data)
        if size < 126:
            header = bytes([0x81, 0x80 | size])
        elif size <= 65535:
            header = b"\x81\xfe" + struct.pack("!H", size)
        else:
            header = b"\x81\xff" + struct.pack("!Q", size)
        mask = os.urandom(4)
        self.socket.sendall(
            header + mask + bytes(x ^ mask[i % 4] for i, x in enumerate(data))
        )
        return self.serial

    def receive(self):
        opcode, size = self.read(2)
        size &= 127
        if size == 126:
            size = struct.unpack("!H", self.read(2))[0]
        elif size == 127:
            size = struct.unpack("!Q", self.read(8))[0]
        payload = self.read(size)
        if opcode & 15 != 1:
            raise RuntimeError(f"Unexpected DevTools opcode: {opcode}")
        return json.loads(payload)

    def call(self, method, params=None):
        serial = self.send(method, params)
        while True:
            event = self.receive()
            if event.get("method") == "Runtime.exceptionThrown":
                self.errors.append(event["params"])
            if event.get("id") == serial:
                if "error" in event:
                    raise RuntimeError(str(event["error"]))
                return event.get("result", {})

    def evaluate(self, expression):
        result = self.call(
            "Runtime.evaluate",
            {"expression": expression, "returnByValue": True, "awaitPromise": True},
        )
        if "exceptionDetails" in result:
            raise AssertionError(str(result["exceptionDetails"]))
        return result["result"].get("value")


FIXTURE = r"""
window.sent = [];
window.preferences = {};
Object.defineProperty(window, "localStorage", {
  value:{getItem:key=>preferences[key] || null,setItem:(key,value)=>{preferences[key]=value;}}
});
window.fixture = {
  revision:1, sequence:0, version:1, tree_status:"IDLE", running:false,
  can_load:true, operation:null,
  xml:'<root BTCPP_format="4"><BehaviorTree ID="Demo"><Sequence _uid="1"><MoveTo _uid="2" goal="{Station_A}"/><StationWait _uid="3" seconds="5"/></Sequence></BehaviorTree></root>',
  nodes:[{uid:1,path:"Sequence",status:"IDLE"},{uid:2,path:"MoveTo",status:"IDLE"},{uid:3,path:"StationWait",status:"IDLE"}]
};
window.emptySnapshot = {...fixture, revision:0, xml:"", nodes:[]};
class FixtureSocket {
  static OPEN = 1;
  constructor(url) {
    window.socketUrl = url; window.testSocket = this; this.readyState = 1;
    setTimeout(() => this.onopen(), 0);
  }
  send(text) {
    const request = JSON.parse(text); sent.push(request);
    setTimeout(() => {
      let data = {};
      if (request.type === "model") data.xml = '<root BTCPP_format="4"><TreeNodesModel><Action ID="MoveTo"><input_port name="goal"/></Action></TreeNodesModel></root>';
      if (request.type === "tasks") data.tasks = ["Demo"];
      if (request.type === "snapshot") data.snapshot = window.currentSnapshot || emptySnapshot;
      if (request.type === "load") {
        window.currentSnapshot = structuredClone(fixture);
        currentSnapshot.version = ++window.fixtureVersion;
        data.snapshot = currentSnapshot;
      }
      if (["run","pause","tick","stop"].includes(request.type)) {
        currentSnapshot.running = request.type === "run";
        currentSnapshot.tree_status = request.type === "stop" ? "IDLE" : "RUNNING";
        currentSnapshot.can_load = request.type === "stop";
        if (request.type === "stop" && currentSnapshot.operation) {
          currentSnapshot.operation = {...currentSnapshot.operation,phase:"cancelled"};
        }
        currentSnapshot.version = ++window.fixtureVersion;
        data.snapshot = currentSnapshot;
      }
      if (request.type === "confirm") window.confirmRequest = request;
      this.onmessage({data:JSON.stringify({id:request.id,ok:true,...data})});
    }, 0);
  }
  close() {this.readyState = 3; this.onclose();}
}
window.fixtureVersion = 2;
window.WebSocket = FixtureSocket;
window.pushState = patch => {
  window.currentSnapshot = {...(window.currentSnapshot || fixture),...patch,version:++window.fixtureVersion};
  testSocket.onmessage({data:JSON.stringify({type:"update",snapshot:currentSnapshot})});
};
"""


class MissionDebugUiTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        chrome = os.environ.get("CHROME_BIN") or shutil.which("google-chrome")
        if not chrome:
            raise RuntimeError("Set CHROME_BIN to an installed Chrome/Chromium")
        cls.profile = tempfile.TemporaryDirectory(prefix="mission-ui-test-")
        cls.browser = subprocess.Popen(
            [chrome, "--headless", "--disable-gpu",
             "--remote-debugging-port=0",
             f"--user-data-dir={cls.profile.name}", "about:blank"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        try:
            active = Path(cls.profile.name) / "DevToolsActivePort"
            deadline = time.monotonic() + 15
            while not active.exists():
                if cls.browser.poll() is not None or time.monotonic() > deadline:
                    raise RuntimeError("Chrome DevTools did not start")
                time.sleep(0.05)
            port = active.read_text().splitlines()[0]
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/json") as reply:
                page = next(x for x in json.load(reply) if x["type"] == "page")
            cls.cdp = DevTools(page["webSocketDebuggerUrl"])
            cls.cdp.call("Runtime.enable")
            cls.cdp.call("Page.enable")
            html = (Path(__file__).parent / "web/mission_debug.html").read_text()
            html = html.replace("<script>", "<script>" + FIXTURE, 1)
            html = html.replace(
                "defaultWebSocketUrl(location)",
                'defaultWebSocketUrl({protocol:"http:",host:"mission.test:9877"})',
            )
            cls.cdp.evaluate(
                "document.open();document.write(" + json.dumps(html)
                + ");document.close()"
            )
        except Exception:
            if hasattr(cls, "cdp"):
                cls.cdp.socket.close()
            cls.browser.terminate()
            cls.browser.wait(timeout=5)
            cls.profile.cleanup()
            raise

    @classmethod
    def tearDownClass(cls):
        cls.cdp.send("Browser.close")
        cls.cdp.socket.close()
        try:
            cls.browser.wait(timeout=5)
        except subprocess.TimeoutExpired:
            cls.browser.kill()
            cls.browser.wait(timeout=5)
        cls.profile.cleanup()

    def wait(self, expression):
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            if self.cdp.evaluate(expression):
                return
            time.sleep(0.05)
        self.fail(expression + "\n" + str(self.cdp.errors) + "\n"
                  + str(self.cdp.evaluate("document.body.innerText")))

    def test_debug_workflow(self):
        js = self.cdp.evaluate
        self.wait("document.getElementById('tasks').options.length === 1")
        js("setLanguage('en')")
        self.assertEqual(js("socketUrl"), "ws://mission.test:9877/mission")
        self.assertTrue(js("$('run').disabled && $('tick').disabled && $('stop').disabled"))
        self.assertTrue(js("$('exportModel').disabled === false"))
        js("""window.downloaded = null;
          URL.createObjectURL = blob => {window.downloaded=blob;return 'blob:test';};
          HTMLAnchorElement.prototype.click = function(){window.downloadName=this.download;};
          $('exportModel').click()""")
        self.assertEqual(js("window.downloadName"), "TreeNodesModel.xml")
        self.assertIn("TreeNodesModel", js("downloaded.text()"))
        js("window.savedRequest=$('request').value;$('request').value='{';$('load').click()")
        self.assertEqual(js("sent.filter(x=>x.type==='load').length"), 0)
        self.assertTrue(js("$('message').textContent.length > 0"))
        js("$('request').value=window.savedRequest")
        js("$('load').click()")
        self.wait("document.querySelectorAll('#runtime .node').length === 3")
        self.assertFalse(js("$('run').disabled"))
        js("document.querySelector('[data-uid=\"2\"]').click()")
        self.assertFalse(js("$('parameters').hidden"))
        js("$('goalX').value='';$('applyParameters').click()")
        self.assertIn("finite", js("$('message').textContent"))
        js("$('goalX').value='42';$('applyParameters').click()")
        self.assertEqual(js("JSON.parse($('request').value).waypoints[0].pose.x"), 42)
        self.assertTrue(js("$('run').disabled"))
        js("$('load').click()")
        self.wait("!$('run').disabled")
        js("$('run').click()")
        self.wait("!commandPending && lastSnapshot.running")
        self.assertEqual(js("sent.filter(x=>x.type==='run').length"), 1)
        js("$('pause').click()")
        self.wait("!commandPending && !lastSnapshot.running")
        self.assertFalse(js("$('tick').disabled"))
        js("$('tick').click()")
        self.wait("!commandPending")
        self.assertEqual(js("sent.filter(x=>x.type==='tick').length"), 1)
        js("""pushState({tree_status:"RUNNING",running:true,can_load:false,
          nodes:fixture.nodes.map(n=>({...n,status:n.uid===3?"IDLE":"RUNNING"})),
          operation:{revision:1,uid:2,command_id:"move-1",phase:"ready",outcome:"",error:""}})""")
        self.wait("!$('confirm').disabled")
        self.assertTrue(js("$('run').disabled && !$('pause').disabled && $('load').disabled"))
        self.assertEqual(js("document.querySelector('.node.awaiting').dataset.uid"), "2")
        self.assertIn("MoveTo", js("$('properties').textContent"))
        self.assertTrue(js("$('applyParameters').disabled"))
        self.assertTrue(js("$('operationPanel').closest('#inspector') !== null"))
        self.assertTrue(js("$('inspector').getBoundingClientRect().left > $('runtime').getBoundingClientRect().left"))
        js("document.querySelector('[data-uid=\"3\"]').click()")
        self.assertTrue(js("$('confirm').disabled"))
        js("$('focusNode').click()")
        self.assertFalse(js("$('confirm').disabled"))
        js("$('outcome').value='failed';$('confirm').click();$('confirm').click()")
        self.wait("window.confirmRequest !== undefined")
        self.assertEqual(js("sent.filter(x=>x.type==='confirm').length"), 1)
        self.assertEqual(js("confirmRequest.command_id"), "move-1")
        self.assertEqual(js("confirmRequest.outcome"), "failed")
        js("$('language').value='zh';$('language').onchange()")
        self.assertEqual(js("$('confirm').textContent"), "确认结果")
        self.assertEqual(js("preferences['mission-debug-language']"), "zh")
        self.assertTrue(js("$('operationPhase').textContent.includes('等待确认')"))
        js("pushState({operation:{...currentSnapshot.operation,phase:'applying'}})")
        self.assertTrue(js("$('confirm').disabled && $('stop').disabled"))
        js("testSocket.close()")
        self.assertTrue(js("$('confirm').disabled && $('run').disabled"))
        self.wait("connectionKey === 'connected'")
        self.assertFalse(js("sent.some(x=>x.type==='confirm' && x.id !== confirmRequest.id)"))
        js("pushState({operation:{...currentSnapshot.operation,phase:'applied'}})")
        js("$('stop').click()")
        self.wait("!commandPending && lastSnapshot.operation.phase === 'cancelled'")
        self.assertEqual(js("sent.filter(x=>x.type==='stop').length"), 1)
        self.assertTrue(js("!$('load').disabled && !$('run').disabled && $('stop').disabled"))
        js("""pushState({running:false,can_load:false,recovery_required:true,
          tree_status:"FAILURE",operation:{...currentSnapshot.operation,phase:"applied",outcome:"failed"}})""")
        self.assertTrue(js("$('run').disabled && $('tick').disabled && $('load').disabled"))
        self.assertIn("恢复", js("$('activeSummary').textContent"))
        self.cdp.call("Emulation.setDeviceMetricsOverride", {
            "width": 390, "height": 844, "deviceScaleFactor": 1, "mobile": True
        })
        self.assertTrue(js("document.documentElement.scrollWidth <= innerWidth"))
        self.assertIsNone(js("document.getElementById('url')"))
        self.assertEqual(self.cdp.errors, [])


if __name__ == "__main__":
    unittest.main()
