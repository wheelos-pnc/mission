# Mission debug console

The debug service runs the production `MissionComponent`, its registered
nodes, and its normal `MissionRequest` lifecycle. It creates a private
execution-state database, loopback Cyber transport, and per-process topic
names. The simulator automatically acknowledges a `MoveTo` directive and
lets the user confirm its completion or failure. Feedback is written to the
private database; it does not calculate trajectories or establish vehicle
safety.

The tree directory and trusted native plugins are read **at startup**. The
service lists the registered `BehaviorTree` IDs and accepts a normal legacy
`MissionRequest` selecting an ID with `task_name`. It does not accept or
hot-register XML. Restart the service after changing trees or plugins.
Parameters and waypoints use the existing `MissionRequest` ProtoJSON mapping.
Typed Mission requests are not converted into behavior-tree tasks.

## Start

Enter the development container from the repository root:

```bash
bash docker/scripts/whl.sh enter dev
```

From `/apollo` in the container, start the service as the mapped user:

```bash
WHEELOS_RUNTIME_ROOT=/apollo/pkgs/core/cyber \
  python3 scripts/bzlmod.py dev run --config=cpu --config=opt \
  @wheelos_mission//modules/mission/simulation:mission_sim_web -- \
  --bind 0.0.0.0 \
  --tree-dir /apollo/pkgs/mission/modules/mission/conf/bt_trees \
  --editor /apollo/pkgs/mission/modules/mission/simulation/web/mission_debug.html
```

The example selects the checked-out Core Cyber configuration; an assembled
runtime may instead provide its own `WHEELOS_RUNTIME_ROOT`.
The existing `--editor` option and `/mission-editor` URL are retained for
compatibility. Stop the service with `Ctrl-C`.
No separate Dreamview service, frontend build, or WebSocket URL entry is
required for this standalone console.

The example listens on all IPv4 interfaces. Open
`http://<server-ip>:9877/mission-editor` from the client. `--bind` also
accepts a specific IPv4 address; its default is `127.0.0.1`. The selected port
must be reachable through the host/container network and firewall.

**Remote mode has no authentication or TLS.** Anyone with network access can
operate this debug service; the browser Origin check is not authentication.
Use it only on a trusted, restricted network, or place it behind an
authenticated TLS gateway before exposing it more broadly. Native plugins
still execute arbitrary code inside the service process.

## Verify

On the same host, open `http://127.0.0.1:9877/mission-editor` and check that
the connection status is `已连接`. Alternatively, check the HTTP endpoint:

```bash
curl --fail --silent --show-error -o /dev/null -w 'HTTP %{http_code}\n' \
  http://127.0.0.1:9877/mission-editor
```

For a manual debug round trip with the bundled trees:

1. Select `PatrolTask`. Keep the default MissionRequest, which supplies its
   `Station_A` and `Station_B` waypoints, and click `选择任务`.
   The tree appears before execution. Optionally select a `MoveTo` node,
   edit its bound waypoint coordinates in the right-hand inspector, save,
   and reload the task.
2. Click `运行`. The tree shows a running `MoveTo` node and `RUNNING`
   transition events. The operation panel shows directive admission and then
   waits for a movement result.
3. Choose `完成` or `失败` and click `确认结果`. The panel shows when
   Mission consumes the feedback; the actual node changes on the next tick.
   In single-step mode, click `单步 Tick` after the result is consumed.
4. Click a node to inspect its ports, or `下载节点模型 XML` to export the
   native `TreeNodesModel` for an external BT editor.

The right-hand inspector groups node details and result confirmation. The
pending node is automatically selected once per command, marked in amber,
and labelled `等待确认` / `Awaiting confirmation`. Other running nodes are
blue and show their actual status as text. Use `定位待确认节点` /
`Focus pending node` to return after inspecting another node. Confirming a
result is only enabled when that exact node is selected.

For a `MoveTo` goal bound to a named waypoint, selecting the node also shows
X/Y/Z fields. Save updates the existing MissionRequest waypoint, not the
running tree. Reload before running with the new values. Other ports remain
read-only; this is not a generic live blackboard or XML editor. Task loading
and parameter editing are disabled until current work has retired. After a
failed command, production recovery gates remain enforced; this debug page
does not provide recovery controls. Restart the isolated debug service for
a fresh session instead of bypassing those gates.

`PatrolTask` repeats indefinitely; this check does not imply task completion,
vehicle motion, or trajectory accuracy. Click `停止树` to cancel an active
motion; the simulator processes the cancellation and the panel shows its
progress before another task may be selected.

Run the automated production lifecycle and WebSocket integration regressions
from `/apollo` in the development container:

```bash
python3 scripts/bzlmod.py dev test --config=cpu --config=opt \
  --test_output=errors \
  @wheelos_mission//modules/mission:mission_lifecycle_test \
  @wheelos_mission//modules/mission/simulation:mission_sim_web_test
```

These tests cover preloaded task selection, model/plugin registration, BT
status transitions, and mock planning feedback; they do not prove browser
rendering or real-vehicle behavior.

Run the standalone UI regression on a machine with an existing Chrome or
Chromium installation, Python 3, and working system fonts:

```bash
python3 pkgs/mission/modules/mission/simulation/mission_debug_ui_test.py
```

Set `CHROME_BIN` if Chrome is not named `google-chrome` on `PATH`.
Minimal machines can use their provisioned fonts through `FONTCONFIG_FILE`.
The test uses Python's standard library and does not install dependencies.
It drives a real headless browser with deterministic WebSocket fixtures:
initial disabled controls, task loading, invalid input, waypoint editing,
node selection/focus, result payload and duplicate prevention, XML download,
language persistence, reconnect, cancellation/recovery controls and mobile
overflow are asserted. It deliberately does not claim native browser-to-server
network coverage; run the socket regression above and the manual round trip
for that separate boundary. Missing browser prerequisites fail rather than
silently skip.

## Updating and handing off

The page is self-contained with no CDN assets or frontend build step. Deliver
this Mission source checkout with its `web/mission_debug.html`, task XML, and
the product's existing Bzlmod/runtime environment; the dynamically linked
server executable alone is not a standalone distribution.

After updating, stop **your** existing debug process with `Ctrl-C`, rerun the
startup command, then reload the browser. The service reads the page and
trees at startup; browser refresh alone does not load updated files.
Do not terminate another user's service or discard an active session.
Use a different `--port` for side-by-side acceptance.

## Runtime contracts and limitations

Pause stops BT ticks, not the planning command already sent. The Mission
execution-state poll continues while paused, and `StationWait` uses a steady
wall clock which continues advancing. Single-step ticks the same production
tree and is only allowed while automatic ticking is paused.

`--plugin /absolute/path/to/plugin.so` loads a trusted native BT.CPP plugin;
repeat it for multiple plugins. It must use the runtime's BT.CPP ABI. Native
plugins execute arbitrary process code and can access Cyber, the filesystem,
and hardware: only load trusted plugins explicitly safe for this environment.
Loopback and topic isolation do not sandbox plugin code.

The page automatically connects to its own host and reconnects after a
disconnect. A language selector supports Chinese and English. The WebSocket
normally accepts an HTTP Origin matching the request Host.
`--origin` instead specifies one exact allowed page Origin, for example when
Dreamview or an HTTPS gateway serves the page from a different origin. The
page served by this service uses its current host and port for WebSocket
connections. The listener and isolated Cyber transport are independent:
`--bind` changes only the HTTP/WebSocket listener.

WebSocket text messages use JSON envelopes, not a JSON tree representation.
Each request has a string `id` and `type`: `model`, `tasks`, `snapshot`,
`load` with a `mission` ProtoJSON object, `run`, `pause`, `tick`, `stop`, or
`confirm` with the current operation's tree `revision`, node `uid`,
`command_id`, and `outcome` (`completed` or `failed`). Responses carry the
request `id`, `ok`, and either data or an error. `update` messages contain the
actual BT.CPP
runtime tree and statuses, plus bounded status transitions and per-tree
sequence numbers. After a queue overflow or reconnection, a fresh `snapshot`
restores current state; transition history may be lost. Only actual active
`MoveTo` commands provide a node operation. A confirmation does not directly
override a node's BT status.

This debug service does not currently simulate chassis or localization
signals; nodes that require them can remain waiting or fail. It does not yet
integrate Dreamview maps or a closed-loop vehicle simulator.

## Troubleshooting

| Symptom | Expected action |
| --- | --- |
| Confirm is disabled after selecting another node | Use `Focus pending node`; only the operation's own node can be confirmed. |
| Run is disabled after editing parameters | Save the waypoint changes and reload the task. |
| Load is disabled while a task is active | Stop and wait for cancellation to finish; pause alone does not retire work. |
| Load remains disabled after command failure | Read the recovery notice; restart the isolated debug service for a new session. |
| A node remains running after a confirmed result | Wait for feedback consumption; single-step mode also needs the next tick. |
| A wait node remains running | `StationWait` uses wall time: 5 seconds in `PatrolTask`, longer in `ShuttleBus`. |
| `ShuttleBus` fails at `CheckBattery` | Chassis/battery input is not mocked by this service; use `PatrolTask` for the supported confirmation walkthrough. |
| The browser still shows the previous layout | Restart the service, then reload the page; HTML is read at startup. |
| An operation times out or the connection drops | Reconnect and inspect the current snapshot before retrying; pending commands are not automatically replayed. |
