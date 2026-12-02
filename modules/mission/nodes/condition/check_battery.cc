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

#include "modules/mission/nodes/condition/check_battery.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#include "cyber/common/log.h"
#include "modules/mission/common/mission_context.h"

namespace apollo {
namespace mission {

namespace {

class MissionBatteryReading : public BatteryReading {
 public:
  bool Read(double* percentage) override {
    auto chassis = MissionContext::Instance()->GetChassis();
    if (!chassis) {
      return false;
    }
    *percentage = chassis->battery_soc_percentage();
    return true;
  }
};

}  // namespace

CheckBatteryNode::CheckBatteryNode(const std::string& name,
                                   const BT::NodeConfig& config)
    : BT::ConditionNode(name, config) {
  reading_ = std::make_shared<MissionBatteryReading>();
}

CheckBatteryNode::CheckBatteryNode(const std::string& name,
                                   const BT::NodeConfig& config,
                                   std::shared_ptr<BatteryReading> reading)
    : BT::ConditionNode(name, config), reading_(std::move(reading)) {
  if (!reading_) {
    throw std::invalid_argument("CheckBattery reading adapter is required");
  }
}

BT::NodeStatus CheckBatteryNode::tick() {
  double min_soc = 0.0;
  if (!getInput("min_percentage", min_soc)) {
    return BT::NodeStatus::FAILURE;
  }

  double percentage = 0.0;
  if (!reading_->Read(&percentage)) {
    AERROR << "CheckBatteryNode: Battery reading unavailable";
    return BT::NodeStatus::FAILURE;
  }

  if (percentage < min_soc) {
    return BT::NodeStatus::FAILURE;
  }
  return BT::NodeStatus::SUCCESS;
}

}  // namespace mission
}  // namespace apollo
