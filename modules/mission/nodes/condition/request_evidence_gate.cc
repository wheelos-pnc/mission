// Copyright 2026 WheelOS All Rights Reserved.
// Licensed under the Apache License, Version 2.0.

#include "modules/mission/nodes/condition/request_evidence_gate.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#include "cyber/common/log.h"
#include "modules/mission/common/mission_context.h"

namespace apollo::mission {
namespace {

class MissionRequestEvidenceReader : public RequestEvidenceReader {
 public:
  bool Read(const std::string& client_epoch, const std::string& request_id,
            RequestEvidence* evidence) override {
    MissionRequestIdentity identity;
    identity.set_client_epoch(client_epoch);
    identity.set_request_id(request_id);
    MissionRequestResult result;
    if (!MissionContext::Instance()->GetMissionRequestResult(identity,
                                                             &result) ||
        !result.has_identity() ||
        result.identity().client_epoch() != client_epoch ||
        result.identity().request_id() != request_id) {
      return false;
    }
    evidence->durable =
        result.has_durably_committed() && result.durably_committed() &&
        result.has_commit_sequence() && result.commit_sequence() > 0;
    evidence->accepted = evidence->durable && result.has_outcome() &&
                         result.outcome() == MISSION_REQUEST_ACCEPTED;
    return true;
  }
};

}  // namespace

RequestEvidenceGate::RequestEvidenceGate(const std::string& name,
                                         const BT::NodeConfig& config,
                                         RequestEvidenceKind kind)
    : BT::ConditionNode(name, config), kind_(kind) {
  reader_ = std::make_shared<MissionRequestEvidenceReader>();
}

RequestEvidenceGate::RequestEvidenceGate(
    const std::string& name, const BT::NodeConfig& config,
    RequestEvidenceKind kind, std::shared_ptr<RequestEvidenceReader> reader)
    : BT::ConditionNode(name, config), kind_(kind), reader_(std::move(reader)) {
  if (!reader_) {
    throw std::invalid_argument("Request evidence reader is required");
  }
}

BT::NodeStatus RequestEvidenceGate::tick() {
  std::string client_epoch;
  std::string request_id;
  if (!getInput("client_epoch", client_epoch) || client_epoch.empty() ||
      !getInput("request_id", request_id) || request_id.empty()) {
    AERROR << "Request evidence gate requires client_epoch and request_id";
    return BT::NodeStatus::FAILURE;
  }
  RequestEvidence evidence;
  if (!reader_->Read(client_epoch, request_id, &evidence)) {
    AERROR << "Request evidence is unavailable for the requested identity";
    return BT::NodeStatus::FAILURE;
  }
  const bool matches = kind_ == RequestEvidenceKind::kCommitted
                           ? evidence.durable
                           : evidence.durable && evidence.accepted;
  return matches ? BT::NodeStatus::SUCCESS : BT::NodeStatus::FAILURE;
}

}  // namespace apollo::mission
