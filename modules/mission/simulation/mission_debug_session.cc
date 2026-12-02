// Copyright 2026 WheelOS All Rights Reserved.
// Licensed under the Apache License, Version 2.0.

#include "modules/mission/simulation/mission_debug_session.h"

#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>  // NOLINT(build/c++17): Mission already uses C++17.
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "execution_state/flags.h"
#include "execution_state/store.h"

#include "modules/mission/proto/mission_config.pb.h"
#include "wheelos_msgs/planning_msgs/mission_directive.pb.h"
#include "wheelos_msgs/planning_msgs/planning_runtime_status.pb.h"

#include "cyber/common/file.h"
#include "cyber/cyber.h"
#include "modules/common/adapters/adapter_gflags.h"
#include "modules/mission/common/mission_context.h"

namespace apollo::mission::simulation {
namespace {

class TemporaryDirectory {
 public:
  TemporaryDirectory() {
    std::string pattern =
        (std::filesystem::temp_directory_path() / "mission-debug-XXXXXX")
            .string();
    std::vector<char> buffer(pattern.begin(), pattern.end());
    buffer.push_back('\0');
    const char* created = mkdtemp(buffer.data());
    if (!created) {
      throw std::runtime_error("Cannot create isolated Mission directory");
    }
    path_ = created;
  }

  ~TemporaryDirectory() {
    std::error_code error;
    for (const char* name :
         {"state.db-wal", "state.db-shm", "state.db", "requests.db-wal",
          "requests.db-shm", "requests.db", "mission.pb.txt"}) {
      std::filesystem::remove(path_ / name, error);
    }
    std::filesystem::remove(path_, error);
  }

  std::string File(const char* name) const { return (path_ / name).string(); }

 private:
  std::filesystem::path path_;
};

class MissionHarness : public MissionComponent {
 public:
  bool Initialize(const std::string& name, const std::string& config) {
    node_ = cyber::CreateNode(name);
    config_file_path_ = config;
    return node_ && Init();
  }

  void Shutdown() { Clear(); }
};

}  // namespace

class MissionDebugSession::Impl {
 public:
  Impl(const std::string& tree_directory,
       const std::vector<std::string>& trusted_plugins) {
    if (tree_directory.empty()) {
      throw std::invalid_argument("A preloaded BT tree directory is required");
    }
    const std::string suffix = std::to_string(getpid());
    const std::string domain = std::to_string(120 + getpid() % 80);
    if (setenv("CYBER_IP", "127.0.0.1", 1) != 0 ||
        setenv("CYBER_DOMAIN_ID", domain.c_str(), 1) != 0) {
      throw std::runtime_error("Cannot isolate Cyber transport");
    }
    if (!cyber::Init("mission_debug")) {
      throw std::runtime_error("Cannot initialize Cyber");
    }
    FLAGS_execution_state_db_path = directory_.File("state.db");
    FLAGS_chassis_topic = "/mission_debug/" + suffix + "/chassis";
    FLAGS_localization_topic = "/mission_debug/" + suffix + "/localization";

    MissionConfig config;
    config.set_bt_tree_dir(tree_directory);
    config.set_tick_interval_ms(100);
    config.set_mission_directive_topic("/mission_debug/" + suffix +
                                       "/directive");
    config.set_mission_runtime_status_topic("/mission_debug/" + suffix +
                                            "/status");
    config.set_mission_request_ledger_path(directory_.File("requests.db"));
    for (const auto& plugin : trusted_plugins) {
      config.add_bt_plugin_path(plugin);
    }
    const auto config_path = directory_.File("mission.pb.txt");
    if (!cyber::common::SetProtoToASCIIFile(config, config_path)) {
      throw std::runtime_error("Cannot write isolated Mission configuration");
    }
    component_ = std::make_unique<MissionHarness>();
    component_->SetTickEnabled(false);
    if (!component_->Initialize("mission_debug_" + suffix, config_path)) {
      throw std::runtime_error("Cannot initialize Mission runtime");
    }
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!MissionContext::Instance()->ExecutionStateHealthy()) {
      if (std::chrono::steady_clock::now() >= deadline) {
        throw std::runtime_error(
            "Mission execution state did not become ready");
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }

  ~Impl() {
    if (component_) {
      component_->Shutdown();
      component_.reset();
    }
    cyber::Clear();
  }

  TemporaryDirectory directory_;
  std::unique_ptr<MissionHarness> component_;
};

MissionDebugSession::MissionDebugSession(
    const std::string& tree_directory,
    const std::vector<std::string>& trusted_plugins)
    : impl_(std::make_unique<Impl>(tree_directory, trusted_plugins)) {}

MissionDebugSession::~MissionDebugSession() = default;

std::vector<std::string> MissionDebugSession::Tasks() {
  return impl_->component_->RegisteredTasks();
}

std::string MissionDebugSession::NodeModels() {
  return impl_->component_->NodeModels();
}

bool MissionDebugSession::SelectTask(const MissionRequest& request,
                                     std::string* error) {
  if (request.has_identity() || request.has_contract_version() ||
      request.operation_case() != MissionRequest::OPERATION_NOT_SET) {
    *error = "Task selection requires the existing task_name request";
    return false;
  }
  if (!impl_->component_->Proc(std::make_shared<MissionRequest>(request))) {
    *error = "Mission rejected the task request; inspect Mission logs";
    return false;
  }
  return true;
}

MissionTreeSnapshot MissionDebugSession::Snapshot() {
  return impl_->component_->TreeSnapshot();
}

MissionCommandSnapshot MissionDebugSession::CommandSnapshot() {
  return MissionContext::Instance()->GetMissionCommandSnapshot();
}

CommandLifecycleStatus MissionDebugSession::CommandStatus(
    const std::string& command_id) {
  return MissionContext::Instance()->GetCommandLifecycleStatus(command_id);
}

std::vector<MissionNodeTransition> MissionDebugSession::TakeTransitions() {
  return impl_->component_->TakeTransitions();
}

void MissionDebugSession::SetTickEnabled(bool enabled) {
  impl_->component_->SetTickEnabled(enabled);
}

bool MissionDebugSession::Step(std::string* error) {
  return impl_->component_->Step(error);
}

bool MissionDebugSession::Halt(std::string* error) {
  return impl_->component_->Halt(error);
}

bool MissionDebugSession::MockPlanningFeedback(
    const std::string& outcome, std::string* error,
    const std::string& expected_command_id, bool* retryable) {
  if (retryable) {
    *retryable = false;
  }
  if (outcome != "accepted" && outcome != "completed" && outcome != "failed" &&
      outcome != "cancel_accepted" && outcome != "cancelled") {
    *error = "Unknown mock planning feedback";
    return false;
  }
  execution_state::Options options;
  options.path = impl_->directory_.File("state.db");
  options.role = execution_state::Role::kPlanning;
  options.writer_epoch = "mission-debug-planning";
  std::unique_ptr<execution_state::Store> store;
  const auto opened = execution_state::Store::Open(options, &store);
  if (!opened.ok()) {
    if (retryable) {
      *retryable = opened.code == execution_state::Code::kBusy &&
                   opened.sqlite_code != 0;
    }
    *error = "Mock planning store: " + opened.message;
    return false;
  }
  execution_state::Snapshot snapshot;
  const auto read = store->ReadSnapshot(&snapshot);
  if (!read.ok()) {
    if (retryable) {
      *retryable =
          read.code == execution_state::Code::kBusy && read.sqlite_code != 0;
    }
    *error = "Mock planning snapshot: " + read.message;
    return false;
  }
  const auto& mission =
      snapshot.latest[static_cast<size_t>(execution_state::Channel::kMission)];
  planning::MissionDirective directive;
  const bool cancel = outcome == "cancel_accepted" || outcome == "cancelled";
  if (!mission || !directive.ParseFromString(mission->operation.payload) ||
      (cancel ? !directive.has_cancel() : !directive.has_activate())) {
    *error = "No active Mission directive is available for mock feedback";
    return false;
  }
  const auto current = MissionContext::Instance()->GetMissionCommandSnapshot();
  const bool admission = outcome == "accepted" || outcome == "cancel_accepted";
  if (admission && current.pending_directive_identity.SerializeAsString() !=
                       directive.identity().SerializeAsString()) {
    *error = "No active Mission directive is available for mock feedback";
    return false;
  }
  if (!admission && current.accepted_directive_identity.SerializeAsString() !=
                        directive.identity().SerializeAsString()) {
    *error = "Mission has not yet consumed planning acceptance";
    return false;
  }
  const auto& task_identity =
      cancel ? directive.cancel().expected_active_identity()
             : directive.identity();
  if (!expected_command_id.empty() &&
      expected_command_id != task_identity.command_id()) {
    *error = "The selected command is no longer active";
    return false;
  }
  if (!task_identity.has_revision() ||
      current.mission_id != task_identity.aggregate_id() ||
      current.active_command_id != task_identity.command_id()) {
    *error = "No active Mission directive is available for mock feedback";
    return false;
  }
  planning::PlanningRuntimeStatus status;
  status.set_mission_id(task_identity.aggregate_id());
  status.set_command_id(task_identity.command_id());
  status.mutable_mission_identity()->CopyFrom(task_identity);
  status.mutable_accepted_directive_identity()->CopyFrom(directive.identity());
  status.set_mission_session_state(
      outcome == "accepted"          ? planning::MISSION_SESSION_EXECUTING
      : outcome == "cancel_accepted" ? planning::MISSION_SESSION_CANCELLING
      : outcome == "cancelled"       ? planning::MISSION_SESSION_CANCELLED
      : outcome == "completed"       ? planning::MISSION_SESSION_COMPLETED
                                     : planning::MISSION_SESSION_FAILED);
  status.set_state(admission                ? planning::RUNTIME_ACCEPTED
                   : outcome == "cancelled" ? planning::RUNTIME_CANCELLED
                   : outcome == "completed" ? planning::RUNTIME_COMPLETED
                                            : planning::RUNTIME_FAILED);
  if (admission) {
    status.mutable_admission_directive_identity()->CopyFrom(
        directive.identity());
    status.set_mission_admission_outcome(planning::MISSION_ADMISSION_ACCEPTED);
  }
  const auto& previous = snapshot.latest[static_cast<size_t>(
      execution_state::Channel::kPlanningStatus)];
  const uint64_t revision =
      previous ? previous->operation.identity.revision + 1 : 1;
  execution_state::Operation operation;
  operation.channel = execution_state::Channel::kPlanningStatus;
  operation.operation_id = "debug-planning-" + std::to_string(revision);
  operation.identity = {"mission-debug-planning", "statuses",
                        operation.operation_id, revision};
  operation.expected_revision = revision - 1;
  operation.guards = {{execution_state::Channel::kMission, mission->sequence}};
  operation.payload = status.SerializeAsString();
  operation.planning_status_kind =
      admission ? execution_state::PlanningStatusKind::kAdmissionAccepted
                : execution_state::PlanningStatusKind::kRuntime;
  execution_state::Commit commit;
  const auto submitted = store->Submit(operation, &commit);
  if (!submitted.ok()) {
    if (retryable) {
      *retryable = submitted.code == execution_state::Code::kBusy &&
                   submitted.sqlite_code != 0;
    }
    *error = "Mock planning submission: " + submitted.message;
    return false;
  }
  return true;
}

}  // namespace apollo::mission::simulation
