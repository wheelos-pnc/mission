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

#include "modules/mission/nodes/action/move_to_node.h"

#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

#include "cyber/common/log.h"
#include "cyber/time/time.h"
#include "modules/mission/common/mission_context.h"

namespace apollo {
namespace mission {

namespace {

std::string BuildMoveToCommandId(const std::string& node_name) {
  const std::string mission_id =
      MissionContext::Instance()->GetCurrentMissionId();
  std::ostringstream oss;
  if (!mission_id.empty()) {
    oss << mission_id << "/";
  }
  oss << "move_to/" << node_name << "/"
      << apollo::cyber::Time::Now().ToNanosecond();
  return oss.str();
}

class MissionMoveToExecution : public MoveToExecution {
 public:
  bool Start(const std::string& node_name, const apollo::common::PointENU& goal,
             std::string* command_id) override {
    planning::PlanningCommand command;
    *command_id = BuildMoveToCommandId(node_name);
    command.set_command_id(*command_id);
    command.set_action(planning::COMMAND_ACTIVATE);
    command.set_requested_scene(planning::SCENE_LANE_CRUISE);
    command.set_preferred_mode(planning::MODE_LANE_GRAPH);
    command.set_preemptible(true);
    *command.mutable_goal()->mutable_goal_pose() = goal;
    return MissionContext::Instance()->SendPlanningCommand(command);
  }

  BT::NodeStatus Poll(const std::string& command_id) override {
    const auto command_status =
        MissionContext::Instance()->GetCommandLifecycleStatus(command_id);
    if (command_status.state == CommandLifecycleState::kCompleted) {
      AINFO << "MoveToNode: Completed by planning runtime status";
      return BT::NodeStatus::SUCCESS;
    }
    if (command_status.state == CommandLifecycleState::kFailed ||
        command_status.state == CommandLifecycleState::kCancelled) {
      AERROR << "MoveToNode: Command lifecycle failed: "
             << command_status.reason;
      return BT::NodeStatus::FAILURE;
    }
    return BT::NodeStatus::RUNNING;
  }

  bool Cancel(const std::string& command_id) override {
    planning::PlanningCommand command;
    command.set_command_id(command_id);
    command.set_action(planning::COMMAND_CANCEL);
    command.set_requested_scene(planning::SCENE_LANE_CRUISE);
    command.set_preferred_mode(planning::MODE_LANE_GRAPH);
    return MissionContext::Instance()->SendPlanningCommand(command);
  }
};

}  // namespace

MoveToNode::MoveToNode(const std::string& name, const BT::NodeConfig& config)
    : MoveToNode(name, config, std::make_shared<MissionMoveToExecution>()) {}

MoveToNode::MoveToNode(const std::string& name, const BT::NodeConfig& config,
                       std::shared_ptr<MoveToExecution> execution)
    : BT::StatefulActionNode(name, config), execution_(std::move(execution)) {
  if (!execution_) {
    throw std::invalid_argument("MoveTo execution adapter is required");
  }
}

BT::NodeStatus MoveToNode::onStart() {
  apollo::common::PointENU target_pose;
  if (!getInput<apollo::common::PointENU>("goal", target_pose)) {
    throw BT::RuntimeError("missing required input [goal]");
  }
  if (!execution_->Start(name(), target_pose, &current_command_id_) ||
      current_command_id_.empty()) {
    AERROR << "MoveToNode: Failed to submit task";
    current_command_id_.clear();
    return BT::NodeStatus::FAILURE;
  }
  return BT::NodeStatus::RUNNING;
}

BT::NodeStatus MoveToNode::onRunning() {
  if (current_command_id_.empty()) {
    AERROR << "MoveToNode: Missing active command_id while running";
    return BT::NodeStatus::FAILURE;
  }
  const auto status = execution_->Poll(current_command_id_);
  if (status != BT::NodeStatus::RUNNING && status != BT::NodeStatus::SUCCESS &&
      status != BT::NodeStatus::FAILURE) {
    throw BT::RuntimeError("MoveTo execution adapter returned invalid status");
  }
  return status;
}

void MoveToNode::onHalted() {
  AINFO << "MoveToNode: Halted (Task Cancelled)";
  if (current_command_id_.empty()) {
    AERROR << "MoveToNode: Missing active command_id on halt";
    return;
  }
  if (!execution_->Cancel(current_command_id_)) {
    AERROR << "MoveToNode: Failed to submit cancellation";
  }
  current_command_id_.clear();
}

}  // namespace mission
}  // namespace apollo
