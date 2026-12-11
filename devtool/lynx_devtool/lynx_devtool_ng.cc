// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
// cspell:ignore lynxsetting lynxnativemodule hsr
#include "devtool/lynx_devtool/lynx_devtool_ng.h"

#include "core/devtool_wrapper/devtool_pool.h"
#include "core/services/recorder/record_payload.h"
#include "core/shell/lynx_shell.h"
#include "devtool/base_devtool/native/public/abstract_devtool.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_animation_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_bts_coverage_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_component_agent.h"
#if ENABLE_CLAY_INSPECTOR
#include "devtool/lynx_devtool/agent/domain_agent/inspector_compositing_agent.h"
#endif
#include "devtool/lynx_devtool/agent/domain_agent/inspector_css_agent_ng.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_debugger_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_dom_agent_ng.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_global_props_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_heap_profiler_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_hsr_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_input_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_io_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_layer_tree_agent_ng.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_log_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_lynx_agent_ng.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_lynx_native_module_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_lynx_setting_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_memory_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_network_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_overlay_agent_ng.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_page_agent_ng.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_performance_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_profiler_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_runtime_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_template_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_testbench_recorder_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_testbench_replay_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_tracing_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_ui_tree_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_white_board_agent.h"
#include "devtool/lynx_devtool/agent/domain_agent/system_info_agent.h"
#include "devtool/lynx_devtool/agent/global_devtool_platform_facade.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator.h"
#include "devtool/lynx_devtool/message_handler/fetch_debug_info_handler.h"
#include "devtool/lynx_devtool/message_handler/stop_at_entry_handler.h"

#if ((!OS_ANDROID && !OS_HARMONY) || defined(ENABLE_HEADLESS))
#include "devtool/lynx_devtool/js_debug/helper/js_debug_helper.h"
#include "devtool/lynx_devtool/js_debug/js/quickjs/proxy/js_debug_proxy_quickjs.h"
#include "devtool/lynx_devtool/js_debug/lepus/proxy/js_debug_proxy_lepus.h"
#if defined(JS_ENGINE_TYPE) && JS_ENGINE_TYPE == 0
#include "devtool/lynx_devtool/js_debug/js/v8/proxy/js_debug_proxy_v8.h"
#endif
#endif

namespace lynx {
namespace devtool {
static constexpr char kDomainKeyPrefix[] = "enable_cdp_domain_";
static constexpr char kBtsCoverageDomainKey[] =
    "enable_cdp_domain_bts_coverage";
static constexpr char kTypeGetStopAtEntry[] = "GetStopAtEntry";
static constexpr char kTypeSetStopAtEntry[] = "SetStopAtEntry";
static constexpr char kTypeGetFetchDebugInfo[] = "GetFetchDebugInfo";
static constexpr char kTypeSetFetchDebugInfo[] = "SetFetchDebugInfo";

LynxDevToolNG::LynxDevToolNG(bool debuggable)
    : devtool_mediator_(std::make_shared<LynxDevToolMediator>()) {
  static std::once_flag flag;
  std::call_once(flag, [] {
    auto& global_dispatcher =
        lynx::devtool::AbstractDevTool::GetGlobalMessageDispatcherInstance();

    tasm::recorder::SetRecordPayloadCallback(
        GlobalDevToolPlatformFacade::SendRecordPayload);

    global_dispatcher.RegisterAgent("HSR",
                                    std::make_unique<InspectorHSRAgent>());

    // Hosts can enable DevTool after this one-time registration.
    RegisterGlobalDomainAgents(global_dispatcher, kBtsCoverageDomainKey);

    if (lynx::tasm::LynxEnv::GetInstance().IsDevToolEnabled() ||
        lynx::tasm::LynxEnv::GetInstance().IsDebugModeEnabled()) {
      RegisterGlobalDomainAgents(global_dispatcher);
    }

    global_dispatcher.RegisterMessageHandler(
        kTypeGetStopAtEntry, std::make_unique<StopAtEntryHandler>());
    global_dispatcher.RegisterMessageHandler(
        kTypeSetStopAtEntry, std::make_unique<StopAtEntryHandler>());
    global_dispatcher.RegisterMessageHandler(
        kTypeGetFetchDebugInfo, std::make_unique<FetchDebugInfoHandler>());
    global_dispatcher.RegisterMessageHandler(
        kTypeSetFetchDebugInfo, std::make_unique<FetchDebugInfoHandler>());

#if ((!OS_ANDROID && !OS_HARMONY) || defined(ENABLE_HEADLESS))
    auto quickjs_proxy = std::make_unique<JSDebugProxyQuickJS>();
    JSDebugHelper::GetInstance()->SetQuickJSProxy(std::move(quickjs_proxy));
    auto lepus_proxy = std::make_unique<JSDebugProxyLepus>();
    JSDebugHelper::GetInstance()->SetLepusProxy(std::move(lepus_proxy));
#if defined(JS_ENGINE_TYPE) && JS_ENGINE_TYPE == 0
    auto v8_proxy = std::make_unique<JSDebugProxyV8>();
    JSDebugHelper::GetInstance()->SetV8Proxy(std::move(v8_proxy));
#endif
#endif
  });
  if (lynx::tasm::LynxEnv::GetInstance().IsDevToolEnabled() ||
      lynx::tasm::LynxEnv::GetInstance().IsDebugModeEnabled()) {
    RegisterInstanceDomainAgents();
  } else if (debuggable) {
    std::unordered_set<std::string> activated_domains =
        lynx::tasm::LynxEnv::GetInstance().GetActivatedCDPDomains();
    for (const auto& domain : activated_domains) {
      RegisterInstanceDomainAgents(domain);
    }
  }
}

LynxDevToolNG::~LynxDevToolNG() { devtool_mediator_->Destroy(); }

#if ENABLE_CLAY_INSPECTOR
void LynxDevToolNG::Detach() {
  AbstractDevTool::Detach();
  devtool_mediator_->EndCompositingInspection();
}
#endif

int32_t LynxDevToolNG::Attach(const std::string& url) {
  int32_t session_id = AbstractDevTool::Attach(url);
  devtool_mediator_->OnAttached();
  return session_id;
}

void LynxDevToolNG::RegisterGlobalDomainAgents(
    DevToolMessageDispatcher& global_dispatcher) {
  global_dispatcher.RegisterAgent("Tracing",
                                  std::make_unique<InspectorTracingAgent>());
  global_dispatcher.RegisterAgent(
      "Recording", std::make_unique<InspectorTestBenchRecorderAgent>());
  global_dispatcher.RegisterAgent(
      "Replay", std::make_unique<InspectorTestBenchReplayAgent>());
  global_dispatcher.RegisterAgent("IO", std::make_unique<InspectorIOAgent>());
  global_dispatcher.RegisterAgent("Memory",
                                  std::make_unique<InspectorMemoryAgent>());
  global_dispatcher.RegisterAgent("SystemInfo",
                                  std::make_unique<SystemInfoAgent>());
  global_dispatcher.RegisterAgent("Component",
                                  std::make_unique<InspectorComponentAgent>());
  global_dispatcher.RegisterAgent(
      "LynxSetting", std::make_unique<InspectorLynxSettingAgent>());
}

void LynxDevToolNG::RegisterGlobalDomainAgents(
    DevToolMessageDispatcher& global_dispatcher,
    const std::string& domain_key) {
  if (domain_key == kBtsCoverageDomainKey) {
#if ENABLE_INSPECTOR
    global_dispatcher.RegisterAgent(
        "BtsCoverage", std::make_unique<InspectorBtsCoverageAgent>());
#endif  // ENABLE_INSPECTOR
    return;
  }

  std::string domain_key_prefix(kDomainKeyPrefix);
  if (!domain_key.compare(domain_key_prefix + "tracing")) {
    global_dispatcher.RegisterAgent("Tracing",
                                    std::make_unique<InspectorTracingAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "recording")) {
    global_dispatcher.RegisterAgent(
        "Recording", std::make_unique<InspectorTestBenchRecorderAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "replay")) {
    global_dispatcher.RegisterAgent(
        "Replay", std::make_unique<InspectorTestBenchReplayAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "io")) {
    global_dispatcher.RegisterAgent("IO", std::make_unique<InspectorIOAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "memory")) {
    global_dispatcher.RegisterAgent("Memory",
                                    std::make_unique<InspectorMemoryAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "systeminfo")) {
    global_dispatcher.RegisterAgent("SystemInfo",
                                    std::make_unique<SystemInfoAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "component")) {
    global_dispatcher.RegisterAgent(
        "Component", std::make_unique<InspectorComponentAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "lynxsetting")) {
    global_dispatcher.RegisterAgent(
        "LynxSetting", std::make_unique<InspectorLynxSettingAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "hsr")) {
    global_dispatcher.RegisterAgent("HSR",
                                    std::make_unique<InspectorHSRAgent>());
  }
}

void LynxDevToolNG::RegisterInstanceDomainAgents() {
  RegisterAgent("Inspector",
                std::make_unique<InspectorAgent>(devtool_mediator_));
  RegisterAgent("CSS",
                std::make_unique<InspectorCSSAgentNG>(devtool_mediator_));
  RegisterAgent("Debugger",
                std::make_unique<InspectorDebuggerAgent>(devtool_mediator_));
  RegisterAgent("DOM",
                std::make_unique<InspectorDOMAgentNG>(devtool_mediator_));
  RegisterAgent("Overlay",
                std::make_unique<InspectorOverlayAgentNG>(devtool_mediator_));
  RegisterAgent("Input",
                std::make_unique<InspectorInputAgent>(devtool_mediator_));
  RegisterAgent("Log", std::make_unique<InspectorLogAgent>(devtool_mediator_));
  RegisterAgent(
      "LynxNativeModule",
      std::make_unique<InspectorLynxNativeModuleAgent>(devtool_mediator_));
  RegisterAgent("Page",
                std::make_unique<InspectorPageAgentNG>(devtool_mediator_));
  RegisterAgent("Runtime",
                std::make_unique<InspectorRuntimeAgent>(devtool_mediator_));
  RegisterAgent("Tracing", std::make_unique<InspectorTracingAgent>());
  RegisterAgent("Recording",
                std::make_unique<InspectorTestBenchRecorderAgent>());
  RegisterAgent("Replay", std::make_unique<InspectorTestBenchReplayAgent>());
  RegisterAgent("IO", std::make_unique<InspectorIOAgent>());
  RegisterAgent("HeapProfiler", std::make_unique<InspectorHeapProfilerAgent>(
                                    devtool_mediator_));
  RegisterAgent("Performance",
                std::make_unique<InspectorPerformanceAgent>(devtool_mediator_));
  RegisterAgent("Memory", std::make_unique<InspectorMemoryAgent>());
  RegisterAgent("Network",
                std::make_unique<InspectorNetworkAgent>(devtool_mediator_));
  RegisterAgent("SystemInfo", std::make_unique<SystemInfoAgent>());
  RegisterAgent("Lynx",
                std::make_unique<InspectorLynxAgentNG>(devtool_mediator_));
  RegisterAgent("Template",
                std::make_unique<InspectorTemplateAgent>(devtool_mediator_));
  RegisterAgent("Profiler",
                std::make_unique<InspectorProfilerAgent>(devtool_mediator_));
  RegisterAgent("Component", std::make_unique<InspectorComponentAgent>());
#if ENABLE_CLAY_INSPECTOR
  RegisterAgent("Compositing",
                std::make_unique<InspectorCompositingAgent>(devtool_mediator_));
#endif

  RegisterAgent("LayerTree",
                std::make_unique<InspectorLayerTreeAgentNG>(devtool_mediator_));
  RegisterAgent("Animation",
                std::make_unique<InspectorAnimationAgent>(devtool_mediator_));
  RegisterAgent("UITree",
                std::make_unique<InspectorUITreeAgent>(devtool_mediator_));
  RegisterAgent("GlobalProps",
                std::make_unique<InspectorGlobalPropsAgent>(devtool_mediator_));
  RegisterAgent("WhiteBoard",
                std::make_unique<InspectorWhiteBoardAgent>(devtool_mediator_));
}

void LynxDevToolNG::RegisterInstanceDomainAgents(
    const std::string& domain_key) {
  std::string domain_key_prefix(kDomainKeyPrefix);
  if (!domain_key.compare(domain_key_prefix + "dom")) {
    RegisterAgent("DOM",
                  std::make_unique<InspectorDOMAgentNG>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "css")) {
    RegisterAgent("CSS",
                  std::make_unique<InspectorCSSAgentNG>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "page")) {
    RegisterAgent("Page",
                  std::make_unique<InspectorPageAgentNG>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "inspector")) {
    RegisterAgent("Inspector",
                  std::make_unique<InspectorAgent>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "debugger")) {
    RegisterAgent("Debugger",
                  std::make_unique<InspectorDebuggerAgent>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "overlay")) {
    RegisterAgent("Overlay",
                  std::make_unique<InspectorOverlayAgentNG>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "input")) {
    RegisterAgent("Input",
                  std::make_unique<InspectorInputAgent>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "log")) {
    RegisterAgent("Log",
                  std::make_unique<InspectorLogAgent>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "lynxnativemodule")) {
    RegisterAgent(
        "LynxNativeModule",
        std::make_unique<InspectorLynxNativeModuleAgent>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "runtime")) {
    RegisterAgent("Runtime",
                  std::make_unique<InspectorRuntimeAgent>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "tracing")) {
    RegisterAgent("Tracing", std::make_unique<InspectorTracingAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "recording")) {
    RegisterAgent("Recording",
                  std::make_unique<InspectorTestBenchRecorderAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "replay")) {
    RegisterAgent("Replay", std::make_unique<InspectorTestBenchReplayAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "io")) {
    RegisterAgent("IO", std::make_unique<InspectorIOAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "memory")) {
    RegisterAgent("Memory", std::make_unique<InspectorMemoryAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "network")) {
    RegisterAgent("Network",
                  std::make_unique<InspectorNetworkAgent>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "heapprofiler")) {
    RegisterAgent("HeapProfiler", std::make_unique<InspectorHeapProfilerAgent>(
                                      devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "performance")) {
    RegisterAgent("Performance", std::make_unique<InspectorPerformanceAgent>(
                                     devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "systeminfo")) {
    RegisterAgent("SystemInfo", std::make_unique<SystemInfoAgent>());
  } else if (!domain_key.compare(domain_key_prefix + "lynx")) {
    RegisterAgent("Lynx",
                  std::make_unique<InspectorLynxAgentNG>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "template")) {
    RegisterAgent("Template",
                  std::make_unique<InspectorTemplateAgent>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "profiler")) {
    RegisterAgent("Profiler",
                  std::make_unique<InspectorProfilerAgent>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "component")) {
    RegisterAgent("Component", std::make_unique<InspectorComponentAgent>());
#if ENABLE_CLAY_INSPECTOR
  } else if (!domain_key.compare(domain_key_prefix + "compositing")) {
    RegisterAgent("Compositing", std::make_unique<InspectorCompositingAgent>(
                                     devtool_mediator_));
#endif

  } else if (!domain_key.compare(domain_key_prefix + "layertree")) {
    RegisterAgent("LayerTree", std::make_unique<InspectorLayerTreeAgentNG>(
                                   devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "globalprops")) {
    RegisterAgent("GlobalProps", std::make_unique<InspectorGlobalPropsAgent>(
                                     devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "animation")) {
    RegisterAgent("Animation",
                  std::make_unique<InspectorAnimationAgent>(devtool_mediator_));
  } else if (!domain_key.compare(domain_key_prefix + "whiteboard")) {
    RegisterAgent("WhiteBoard", std::make_unique<InspectorWhiteBoardAgent>(
                                    devtool_mediator_));
  }
}

void LynxDevToolNG::OnTasmCreated(intptr_t shell_ptr) {
  auto* shell = reinterpret_cast<lynx::shell::LynxShell*>(shell_ptr);
  devtool_mediator_->Init(shell, shared_from_this());
}

void LynxDevToolNG::SendMessageToDebugPlatform(const std::string& type,
                                               const std::string& message) {
  GetCurrentSender()->SendMessage(type, message);
}

void LynxDevToolNG::SetDevToolPlatformFacade(
    const std::shared_ptr<DevToolPlatformFacade>& platform_facade) {
  devtool_mediator_->SetDevToolPlatformFacade(platform_facade);
  platform_facade->InitWithDevToolMediator(devtool_mediator_);
}

void LynxDevToolNG::AddCDPEventListener(
    const std::string& name, const std::shared_ptr<MessageSender>& listener) {
  devtool_mediator_->AddCDPEventListener(name, listener);
}

void LynxDevToolNG::RemoveCDPEventListener(const std::string& name) {
  devtool_mediator_->RemoveCDPEventListener(name);
}

std::shared_ptr<MessageSender> LynxDevToolNG::GetMessageSender() const {
  return GetCurrentSender();
}

std::shared_ptr<lynx::runtime::js::InspectorRuntimeObserverNG>
LynxDevToolNG::OnBackgroundRuntimeCreated(
    const std::string& group_thread_name) {
  return devtool_mediator_->InitWhenBackgroundRuntimeCreated(
      group_thread_name, shared_from_this());
}

void LynxDevToolNG::OnMTSRuntimeCreated(intptr_t devtool_pool_ptr) {
  auto* devtool_pool = reinterpret_cast<DevToolPool*>(devtool_pool_ptr);
  devtool_mediator_->InitWhenMTSRuntimeCreated(devtool_pool,
                                               shared_from_this());
}

void LynxDevToolNG::SetTag(const std::string& tag) {
  devtool_mediator_->SetTag(tag);
}

}  // namespace devtool

}  // namespace lynx
