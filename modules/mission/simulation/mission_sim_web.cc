// Copyright 2026 WheelOS All Rights Reserved.
// Licensed under the Apache License, Version 2.0.

#include <arpa/inet.h>

#include <charconv>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <deque>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "CivetServer.h"
#include "google/protobuf/util/json_util.h"
#include "nlohmann/json.hpp"

#include "modules/mission/simulation/mission_debug_session.h"

namespace apollo::mission::simulation {
namespace {

using Json = nlohmann::json;
constexpr size_t kMaxMessageBytes = 2 * 1024 * 1024;
constexpr size_t kMaxConnections = 8;

class EditorHandler : public CivetHandler {
 public:
  explicit EditorHandler(std::string html) : html_(std::move(html)) {}

  bool handleGet(CivetServer*, mg_connection* connection) override {
    mg_printf(connection,
              "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
              "X-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\n"
              "Content-Length: %zu\r\n\r\n",
              html_.size());
    mg_write(connection, html_.data(), html_.size());
    return true;
  }

 private:
  const std::string html_;
};

Json SnapshotJson(const MissionTreeSnapshot& snapshot) {
  Json nodes = Json::array();
  for (const auto& node : snapshot.nodes) {
    nodes.push_back({{"uid", node.uid},
                     {"path", node.path},
                     {"status", BT::toStr(node.status)},
                     {"command_id", node.command_id}});
  }
  return {{"revision", snapshot.revision},
          {"sequence", snapshot.sequence},
          {"tree_status", BT::toStr(snapshot.tree_status)},
          {"xml", snapshot.xml},
          {"nodes", nodes}};
}

class SimulationSocket : public CivetWebSocketHandler {
 public:
  SimulationSocket(std::string origin, const std::string& tree_directory,
                   const std::vector<std::string>& plugins)
      : origin_(std::move(origin)),
        runtime_(tree_directory, plugins),
        sender_(&SimulationSocket::SendUpdates, this) {}

  ~SimulationSocket() override { StopSending(); }

  void StopSending() {
    {
      std::lock_guard<std::mutex> lock(updates_mutex_);
      sending_ = false;
    }
    updates_ready_.notify_one();
    if (sender_.joinable()) {
      sender_.join();
    }
  }

  bool handleConnection(CivetServer*,
                        const mg_connection* connection) override {
    const char* origin = mg_get_header(connection, "Origin");
    const char* host = mg_get_header(connection, "Host");
    const bool origin_allowed =
        origin &&
        (origin_.empty() ? host && origin == std::string("http://") + host
                         : origin_ == origin);
    std::lock_guard<std::mutex> lock(clients_mutex_);
    return origin_allowed && clients_.size() < kMaxConnections;
  }

  void handleReadyState(CivetServer*, mg_connection* connection) override {
    std::lock_guard<std::mutex> lock(clients_mutex_);
    clients_.emplace(connection, std::string());
  }

  void handleClose(CivetServer*, const mg_connection* connection) override {
    std::lock_guard<std::mutex> lock(clients_mutex_);
    clients_.erase(const_cast<mg_connection*>(connection));
  }

  bool handleData(CivetServer*, mg_connection* connection, int bits, char* data,
                  size_t length) override {
    const int opcode = bits & 0x0f;
    if (opcode == MG_WEBSOCKET_OPCODE_CONNECTION_CLOSE) {
      return false;
    }
    if (opcode == MG_WEBSOCKET_OPCODE_PING ||
        opcode == MG_WEBSOCKET_OPCODE_PONG) {
      return true;
    }
    if (opcode != MG_WEBSOCKET_OPCODE_TEXT &&
        opcode != MG_WEBSOCKET_OPCODE_CONTINUATION) {
      return false;
    }
    std::string message;
    {
      std::lock_guard<std::mutex> lock(clients_mutex_);
      auto it = clients_.find(connection);
      if (it == clients_.end() ||
          length > kMaxMessageBytes - it->second.size()) {
        return false;
      }
      it->second.append(data, length);
      if (!(bits & 0x80)) {
        return true;
      }
      message.swap(it->second);
    }

    Json request = Json::parse(message, nullptr, false);
    if (!request.is_object()) {
      Send(connection, {{"ok", false}, {"error", "Invalid request JSON"}});
      return true;
    }
    Json response;
    Json update;
    try {
      const auto type = request.at("type").get<std::string>();
      const auto id = request.at("id").get<std::string>();
      if (id.empty() || id.size() > 128) {
        throw std::invalid_argument("Invalid request id");
      }
      response = {{"id", id}, {"type", type}, {"ok", true}};
      std::string error;
      {
        std::lock_guard<std::mutex> lock(runtime_mutex_);
        if (running_) {
          const auto status = runtime_.Snapshot().tree_status;
          if (status == BT::NodeStatus::SUCCESS ||
              status == BT::NodeStatus::FAILURE) {
            running_ = false;
            runtime_.SetTickEnabled(false);
          }
        }
        if (type == "model") {
          response["xml"] = runtime_.NodeModels();
        } else if (type == "tasks") {
          response["tasks"] = runtime_.Tasks();
        } else if (type == "snapshot") {
          response["snapshot"] = SnapshotLocked();
        } else if (type == "load") {
          MissionRequest mission;
          const auto parsed = google::protobuf::util::JsonStringToMessage(
              request.at("mission").dump(), &mission);
          if (running_) {
            response["ok"] = false;
            error = "Pause and retire the active task before selecting another";
          } else if (!parsed.ok()) {
            response["ok"] = false;
            error = std::string(parsed.message());
          } else if (!runtime_.SelectTask(mission, &error)) {
            response["ok"] = false;
          } else {
            operation_ = {};
            stop_requested_ = false;
            response["snapshot"] = SnapshotLocked();
            update = UpdateLocked();
          }
        } else if (type == "confirm") {
          const auto revision = request.at("revision").get<uint64_t>();
          const auto uid = request.at("uid").get<uint16_t>();
          const auto command_id = request.at("command_id").get<std::string>();
          const auto outcome = request.at("outcome").get<std::string>();
          if (outcome != "completed" && outcome != "failed") {
            response["ok"] = false;
            error = "Unsupported operation result";
          } else if (revision != operation_.revision || uid != operation_.uid ||
                     command_id.empty() ||
                     command_id != operation_.command_id ||
                     operation_.phase != "ready" || stop_requested_) {
            response["ok"] = false;
            error = "The selected operation is no longer awaiting a result";
          } else {
            operation_.outcome = outcome;
            SetPhase("result_submitting");
            update = UpdateLocked();
          }
        } else if (type == "run") {
          const auto snapshot = runtime_.Snapshot();
          if (stop_requested_ || operation_.phase == "cancel_admitting" ||
              operation_.phase == "cancel_admission_submitted" ||
              operation_.phase == "cancel_result_submitting" ||
              operation_.phase == "cancelling") {
            response["ok"] = false;
            error = "Wait for cancellation before running";
          } else if (snapshot.xml.empty() ||
                     snapshot.tree_status == BT::NodeStatus::SUCCESS ||
                     snapshot.tree_status == BT::NodeStatus::FAILURE) {
            response["ok"] = false;
            error = "Load or reset a tree before running";
          } else {
            runtime_.SetTickEnabled(true);
            running_ = true;
            update = UpdateLocked();
          }
        } else if (type == "pause") {
          running_ = false;
          runtime_.SetTickEnabled(false);
          update = UpdateLocked();
        } else if (type == "stop") {
          AdvanceOperation();
          if (operation_.phase == "result_submitting" ||
              operation_.phase == "applying") {
            response["ok"] = false;
            error = "Wait for the submitted result before stopping";
          } else if (operation_.phase == "admitting" ||
                     operation_.phase == "admission_submitted") {
            stop_requested_ = true;
            running_ = false;
            runtime_.SetTickEnabled(false);
            update = UpdateLocked();
          } else {
            response["ok"] = runtime_.Halt(&error);
            if (response["ok"]) {
              running_ = false;
              if (operation_.phase == "ready") {
                SetPhase("cancel_admitting");
              }
              update = UpdateLocked();
            }
          }
        } else if (type == "tick") {
          if (running_) {
            response["ok"] = false;
            error = "Pause automatic ticking before stepping";
          } else {
            response["ok"] = runtime_.Step(&error);
            update = UpdateLocked();
          }
        } else {
          response["ok"] = false;
          error = "Unknown request type";
        }
        if (!error.empty()) {
          response["error"] = error;
        }
      }
    } catch (const std::exception& e) {
      response = {{"ok", false}, {"error", e.what()}};
      if (request.contains("id") && request["id"].is_string()) {
        response["id"] = request["id"];
      }
    }
    Send(connection, response);
    if (!update.is_null()) {
      Enqueue(std::move(update));
    }
    return true;
  }

  void Tick() {
    Json update;
    {
      std::lock_guard<std::mutex> lock(runtime_mutex_);
      const Json before = OperationJson();
      AdvanceOperation();
      if (running_) {
        const auto snapshot = runtime_.Snapshot();
        if (snapshot.tree_status == BT::NodeStatus::SUCCESS ||
            snapshot.tree_status == BT::NodeStatus::FAILURE) {
          running_ = false;
          runtime_.SetTickEnabled(false);
        }
      }
      if (running_ || before != OperationJson()) {
        update = UpdateLocked();
      }
    }
    if (!update.is_null()) {
      Enqueue(std::move(update));
    }
  }

 private:
  struct Operation {
    uint64_t revision = 0;
    uint16_t uid = 0;
    std::string command_id;
    std::string phase;
    std::string outcome;
    std::string error;
    std::string directive;
    std::chrono::steady_clock::time_point since;
  };

  void SetPhase(const std::string& phase) {
    operation_.phase = phase;
    operation_.since = std::chrono::steady_clock::now();
  }

  void FailOperation(const std::string& error) {
    operation_.error = error;
    stop_requested_ = false;
    SetPhase("error");
  }

  Json OperationJson() const {
    if (operation_.command_id.empty()) {
      return nullptr;
    }
    return {{"revision", operation_.revision},     {"uid", operation_.uid},
            {"command_id", operation_.command_id}, {"phase", operation_.phase},
            {"outcome", operation_.outcome},       {"error", operation_.error},
            {"stop_requested", stop_requested_}};
  }

  Json SnapshotLocked() {
    Json snapshot = SnapshotJson(runtime_.Snapshot());
    const auto command = runtime_.CommandSnapshot();
    snapshot["recovery_required"] = command.operator_recovery_required;
    snapshot["can_load"] = !running_ && snapshot["tree_status"] != "RUNNING" &&
                           command.active_command_id.empty() &&
                           command.queued_command_ids.empty() &&
                           !command.pending_directive_identity.has_revision() &&
                           !command.operator_recovery_required;
    snapshot["version"] = ++snapshot_version_;
    snapshot["running"] = running_;
    snapshot["operation"] = OperationJson();
    return snapshot;
  }

  void AdvanceOperation() {
    const auto tree = runtime_.Snapshot();
    const auto command = runtime_.CommandSnapshot();
    if (tree.revision != operation_.revision &&
        !operation_.command_id.empty()) {
      operation_ = {};
      stop_requested_ = false;
    }
    for (const auto& node : tree.nodes) {
      if (!node.command_id.empty() &&
          node.command_id == command.active_command_id &&
          node.command_id != operation_.command_id) {
        operation_ = {};
        operation_.revision = tree.revision;
        operation_.uid = node.uid;
        operation_.command_id = node.command_id;
        SetPhase("admitting");
        break;
      }
    }
    if (operation_.command_id.empty() || operation_.phase == "ready" ||
        operation_.phase == "applied" || operation_.phase == "cancelled" ||
        operation_.phase == "error") {
      if (stop_requested_ && operation_.phase == "ready") {
        std::string error;
        if (runtime_.Halt(&error)) {
          stop_requested_ = false;
          SetPhase("cancel_admitting");
        } else {
          FailOperation(error);
        }
      }
      return;
    }
    if (std::chrono::steady_clock::now() - operation_.since >
        std::chrono::seconds(10)) {
      FailOperation("Timed out waiting for Mission to consume feedback");
      return;
    }
    if (operation_.phase == "admitting" ||
        operation_.phase == "cancel_admitting") {
      const bool cancel = operation_.phase == "cancel_admitting";
      if (!command.pending_directive_identity.has_revision() ||
          command.pending_directive_identity.command_id() !=
              operation_.command_id) {
        return;
      }
      std::string error;
      bool retryable = false;
      if (runtime_.MockPlanningFeedback(cancel ? "cancel_accepted" : "accepted",
                                        &error, operation_.command_id,
                                        &retryable)) {
        operation_.error.clear();
        operation_.directive =
            command.pending_directive_identity.SerializeAsString();
        SetPhase(cancel ? "cancel_admission_submitted" : "admission_submitted");
      } else if (retryable) {
        operation_.error = error;
      } else if (error !=
                 "No active Mission directive is available for mock feedback") {
        FailOperation(error);
      }
      return;
    }
    if (operation_.phase == "admission_submitted" ||
        operation_.phase == "cancel_admission_submitted") {
      if (command.accepted_directive_identity.SerializeAsString() !=
          operation_.directive) {
        return;
      }
      if (operation_.phase == "admission_submitted") {
        SetPhase("ready");
      } else {
        SetPhase("cancel_result_submitting");
      }
      return;
    }
    if (operation_.phase == "result_submitting" ||
        operation_.phase == "cancel_result_submitting") {
      const bool cancel = operation_.phase == "cancel_result_submitting";
      std::string error;
      bool retryable = false;
      if (runtime_.MockPlanningFeedback(
              cancel ? "cancelled" : operation_.outcome, &error,
              operation_.command_id, &retryable)) {
        operation_.error.clear();
        SetPhase(cancel ? "cancelling" : "applying");
      } else {
        operation_.error = error;
        if (!retryable) {
          FailOperation(error);
        }
      }
      return;
    }
    const auto status = runtime_.CommandStatus(operation_.command_id);
    if (operation_.phase == "applying" &&
        ((operation_.outcome == "completed" &&
          status.state == CommandLifecycleState::kCompleted) ||
         (operation_.outcome == "failed" &&
          status.state == CommandLifecycleState::kFailed))) {
      SetPhase("applied");
    } else if (operation_.phase == "cancelling" &&
               status.state == CommandLifecycleState::kCancelled) {
      SetPhase("cancelled");
    }
  }

  Json UpdateLocked() {
    const auto transitions = runtime_.TakeTransitions();
    const auto snapshot = SnapshotLocked();
    Json events = Json::array();
    for (const auto& event : transitions) {
      events.push_back({{"sequence", event.sequence},
                        {"uid", event.uid},
                        {"elapsed_ns", event.elapsed_ns},
                        {"previous", BT::toStr(event.previous)},
                        {"current", BT::toStr(event.current)}});
    }
    return {
        {"type", "update"}, {"snapshot", snapshot}, {"transitions", events}};
  }

  void Send(mg_connection* connection, const Json& data) {
    const auto text = data.dump();
    std::lock_guard<std::mutex> lock(clients_mutex_);
    if (clients_.count(connection) &&
        mg_websocket_write(connection, MG_WEBSOCKET_OPCODE_TEXT, text.data(),
                           text.size()) != static_cast<int>(text.size())) {
      std::cerr << "Failed to send simulation WebSocket message\n";
    }
  }

  void Broadcast(const Json& data) {
    const auto text = data.dump();
    std::lock_guard<std::mutex> lock(clients_mutex_);
    for (const auto& [connection, unused] : clients_) {
      if (mg_websocket_write(connection, MG_WEBSOCKET_OPCODE_TEXT, text.data(),
                             text.size()) != static_cast<int>(text.size())) {
        std::cerr << "Failed to broadcast simulation WebSocket message\n";
      }
    }
  }

  void Enqueue(Json update) {
    {
      std::lock_guard<std::mutex> lock(updates_mutex_);
      if (!sending_) {
        return;
      }
      if (updates_.size() == 128) {
        updates_.pop_front();
        std::cerr << "Simulation update queue overflow; snapshot required\n";
      }
      updates_.push_back(std::move(update));
    }
    updates_ready_.notify_one();
  }

  void SendUpdates() {
    while (true) {
      Json update;
      {
        std::unique_lock<std::mutex> lock(updates_mutex_);
        updates_ready_.wait(lock,
                            [this] { return !sending_ || !updates_.empty(); });
        if (!sending_) {
          return;
        }
        update = std::move(updates_.front());
        updates_.pop_front();
      }
      Broadcast(update);
    }
  }

  const std::string origin_;
  std::mutex runtime_mutex_;
  MissionDebugSession runtime_;
  bool running_ = false;
  bool stop_requested_ = false;
  uint64_t snapshot_version_ = 0;
  Operation operation_;
  std::mutex clients_mutex_;
  std::map<mg_connection*, std::string> clients_;
  std::mutex updates_mutex_;
  std::condition_variable updates_ready_;
  std::deque<Json> updates_;
  bool sending_ = true;
  std::thread sender_;
};

volatile std::sig_atomic_t exit_requested = 0;
void RequestExit(int) { exit_requested = 1; }

}  // namespace
}  // namespace apollo::mission::simulation

int main(int argc, char** argv) {
  using apollo::mission::simulation::EditorHandler;
  using apollo::mission::simulation::exit_requested;
  using apollo::mission::simulation::RequestExit;
  using apollo::mission::simulation::SimulationSocket;
  std::string port = "9877";
  std::string bind_address = "127.0.0.1";
  std::string origin;
  std::string editor_path;
  std::string tree_directory;
  std::vector<std::string> plugins;
  for (int i = 1; i < argc; ++i) {
    const std::string option = argv[i];
    if (i + 1 >= argc) {
      std::cerr << "Expected value after " << option << '\n';
      return 2;
    }
    if (option == "--port") {
      port = argv[++i];
    } else if (option == "--bind") {
      bind_address = argv[++i];
    } else if (option == "--origin") {
      origin = argv[++i];
    } else if (option == "--plugin") {
      plugins.emplace_back(argv[++i]);
    } else if (option == "--editor") {
      editor_path = argv[++i];
    } else if (option == "--tree-dir") {
      tree_directory = argv[++i];
    } else {
      std::cerr << "Unknown option: " << option << '\n';
      return 2;
    }
  }

  in_addr address{};
  if (inet_pton(AF_INET, bind_address.c_str(), &address) != 1) {
    std::cerr << "--bind requires an IPv4 address\n";
    return 2;
  }
  unsigned int port_number = 0;
  const auto parsed_port =
      std::from_chars(port.data(), port.data() + port.size(), port_number);
  if (parsed_port.ec != std::errc() ||
      parsed_port.ptr != port.data() + port.size() || port_number == 0 ||
      port_number > 65535) {
    std::cerr << "--port requires a number between 1 and 65535\n";
    return 2;
  }
  const bool loopback = (ntohl(address.s_addr) >> 24) == 127;

  try {
    port = std::to_string(port_number);
    if (!loopback) {
      std::cerr << "Warning: remote debug access has no authentication or TLS; "
                   "restrict network access\n";
    }
    std::string html;
    if (!editor_path.empty()) {
      std::ifstream input(editor_path);
      if (!input) {
        std::cerr << "Cannot open editor: " << editor_path << '\n';
        return 1;
      }
      html.assign(std::istreambuf_iterator<char>(input),
                  std::istreambuf_iterator<char>());
      if (!input.eof() && input.fail()) {
        std::cerr << "Cannot read editor: " << editor_path << '\n';
        return 1;
      }
    }
    EditorHandler editor(std::move(html));
    SimulationSocket socket(origin, tree_directory, plugins);
    CivetServer server(
        std::vector<std::string>{"listening_ports", bind_address + ":" + port,
                                 "enable_directory_listing", "no"});
    server.addWebSocketHandler("/mission", socket);
    if (!editor_path.empty()) {
      server.addHandler("/mission-editor", editor);
    }
    std::signal(SIGINT, RequestExit);
    std::signal(SIGTERM, RequestExit);
    std::cout << "Simulation WebSocket listening on " << bind_address << ":"
              << port << "; allowed Origin: "
              << (origin.empty() ? "same HTTP host" : origin) << std::endl;
    while (!exit_requested) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      socket.Tick();
    }
    socket.StopSending();
    server.close();
  } catch (const std::exception& e) {
    std::cerr << "Simulation server failed: " << e.what() << '\n';
    return 1;
  }
  return 0;
}
