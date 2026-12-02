// Copyright 2026 WheelOS All Rights Reserved.
// Licensed under the Apache License, Version 2.0.

#include "behaviortree_cpp/bt_factory.h"

BT_REGISTER_NODES(factory) {
  factory.registerSimpleCondition("SimAgriPermit",
                                  [](BT::TreeNode& node) {
                                    bool permit = false;
                                    if (!node.getInput("permit", permit)) {
                                      return BT::NodeStatus::FAILURE;
                                    }
                                    return permit ? BT::NodeStatus::SUCCESS
                                                  : BT::NodeStatus::FAILURE;
                                  },
                                  {BT::InputPort<bool>("permit")});
}
