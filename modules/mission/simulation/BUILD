load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library", "cc_test")
load("@rules_python//python:defs.bzl", "py_test")

package(default_visibility = ["//visibility:public"])

filegroup(
    name = "mission_debug_ui",
    srcs = ["web/mission_debug.html"],
)

cc_library(
    name = "mission_debug_session",
    srcs = ["mission_debug_session.cc"],
    hdrs = ["mission_debug_session.h"],
    deps = [
        "//modules/mission:mission_component_lib",
        "//modules/mission/common:mission_context",
        "//modules/mission/proto:mission_config_cc_proto",
        "@core//cyber",
        "@wheelos_common//execution_state:flags",
        "@wheelos_common//execution_state:store",
        "@wheelos_common//modules/common/adapters:adapter_gflags",
        "@wheelos_msgs//wheelos_msgs/planning_msgs:mission_directive_cc_proto",
        "@wheelos_msgs//wheelos_msgs/planning_msgs:planning_runtime_status_cc_proto",
    ],
)

cc_binary(
    name = "mission_sim_web",
    srcs = ["mission_sim_web.cc"],
    data = [":mission_debug_ui"],
    linkstatic = False,
    deps = [
        ":mission_debug_session",
        "@behaviortree_cpp",
        "@civetweb",
        "@civetweb//:civetserver",
        "@com_github_nlohmann_json//:json",
        "@com_google_protobuf//:protobuf",
    ],
)

py_test(
    name = "mission_sim_web_test",
    size = "small",
    srcs = ["mission_sim_web_test.py"],
    args = [
        "$(location :mission_sim_web)",
        "$(location :sim_agri_plugin.so)",
        "$(location :mission_debug_ui)",
    ],
    data = [
        ":mission_sim_web",
        ":sim_agri_plugin.so",
        ":mission_debug_ui",
    ],
    legacy_create_init = False,
    python_version = "PY3",
)

cc_binary(
    name = "sim_agri_plugin.so",
    srcs = ["sim_agri_plugin.cc"],
    copts = ["-DBT_PLUGIN_EXPORT"],
    linkshared = True,
    linkstatic = False,
    deps = ["@behaviortree_cpp"],
)
