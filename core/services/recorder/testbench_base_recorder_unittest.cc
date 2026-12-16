// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <sstream>
#include <thread>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

#define private public
#include "core/services/recorder/testbench_base_recorder.h"
#undef private
#include <mutex>

#include "base/include/application_directory.h"
#include "core/services/recorder/fixture_writer.h"
#include "testing/utils/make_js_runtime.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/modp_b64/modp_b64.h"
#include "third_party/zlib/zlib.h"

namespace lynx {
namespace tasm {
namespace recorder {

extern thread_local rapidjson::Document dumped_document;

void wait(fml::Thread& thread) {
  std::condition_variable condition;
  std::mutex local_mutex;
  std::unique_lock<std::mutex> lock(local_mutex);
  thread.GetTaskRunner()->PostTask([&condition, &local_mutex]() {
    std::unique_lock<std::mutex> lock(local_mutex);
    condition.notify_one();
  });
  condition.wait(lock);
}

namespace {

// Reverses CompressToBase64String's encode half (base64 -> compressed bytes).
std::string DecodeBase64(const std::string& input) {
  std::string out(lynx_modp_b64_decode_len(input.size()), '\0');
  const size_t decoded_len = lynx_modp_b64_decode(
      &out[0], input.c_str(), static_cast<int>(input.size()));
  if (decoded_len == MODP_B64_ERROR) {
    return "";
  }
  out.resize(decoded_len);
  return out;
}

// Reverses CompressToBase64String's compress half (zlib wrapper stream).
// Grows the output buffer until the payload fits.
std::string ZlibDecompress(const std::string& compressed) {
  if (compressed.empty()) {
    return "";
  }
  std::string out(compressed.size() * 8 + 1024, '\0');
  for (int attempt = 0; attempt < 8; ++attempt) {
    uLongf dest_len = static_cast<uLongf>(out.size());
    const int ret =
        uncompress(reinterpret_cast<Bytef*>(&out[0]), &dest_len,
                   reinterpret_cast<const Bytef*>(compressed.data()),
                   static_cast<uLong>(compressed.size()));
    if (ret == Z_OK) {
      out.resize(dest_len);
      return out;
    }
    if (ret != Z_BUF_ERROR) {
      return "";
    }
    out.resize(out.size() * 4);
  }
  return "";
}

int64_t NowMillis() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string ReadFileContent(const std::string& path) {
  std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
}

class RecorderDirectoryTest : public ::testing::Test {
 protected:
  void SetUp() override {
    wait(ark_.thread_);
    ark_.ResetForTesting();
    previous_directory_ = base::GetApplicationDataDirectory();
    previous_path_ = ark_.file_path_;
    ark_.SetRecorderPath("");
    directory_ =
        (std::filesystem::temp_directory_path() /
         std::filesystem::u8path(u8"lynx recorder \u5e94\u7528 \U0001f680"))
            .u8string();
    std::filesystem::remove_all(std::filesystem::u8path(directory_));
    std::filesystem::create_directories(std::filesystem::u8path(directory_));
    base::SetApplicationDataDirectory(directory_);
  }

  void TearDown() override {
    wait(ark_.thread_);
    ark_.ResetForTesting();
    ark_.SetRecorderPath(previous_path_);
    base::SetApplicationDataDirectory(previous_directory_);
    std::filesystem::remove_all(std::filesystem::u8path(directory_));
  }

  std::vector<std::string> FinishRecording(
      const std::vector<int64_t>& expected_sessions) {
    std::vector<std::string> files;
    std::vector<int64_t> sessions;
    ark_.EndRecord(
        [&](std::vector<std::string>& paths, std::vector<int64_t>& ids) {
          files = paths;
          sessions = ids;
        });
    wait(ark_.thread_);
    EXPECT_EQ(sessions, expected_sessions);
    return files;
  }

  TestBenchBaseRecorder& ark_ = TestBenchBaseRecorder::GetInstance();
  std::string directory_;
  std::string previous_directory_;
  std::string previous_path_;
};

}  // namespace

TEST(TestBenchBaseRecorder, RecordScripts) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  int64_t record_id = 1;
  ark.ResetForTesting();
  ark.is_recording_ = false;

  std::string url = "url";
  std::string content = "content";
  ark.RecordScripts(url.c_str(), content.c_str(), record_id);
  wait(ark.thread_);

  ASSERT_EQ(ark.script_cache_.count(record_id), 1);
  ASSERT_EQ(ark.script_cache_[record_id].count(url), 1);
  EXPECT_STREQ(ark.script_cache_[record_id][url].c_str(),
               "eJxLzs8rSc0rAQALywL8");

  // Scripts loaded before recording starts are copied into the new record.
  ark.StartRecord();
  rapidjson::Value& scripts_table = ark.GetRecordedFile(record_id)[kScripts];
  ASSERT_TRUE(scripts_table.IsObject());
  EXPECT_EQ(scripts_table.MemberCount(), 1);
  ASSERT_TRUE(scripts_table.HasMember(url));
  EXPECT_STREQ((scripts_table[url]).GetString(), "eJxLzs8rSc0rAQALywL8");

  ark.is_recording_ = false;
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, RecordScriptsPreservesBinaryData) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  constexpr int64_t record_id = 2;
  ark.ResetForTesting();
  ark.is_recording_ = false;

  const std::string content("abc\0def", 7);
  ark.RecordScripts("binary-script", content, record_id);
  wait(ark.thread_);

  ASSERT_EQ(ark.script_cache_.count(record_id), 1);
  EXPECT_EQ(ark.script_cache_[record_id]["binary-script"],
            "eJxLTEpmSElNAwAJRQJW");
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, RejectsExternalScriptBeforeRecordingStarts) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  constexpr int64_t record_id = 3;
  ark.ResetForTesting();
  ark.is_recording_ = false;

  ark.RecordExternalScript("app-service.js", "external source");
  wait(ark.thread_);

  ASSERT_EQ(ark.external_script_cache_.count("app-service.js"), 0);
  ark.StartRecord();
  rapidjson::Value& scripts = ark.GetRecordedFile(record_id)[kScripts];
  ASSERT_TRUE(scripts.IsObject());
  ASSERT_FALSE(scripts.HasMember("app-service.js"));

  ark.is_recording_ = false;
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, ExternalScriptIsClearedAfterRecordingSession) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  constexpr int64_t first_record_id = 31;
  constexpr int64_t second_record_id = 32;
  ark.ResetForTesting();
  ark.SetRecorderPath("/tmp");

  ark.StartRecord();
  ark.RecordExternalScript("lynx-main-thread.js", "main thread source");
  wait(ark.thread_);

  ASSERT_TRUE(ark.GetRecordedFile(first_record_id)[kScripts].HasMember(
      "lynx-main-thread.js"));

  std::atomic_bool completed{false};
  ark.EndRecord(base::MoveOnlyClosure<void, std::vector<std::string>&,
                                      std::vector<int64_t>&>(
      [&completed](std::vector<std::string>&, std::vector<int64_t>&) {
        completed = true;
      }));
  wait(ark.thread_);

  ASSERT_TRUE(completed);
  ASSERT_EQ(ark.external_script_cache_.count("lynx-main-thread.js"), 0);

  ark.StartRecord();
  rapidjson::Value& second_scripts =
      ark.GetRecordedFile(second_record_id)[kScripts];
  ASSERT_FALSE(second_scripts.HasMember("lynx-main-thread.js"));

  ark.is_recording_ = false;
  ark.ResetForTesting();
  std::remove("/tmp/31.json");
}

TEST(TestBenchBaseRecorder, RecordPreloadScriptsBeforeRecordingStarts) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  constexpr int64_t record_id = 3;
  ark.ResetForTesting();
  ark.is_recording_ = false;

  ark.RecordPreloadScript("example-runtime.js", "preload", record_id);
  wait(ark.thread_);

  ark.StartRecord();
  rapidjson::Value& preload_scripts =
      ark.GetRecordedFile(record_id)[kPreloadScripts];
  ASSERT_TRUE(preload_scripts.IsObject());
  ASSERT_TRUE(preload_scripts.HasMember("example-runtime.js"));
  EXPECT_STREQ(preload_scripts["example-runtime.js"].GetString(),
               "eJwrKErNyU9MAQAL3wLo");
  rapidjson::Value& preload_script_paths =
      ark.GetRecordedFile(record_id)[kPreloadScriptPaths];
  ASSERT_TRUE(preload_script_paths.IsArray());
  ASSERT_EQ(preload_script_paths.Size(), 1);
  EXPECT_STREQ(preload_script_paths[0].GetString(), "example-runtime.js");
  ark.is_recording_ = false;
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, IgnoresPreloadScriptsWithoutRecordID) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  ark.ResetForTesting();

  ark.RecordPreloadScript("example-runtime.js", "preload", 0);
  wait(ark.thread_);

  EXPECT_EQ(ark.preload_script_cache_.count(0), 0);
  EXPECT_EQ(ark.preload_script_paths_cache_.count(0), 0);
  EXPECT_EQ(ark.lynx_view_table_.count(0), 0);
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, IgnoresRecordsWithoutRecordID) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  ark.ResetForTesting();
  ark.StartRecord();

  rapidjson::Value params(rapidjson::kObjectType);
  ark.RecordAction("loadTemplateBundle", params, 0);
  ark.RecordScripts("lynx-main-thread.js", "main thread source", 0);
  ark.RecordInvokedMethodData("ExampleBridge", "invoke", params, 0);
  ark.RecordCallback("ExampleBridge", "invoke", params, 1, 0);

  wait(ark.thread_);

  EXPECT_EQ(ark.lynx_view_table_.count(0), 0);
  EXPECT_EQ(ark.script_cache_.count(0), 0);

  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, PreloadScriptDoesNotCreateRecordedFile) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  constexpr int64_t record_id = 4;
  ark.ResetForTesting();
  ark.StartRecord();

  ark.RecordPreloadScript("example-runtime.js", "preload", record_id);
  wait(ark.thread_);

  EXPECT_EQ(ark.lynx_view_table_.count(record_id), 0);
  ASSERT_EQ(ark.preload_script_cache_.count(record_id), 1);

  rapidjson::Value& preload_scripts =
      ark.GetRecordedFile(record_id)[kPreloadScripts];
  ASSERT_TRUE(preload_scripts.HasMember("example-runtime.js"));
  EXPECT_STREQ(preload_scripts["example-runtime.js"].GetString(),
               "eJwrKErNyU9MAQAL3wLo");
  ark.ResetForTesting();
}

void CheckLynxViewTable(TestBenchBaseRecorder& ark, int64_t record_id) {
  rapidjson::Value& recorded_file = ark.lynx_view_table_[record_id];

  ASSERT_TRUE(recorded_file.IsObject());
  EXPECT_EQ(recorded_file.MemberCount(), 9);

  rapidjson::Value& action_list = recorded_file[kActionList];
  ASSERT_TRUE(action_list.IsArray());
  EXPECT_EQ(action_list.Size(), 0);

  rapidjson::Value& invoked_method_data = recorded_file[kInvokedMethodData];
  ASSERT_TRUE(invoked_method_data.IsArray());
  EXPECT_EQ(invoked_method_data.Size(), 0);

  rapidjson::Value& callback = recorded_file[kCallback];
  ASSERT_TRUE(callback.IsObject());
  EXPECT_EQ(callback.MemberCount(), 0);

  rapidjson::Value& component_list_value = recorded_file[kComponentList];
  ASSERT_TRUE(component_list_value.IsArray());
  EXPECT_EQ(component_list_value.Size(), 0);

  rapidjson::Value& debugInfo = recorded_file[kDebugInfo];
  ASSERT_TRUE(debugInfo.IsArray());
  EXPECT_EQ(debugInfo.Size(), 0);

  rapidjson::Value& shared_data = recorded_file[kSharedData];
  ASSERT_TRUE(shared_data.IsObject());
  EXPECT_EQ(shared_data.MemberCount(), 0);

  rapidjson::Value& scripts = recorded_file[kScripts];
  ASSERT_TRUE(scripts.IsObject());
  EXPECT_EQ(scripts.MemberCount(), 0);

  rapidjson::Value& preload_scripts = recorded_file[kPreloadScripts];
  ASSERT_TRUE(preload_scripts.IsObject());
  EXPECT_EQ(preload_scripts.MemberCount(), 0);

  rapidjson::Value& preload_script_paths = recorded_file[kPreloadScriptPaths];
  ASSERT_TRUE(preload_script_paths.IsArray());
  EXPECT_EQ(preload_script_paths.Size(), 0);
}

TEST(TestBenchBaseRecorder, Clear) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  int64_t record_id = 1;

  ark.StartRecord();
  ark.GetRecordedFile(record_id);
  ark.SetScreenSize(record_id, 123, 456);
  wait(ark.thread_);
  ark.AddLynxViewSessionID(record_id, 42);
  ark.url_map_[record_id] = "url";
  ark.fixture_table_[record_id].actions.push_back({"TestFunction", "{}", 1});

  EXPECT_EQ(ark.lynx_view_table_.size(), 1);
  EXPECT_EQ(ark.fixture_table_.size(), 1);
  EXPECT_EQ(ark.replay_config_map_.size(), 1);
  EXPECT_EQ(ark.url_map_.size(), 1);
  EXPECT_EQ(ark.session_ids_.size(), 1);

  ark.ResetForTesting();

  EXPECT_EQ(ark.lynx_view_table_.size(), 0);
  EXPECT_EQ(ark.fixture_table_.size(), 0);
  EXPECT_EQ(ark.replay_config_map_.size(), 0);
  EXPECT_EQ(ark.url_map_.size(), 0);
  EXPECT_EQ(ark.session_ids_.size(), 0);
  EXPECT_FALSE(ark.is_recording_);
}

TEST(TestBenchBaseRecorder, RemoveRecord) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  int64_t record_id = 1;

  ark.ResetForTesting();
  ark.is_recording_ = false;
  ark.RecordScripts("script.js", "script", record_id);
  ark.RecordPreloadScript("preload.js", "preload", record_id);
  ark.GetRecordedFile(record_id);
  ark.SetScreenSize(record_id, 123, 456);
  wait(ark.thread_);
  ark.AddLynxViewSessionID(record_id, 42);
  ark.fixture_table_[record_id].actions.push_back({"TestFunction", "{}", 1});

  EXPECT_EQ(ark.lynx_view_table_.count(record_id), 1);
  EXPECT_EQ(ark.fixture_table_.count(record_id), 1);
  EXPECT_EQ(ark.replay_config_map_.count(record_id), 1);
  EXPECT_EQ(ark.session_ids_.count(record_id), 1);

  ark.RemoveRecord(record_id);
  wait(ark.thread_);

  EXPECT_EQ(ark.lynx_view_table_.count(record_id), 0);
  EXPECT_EQ(ark.fixture_table_.count(record_id), 0);
  EXPECT_EQ(ark.replay_config_map_.count(record_id), 0);
  EXPECT_EQ(ark.url_map_.count(record_id), 0);
  EXPECT_EQ(ark.session_ids_.count(record_id), 0);
  EXPECT_EQ(ark.script_cache_.count(record_id), 0);
  EXPECT_EQ(ark.preload_script_cache_.count(record_id), 0);
  EXPECT_EQ(ark.preload_script_paths_cache_.count(record_id), 0);

  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, CreateRecordedFile) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  EXPECT_EQ(ark.lynx_view_table_.size(), 0);
  int64_t record_id = 1;
  ark.CreateRecordedFile(record_id);
  EXPECT_EQ(ark.lynx_view_table_.size(), 1);
  CheckLynxViewTable(ark, record_id);
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, GetRecordedFile) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  ark.GetRecordedFile(1);
  CheckLynxViewTable(ark, 1);
  EXPECT_EQ(ark.lynx_view_table_.size(), 1);
  ark.GetRecordedFile(2);
  CheckLynxViewTable(ark, 2);
  EXPECT_EQ(ark.lynx_view_table_.size(), 2);
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, GetRecordedFileField) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  int64_t record_id = 1;
  rapidjson::Value& value = ark.GetRecordedFileField(record_id, kActionList);
  ASSERT_TRUE(value.IsArray());
  EXPECT_EQ(value.Size(), 0);

  value = ark.GetRecordedFileField(record_id, kInvokedMethodData);
  ASSERT_TRUE(value.IsArray());
  EXPECT_EQ(value.Size(), 0);

  value = ark.GetRecordedFileField(record_id, kCallback);
  ASSERT_TRUE(value.IsObject());
  EXPECT_EQ(value.MemberCount(), 0);

  value = ark.GetRecordedFileField(record_id, kComponentList);
  ASSERT_TRUE(value.IsArray());
  EXPECT_EQ(value.Size(), 0);
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, RecordInvokedMethodCreatesFileForNewRecord) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  constexpr int64_t record_id = 90210;
  ark.ResetForTesting();
  ark.StartRecord();

  rapidjson::Value params(rapidjson::kObjectType);
  params.AddMember(rapidjson::StringRef(kParamArgc), 0, ark.GetAllocator());
  params.AddMember(rapidjson::StringRef(kParamReturnValue), "undefined",
                   ark.GetAllocator());
  ark.RecordInvokedMethodData("ExampleBridge", "invoke", params, record_id);
  wait(ark.thread_);

  ASSERT_EQ(ark.lynx_view_table_.count(record_id), 1);
  rapidjson::Value& invoked_method_data =
      ark.lynx_view_table_[record_id][kInvokedMethodData];
  ASSERT_TRUE(invoked_method_data.IsArray());
  ASSERT_EQ(invoked_method_data.Size(), 1);
  EXPECT_STREQ(invoked_method_data[0][kModuleName].GetString(),
               "ExampleBridge");
  EXPECT_STREQ(invoked_method_data[0][kMethodName].GetString(), "invoke");

  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, SetRecorderPath) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  ark.SetRecorderPath("/your/local/path");
  EXPECT_STREQ(ark.file_path_.c_str(), "/your/local/path/");
}

TEST(TestBenchBaseRecorder, SetScreenSize) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  int64_t record_id = 1;
  ark.SetScreenSize(record_id, 123, 456);
  wait(ark.thread_);
  EXPECT_EQ(ark.replay_config_map_.size(), 1);

  rapidjson::Value& config = ark.replay_config_map_[record_id];
  ASSERT_TRUE(config.IsObject());
  EXPECT_EQ(config.MemberCount(), 4);

  rapidjson::Value& jsb_ignored_info = config["jsbIgnoredInfo"];
  ASSERT_TRUE(jsb_ignored_info.IsArray());
  EXPECT_EQ(jsb_ignored_info.Size(), 0);

  rapidjson::Value& jsb_settings = config["jsbSettings"];
  ASSERT_TRUE(jsb_settings.IsObject());
  EXPECT_EQ(jsb_settings.MemberCount(), 1);

  rapidjson::Value& strict = jsb_settings["strict"];
  ASSERT_TRUE(strict.IsBool());
  ASSERT_TRUE(strict.GetBool());
}

TEST(TestBenchBaseRecorder, StartRecord) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  ark.StartRecord();
  ASSERT_TRUE(ark.is_recording_);
}

TEST(TestBenchBaseRecorder, RecordDebugInfo) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  int64_t record_id = 1;
  rapidjson::Value& debug_info_array =
      ark.GetRecordedFile(record_id)[kDebugInfo];
  EXPECT_EQ(debug_info_array.Size(), 0);
  ark.StartRecord();

  const char* test_url = "debug/test_url";
  const char* test_content =
      "Sample debug information with special characters: test content 🚀";

  ark.RecordDebugInfo(record_id, test_url, test_content);
  wait(ark.thread_);

  debug_info_array = ark.GetRecordedFile(record_id)[kDebugInfo];
  ASSERT_TRUE(debug_info_array.IsArray());
  EXPECT_EQ(debug_info_array.Size(), 1);

  rapidjson::Value& debug_entry = debug_info_array[0];
  ASSERT_TRUE(debug_entry.IsObject());
  EXPECT_STREQ(debug_entry[kParamDebugInfoUrl].GetString(), test_url);

  std::string encoded_content = debug_entry[kParamContent].GetString();
  EXPECT_FALSE(encoded_content.empty());
  EXPECT_EQ(
      encoded_content,
      "eJwFwcERgCAMBMBWrg7bsIIYg2QGAgPn+"
      "LUOP7ZoCe6uUnsx7LadBzxSG1XoLXA5M2Y3dSnQLEOUNuYC2iS0BS2I733uH2JDGms=");

  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, RecordAction) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  int64_t record_id = 1;
  rapidjson::Value& action_list = ark.GetRecordedFile(record_id)[kActionList];
  EXPECT_EQ(action_list.Size(), 0);
  ark.StartRecord();
  rapidjson::Value params(rapidjson::kObjectType);

  ark.RecordAction("TestFunction", params, record_id);
  ark.RecordAction("TestGlobalFunction", params, record_id);

  wait(ark.thread_);

  EXPECT_EQ(action_list.Size(), 2);
  rapidjson::Value& test_action = action_list[0];
  ASSERT_TRUE(test_action.IsObject());
  EXPECT_EQ(test_action.MemberCount(), 4);
  rapidjson::Value& function_name = test_action[kFunctionName];
  EXPECT_STREQ(function_name.GetString(), "TestFunction");

  ASSERT_TRUE(test_action.HasMember(kParamRecordTime));
  ASSERT_TRUE(test_action.HasMember(kParamRecordMillisecond));
  ASSERT_TRUE(test_action.HasMember(kParams));

  rapidjson::Value& recorded_params = test_action[kParams];
  ASSERT_TRUE(recorded_params.IsObject());

  test_action = action_list[1];
  ASSERT_TRUE(test_action.IsObject());
  EXPECT_EQ(test_action.MemberCount(), 4);
  function_name = test_action[kFunctionName];
  EXPECT_STREQ(function_name.GetString(), "TestGlobalFunction");

  ASSERT_TRUE(test_action.HasMember(kParamRecordTime));
  ASSERT_TRUE(test_action.HasMember(kParamRecordMillisecond));
  ASSERT_TRUE(test_action.HasMember(kParams));

  recorded_params = test_action[kParams];
  ASSERT_TRUE(recorded_params.IsObject());

  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, RecordsOwnedDocumentsWithGeneration) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  constexpr int64_t record_id = 90219;
  constexpr int64_t callback_id = 7;
  ark.ResetForTesting();
  ark.StartRecord();
  const uint64_t recording_generation = ark.RecordingGeneration();

  rapidjson::Document action_params;
  action_params.Parse(R"({"action":"owned"})");
  ark.RecordActionWithGeneration("TestFunction", std::move(action_params),
                                 record_id, recording_generation);

  rapidjson::Document invoked_params;
  invoked_params.Parse(R"({"invoke":"owned"})");
  ark.RecordInvokedMethodDataWithGeneration("bridge", "call",
                                            std::move(invoked_params),
                                            record_id, recording_generation);

  rapidjson::Document callback_params;
  callback_params.Parse(R"({"callback":"owned"})");
  ark.RecordCallbackWithGeneration("bridge", "call", std::move(callback_params),
                                   callback_id, record_id,
                                   recording_generation);
  wait(ark.thread_);

  rapidjson::Value& record = ark.GetRecordedFile(record_id);
  EXPECT_STREQ(record[kActionList][0][kParams]["action"].GetString(), "owned");
  EXPECT_STREQ(record[kInvokedMethodData][0][kParams]["invoke"].GetString(),
               "owned");
  EXPECT_STREQ(record[kCallback]["7"][kParams]["callback"].GetString(),
               "owned");
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, LegacyApisOwnParamsAcrossTaskBoundary) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  constexpr int64_t record_id = 90220;
  constexpr int64_t callback_id = 8;
  ark.ResetForTesting();
  ark.StartRecord();

  std::mutex gate_mutex;
  std::condition_variable gate_condition;
  bool task_started = false;
  bool release_task = false;
  ark.thread_.GetTaskRunner()->PostTask([&]() {
    std::unique_lock<std::mutex> lock(gate_mutex);
    task_started = true;
    gate_condition.notify_one();
    gate_condition.wait(lock, [&]() { return release_task; });
  });
  {
    std::unique_lock<std::mutex> lock(gate_mutex);
    gate_condition.wait(lock, [&]() { return task_started; });
  }

  rapidjson::Document params;
  params.Parse(R"({"value":"survives-caller-allocator-clear"})");
  ark.RecordAction("TestFunction", params, record_id);
  ark.RecordInvokedMethodData("bridge", "call", params, record_id);
  ark.RecordCallback("bridge", "call", params, callback_id, record_id);
  ark.RecordSharedData("shared", params, record_id);

  dumped_document.GetAllocator().Clear();
  rapidjson::Value overwrite(rapidjson::kStringType);
  overwrite.SetString("caller-allocator-reused-after-recording-call",
                      dumped_document.GetAllocator());

  {
    std::lock_guard<std::mutex> lock(gate_mutex);
    release_task = true;
  }
  gate_condition.notify_one();
  wait(ark.thread_);

  rapidjson::Value& record = ark.GetRecordedFile(record_id);
  EXPECT_STREQ(record[kActionList][0][kParams]["value"].GetString(),
               "survives-caller-allocator-clear");
  EXPECT_STREQ(record[kInvokedMethodData][0][kParams]["value"].GetString(),
               "survives-caller-allocator-clear");
  EXPECT_STREQ(record[kCallback]["8"][kParams]["value"].GetString(),
               "survives-caller-allocator-clear");
  EXPECT_STREQ(record[kSharedData]["shared"]["value"].GetString(),
               "survives-caller-allocator-clear");
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, LegacyApisRejectPreviousRecordingGeneration) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  constexpr int64_t record_id = 90221;
  constexpr int64_t callback_id = 9;
  ark.ResetForTesting();
  ark.StartRecord();
  const uint64_t previous_generation = ark.RecordingGeneration();

  std::mutex gate_mutex;
  std::condition_variable gate_condition;
  bool task_started = false;
  bool release_task = false;
  ark.thread_.GetTaskRunner()->PostTask([&]() {
    std::unique_lock<std::mutex> lock(gate_mutex);
    task_started = true;
    gate_condition.notify_one();
    gate_condition.wait(lock, [&]() { return release_task; });
  });
  {
    std::unique_lock<std::mutex> lock(gate_mutex);
    gate_condition.wait(lock, [&]() { return task_started; });
  }

  ark.EndRecord([&](std::vector<std::string>&, std::vector<int64_t>&) {
    ark.StartRecord();
  });

  rapidjson::Document params;
  params.Parse(R"({"value":"previous-generation"})");
  ark.RecordAction("TestFunction", params, record_id);
  ark.RecordInvokedMethodData("bridge", "call", params, record_id);
  ark.RecordCallback("bridge", "call", params, callback_id, record_id);

  {
    std::lock_guard<std::mutex> lock(gate_mutex);
    release_task = true;
  }
  gate_condition.notify_one();
  wait(ark.thread_);

  EXPECT_NE(previous_generation, ark.RecordingGeneration());
  rapidjson::Value& record = ark.GetRecordedFile(record_id);
  EXPECT_TRUE(record[kActionList].Empty());
  EXPECT_TRUE(record[kInvokedMethodData].Empty());
  EXPECT_TRUE(record[kCallback].ObjectEmpty());
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, RecordInvokedMethodData) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  int record_id = 1;
  ark.StartRecord();
  ark.CreateRecordedFile(record_id);
  rapidjson::Value& invoked_method_data =
      ark.GetRecordedFileField(record_id, kInvokedMethodData);
  EXPECT_EQ(invoked_method_data.Size(), 0);
  rapidjson::Value params(rapidjson::kObjectType);
  ark.RecordInvokedMethodData("bridge", "call", params, record_id);
  wait(ark.thread_);
  EXPECT_EQ(invoked_method_data.Size(), 1);
  rapidjson::Value& invoked_module = invoked_method_data[0];
  ASSERT_TRUE(invoked_module.IsObject());
  EXPECT_EQ(invoked_module.MemberCount(), 5);
  ASSERT_TRUE(invoked_module.HasMember(kModuleName));
  EXPECT_STREQ(invoked_module[kModuleName].GetString(), "bridge");

  ASSERT_TRUE(invoked_module.HasMember(kMethodName));
  EXPECT_STREQ(invoked_module[kMethodName].GetString(), "call");

  ASSERT_TRUE(invoked_module.HasMember(kParamRecordTime));
  ASSERT_TRUE(invoked_module.HasMember(kParamRecordMillisecond));
  ASSERT_TRUE(invoked_module.HasMember(kParams));
  ASSERT_TRUE(invoked_module[kParams].IsObject());

  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, RecordCallback) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  int64_t record_id = 1;
  int64_t callback_id = 2;
  ark.StartRecord();
  ark.CreateRecordedFile(record_id);
  rapidjson::Value& callback = ark.GetRecordedFileField(record_id, kCallback);
  EXPECT_EQ(callback.MemberCount(), 0);
  rapidjson::Value params(rapidjson::kObjectType);
  ark.RecordCallback("bridge", "call", params, callback_id, record_id);
  wait(ark.thread_);
  EXPECT_EQ(callback.MemberCount(), 1);
  ASSERT_TRUE(callback.HasMember("2"));
  rapidjson::Value& callback_info = callback["2"];

  ASSERT_TRUE(callback_info.IsObject());
  EXPECT_EQ(callback_info.MemberCount(), 5);
  ASSERT_TRUE(callback_info.HasMember(kModuleName));
  EXPECT_STREQ(callback_info[kModuleName].GetString(), "bridge");

  ASSERT_TRUE(callback_info.HasMember(kMethodName));
  EXPECT_STREQ(callback_info[kMethodName].GetString(), "call");

  ASSERT_TRUE(callback_info.HasMember(kParamRecordTime));
  ASSERT_TRUE(callback_info.HasMember(kParamRecordMillisecond));
  ASSERT_TRUE(callback_info.HasMember(kParams));
  ASSERT_TRUE(callback_info[kParams].IsObject());
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, PreservesRepeatedCallbackIDs) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  constexpr int64_t kRecordId = 3;
  constexpr int64_t kCallbackId = 9;
  ark.StartRecord();
  ark.CreateRecordedFile(kRecordId);
  rapidjson::Value first_params(rapidjson::kObjectType);
  rapidjson::Value second_params(rapidjson::kObjectType);

  ark.RecordCallback("bridge", "call", first_params, kCallbackId, kRecordId);
  ark.RecordCallback("bridge", "call", second_params, kCallbackId, kRecordId);
  wait(ark.thread_);

  rapidjson::Value& callback = ark.GetRecordedFileField(kRecordId, kCallback);
  ASSERT_EQ(callback.MemberCount(), 1);
  ASSERT_TRUE(callback["9"].IsArray());
  EXPECT_EQ(callback["9"].Size(), 2);
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, RecordComponent) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  int64_t record_id = 1;
  int64_t type = 66;
  const char* component_name = "test-ui";
  ark.StartRecord();
  rapidjson::Value& component_list =
      ark.GetRecordedFileField(record_id, kComponentList);
  EXPECT_EQ(component_list.Size(), 0);

  ark.RecordComponent(component_name, type, record_id);
  wait(ark.thread_);
  ASSERT_EQ(component_list.Size(), 1);
  rapidjson::Value& component = component_list[0];
  ASSERT_TRUE(component.IsObject());
  EXPECT_EQ(component.MemberCount(), 2);
  ASSERT_TRUE(component.HasMember(kComponentName));
  EXPECT_STREQ(component[kComponentName].GetString(), component_name);
  ASSERT_TRUE(component.HasMember(kComponentType));
  EXPECT_EQ(component[kComponentType].GetInt(), type);
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, CompressToBase64String) {
  const std::string source =
      "recorder codec round-trip payload with utf8 chars "
      "\xe4\xb8\xad\xe6\x96\x87 "
      "and symbols";
  const std::string encoded = TestBenchBaseRecorder::CompressToBase64String(
      source.data(), source.size());
  EXPECT_FALSE(encoded.empty());
  EXPECT_EQ(ZlibDecompress(DecodeBase64(encoded)), source);

  // Empty input still yields a valid, decodable encoding.
  const std::string empty_encoded =
      TestBenchBaseRecorder::CompressToBase64String("", 0);
  EXPECT_FALSE(empty_encoded.empty());
  EXPECT_EQ(ZlibDecompress(DecodeBase64(empty_encoded)), "");

  // Multi-megabyte payload.
  std::string large(4u * 1024 * 1024, 'x');
  large.append("tail");
  EXPECT_EQ(
      ZlibDecompress(DecodeBase64(TestBenchBaseRecorder::CompressToBase64String(
          large.data(), large.size()))),
      large);
}

TEST(TestBenchBaseRecorder, WriteRecordJsonRoundTrip) {
  rapidjson::Document doc(rapidjson::kObjectType);
  rapidjson::Document::AllocatorType& allocator = doc.GetAllocator();
  rapidjson::Value action_list(rapidjson::kArrayType);
  doc.AddMember(rapidjson::StringRef(kActionList), action_list, allocator);

  const std::string path = (std::filesystem::temp_directory_path() /
                            "lynx_recorder_write_record_json_roundtrip.json")
                               .string();
  std::remove(path.c_str());
  ASSERT_TRUE(TestBenchBaseRecorder::WriteRecordJson(path, doc));

  const std::string encoded = ReadFileContent(path);
  ASSERT_FALSE(encoded.empty());
  const std::string plain = ZlibDecompress(DecodeBase64(encoded));
  ASSERT_FALSE(plain.empty());
  rapidjson::Document parsed;
  parsed.Parse(plain.c_str());
  ASSERT_FALSE(parsed.HasParseError());
  ASSERT_TRUE(parsed.IsObject());
  EXPECT_TRUE(parsed.HasMember(kActionList));
  std::remove(path.c_str());

  // Unwritable path fails without crashing.
  EXPECT_FALSE(TestBenchBaseRecorder::WriteRecordJson(
      "/nonexistent_dir_for_lynx_ut/sub/file.json", doc));
}

TEST(TestBenchBaseRecorder, RecordTime) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  const int64_t before = NowMillis();
  rapidjson::Document doc(rapidjson::kObjectType);
  ark.RecordTime(doc);
  const int64_t after = NowMillis();

  ASSERT_TRUE(doc.IsObject());
  EXPECT_EQ(doc.MemberCount(), 2);
  ASSERT_TRUE(doc.HasMember(kParamRecordTime));
  EXPECT_TRUE(doc[kParamRecordTime].IsString());
  const int64_t seconds = std::stoll(doc[kParamRecordTime].GetString());
  EXPECT_GE(seconds, before / 1000 - 1);
  EXPECT_LE(seconds, after / 1000 + 1);

  ASSERT_TRUE(doc.HasMember(kParamRecordMillisecond));
  ASSERT_TRUE(doc[kParamRecordMillisecond].IsInt64());
  const int64_t millis = doc[kParamRecordMillisecond].GetInt64();
  EXPECT_GE(millis, before);
  EXPECT_LE(millis, after);
  // Both fields come from the same clock sample.
  EXPECT_EQ(seconds, millis / 1000);
}

TEST(TestBenchBaseRecorder, EndRecordOutput) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  wait(ark.thread_);
  ark.ResetForTesting();
  wait(ark.thread_);
  const std::string temp_dir =
      std::filesystem::temp_directory_path().generic_string();
  ark.SetRecorderPath(temp_dir);
  ark.StartRecord();

  const int64_t recorded_id = 4242;
  const int64_t bare_id = 4243;
  ark.AddLynxViewSessionID(recorded_id, 777);
  rapidjson::Value params(rapidjson::kObjectType);
  ark.RecordAction("TestFunction", params, recorded_id);
  ark.RecordAction("TestFunction", params, bare_id);
  wait(ark.thread_);
  EXPECT_TRUE(ark.fixture_table_.empty());

  std::vector<std::string> filenames;
  std::vector<int64_t> sessions;
  ark.EndRecord(
      [&](std::vector<std::string>& files, std::vector<int64_t>& ids) {
        filenames = files;
        sessions = ids;
      });
  wait(ark.thread_);

  ASSERT_EQ(filenames.size(), 2u);
  ASSERT_EQ(sessions.size(), 2u);
  for (size_t i = 0; i < filenames.size(); ++i) {
    const int64_t expected_id = sessions[i] == 777 ? recorded_id : bare_id;
    EXPECT_EQ(filenames[i], (std::filesystem::path(temp_dir) /
                             (std::to_string(expected_id) + ".json"))
                                .generic_string());
    const std::string encoded = ReadFileContent(filenames[i]);
    EXPECT_FALSE(encoded.empty());
    const std::string plain = ZlibDecompress(DecodeBase64(encoded));
    EXPECT_FALSE(plain.empty());
    std::remove(filenames[i].c_str());
  }
  std::vector<int64_t> sorted_sessions = sessions;
  std::sort(sorted_sessions.begin(), sorted_sessions.end());
  EXPECT_EQ(sorted_sessions[0], -1);
  EXPECT_EQ(sorted_sessions[1], 777);

  // EndRecord stops recording and clears only the current session. View state
  // remains available until RemoveRecord so the page can be recorded again.
  EXPECT_FALSE(ark.is_recording_);
  EXPECT_TRUE(ark.lynx_view_table_.empty());
  ASSERT_EQ(ark.session_ids_.size(), 1u);
  EXPECT_EQ(ark.session_ids_[recorded_id], 777);
}

TEST(TestBenchBaseRecorder, EndRecordPreservesViewConfigForNextRecording) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  wait(ark.thread_);
  ark.ResetForTesting();
  wait(ark.thread_);
  const std::string temp_dir = std::filesystem::temp_directory_path().string();
  constexpr int64_t record_id = 4244;
  constexpr int64_t session_id = 778;
  ark.InitConfig(temp_dir, session_id, 390, 844, record_id);
  wait(ark.thread_);

  for (int round = 1; round <= 2; ++round) {
    ark.StartRecord();
    rapidjson::Document params(rapidjson::kObjectType);
    params.AddMember("round", round, params.GetAllocator());
    ark.RecordAction("TestFunction", params, record_id);
    wait(ark.thread_);

    std::vector<std::string> filenames;
    std::vector<int64_t> sessions;
    ark.EndRecord(
        [&](std::vector<std::string>& files, std::vector<int64_t>& ids) {
          filenames = files;
          sessions = ids;
        });
    wait(ark.thread_);

    ASSERT_EQ(filenames.size(), 1u);
    ASSERT_EQ(sessions.size(), 1u);
    EXPECT_EQ(sessions[0], session_id);
    const std::string plain =
        ZlibDecompress(DecodeBase64(ReadFileContent(filenames[0])));
    rapidjson::Document recorded;
    recorded.Parse(plain.c_str());
    ASSERT_FALSE(recorded.HasParseError());
    ASSERT_TRUE(recorded[kConfig].IsObject());
    EXPECT_FLOAT_EQ(recorded[kConfig]["screenWidth"].GetFloat(), 390);
    EXPECT_FLOAT_EQ(recorded[kConfig]["screenHeight"].GetFloat(), 844);
    ASSERT_EQ(recorded[kActionList].Size(), 1u);
    EXPECT_EQ(recorded[kActionList][0][kParams]["round"].GetInt(), round);
    std::remove(filenames[0].c_str());
  }

  ark.RemoveRecord(record_id);
  wait(ark.thread_);
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, EndRecordSkipsFailedWrites) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  wait(ark.thread_);
  ark.ResetForTesting();
  wait(ark.thread_);
  // Unwritable directory: WriteRecordJson fails, so the shell must not be
  // reported in the recordingComplete payload at all.
  ark.SetRecorderPath("/nonexistent_dir_for_lynx_ut");
  ark.StartRecord();

  rapidjson::Value params(rapidjson::kObjectType);
  ark.RecordAction("TestFunction", params, 1);
  wait(ark.thread_);

  std::vector<std::string> filenames;
  std::vector<int64_t> sessions;
  ark.EndRecord(
      [&](std::vector<std::string>& files, std::vector<int64_t>& ids) {
        filenames = files;
        sessions = ids;
      });
  wait(ark.thread_);

  EXPECT_TRUE(filenames.empty());
  EXPECT_TRUE(sessions.empty());
  EXPECT_FALSE(ark.is_recording_);
  EXPECT_TRUE(ark.lynx_view_table_.empty());

  // Restore a writable path for any later tests on this singleton.
  ark.SetRecorderPath(std::filesystem::temp_directory_path().string());
}

constexpr const char* kTestBase64Source =
    "dGVtcGxhdGUtYmluYXJ5";  // "template-binary"

bool ReadZipEntries(const std::string& path,
                    std::map<std::string, std::string>* entries) {
  const std::string data = ReadFileContent(path);
  auto read16 = [&data](size_t at) -> uint32_t {
    return static_cast<uint32_t>(static_cast<uint8_t>(data[at])) |
           (static_cast<uint32_t>(static_cast<uint8_t>(data[at + 1])) << 8);
  };
  auto read32 = [&read16](size_t at) -> uint32_t {
    return read16(at) | (read16(at + 2) << 16);
  };
  size_t pos = 0;
  while (pos + 30 <= data.size() && read32(pos) == 0x04034b50) {
    const uint32_t method = read16(pos + 8);
    const uint32_t compressed_size = read32(pos + 18);
    const uint32_t uncompressed_size = read32(pos + 22);
    const uint32_t name_len = read16(pos + 26);
    const uint32_t extra_len = read16(pos + 28);
    const size_t content_at = pos + 30 + name_len + extra_len;
    if (content_at + compressed_size > data.size()) {
      return false;
    }
    const std::string name = data.substr(pos + 30, name_len);
    std::string content;
    if (method == 0) {  // store
      content = data.substr(content_at, compressed_size);
    } else if (method == 8) {  // raw deflate
      content.resize(uncompressed_size);
      z_stream strm = {};
      if (inflateInit2(&strm, -MAX_WBITS) != Z_OK) {
        return false;
      }
      strm.next_in =
          reinterpret_cast<Bytef*>(const_cast<char*>(&data[content_at]));
      strm.avail_in = compressed_size;
      strm.next_out = reinterpret_cast<Bytef*>(&content[0]);
      strm.avail_out = uncompressed_size;
      const int ret = inflate(&strm, Z_FINISH);
      inflateEnd(&strm);
      if (ret != Z_STREAM_END) {
        return false;
      }
      content.resize(strm.total_out);
    } else {
      return false;
    }
    (*entries)[name] = std::move(content);
    pos = content_at + compressed_size;
  }
  return !entries->empty();
}

TEST_F(RecorderDirectoryTest, DefaultDirectoryIsCapturedBeforeQueuedConfig) {
  constexpr int64_t record_id = 62520;
  constexpr int64_t session_id = 8899;
  const auto next_directory = directory_ + "/next";
  std::filesystem::create_directory(std::filesystem::u8path(next_directory));

  // Hold the recorder queue until the root changes, proving InitConfig captures
  // the effective directory on its caller rather than inside the queued task.
  std::mutex queue_mutex;
  std::unique_lock<std::mutex> queue_lock(queue_mutex);
  ark_.thread_.GetTaskRunner()->PostTask(
      [&queue_mutex]() { std::lock_guard<std::mutex> lock(queue_mutex); });
  ark_.InitConfig("", session_id, 390, 844, record_id);
  base::SetApplicationDataDirectory(next_directory);
  queue_lock.unlock();
  wait(ark_.thread_);

  ark_.StartRecord(ArtifactFormat::kBoth);
  rapidjson::Document params;
  params.Parse(
      R"({"url":"https://example.com/page.lynx.bundle","source":"dGVtcGxhdGUtYmluYXJ5"})");
  ark_.RecordAction(kFuncLoadTemplate, params, record_id);
  std::vector<std::string> filenames;
  std::vector<int64_t> sessions;
  ark_.EndRecord(
      [&](std::vector<std::string>& files, std::vector<int64_t>& ids) {
        filenames = files;
        sessions = ids;
      });
  wait(ark_.thread_);

  const auto json_path = directory_ + "/testbench/62520.json";
  const auto zip_path = directory_ + "/testbench/62520.zip";
  ASSERT_EQ(filenames, (std::vector<std::string>{json_path, zip_path}));
  EXPECT_EQ(sessions, (std::vector<int64_t>{session_id, session_id}));
  rapidjson::Document recorded;
  recorded.Parse(
      ZlibDecompress(DecodeBase64(ReadFileContent(json_path))).c_str());
  ASSERT_FALSE(recorded.HasParseError());
  ASSERT_TRUE(recorded.HasMember(kActionList));
  EXPECT_EQ(recorded[kActionList].Size(), 1u);
  EXPECT_FLOAT_EQ(recorded[kConfig]["screenWidth"].GetFloat(), 390);
  std::map<std::string, std::string> entries;
  ASSERT_TRUE(ReadZipEntries(zip_path, &entries));
  EXPECT_EQ(entries["assets/template/template.bin"], "template-binary");
  EXPECT_FALSE(entries["fixture.js"].empty());
  EXPECT_FALSE(std::filesystem::exists(
      std::filesystem::u8path(directory_ + "/62520.json")));
  EXPECT_FALSE(std::filesystem::exists(
      std::filesystem::u8path(directory_ + "/62520.zip")));
  EXPECT_TRUE(
      std::filesystem::is_empty(std::filesystem::u8path(next_directory)));
}

TEST_F(RecorderDirectoryTest, ExplicitDirectoryOverridesBaseDefault) {
  constexpr int64_t record_id = 62521;
  const auto explicit_directory = directory_ + "/explicit";
  std::filesystem::create_directory(
      std::filesystem::u8path(explicit_directory));
  ark_.InitConfig(explicit_directory, 8900, 390, 844, record_id);
  ark_.StartRecord();
  rapidjson::Document params(rapidjson::kObjectType);
  ark_.RecordAction("TestFunction", params, record_id);
  std::vector<std::string> filenames;
  ark_.EndRecord([&](std::vector<std::string>& files, std::vector<int64_t>&) {
    filenames = files;
  });
  wait(ark_.thread_);

  const auto output = explicit_directory + "/62521.json";
  ASSERT_EQ(filenames, (std::vector<std::string>{output}));
  EXPECT_FALSE(ZlibDecompress(DecodeBase64(ReadFileContent(output))).empty());
  EXPECT_FALSE(std::filesystem::exists(
      std::filesystem::u8path(directory_ + "/62521.json")));
  EXPECT_FALSE(std::filesystem::exists(
      std::filesystem::u8path(explicit_directory + "/testbench")));
}

TEST_F(RecorderDirectoryTest, DefaultDirectoryCreationFailureCanRetry) {
  constexpr int64_t record_id = 62525;
  const auto child = std::filesystem::u8path(directory_ + "/testbench");
  std::ofstream(child) << "occupied";
  ark_.InitConfig("", 8901, 390, 844, record_id);
  wait(ark_.thread_);
  EXPECT_TRUE(ark_.file_path_.empty());
  ark_.StartRecord();
  rapidjson::Document params(rapidjson::kObjectType);
  ark_.RecordAction("TestFunction", params, record_id);
  bool completed = false;
  ark_.EndRecord(
      [&](std::vector<std::string>& files, std::vector<int64_t>& sessions) {
        completed = true;
        EXPECT_TRUE(files.empty());
        EXPECT_TRUE(sessions.empty());
      });
  wait(ark_.thread_);
  EXPECT_TRUE(completed);
  EXPECT_TRUE(std::filesystem::is_regular_file(child));
  EXPECT_FALSE(std::filesystem::exists("62525.json"));

  std::filesystem::remove(child);
  ark_.InitConfig("", 8901, 390, 844, record_id);
  ark_.StartRecord();
  ark_.RecordAction("TestFunction", params, record_id);
  std::vector<std::string> filenames;
  ark_.EndRecord(
      [&](std::vector<std::string>& files, std::vector<int64_t>& sessions) {
        filenames = files;
        EXPECT_EQ(sessions, (std::vector<int64_t>{8901}));
      });
  wait(ark_.thread_);
  const auto output = directory_ + "/testbench/62525.json";
  ASSERT_EQ(filenames, (std::vector<std::string>{output}));
  EXPECT_FALSE(ZlibDecompress(DecodeBase64(ReadFileContent(output))).empty());
}

TEST_F(RecorderDirectoryTest, ExportsBothFormatsWithoutViewConfig) {
  constexpr int64_t record_id = 62526;
  ark_.StartRecord(ArtifactFormat::kBoth);
  wait(ark_.thread_);
  EXPECT_EQ(ark_.file_path_, directory_ + "/testbench/");
  rapidjson::Document params;
  params.Parse(
      R"({"url":"https://example.com/page.lynx.bundle","source":"dGVtcGxhdGUtYmluYXJ5"})");
  ark_.RecordAction(kFuncLoadTemplate, params, record_id);
  const auto files = FinishRecording({-1, -1});

  const auto prefix = directory_ + "/testbench/62526";
  ASSERT_EQ(files,
            (std::vector<std::string>{prefix + ".json", prefix + ".zip"}));
  rapidjson::Document recorded;
  recorded.Parse(
      ZlibDecompress(DecodeBase64(ReadFileContent(files[0]))).c_str());
  ASSERT_FALSE(recorded.HasParseError());
  ASSERT_EQ(recorded[kActionList].Size(), 1u);
  EXPECT_STREQ(recorded[kActionList][0][kFunctionName].GetString(),
               kFuncLoadTemplate);
  const auto& config = recorded[kConfig];
  ASSERT_TRUE(config.IsObject());
  EXPECT_FALSE(config.HasMember("screenWidth"));
  EXPECT_FALSE(config.HasMember("screenHeight"));
  EXPECT_EQ(
      JsonToCompactString(config),
      R"({"missingMetadata":["sessionId","screenWidth","screenHeight"]})");
  std::map<std::string, std::string> entries;
  ASSERT_TRUE(ReadZipEntries(files[1], &entries));
  EXPECT_EQ(entries["assets/template/template.bin"], "template-binary");
  EXPECT_EQ(entries["config.json"], JsonToCompactString(config));
  EXPECT_TRUE(ark_.replay_config_map_.empty());
  EXPECT_TRUE(ark_.session_ids_.empty());
}

TEST_F(RecorderDirectoryTest, RetriesUnavailableDirectoryAtExport) {
  constexpr int64_t record_id = 62527;
  const auto child = std::filesystem::u8path(directory_ + "/testbench");
  std::ofstream(child) << "occupied";
  ark_.StartRecord();
  rapidjson::Document params(rapidjson::kObjectType);
  ark_.RecordAction("TestFunction", params, record_id);
  wait(ark_.thread_);
  EXPECT_TRUE(ark_.file_path_.empty());
  std::filesystem::remove(child);

  const auto files = FinishRecording({-1});
  ASSERT_EQ(files,
            (std::vector<std::string>{directory_ + "/testbench/62527.json"}));
  EXPECT_FALSE(ZlibDecompress(DecodeBase64(ReadFileContent(files[0]))).empty());
}

TEST_F(RecorderDirectoryTest, RefreshingViewMetricsPreservesPreloadActions) {
  constexpr int64_t record_id = 62530;
  constexpr int64_t session_id = 44;
  ark_.StartRecord();
  ark_.InitConfig("", session_id, 1080, 2277, record_id);
  rapidjson::Document params(rapidjson::kObjectType);
  ark_.RecordAction(kFuncLoadTemplate, params, record_id);
  // Attaching the view updates the metrics for the same preloaded engine.
  ark_.InitConfig("", session_id, 720, 1280, record_id);
  const auto files = FinishRecording({session_id});

  ASSERT_EQ(files.size(), 1u);
  rapidjson::Document recorded;
  recorded.Parse(
      ZlibDecompress(DecodeBase64(ReadFileContent(files[0]))).c_str());
  ASSERT_FALSE(recorded.HasParseError());
  ASSERT_EQ(recorded[kActionList].Size(), 1u);
  EXPECT_STREQ(recorded[kActionList][0][kFunctionName].GetString(),
               kFuncLoadTemplate);
  const auto& config = recorded[kConfig];
  EXPECT_FLOAT_EQ(config["screenWidth"].GetFloat(), 720);
  EXPECT_FLOAT_EQ(config["screenHeight"].GetFloat(), 1280);
  EXPECT_FALSE(config.HasMember("missingMetadata"));
}

TEST_F(RecorderDirectoryTest, MissingMetadataIsScopedToEachExport) {
  constexpr int64_t record_id = 62528;
  ark_.SetScreenSize(record_id, 390, 844);
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (attempt == 1) {
      ark_.InitConfig("", 42, 390, 844, record_id);
    }
    ark_.StartRecord();
    const auto files = FinishRecording({attempt == 0 ? -1 : 42});
    ASSERT_EQ(files.size(), 1u);
    rapidjson::Document recorded;
    recorded.Parse(
        ZlibDecompress(DecodeBase64(ReadFileContent(files[0]))).c_str());
    ASSERT_FALSE(recorded.HasParseError());
    const auto& config = recorded[kConfig];
    ASSERT_TRUE(config.IsObject());
    EXPECT_FLOAT_EQ(config["screenWidth"].GetFloat(), 390);
    EXPECT_FLOAT_EQ(config["screenHeight"].GetFloat(), 844);
    if (attempt == 0) {
      ASSERT_TRUE(config.HasMember("missingMetadata"));
      EXPECT_EQ(JsonToCompactString(config["missingMetadata"]),
                R"(["sessionId"])");
    } else {
      EXPECT_FALSE(config.HasMember("missingMetadata"));
    }
    EXPECT_FALSE(
        ark_.replay_config_map_.at(record_id).HasMember("missingMetadata"));
  }
}

TEST_F(RecorderDirectoryTest, PreservesValidFieldsWithIncompleteScreenSize) {
  constexpr int64_t record_id = 62529;
  ark_.InitConfig("", 43, 0, 844, record_id);
  ark_.StartRecord();
  const auto files = FinishRecording({43});
  ASSERT_EQ(files.size(), 1u);
  rapidjson::Document recorded;
  recorded.Parse(
      ZlibDecompress(DecodeBase64(ReadFileContent(files[0]))).c_str());
  ASSERT_FALSE(recorded.HasParseError());
  const auto& config = recorded[kConfig];
  ASSERT_TRUE(config.IsObject());
  EXPECT_FALSE(config.HasMember("screenWidth"));
  EXPECT_FLOAT_EQ(config["screenHeight"].GetFloat(), 844);
  ASSERT_TRUE(config.HasMember("missingMetadata"));
  EXPECT_EQ(JsonToCompactString(config["missingMetadata"]),
            R"(["screenWidth"])");
}

TEST_F(RecorderDirectoryTest, EmptyDirectorySkipsRelativeArtifacts) {
  constexpr int64_t record_id = 62522;
  ASSERT_FALSE(std::filesystem::exists("62522.json"));
  ASSERT_FALSE(std::filesystem::exists("62522.zip"));
  // Neither start nor export can resolve a default under a missing root.
  base::SetApplicationDataDirectory(directory_ + "/missing");
  ark_.StartRecord(ArtifactFormat::kBoth);
  rapidjson::Document params;
  params.Parse(
      R"({"url":"https://example.com/page.lynx.bundle","source":"dGVtcGxhdGUtYmluYXJ5"})");
  ark_.RecordAction(kFuncLoadTemplate, params, record_id);
  bool completed = false;
  ark_.EndRecord(
      [&](std::vector<std::string>& files, std::vector<int64_t>& sessions) {
        completed = true;
        EXPECT_TRUE(files.empty());
        EXPECT_TRUE(sessions.empty());
      });
  wait(ark_.thread_);

  EXPECT_TRUE(completed);
  EXPECT_FALSE(ark_.IsRecordingProcess());
  EXPECT_FALSE(std::filesystem::exists("62522.json"));
  EXPECT_FALSE(std::filesystem::exists("62522.zip"));
}

// Builds a JSON object string with the given member count, used to cross the
// pretty-printed line thresholds (>50 for global props, >30 for events) that
// trigger asset extraction.
std::string MakeObjectJson(int members) {
  std::string json = "{";
  for (int i = 0; i < members; ++i) {
    json +=
        (i ? ",\"k" : "\"k") + std::to_string(i) + "\":" + std::to_string(i);
  }
  return json + "}";
}

FixtureAction MakeAction(const char* fn, std::string params, int64_t ms) {
  return {fn, std::move(params), ms};
}

FixtureCallGroup& AddCallGroup(FixtureData& data, std::string module,
                               std::string method) {
  data.call_groups.push_back(
      {std::move(module), std::move(method), std::vector<FixtureCall>()});
  return data.call_groups.back();
}

FixtureCallGroup* FindCallGroup(FixtureData& data, const std::string& module,
                                const std::string& method) {
  for (auto& group : data.call_groups) {
    if (group.module_name == module && group.method_name == method) {
      return &group;
    }
  }
  return nullptr;
}

// Writes data to a fresh zip in the test temp dir and reads its entries back.
bool WriteZipForTest(const std::string& name, const FixtureData& data,
                     std::map<std::string, std::string>* entries) {
  const std::string path =
      (std::filesystem::temp_directory_path() / name).string();
  return WriteFixtureZip(path, data) && ReadZipEntries(path, entries);
}

TEST(TestBenchBaseRecorder, RecordsJsonAndFixtureFromOneSession) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  wait(ark.thread_);
  ark.ResetForTesting();
  constexpr int64_t record_id = 52520;
  constexpr int64_t session_id = 8899;
  constexpr int64_t callback_id = 42;
  const std::string temp_dir =
      std::filesystem::temp_directory_path().generic_string();
  const std::string json_path =
      (std::filesystem::path(temp_dir) / (std::to_string(record_id) + ".json"))
          .generic_string();
  const std::string zip_path =
      (std::filesystem::path(temp_dir) / (std::to_string(record_id) + ".zip"))
          .generic_string();
  std::remove(json_path.c_str());
  std::remove(zip_path.c_str());

  ark.InitConfig(temp_dir, session_id, 390, 844, record_id);
  wait(ark.thread_);
  ark.StartRecord(ArtifactFormat::kBoth);

  rapidjson::Document load_template_params;
  load_template_params.Parse(
      R"({"url":"https://example.com/page.lynx.bundle","source":"dGVtcGxhdGUtYmluYXJ5","templateData":{"answer":42}})");
  ark.RecordAction(kFuncLoadTemplate, load_template_params, record_id);

  rapidjson::Document invoked_params;
  invoked_params.Parse(
      R"({"args":[1,"function"],"returnValue":{"ok":true},"callback":["42"]})");
  ark.RecordInvokedMethodData("ExampleBridge", "invoke", invoked_params,
                              record_id);

  rapidjson::Document callback_params;
  callback_params.Parse(R"({"returnValue":{"done":true}})");
  ark.RecordCallback("ExampleBridge", "invoke", callback_params, callback_id,
                     record_id);
  ark.RecordComponent("example-view", 7, record_id);

  rapidjson::Document shared_value;
  shared_value.Parse(R"({"token":"value"})");
  ark.RecordSharedData("example-key", shared_value, record_id);
  wait(ark.thread_);

  ASSERT_EQ(ark.fixture_table_.count(record_id), 1u);
  FixtureData& fixture = ark.fixture_table_[record_id];
  ASSERT_EQ(fixture.actions.size(), 1u);
  EXPECT_EQ(
      fixture.actions[0].record_ms,
      ark.lynx_view_table_[record_id][kActionList][0][kParamRecordMillisecond]
          .GetInt64());
  FixtureCallGroup* call_group =
      FindCallGroup(fixture, "ExampleBridge", "invoke");
  ASSERT_NE(call_group, nullptr);
  ASSERT_EQ(call_group->calls.size(), 1u);
  EXPECT_EQ(call_group->calls[0].record_ms,
            ark.lynx_view_table_[record_id][kInvokedMethodData][0]
                                [kParamRecordMillisecond]
                                    .GetInt64());
  ASSERT_EQ(call_group->calls[0].callbacks.size(), 1u);
  EXPECT_EQ(call_group->calls[0].callbacks[0].index, 0);
  EXPECT_EQ(call_group->calls[0].callbacks[0].value_json, R"({"done":true})");
  EXPECT_GE(call_group->calls[0].callbacks[0].delay_ms, 0);

  std::vector<std::string> filenames;
  std::vector<int64_t> sessions;
  bool fixture_available_during_completion = false;
  std::string callback_config_json;
  ark.EndRecord(
      [&](std::vector<std::string>& files, std::vector<int64_t>& ids) {
        filenames = files;
        sessions = ids;
        const auto fixture_it = ark.fixture_table_.find(record_id);
        fixture_available_during_completion =
            fixture_it != ark.fixture_table_.end();
        if (fixture_available_during_completion) {
          callback_config_json = fixture_it->second.config_json;
        }
      });
  wait(ark.thread_);

  ASSERT_EQ(filenames, (std::vector<std::string>{json_path, zip_path}));
  ASSERT_EQ(sessions, (std::vector<int64_t>{session_id, session_id}));
  EXPECT_TRUE(fixture_available_during_completion);
  EXPECT_NE(callback_config_json.find("\"screenWidth\":390.0"),
            std::string::npos);
  EXPECT_TRUE(ark.fixture_table_.empty());

  std::map<std::string, std::string> entries;
  ASSERT_TRUE(ReadZipEntries(zip_path, &entries));
  EXPECT_EQ(entries["assets/template/template.bin"], "template-binary");
  EXPECT_NE(entries["fixture.js"].find("ctx.sharedData(\"example-key\""),
            std::string::npos);
  EXPECT_NE(entries["config.json"].find("\"screenWidth\":390.0"),
            std::string::npos);
  EXPECT_NE(entries["assets/ExampleBridge/invoke.json"].find("\"index\":0"),
            std::string::npos);
  EXPECT_NE(entries["assets/ExampleBridge/invoke.json"].find("\"done\":true"),
            std::string::npos);
  ASSERT_TRUE(entries.count("component_list.json"));

  std::remove(json_path.c_str());
  std::remove(zip_path.c_str());
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, FixturePreservesNullReturnValue) {
  auto& ark = TestBenchBaseRecorder::GetInstance();
  wait(ark.thread_);
  ark.ResetForTesting();
  const int64_t record_id = 52524;
  ark.StartRecord(ArtifactFormat::kFixture);
  rapidjson::Document params;
  params.Parse(R"({"args":[],"returnValue":null})");
  ark.RecordInvokedMethodData("ExampleBridge", "getValue", params, record_id);
  rapidjson::Document action(rapidjson::kObjectType);
  ark.RecordAction("TestFunction", action, record_id);
  wait(ark.thread_);

  std::map<std::string, std::string> entries;
  ASSERT_TRUE(WriteZipForTest("lynx_recorder_null_return.zip",
                              ark.fixture_table_.at(record_id), &entries));
  rapidjson::Document calls;
  calls.Parse(entries.at("assets/ExampleBridge/getValue.json").c_str());
  ASSERT_TRUE(calls.IsArray());
  ASSERT_EQ(calls.Size(), 1u);
  EXPECT_TRUE(calls[0].HasMember("returnValue"));
  if (calls[0].HasMember("returnValue")) {
    EXPECT_TRUE(calls[0]["returnValue"].IsNull());
  }
  ark.ResetForTesting();
}

#if !defined(_WIN32)
TEST(TestBenchBaseRecorder, RestartDuringWritePreservesFixtureFormat) {
  auto& ark = TestBenchBaseRecorder::GetInstance();
  wait(ark.thread_);
  ark.ResetForTesting();
  const auto dir = std::filesystem::temp_directory_path() /
                   "lynx_recorder_restart_during_write";
  std::filesystem::create_directories(dir);
  const auto fifo = dir / "52525.json";
  std::filesystem::remove(fifo);
  ASSERT_EQ(mkfifo(fifo.c_str(), 0600), 0);
  ark.SetRecorderPath(dir.string());
  ark.StartRecord();
  rapidjson::Document params(rapidjson::kObjectType);
  ark.RecordAction("TestFunction", params, 52525);
  wait(ark.thread_);
  ark.EndRecord([](std::vector<std::string>&, std::vector<int64_t>&) {});

  // Opening the JSON FIFO blocks the old writer until a reader connects.
  // Start the next session while that writer still owns the recorder thread.
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (ark.IsRecordingProcess() &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  const bool stopped = !ark.IsRecordingProcess();
  if (stopped) {
    ark.StartRecord(ArtifactFormat::kFixture);
    ark.RecordAction("TestFunction", params, 52526);
  }
  // Drain the first output, allowing its cleanup and the new events to run.
  const auto first_output = ReadFileContent(fifo.string());
  wait(ark.thread_);
  EXPECT_TRUE(stopped);
  EXPECT_FALSE(first_output.empty());
  std::vector<std::string> files;
  ark.EndRecord([&](std::vector<std::string>& paths, std::vector<int64_t>&) {
    files = paths;
  });
  wait(ark.thread_);
  EXPECT_EQ(files, (std::vector<std::string>{(dir / "52526.zip").string()}));
  ark.ResetForTesting();
  std::filesystem::remove_all(dir);
}
#endif

TEST(TestBenchBaseRecorder, MatchesReusedCallbackIdsByModuleAndMethod) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  ark.ResetForTesting();
  constexpr int64_t record_id = 52521;
  constexpr int64_t callback_id = 9;
  ark.StartRecord(ArtifactFormat::kBoth);

  rapidjson::Document first_call;
  first_call.Parse(R"({"args":["first","function"],"callback":["9"]})");
  ark.RecordInvokedMethodData("FirstBridge", "invoke", first_call, record_id);
  rapidjson::Document second_call;
  second_call.Parse(R"({"args":["second","function"],"callback":["9"]})");
  ark.RecordInvokedMethodData("SecondBridge", "invoke", second_call, record_id);

  rapidjson::Document first_callback;
  first_callback.Parse(R"({"returnValue":"first-result"})");
  ark.RecordCallback("FirstBridge", "invoke", first_callback, callback_id,
                     record_id);
  rapidjson::Document second_callback;
  second_callback.Parse(R"({"returnValue":"second-result"})");
  ark.RecordCallback("SecondBridge", "invoke", second_callback, callback_id,
                     record_id);
  wait(ark.thread_);

  FixtureData& fixture = ark.fixture_table_[record_id];
  ASSERT_EQ(fixture.callback_targets.size(), 2u);
  FixtureCallGroup* first_group =
      FindCallGroup(fixture, "FirstBridge", "invoke");
  FixtureCallGroup* second_group =
      FindCallGroup(fixture, "SecondBridge", "invoke");
  ASSERT_NE(first_group, nullptr);
  ASSERT_NE(second_group, nullptr);
  ASSERT_EQ(first_group->calls[0].callbacks.size(), 1u);
  EXPECT_EQ(first_group->calls[0].callbacks[0].value_json, R"("first-result")");
  ASSERT_EQ(second_group->calls[0].callbacks.size(), 1u);
  EXPECT_EQ(second_group->calls[0].callbacks[0].value_json,
            R"("second-result")");
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, FixtureOnlyReportsZip) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  ark.ResetForTesting();
  constexpr int64_t record_id = 52522;
  const std::string temp_dir =
      std::filesystem::temp_directory_path().generic_string();
  const std::string zip_path =
      (std::filesystem::path(temp_dir) / (std::to_string(record_id) + ".zip"))
          .generic_string();
  std::remove(zip_path.c_str());
  ark.SetRecorderPath(temp_dir);
  ark.StartRecord(ArtifactFormat::kFixture);
  rapidjson::Document params(rapidjson::kObjectType);
  ark.RecordAction("TestFunction", params, record_id);
  wait(ark.thread_);

  std::vector<std::string> filenames;
  std::vector<int64_t> sessions;
  ark.EndRecord(
      [&](std::vector<std::string>& files, std::vector<int64_t>& ids) {
        filenames = files;
        sessions = ids;
      });
  wait(ark.thread_);

  ASSERT_EQ(filenames, (std::vector<std::string>{zip_path}));
  ASSERT_EQ(sessions, (std::vector<int64_t>{-1}));
  EXPECT_TRUE(ReadFileContent(zip_path).size() > 0);
  EXPECT_FALSE(std::filesystem::exists(temp_dir + "/" +
                                       std::to_string(record_id) + ".json"));
  std::remove(zip_path.c_str());
  ark.ResetForTesting();
}

TEST(TestBenchBaseRecorder, RejectsStaleFixtureTasksFromPreviousSession) {
  TestBenchBaseRecorder& ark = TestBenchBaseRecorder::GetInstance();
  ark.ResetForTesting();
  constexpr int64_t record_id = 52523;
  ark.StartRecord(ArtifactFormat::kBoth);

  std::mutex gate_mutex;
  std::condition_variable gate_condition;
  bool task_started = false;
  bool release_task = false;
  ark.thread_.GetTaskRunner()->PostTask([&]() {
    std::unique_lock<std::mutex> lock(gate_mutex);
    task_started = true;
    gate_condition.notify_one();
    gate_condition.wait(lock, [&]() { return release_task; });
  });
  {
    std::unique_lock<std::mutex> lock(gate_mutex);
    gate_condition.wait(lock, [&]() { return task_started; });
  }

  ark.EndRecord([&](std::vector<std::string>&, std::vector<int64_t>&) {
    ark.StartRecord(ArtifactFormat::kBoth);
  });
  rapidjson::Document shared_value;
  shared_value.Parse(R"({"stale":true})");
  ark.RecordComponent("stale-view", 1, record_id);
  ark.RecordSharedData("stale-key", shared_value, record_id);

  {
    std::lock_guard<std::mutex> lock(gate_mutex);
    release_task = true;
  }
  gate_condition.notify_one();
  wait(ark.thread_);

  EXPECT_TRUE(ark.lynx_view_table_.empty());
  EXPECT_TRUE(ark.fixture_table_.empty());
  ark.ResetForTesting();
}

TEST(FixtureWriter, DeterministicZipBytes) {
  auto make_data = [](bool reverse) {
    FixtureData data;
    data.actions.push_back(MakeAction("setThreadStrategy", "{\"id\":0}", 1000));
    const char* modules[] = {"alpha", "beta", "gamma", "delta"};
    for (int i = 0; i < 4; ++i) {
      const int idx = reverse ? 3 - i : i;
      FixtureCall call{
          "[\"" + std::string(modules[idx]) + "\"]", "{\"ok\":true}", {}, 1000};
      AddCallGroup(data, modules[idx], "call").calls.push_back(call);
    }
    data.config_json = "{}";
    return data;
  };

  // Same recording content, different group insertion order. The writer must
  // sort groups so insertion order cannot change the archive.
  const std::string dir = std::filesystem::temp_directory_path().string();
  const std::string zip_a = dir + "/lynx_recorder_determinism_a.zip";
  const std::string zip_b = dir + "/lynx_recorder_determinism_b.zip";
  ASSERT_TRUE(WriteFixtureZip(zip_a, make_data(false)));
  ASSERT_TRUE(WriteFixtureZip(zip_b, make_data(true)));
  EXPECT_EQ(ReadFileContent(zip_a), ReadFileContent(zip_b));
}

TEST(FixtureWriter, FullFixtureGeneration) {
  const int64_t t0 = 1000;
  const std::string template_params =
      std::string("{\"url\":\"https://example.com/t.js\",\"source\":\"") +
      kTestBase64Source + "\"}";

  FixtureData data;
  data.actions = {
      MakeAction("loadTemplate", template_params, t0),
      // Immediate lifecycle actions (< 100ms from the first action).
      MakeAction("setThreadStrategy", "{\"id\":0}", t0 + 10),
      MakeAction("updateViewPort", "{\"width\":375}", t0 + 20),
      MakeAction("setGlobalProps", "{\"global_props\":{\"theme\":\"dark\"}}",
                 t0 + 30),
      // Same asset name: the last large global-props value wins.
      MakeAction("setGlobalProps",
                 "{\"global_props\":{\"marker\":\"first\",\"data\":" +
                     MakeObjectJson(60) + "}}",
                 t0 + 40),
      MakeAction("setGlobalProps",
                 "{\"global_props\":{\"marker\":\"last\",\"data\":" +
                     MakeObjectJson(60) + "}}",
                 t0 + 50),
      // Timed events cover lifecycle, decapitalization, asset, and fallback.
      MakeAction("sendGlobalEvent", "{\"name\":\"n\"}", t0 + 1000),
      MakeAction("SendCustomEvent", "{\"c\":1}", t0 + 1100),
      MakeAction("updateViewPort", "{\"width\":750}", t0 + 1200),
      MakeAction("setGlobalProps", "{\"global_props\":{\"x\":1}}", t0 + 1300),
      MakeAction("sendGlobalEvent", "{\"big\":" + MakeObjectJson(40) + "}",
                 t0 + 1400),
      MakeAction("myCustomAction", "{\"z\":1}", t0 + 1500)};
  data.has_load_template = true;
  data.load_template_url = "https://example.com/t.js";
  data.load_template_source_base64 = kTestBase64Source;
  data.load_template_data_json =
      "{\"value\":{\"web_id\":7},\"preprocessorName\":\"p\",\"readOnly\":true}";
  data.load_template_data_format = FixtureTemplateDataFormat::kLegacyEnvelope;

  data.shared_data.emplace_back("skey", "{\"v\":1}");
  data.config_json = "{\"jsbIgnoredInfo\":[\"foo\",123,\"bar\"]}";

  // JSB calls: callback with delay, malformed args, malformed callback value.
  FixtureCall c1{"[1]", "{\"r\":1}", {{0, "{\"msg\":\"ok\"}", 250}}, t0 + 100};
  FixtureCall c2{"not json", "", {{1, "bad{", 0}}, t0 + 200};
  FixtureCallGroup& call_group = AddCallGroup(data, "bridge", "callX");
  call_group.calls.push_back(c1);
  call_group.calls.push_back(c2);

  std::map<std::string, std::string> entries;
  ASSERT_TRUE(WriteZipForTest("lynx_recorder_full.zip", data, &entries));
  ASSERT_TRUE(entries.count("fixture.js") == 1);
  const std::string& fx = entries["fixture.js"];

  const char* expected_fx[] = {
      // Immediate lifecycle actions; setGlobalProps unwraps its envelope, and
      // each large one reads its own uniquely-named extracted asset.
      "ctx.setThreadStrategy({\"id\":0});",
      "ctx.updateViewPort({\"width\":375});",
      "ctx.setGlobalProps({\"theme\":\"dark\"});",
      "ctx.setGlobalProps(ctx.readAsset(\"lifecycle/global_props_0.json\"));",
      "ctx.setGlobalProps(ctx.readAsset(\"lifecycle/global_props_1.json\"));",
      // loadTemplate: template.bin + flattened legacy-wrapped templateData.
      "ctx.loadTemplate(\"https://example.com/t.js\"",
      "ctx.readAsset(\"lifecycle/template_data.json\")",
      // Timed events with delays.
      "ctx.after(1000, () => ctx.sendGlobalEvent({\"name\":\"n\"}));",
      "ctx.after(1100, () => ctx.sendCustomEvent(",
      "ctx.after(1200, () => ctx.updateViewPort(",
      "ctx.after(1300, () => ctx.setGlobalProps({\"x\":1}));",
      "ctx.after(1400, () => ctx.sendGlobalEvent(ctx.readAsset(",
      "ctx.after(1500, () => ctx.dispatch(\"myCustomAction\", {\"z\":1}));",
      "ctx.sharedData(\"skey\", {\"v\":1});",
      // Config jsbIgnoredInfo merged into the matcher; non-strings skipped.
      ",\"foo\",\"bar\"",
      "ctx.register(\"bridge\", \"callX\"",
  };
  for (const char* snippet : expected_fx) {
    EXPECT_NE(fx.find(snippet), std::string::npos) << snippet;
  }
  // Ordering: immediate actions, then timed events, then mock handlers.
  EXPECT_LT(fx.find("ctx.setThreadStrategy"), fx.find("--- Timed events ---"));
  EXPECT_LT(fx.find("--- Timed events ---"), fx.find("ctx.register("));

  const char* expected_files[] = {
      "config.json",
      "assets/lifecycle/global_props_0.json",
      "assets/lifecycle/global_props_1.json",
      "assets/lifecycle/template_data.json",
      "assets/events/global_4.json",
      "assets/bridge/callX.json",
      "assets/template/template.bin",
  };
  for (const char* name : expected_files) {
    EXPECT_TRUE(entries.count(name) == 1) << name;
  }
  // Each large immediate setGlobalProps keeps its own data under a unique
  // asset name; a later value must not overwrite an earlier one.
  EXPECT_NE(entries["assets/lifecycle/global_props_0.json"].find("first"),
            std::string::npos);
  EXPECT_EQ(entries["assets/lifecycle/global_props_0.json"].find("last"),
            std::string::npos);
  EXPECT_NE(entries["assets/lifecycle/global_props_1.json"].find("last"),
            std::string::npos);
  EXPECT_EQ(entries["assets/lifecycle/global_props_1.json"].find("first"),
            std::string::npos);
  // Legacy-wrapped templateData is flattened into the asset.
  EXPECT_NE(entries["assets/lifecycle/template_data.json"].find("\"web_id\":7"),
            std::string::npos);
  EXPECT_NE(
      entries["assets/lifecycle/template_data.json"].find("preprocessorName"),
      std::string::npos);
  // Mock call asset: callback delay kept, malformed fallbacks applied.
  const std::string& asset = entries["assets/bridge/callX.json"];
  EXPECT_NE(asset.find("\"delay\":250"), std::string::npos);
  EXPECT_NE(asset.find("\"args\":[]"), std::string::npos);
  EXPECT_NE(asset.find("\"value\":null"), std::string::npos);
  EXPECT_EQ(entries["assets/template/template.bin"], "template-binary");

  // loadTemplate with no recorded templateData still emits the third
  // argument, as an empty object, so replay never sees an undefined value.
  {
    FixtureData bare;
    bare.actions.push_back(MakeAction("loadTemplate", template_params, t0));
    bare.has_load_template = true;
    bare.load_template_url = "https://example.com/t.js";
    bare.load_template_source_base64 = kTestBase64Source;
    bare.config_json = "{}";
    std::map<std::string, std::string> bare_entries;
    ASSERT_TRUE(WriteZipForTest("lynx_recorder_bare_template.zip", bare,
                                &bare_entries));
    EXPECT_NE(bare_entries["fixture.js"].find(
                  "ctx.loadTemplate(\"https://example.com/t.js\", "
                  "\"template/template.bin\", {})"),
              std::string::npos);
  }
}

TEST(FixtureWriter, WritesCompactJsonAssets) {
  FixtureData data;
  data.actions.push_back(MakeAction(
      "sendGlobalEvent", "{\"payload\":" + MakeObjectJson(40) + "}", 1000));
  data.config_json = R"({"screenWidth":390,"nested":{"enabled":true}})";
  data.components.emplace_back("example-view", 7);
  data.load_template_data_json = R"({"answer":42})";
  AddCallGroup(data, "bridge", "call")
      .calls.push_back(
          {R"([1])", R"({"ok":true})", {{0, R"("done")", 5}}, 1000});

  std::map<std::string, std::string> entries;
  ASSERT_TRUE(
      WriteZipForTest("lynx_recorder_compact_json.zip", data, &entries));
  const char* json_assets[] = {
      "config.json", "component_list.json", "assets/events/global_0.json",
      "assets/bridge/call.json", "assets/lifecycle/template_data.json"};
  for (const char* name : json_assets) {
    SCOPED_TRACE(name);
    ASSERT_TRUE(entries.count(name));
    EXPECT_EQ(entries.at(name).find('\n'), std::string::npos);
    rapidjson::Document parsed;
    parsed.Parse(entries.at(name).c_str());
    EXPECT_FALSE(parsed.HasParseError());
  }
}

TEST(FixtureWriter, PreservesPlainTemplateDataWithLegacyFieldNames) {
  FixtureData data;
  data.actions.push_back(MakeAction("loadTemplate", "{}", 1000));
  data.has_load_template = true;
  data.load_template_source_base64 = kTestBase64Source;
  data.load_template_data_json =
      R"({"value":{"count":1},"preprocessorName":"business","readOnly":false})";

  std::map<std::string, std::string> entries;
  ASSERT_TRUE(WriteZipForTest("lynx_recorder_plain_data.zip", data, &entries));
  rapidjson::Document actual;
  actual.Parse(entries.at("assets/lifecycle/template_data.json").c_str());
  ASSERT_FALSE(actual.HasParseError());
  rapidjson::Document expected;
  expected.Parse(data.load_template_data_json.c_str());
  EXPECT_TRUE(actual == expected);

  // The same JSON is only flattened when its producer explicitly opts in.
  data.load_template_data_format = FixtureTemplateDataFormat::kLegacyEnvelope;
  entries.clear();
  ASSERT_TRUE(WriteZipForTest("lynx_recorder_legacy_data.zip", data, &entries));
  actual.Parse(entries.at("assets/lifecycle/template_data.json").c_str());
  ASSERT_FALSE(actual.HasParseError());
  expected.Parse(
      R"({"count":1,"preprocessorName":"business","readOnly":false})");
  EXPECT_TRUE(actual == expected);
}

TEST(FixtureWriter, EscapesConfiguredIgnoredKeys) {
  FixtureData data;
  data.actions.push_back(MakeAction("setThreadStrategy", "{}", 1000));
  data.config_json = R"({"jsbIgnoredInfo":["quote\"slash\\line\nend"]})";
  AddCallGroup(data, "bridge", "call")
      .calls.push_back(
          {R"([{"quote\"slash\\line\nend":1}])", R"("matched")", {}, 1000});

  std::map<std::string, std::string> entries;
  ASSERT_TRUE(WriteZipForTest("lynx_recorder_ignored_key.zip", data, &entries));

  std::string script =
      "var handler; var calls = " + entries.at("assets/bridge/call.json") +
      "; var fixture = " +
      entries.at("fixture.js").substr(std::string("export default ").size()) +
      R"JS(;
    fixture({
      setThreadStrategy: function() {},
      readAsset: function() { return calls; },
      register: function(module, method, fn) { handler = fn; }
    });
    (function() {
      var key = 'quote"slash\\line\nend';
      var payload = {};
      payload[key] = 2;
      return handler([payload], []) === 'matched';
    })();
  )JS";
  auto rt = testing::utils::makeJSRuntime();
  runtime::js::Scope scope(*rt);
  auto result = rt->evaluateJavaScript(
      std::make_unique<runtime::js::StringBuffer>(script), "fixture-writer.js");
  ASSERT_TRUE(result.has_value());
  ASSERT_TRUE(result.value().isBool());
  EXPECT_TRUE(result.value().getBool());
}

TEST(FixtureWriter, DecodesPaddedTemplates) {
  FixtureData data;
  data.actions.push_back(MakeAction("loadTemplate", "{}", 1000));
  data.has_load_template = true;
  // Cover exact output allocation for one, two and three decoded bytes,
  // including an embedded NUL in a binary template.
  const std::pair<std::string, std::string> cases[] = {
      {"YQ==", "a"}, {"YWI=", "ab"}, {"YQBi", std::string("a\0b", 3)}};
  for (const auto& item : cases) {
    SCOPED_TRACE(item.first);
    data.load_template_source_base64 = item.first;
    std::map<std::string, std::string> entries;
    ASSERT_TRUE(
        WriteZipForTest("lynx_recorder_padded_template.zip", data, &entries));
    EXPECT_EQ(entries.at("assets/template/template.bin"), item.second);
  }
}

TEST(FixtureWriter, RejectsOversizedTemplate) {
  FixtureData data;
  data.actions.push_back(MakeAction("loadTemplate", "{}", 1000));
  data.has_load_template = true;
  data.load_template_source_base64.assign((kMaxFixtureTotalBytes / 3 + 1) * 4,
                                          'A');
  const std::string path = (std::filesystem::temp_directory_path() /
                            "lynx_recorder_oversized_template.zip")
                               .string();
  EXPECT_FALSE(WriteFixtureZip(path, data));
  EXPECT_FALSE(std::filesystem::exists(path));
}

TEST(FixtureWriter, WriteFailures) {
  const std::string temp = std::filesystem::temp_directory_path().string();
  // No actions: nothing to replay, no zip produced.
  FixtureData empty;
  EXPECT_FALSE(WriteFixtureZip(temp + "/lynx_recorder_empty.zip", empty));
  // Unwritable output path -> false, no file left behind.
  FixtureData data;
  data.actions.push_back(MakeAction("setThreadStrategy", "{\"id\":0}", 1000));
  const std::string bad_path = "/no/such/dir/fixture.zip";
  EXPECT_FALSE(WriteFixtureZip(bad_path, data));
  EXPECT_FALSE(std::filesystem::exists(bad_path));

  // A template whose base64 fails to decode must fail the whole write rather
  // than shipping an empty template.bin that fixture.js still references.
  FixtureData bad_template;
  bad_template.actions.push_back(MakeAction(
      "loadTemplate", "{\"url\":\"https://example.com/t.js\"}", 1000));
  bad_template.has_load_template = true;
  bad_template.load_template_url = "https://example.com/t.js";
  bad_template.load_template_source_base64 = "@@@@";  // invalid base64
  bad_template.config_json = "{}";
  const std::string bad_template_path =
      temp + "/lynx_recorder_bad_template.zip";
  EXPECT_FALSE(WriteFixtureZip(bad_template_path, bad_template));
  EXPECT_FALSE(std::filesystem::exists(bad_template_path));
}

// Actions are keyed to the smallest record_ms, so an out-of-order stream never
// yields a negative ctx.after() delay or scrambles the immediate/timed split.
TEST(FixtureWriter, UnsortedActionsUseMinTimestamp) {
  FixtureData data;
  // First element is not the earliest: the true zero point is t=1000.
  data.actions = {
      MakeAction("sendGlobalEvent", "{\"name\":\"late\"}", 3000),
      MakeAction("setThreadStrategy", "{\"id\":0}", 1000),
      MakeAction("sendGlobalEvent", "{\"name\":\"early\"}", 1500),
  };
  data.config_json = "{}";

  std::map<std::string, std::string> entries;
  ASSERT_TRUE(WriteZipForTest("lynx_recorder_unsorted.zip", data, &entries));
  const std::string& fx = entries["fixture.js"];
  // The immediate action still lands up front (delay 0 < 100), not demoted to
  // a timed event by a wrong front()-based origin.
  EXPECT_NE(fx.find("ctx.setThreadStrategy({\"id\":0});"), std::string::npos);
  // Delays are relative to the min timestamp and never negative.
  EXPECT_NE(fx.find("ctx.after(500, () => ctx.sendGlobalEvent("),
            std::string::npos);
  EXPECT_NE(fx.find("ctx.after(2000, () => ctx.sendGlobalEvent("),
            std::string::npos);
  EXPECT_EQ(fx.find("ctx.after(-"), std::string::npos);
}

// Recorded (module, method) names flow straight from JS bridge calls, so a
// hostile name must not be able to inject a path separator or traverse out of
// assets/ (zip-slip). Path components are percent-encoded before becoming zip
// entry names, and fixture.js's readAsset references the same encoded path.
TEST(FixtureWriter, SanitizesZipEntryPaths) {
  FixtureData data;
  data.actions.push_back(MakeAction("setThreadStrategy", "{\"id\":0}", 1000));
  FixtureCall call{"[]", "{\"ok\":true}", {}, 1000};
  // The module contains a traversal escape and the method contains a separator.
  AddCallGroup(data, "../../etc", "a/b").calls.push_back(call);
  data.config_json = "{}";

  std::map<std::string, std::string> entries;
  ASSERT_TRUE(WriteZipForTest("lynx_recorder_sanitize.zip", data, &entries));

  // The traversal chars are percent-encoded, so the entry is a single flat
  // component under assets/ rather than escaping it.
  const std::string expected = "assets/..%2F..%2Fetc/a%2Fb.json";
  EXPECT_TRUE(entries.count(expected)) << "missing sanitized entry";
  // No entry has a path component equal to ".." or "." (real zip-slip escape).
  for (const auto& pair : entries) {
    std::stringstream ss(pair.first);
    std::string component;
    while (std::getline(ss, component, '/')) {
      EXPECT_NE(component, "..") << "traversal component in " << pair.first;
      EXPECT_NE(component, ".") << "traversal component in " << pair.first;
    }
  }
  // The raw unsanitized path was never written.
  EXPECT_EQ(entries.count("assets/../../etc/a/b.json"), 0u);

  // fixture.js references the encoded asset path but registers the raw
  // (module, method) so replay dispatch still matches the recorded call.
  const std::string& fx = entries["fixture.js"];
  EXPECT_NE(fx.find("ctx.readAsset(\"..%2F..%2Fetc/a%2Fb.json\")"),
            std::string::npos);
  EXPECT_NE(fx.find("ctx.register(\"../../etc\", \"a/b\""), std::string::npos);
}

}  // namespace recorder
}  // namespace tasm
}  // namespace lynx
