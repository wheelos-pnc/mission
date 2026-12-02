// Copyright 2026 WheelOS All Rights Reserved.
// Licensed under the Apache License, Version 2.0.

#pragma once

#include <memory>
#include <string>

#include "behaviortree_cpp/behavior_tree.h"

namespace apollo::mission {

struct RequestEvidence {
  bool durable = false;
  bool accepted = false;
};

class RequestEvidenceReader {
 public:
  virtual ~RequestEvidenceReader() = default;
  virtual bool Read(const std::string& client_epoch,
                    const std::string& request_id,
                    RequestEvidence* evidence) = 0;
};

enum class RequestEvidenceKind { kCommitted, kAccepted };

class RequestEvidenceGate : public BT::ConditionNode {
 public:
  RequestEvidenceGate(const std::string& name, const BT::NodeConfig& config,
                      RequestEvidenceKind kind);
  RequestEvidenceGate(const std::string& name, const BT::NodeConfig& config,
                      RequestEvidenceKind kind,
                      std::shared_ptr<RequestEvidenceReader> reader);

  static BT::PortsList providedPorts() {
    return {BT::InputPort<std::string>("client_epoch"),
            BT::InputPort<std::string>("request_id")};
  }

  BT::NodeStatus tick() override;

 private:
  RequestEvidenceKind kind_;
  std::shared_ptr<RequestEvidenceReader> reader_;
};

}  // namespace apollo::mission
