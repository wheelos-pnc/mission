# WheelOS Mission

Independent `wheelos_mission` Bzlmod module. Source and Proto import paths
retain `modules/mission`. It owns mission lifecycle, behavior-tree nodes,
configuration and trees, and depends on shared Core/Common/message contracts,
BehaviorTree.CPP, TinyXML2 and SQLite, not the Apollo product.

From `/apollo`, in the mapped-user managed development container:

```bash
python3 scripts/bzlmod.py dev build --config=cpu --config=opt @wheelos_mission//modules/mission:libmission_component.so
python3 scripts/bzlmod.py dev test --config=cpu --config=opt @wheelos_mission//modules/mission:mission_lifecycle_test
```

`modules/mission:package_files` includes the plugin, configuration, launch
file and behavior trees. Source launch paths point to this checkout and the
Apollo Bazel outputs; actual mission execution still requires approved runtime
configuration.

Trusted BT.CPP plugins may be configured with repeated `bt_plugin_path` entries
in the Mission configuration. They are loaded before tree XML and run as
native code in the Mission process. The deployer must verify plugin provenance,
ABI compatibility, node contracts, and suitability for the target runtime;
simulation plugins are not safe substitutes for vehicle integrations.
A plugin that cannot be loaded or registers no nodes prevents startup. Typed
Mission requests retain their existing lifecycle and do not execute arbitrary
BT XML.

The [Mission debug console](modules/mission/simulation/README.md) runs the
production Mission runtime: select a preloaded task, inspect its behavior
tree, run it, and confirm a waiting `MoveTo` result in the right-hand node
inspector. It supports Chinese/English, same-host automatic connection,
native node-model XML export, and waypoint editing before reloading a task.
The guide covers container startup, remote access, plugins, browser and
backend regressions, and delivery/update steps. This is external-feedback
simulation, not vehicle motion or production safety evidence.

Like `transform`, this ignored checkout must accompany the product changes.
Its Git source is registered in `wheelos.repos`; no Bzlmod registry release
has been published.
