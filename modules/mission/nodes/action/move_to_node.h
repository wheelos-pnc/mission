// Copyright 2025 WheelOS All Rights Reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

//  Created Date: 2025-12-13
//  Author: daohu527

#pragma once

#include <memory>
#include <string>

#include "behaviortree_cpp/behavior_tree.h"

#include "modules/mission/common/bt_type_converters.h"

namespace apollo {
namespace mission {

class MoveToExecution {
 public:
  virtual ~MoveToExecution() = default;
  virtual bool Start(const std::string& node_name,
                     const apollo::common::PointENU& goal,
                     std::string* command_id) = 0;
  virtual BT::NodeStatus Poll(const std::string& command_id) = 0;
  virtual bool Cancel(const std::string& command_id) = 0;
};

class MoveToNode : public BT::StatefulActionNode {
 public:
  MoveToNode(const std::string& name, const BT::NodeConfig& config);
  MoveToNode(const std::string& name, const BT::NodeConfig& config,
             std::shared_ptr<MoveToExecution> execution);

  static BT::PortsList providedPorts() {
    return {BT::InputPort<apollo::common::PointENU>("goal")};
  }

  BT::NodeStatus onStart() override;

  BT::NodeStatus onRunning() override;

  void onHalted() override;

  const std::string& ActiveCommandId() const { return current_command_id_; }

 private:
  std::shared_ptr<MoveToExecution> execution_;
  std::string current_command_id_;
};

}  // namespace mission
}  // namespace apollo
