// Copyright 2026 WheelOS All Rights Reserved.
// Licensed under the Apache License, Version 2.0.

#pragma once

#include <string>

#include "behaviortree_cpp/bt_factory.h"

namespace apollo::mission {

void RegisterBtPlugin(BT::BehaviorTreeFactory& factory,
                      const std::string& path);

}  // namespace apollo::mission
