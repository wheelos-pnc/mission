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
#include <mutex>
#include <string>
#include <vector>

#include "behaviortree_cpp/bt_factory.h"
#include "behaviortree_cpp/loggers/abstract_logger.h"

#include "modules/mission/proto/mission_config.pb.h"
#include "wheelos_msgs/chassis_msgs/chassis.pb.h"
#include "wheelos_msgs/localization_msgs/localization.pb.h"
#include "wheelos_msgs/mission_msgs/mission_request.pb.h"
#include "wheelos_msgs/mission_msgs/mission_runtime_status.pb.h"

#include "cyber/component/component.h"
#include "cyber/cyber.h"

namespace apollo {
namespace mission {

struct MissionNodeState {
  uint16_t uid;
  std::string path;
  BT::NodeStatus status;
  std::string command_id;
};

struct MissionNodeTransition {
  uint64_t sequence;
  uint16_t uid;
  int64_t elapsed_ns;
  BT::NodeStatus previous;
  BT::NodeStatus current;
};

struct MissionTreeSnapshot {
  uint64_t revision;
  uint64_t sequence;
  BT::NodeStatus tree_status;
  std::string xml;
  std::vector<MissionNodeState> nodes;
};

class MissionComponent : public ::apollo::cyber::Component<MissionRequest> {
 public:
  ~MissionComponent() override;
  bool Init() override;

  bool Proc(const std::shared_ptr<MissionRequest>& request) override;

  std::vector<std::string> RegisteredTasks();
  std::string NodeModels();
  MissionTreeSnapshot TreeSnapshot();
  std::vector<MissionNodeTransition> TakeTransitions();
  void SetTickEnabled(bool enabled);
  bool Step(std::string* error);
  bool Halt(std::string* error);

 protected:
  void Clear() override;

 private:
  bool RegisterBehaviorNodes();
  bool InitCyberCommunication();

  void OnTimer();
  bool TickLocked(bool force, std::string* error);
  void PublishMissionRuntimeStatus(BT::NodeStatus tree_status);

 private:
  MissionConfig mission_config_;

  BT::BehaviorTreeFactory factory_;
  BT::Tree tree_;
  BT::NodeStatus tree_status_ = BT::NodeStatus::IDLE;
  bool tick_enabled_ = true;
  uint64_t tree_revision_ = 0;
  uint64_t transition_sequence_ = 0;
  std::mutex transitions_mutex_;
  std::vector<MissionNodeTransition> transitions_;
  std::unique_ptr<BT::StatusChangeLogger> tree_logger_;

  std::shared_ptr<apollo::cyber::Reader<apollo::canbus::Chassis>>
      chassis_reader_;
  std::shared_ptr<
      apollo::cyber::Reader<apollo::localization::LocalizationEstimate>>
      localization_reader_;
  std::shared_ptr<apollo::cyber::Writer<apollo::mission::MissionRuntimeStatus>>
      mission_runtime_status_writer_;

  std::unique_ptr<cyber::Timer> tick_timer_;
  MissionRequestResult last_request_result_;
  std::string legacy_request_fingerprint_;
  bool owns_execution_state_ = false;
  std::mutex mutex_;
};

}  // namespace mission
}  // namespace apollo
