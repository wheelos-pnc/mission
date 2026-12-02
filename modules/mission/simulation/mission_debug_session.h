// Copyright 2026 WheelOS All Rights Reserved.
// Licensed under the Apache License, Version 2.0.

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "modules/mission/common/mission_command_supervisor.h"
#include "modules/mission/mission_component.h"

namespace apollo::mission::simulation {

class MissionDebugSession {
 public:
  MissionDebugSession(const std::string& tree_directory,
                      const std::vector<std::string>& trusted_plugins);
  ~MissionDebugSession();

  std::vector<std::string> Tasks();
  std::string NodeModels();
  bool SelectTask(const MissionRequest& request, std::string* error);
  MissionTreeSnapshot Snapshot();
  MissionCommandSnapshot CommandSnapshot();
  CommandLifecycleStatus CommandStatus(const std::string& command_id);
  std::vector<MissionNodeTransition> TakeTransitions();
  void SetTickEnabled(bool enabled);
  bool Step(std::string* error);
  bool Halt(std::string* error);
  bool MockPlanningFeedback(const std::string& outcome, std::string* error,
                            const std::string& expected_command_id = "",
                            bool* retryable = nullptr);

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace apollo::mission::simulation
