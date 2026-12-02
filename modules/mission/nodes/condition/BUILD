load("@rules_cc//cc:defs.bzl", "cc_library")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "condition",
    deps = [
        ":check_battery",
        ":request_evidence_gate",
    ],
)

cc_library(
    name = "request_evidence_gate",
    srcs = ["request_evidence_gate.cc"],
    hdrs = ["request_evidence_gate.h"],
    deps = [
        "//modules/mission/common:mission_context",
        "@behaviortree_cpp",
        "@core//cyber",
    ],
)

cc_library(
    name = "check_battery",
    srcs = ["check_battery.cc"],
    hdrs = ["check_battery.h"],
    deps = [
        "//modules/mission/common:mission_context",
        "@behaviortree_cpp",
        "@core//cyber",
    ],
)
