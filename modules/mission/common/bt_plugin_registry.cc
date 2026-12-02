// Copyright 2026 WheelOS All Rights Reserved.
// Licensed under the Apache License, Version 2.0.

#include "modules/mission/common/bt_plugin_registry.h"

#include <stdexcept>
#include <string>

namespace apollo::mission {

void RegisterBtPlugin(BT::BehaviorTreeFactory& factory,
                      const std::string& path) {
  const auto count = factory.manifests().size();
  factory.registerFromPlugin(path);
  if (factory.manifests().size() == count) {
    throw std::runtime_error("Plugin registered no nodes: " + path);
  }
}

}  // namespace apollo::mission
