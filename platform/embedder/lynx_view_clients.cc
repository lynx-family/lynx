// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/lynx_view_clients.h"

#include <memory>
#include <optional>
#include <vector>

#include "base/include/value/table.h"
#include "core/build/gen/lynx_sub_error_code.h"
#include "core/renderer/data/template_data.h"
#include "core/runtime/lepus/json_parser.h"
#include "platform/embedder/lynx_view_host_script.h"
#include "platform/embedder/lynx_view_priv.h"

namespace lynx {
namespace embedder {
namespace {

constexpr int kLynxPipelineOriginFirstScreen = 1;
constexpr int kLynxPipelineOriginReload = 2;

}  // namespace

LynxViewClients::LynxViewClients(lynx_view_t* lynx_view)
    : lynx_view_(lynx_view) {}

void LynxViewClients::AddClient(lynx_view_client_t* client) {
  if (std::find(clients_.begin(), clients_.end(), client) == clients_.end()) {
    clients_.emplace_back(client);
    has_registered_client_ = true;
    if (!pending_errors_.empty()) {
      std::vector<base::LynxError> pending_errors;
      pending_errors.swap(pending_errors_);
      for (const auto& error : pending_errors) {
        DispatchErrorToClients(static_cast<int>(error.error_level_),
                               error.error_code_, error.error_message_,
                               error.fix_suggestion_, error.custom_info_,
                               error.is_logbox_only_, error.root_cause_);
      }
    }
  }
}

void LynxViewClients::RemoveClient(lynx_view_client_t* client) {
  clients_.erase(std::remove(clients_.begin(), clients_.end(), client),
                 clients_.end());
}

void LynxViewClients::OnIntrinsicContentSizeChanged(float width, float height) {
  for (auto* client : clients_) {
    if (client->on_intrinsic_content_size_changed) {
      client->on_intrinsic_content_size_changed(client, width, height);
    }
  }
}

void LynxViewClients::OnLoaded(const std::string& url) {
  NotifyEmbedderHostScriptViewLifecycle(lynx_view_, "loadSuccess");
  for (auto& client : clients_) {
    if (client->on_load_success) {
      client->on_load_success(client);
    }
  }
}

void LynxViewClients::OnRuntimeReady() {
  for (auto& client : clients_) {
    if (client->on_runtime_ready) {
      client->on_runtime_ready(client);
    }
  }
}

void LynxViewClients::OnDataUpdated() {
  NotifyEmbedderHostScriptViewLifecycle(lynx_view_, "dataUpdated");
  for (auto& client : clients_) {
    if (client->on_data_updated) {
      client->on_data_updated(client);
    }
  }
}

void LynxViewClients::OnPageChanged(bool is_first_screen) {
  NotifyEmbedderHostScriptViewLifecycle(
      lynx_view_, is_first_screen ? "firstScreen" : "pageUpdate");
  for (auto& client : clients_) {
    if (is_first_screen) {
      if (client->on_first_screen) {
        client->on_first_screen(client);
      }
    } else {
      if (client->on_page_updated) {
        client->on_page_updated(client);
      }
    }
  }
}

void LynxViewClients::OnFirstLoadPerfReady(
    const std::unordered_map<int32_t, double>& perf,
    const std::unordered_map<int32_t, std::string>& perf_timing) {}

void LynxViewClients::OnUpdatePerfReady(
    const std::unordered_map<int32_t, double>& perf,
    const std::unordered_map<int32_t, std::string>& perf_timing) {}

void LynxViewClients::OnErrorOccurred(
    int level, int32_t error_code, const std::string& message,
    const std::string& fix_suggestion,
    const std::unordered_map<std::string, std::string>& custom_info,
    bool is_logbox_only, const std::string& root_cause) {
  if (!is_logbox_only) {
    NotifyEmbedderHostScriptViewLifecycle(lynx_view_, "error", error_code,
                                          message);
  }
  // Creation can fail before the host has a view to attach a client to.
  // Retain errors in arrival order until the first client is registered.
  if (!has_registered_client_) {
    auto& error = pending_errors_.emplace_back(
        error_code, message, fix_suggestion,
        static_cast<base::LynxErrorLevel>(level), is_logbox_only);
    error.custom_info_ = custom_info;
    error.root_cause_ = root_cause;
    return;
  }
  DispatchErrorToClients(level, error_code, message, fix_suggestion,
                         custom_info, is_logbox_only, root_cause);
}

void LynxViewClients::DispatchErrorToClients(
    int level, int32_t error_code, const std::string& message,
    const std::string& fix_suggestion,
    const std::unordered_map<std::string, std::string>& custom_info,
    bool is_logbox_only, const std::string& root_cause) {
  std::optional<lepus::Value> custom_fields;
  std::shared_ptr<error::MetaData> metadata;
  std::vector<int32_t> consumers;
  lynx_error_t error_info{};
  for (auto* client : clients_) {
    if (client->on_received_error_v2) {
      if (!is_logbox_only) {
        if (!custom_fields) {
          custom_fields.emplace(lepus::Dictionary::Create());
          for (const auto& entry : custom_info) {
            custom_fields->SetProperty(entry.first, lepus::Value(entry.second));
          }
          metadata = error::GetMetaData(error_code);
          auto category_code = error_code;
          auto final_level = level;
          const auto* suggestion = &fix_suggestion;
          if (metadata) {
            category_code = error_code / 100;
            const auto metadata_level = static_cast<int32_t>(metadata->level_);
            if (metadata_level >= static_cast<int32_t>(error::Level::FATAL) &&
                metadata_level <= static_cast<int32_t>(error::Level::WARN)) {
              final_level = metadata_level;
            }
            if (!metadata->fix_suggestion_.empty()) {
              suggestion = &metadata->fix_suggestion_;
            }
            consumers.reserve(metadata->consumer_.size());
            for (auto consumer : metadata->consumer_) {
              consumers.push_back(static_cast<int32_t>(consumer));
            }
          }
          error_info = {
              sizeof(lynx_error_t),
              category_code,
              error_code,
              final_level,
              -1,
              message.c_str(),
              message.size(),
              suggestion->c_str(),
              suggestion->size(),
              root_cause.c_str(),
              root_cause.size(),
              &custom_fields->value(),
              consumers.data(),
              consumers.size(),
          };
        }
        client->on_received_error_v2(client, &error_info);
      }
    } else if (client->on_received_error) {
      client->on_received_error(client, error_code, message.c_str());
    }
  }
}

void LynxViewClients::OnModuleMethodInvoked(const std::string& module,
                                            const std::string& method,
                                            int32_t code) {
  for (auto* client : clients_) {
    if (client->on_module_method_invoked) {
      client->on_module_method_invoked(client, module.c_str(), method.c_str(),
                                       code);
    }
  }
}

void LynxViewClients::OnThemeUpdatedByJs(
    const std::unordered_map<std::string, std::string>& theme) {}

void LynxViewClients::OnLoadTemplate(
    const std::string& url, const std::vector<uint8_t>& source,
    const std::shared_ptr<tasm::TemplateData>& data) {
  OnTemplateLoadStart(url);
}

void LynxViewClients::OnTemplateLoadStart(const std::string& url) {
  started_template_url_ = url;
  DispatchPageStart(url, kLynxPipelineOriginFirstScreen);
}

void LynxViewClients::OnTemplateReloadStart() {
  // A callback can start a different template on this view.
  const auto url = started_template_url_;
  if (url) {
    DispatchPageStart(*url, kLynxPipelineOriginReload);
  }
}

void LynxViewClients::DispatchPageStart(const std::string& url, int origin) {
  for (auto* client : clients_) {
    if (client->on_page_start_v2) {
      client->on_page_start_v2(client, url.c_str(), origin);
    } else if (origin == kLynxPipelineOriginFirstScreen &&
               client->on_page_start) {
      client->on_page_start(client, url.c_str());
    }
  }
}

void LynxViewClients::OnReloadTemplate(
    const std::string& url, const std::vector<uint8_t>& source,
    const std::shared_ptr<tasm::TemplateData>& data) {
  started_template_url_.reset();
  auto& ui_renderer = lynx_view_->lynx_ui_renderer;
  auto& template_renderer = lynx_view_->lynx_template_renderer;
  // Clone global props while the old runtime is still alive.
  auto global_props =
      lynx_view_->global_props
          ? std::make_shared<tasm::TemplateData>(
                tasm::TemplateData::DeepClone(*lynx_view_->global_props))
          : nullptr;
  // Keep the cached global props valid for subsequent reloads.
  lynx_view_->global_props = global_props;
  // Reset ui renderer
  ui_renderer->Reset();
  // Reset template renderer
  template_renderer->Reset(true);
  if (lynx_view_->global_props) {
    // Update global props if available
    template_renderer->UpdateGlobalProps(lynx_view_->global_props->GetValue());
  }
  // Load template
  if (!source.empty()) {
    std::shared_ptr<tasm::PipelineOptions> pipeline_options = nullptr;
    template_renderer->LoadTemplate(url, source, pipeline_options, data);
  } else {
    template_renderer->LoadTemplateFromURL(url, data);
  }
  // Update screen metrics & viewport
  auto& settings = template_renderer->GetSettings();
  lynx_view_update_screen_metrics(lynx_view_, settings.screen_size.cx,
                                  settings.screen_size.cy,
                                  settings.device_pixel_ratio);
  if (settings.has_viewport) {
    lynx_view_set_viewport(
        lynx_view_, ui_renderer->GetWidth(), settings.viewport_width_mode,
        ui_renderer->GetHeight(), settings.viewport_height_mode);
  }
}

void LynxViewClients::OnLoadTemplateBundle(
    const std::string& url, const tasm::LynxTemplateBundle& template_bundle,
    const std::shared_ptr<tasm::TemplateData>& data) {
  OnTemplateLoadStart(url);
}

void LynxViewClients::OnLoadScriptAsync(const std::string& url,
                                        const std::string& source) {}

void LynxViewClients::OnPageConfigDecoded(
    const std::shared_ptr<tasm::PageConfig>& config) {}

void LynxViewClients::OnTimingSetup(const lepus::Value& timing_info) {
  if (clients_.empty()) {
    return;
  }
  std::string timing_info_str =
      lepus::lepusValueToString(timing_info, false, true);
  for (auto* client : clients_) {
    if (client->on_timing_setup) {
      client->on_timing_setup(client, timing_info_str.c_str());
    }
  }
}

void LynxViewClients::OnTimingUpdate(const lepus::Value& timing_info,
                                     const lepus::Value& update_timing,
                                     const std::string& update_flag) {
  if (clients_.empty()) {
    return;
  }
  std::string timing_info_str =
      lepus::lepusValueToString(timing_info, false, true);
  std::string update_timing_str =
      lepus::lepusValueToString(update_timing, false, true);
  for (auto* client : clients_) {
    if (client->on_timing_update) {
      client->on_timing_update(client, timing_info_str.c_str(),
                               update_timing_str.c_str(), update_flag.c_str());
    }
  }
}

void LynxViewClients::OnPerformanceEntry(const lepus::Value& entry) {
  for (auto* client : clients_) {
    if (client->on_performance_event) {
      client->on_performance_event(client, &entry.value());
    }
  }
}

void LynxViewClients::OnTemplateBundleReady(
    const tasm::LynxTemplateBundle& bundle) {}

void LynxViewClients::OnFrameTiming(int64_t frame_start_time_in_ns,
                                    int64_t frame_finish_time_in_ns) {
  for (auto* client : clients_) {
    if (client->on_frame_timing) {
      client->on_frame_timing(client, frame_start_time_in_ns,
                              frame_finish_time_in_ns);
    }
  }
}

}  // namespace embedder
}  // namespace lynx
