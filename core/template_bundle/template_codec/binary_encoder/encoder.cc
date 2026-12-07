// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "core/template_bundle/template_codec/binary_encoder/encoder.h"

#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/renderer/css/unit_handler.h"
#include "core/renderer/tasm/config.h"
#include "core/runtime/lepus/bindings/renderer.h"
#include "core/runtime/lepus/bytecode_generator.h"
#include "core/runtime/lepus/exception.h"
#include "core/runtime/lepus/json_parser.h"
#include "core/runtime/lepus/vm_context.h"
#include "core/runtime/lepusng/quick_context.h"
#include "core/shell/runtime/mts/mts_runtime.h"
#include "core/template_bundle/template_codec/binary_encoder/css_encoder/css_parser.h"
#include "core/template_bundle/template_codec/binary_encoder/encode_tracer.h"
#include "core/template_bundle/template_codec/binary_encoder/encode_util.h"
#include "core/template_bundle/template_codec/binary_encoder/repack_binary_reader.h"
#include "core/template_bundle/template_codec/binary_encoder/repack_binary_writer.h"
#include "core/template_bundle/template_codec/binary_encoder/style_object_encoder/style_object_parser.h"
#include "core/template_bundle/template_codec/binary_encoder/template_binary_writer.h"
#include "core/template_bundle/template_codec/generator/base_struct.h"
#include "core/template_bundle/template_codec/generator/meta_factory.h"
#include "core/template_bundle/template_codec/generator/source_generator.h"
#include "core/template_bundle/template_codec/generator/template_parser.h"
#include "core/template_bundle/template_codec/generator/template_scope.h"
#include "core/template_bundle/template_codec/ttml_constant.h"
#include "quickjs/include/quickjs.h"
#ifdef OS_IOS
#include "trace-gc.h"
#else
#include "quickjs/include/trace-gc.h"
#endif
#include "third_party/rapidjson/document.h"
#include "third_party/rapidjson/stringbuffer.h"
#include "third_party/rapidjson/writer.h"

namespace lynx {
namespace tasm {

namespace {
#define IF_FAIL_RETURN                                  \
  if (!encoder_options.parser_result_) {                \
    return CreateErrorResult(encoder_options.err_msg_); \
  }

std::string GetExceptionMessage(LEPUSContext* ctx) {
  LEPUSValue exception_val = LEPUS_GetException(ctx);
  HandleScope func_scope(ctx, &exception_val, HANDLE_TYPE_LEPUS_VALUE);
  LEPUSValue val;
  const char* stack;
  const char* message = LEPUS_ToCString(ctx, exception_val);
  std::string ret = "quickjs: ";
  if (message) {
    ret += message;
    if (!LEPUS_IsGCMode(ctx)) LEPUS_FreeCString(ctx, message);
  }

  bool is_error = LEPUS_IsError(ctx, exception_val);
  if (is_error) {
    val = LEPUS_GetPropertyStr(ctx, exception_val, "stack");
    func_scope.PushHandle(&val, HANDLE_TYPE_LEPUS_VALUE);
    if (!LEPUS_IsUndefined(val)) {
      stack = LEPUS_ToCString(ctx, val);
      ret += stack;
      if (!LEPUS_IsGCMode(ctx)) LEPUS_FreeCString(ctx, stack);
    }
    if (!LEPUS_IsGCMode(ctx)) LEPUS_FreeValue(ctx, val);
  }
  if (!LEPUS_IsGCMode(ctx)) LEPUS_FreeValue(ctx, exception_val);
  return ret;
}
}  // namespace

std::unique_ptr<SourceGenerator> GetTTMLParser(
    const EncoderOptions& encoder_options) {
  return SourceGenerator::GenerateParser(encoder_options);
}

std::unique_ptr<SourceGenerator> ParserTTML(CSSParser* css_parser,
                                            EncoderOptions& encoder_options) {
  if (!encoder_options.generator_options_.silence_) {
    printf("    parsing ttml...\n");
  }

  if (encoder_options.source_generator_options_.enable_tt_for_full_version) {
    std::cout << "use enableTTForFullVersion..." << std::endl;
  }

  std::unique_ptr<lynx::tasm::SourceGenerator> ttml_parser =
      GetTTMLParser(encoder_options);
  if (!ttml_parser) {
    encoder_options.parser_result_ = false;
    encoder_options.err_msg_ =
        "No Parser Implementation for Non-Card and Non-DynamicComponent";
    return ttml_parser;
  }
  ttml_parser->SetClosureFix(
      encoder_options.generator_options_.lepus_closure_fix_);

  // if enable fiber arch, no need to parse ttml
  if (encoder_options.compile_options_.enable_fiber_arch_) {
    return ttml_parser;
  }

  CheckPackageInstance(
      encoder_options.generator_options_.app_type_ == APP_TYPE_CARD
          ? PackageInstanceType::CARD
          : PackageInstanceType::DYNAMIC_COMPONENT,
      encoder_options.generator_options_.source_content_obj_,
      encoder_options.err_msg_);

  // Prepare ttss ids
  std::unordered_map<std::string, uint32_t> ttss_ids;
  for (auto it = css_parser->fragments().begin();
       it != css_parser->fragments().end(); ++it) {
    ttss_ids.insert({it->first, it->second->id()});
  }
  ttml_parser->set_ttss_ids(ttss_ids);
  try {
    ttml_parser->Parse();
  } catch (lynx::lepus::ParseException& e) {
    std::string err_str =
        MakeErrorResult(e.msg_.c_str(), e.file_.c_str(), e.location_.c_str());
    encoder_options.parser_result_ = false;
    encoder_options.err_msg_ = err_str;
    return ttml_parser;
  } catch (lynx::lepus::CompileException& e) {
    std::string err_str = MakeErrorResult(e.message().c_str(), "", "");
    encoder_options.parser_result_ = false;
    encoder_options.err_msg_ = err_str;
    return ttml_parser;
  }
  return ttml_parser;
}

std::shared_ptr<lynx::runtime::MTSRuntime> GetVMContent(
    const EncoderOptions& encoder_options, runtime::ContextType ctx_type) {
  std::shared_ptr<lynx::runtime::MTSRuntime> vm_context(
      lynx::runtime::MTSRuntime::CreateContext(ctx_type));

  if (vm_context && vm_context->IsVMContext()) {
    lynx::runtime::MTSRuntime::ToVMContext(vm_context.get())
        ->SetSdkVersion(encoder_options.compile_options_.target_sdk_version_);
    lynx::runtime::MTSRuntime::ToVMContext(vm_context.get())
        ->SetClosureFix(encoder_options.generator_options_.lepus_closure_fix_);

    // only opt lepus bytecode when sdk version is greater than or equal to 3.8
    // and opt bytecode is enabled
    bool opt_lepus_bytecode =
        lynx::tasm::Config::IsHigherOrEqual(
            encoder_options.compile_options_.target_sdk_version_,
            FEATURE_OPT_LEPUS_BYTECODE) &&
        encoder_options.compile_options_.enable_opt_lepus_bytecode_;
    lynx::runtime::MTSRuntime::ToVMContext(vm_context.get())
        ->SetOptBytecode(opt_lepus_bytecode);
    lynx::runtime::MTSRuntime::ToVMContext(vm_context.get())
        ->SetNullPropAsUndef(encoder_options.source_generator_options_
                                 .lepus_null_prop_as_undef_);
  }
  vm_context->Initialize();

  // When encoder, $kTemplateAssembler only needs a pointer address.
  // It's address is not used, so we can provide any address.
  void* assembler = vm_context.get();
  if (vm_context->IsLepusNGContext()) {
    lynx::lepus::QuickContext* quick_ctx =
        lynx::runtime::MTSRuntime::ToQuickContext(vm_context.get());

    LEPUS_SetOptLepusNGPackageSize(
        LEPUS_GetRuntime(quick_ctx->context()),
        encoder_options.compile_options_.enable_opt_lepusng_bytecode_ ? 1 : 0);

    if (encoder_options.compile_options_.lepusng_debuginfo_outside_) {
      quick_ctx->set_debuginfo_outside(true);
      SetDebugInfoOutside(quick_ctx->context(), true);
    }
    LEPUSValue self =
        LEPUS_MKPTR(LEPUS_TAG_LEPUS_CPOINTER,
                    static_cast<runtime::MTSRuntime::Delegate*>(assembler));
    quick_ctx->RegisterGlobalProperty("$kTemplateAssembler", self);
  } else if (vm_context->IsVMContext()) {
    lynx::lepus::Value self(
        static_cast<runtime::MTSRuntime::Delegate*>(assembler));
    lynx::runtime::MTSRuntime::ToVMContext(vm_context.get())
        ->SetGlobalData("$kTemplateAssembler", self);
  }
  Renderer::RegisterBuiltin(vm_context.get(),
                            encoder_options.compile_options_.arch_option_);
  return vm_context;
}

std::unique_ptr<CSSParser> ParserCSS(EncoderOptions& encoder_options) {
  if (!encoder_options.generator_options_.silence_) {
    printf("    parsing ttss...\n");
  }

  auto css_parser =
      std::make_unique<CSSParser>(encoder_options.compile_options_);
  try {
    if (encoder_options.compile_options_.enable_fiber_arch_) {
      css_parser->ParseCSSForFiber(
          encoder_options.generator_options_.css_map_,
          encoder_options.generator_options_.css_source_);
    } else {
      css_parser->Parse(encoder_options.generator_options_.css_obj_);
    }
  } catch (lynx::lepus::ParseException& e) {
    std::string err_str =
        MakeErrorResult(e.msg_.c_str(), e.file_.c_str(), e.location_.c_str());
    encoder_options.parser_result_ = false;
    encoder_options.err_msg_ = err_str;
    return css_parser;
  } catch (lynx::lepus::CompileException& e) {
    std::string err_str = MakeErrorResult(e.message().c_str(), "", "");
    encoder_options.parser_result_ = false;
    encoder_options.err_msg_ = err_str;
    return css_parser;
  }
  return css_parser;
}

std::unique_ptr<StyleObjectParser> ParserStyleObject(
    EncoderOptions& encoder_options) {
  if (!encoder_options.generator_options_.silence_) {
    printf("    parsing style objects...\n");
  }
  auto style_object_parser =
      std::make_unique<StyleObjectParser>(encoder_options.compile_options_);
  try {
    if (encoder_options.compile_options_.enable_simple_styling_) {
      style_object_parser->Parse(
          encoder_options.generator_options_.style_objects_);
    } else {
      return nullptr;
    }
  } catch (lynx::lepus::ParseException& e) {
    std::string err_str =
        MakeErrorResult(e.msg_.c_str(), e.file_.c_str(), e.location_.c_str());
    encoder_options.parser_result_ = false;
    encoder_options.err_msg_ = err_str;
    return style_object_parser;
  } catch (lynx::lepus::CompileException& e) {
    std::string err_str = MakeErrorResult(e.message().c_str(), "", "");
    encoder_options.parser_result_ = false;
    encoder_options.err_msg_ = err_str;
    return style_object_parser;
  }
  return style_object_parser;
}

std::unique_ptr<TemplateBinaryWriter> EncodeTemplate(
    CSSParser* css_parser, StyleObjectParser* style_object_parser,
    SourceGenerator* ttml_parser, runtime::MTSRuntime* vm_context,
    EncoderOptions& encoder_options, EncodeTracer* trace) {
  if (!encoder_options.generator_options_.silence_) {
    printf("    encoding...\n");
    printf("engine version:%s\n", targetSdkVersion);
    printf("lepus version:%s\n", lepusVersion);
  }

  runtime::ContextType ctx_type = GetContextType(encoder_options);
  auto encoder = std::make_unique<TemplateBinaryWriter>(
      vm_context ? vm_context->GetMTSContext() : nullptr, ctx_type,
      encoder_options.generator_options_.silence_, ttml_parser, css_parser,
      style_object_parser,
      &encoder_options.generator_options_.air_parsed_styles_,
      &encoder_options.generator_options_.parsed_styles_,
      &encoder_options.generator_options_.element_template_,
      encoder_options.generator_options_.lepus_version_.c_str(),
      encoder_options.generator_options_.cli_version_,
      encoder_options.generator_options_.app_type_,
      encoder_options.generator_options_.config_,
      encoder_options.generator_options_.lepus_code_,
      encoder_options.generator_options_.lepus_code_filename_,
      encoder_options.generator_options_.lepus_chunk_code_,
      encoder_options.compile_options_,
      encoder_options.generator_options_.trial_options_,
      encoder_options.generator_options_.template_info_,
      encoder_options.generator_options_.js_code_,
      &encoder_options.generator_options_.custom_sections_,
      encoder_options.generator_options_.enable_debug_info_);
  encoder->SetEncodeTracer(trace);
  try {
    size_t binary_size = encoder->Encode();
    if (binary_size == 0) {
      std::stringstream ss;
      ss << "error: encode failed:";
      encoder_options.parser_result_ = false;
      encoder_options.err_msg_ = ss.str();
      return encoder;
    }
  } catch (lynx::lepus::CompileException& e) {
    std::string err_str = MakeErrorResult(e.message().c_str(), "", "");
    encoder_options.parser_result_ = false;
    encoder_options.err_msg_ = err_str;
    return encoder;
  }
  return encoder;
}

std::pair<std::vector<uint8_t>, std::string> GenerateEncodeResult(
    TemplateBinaryWriter* encoder, EncoderOptions& encoder_options) {
  auto encode_result = encoder->WriteToVector();
  uint32_t header_size = encoder->HeaderSize();
  auto& section_size_info = encoder->SectionSizeInfo();
  auto section_document = rapidjson::Document{};
  section_document.SetObject();
  auto& allocator = section_document.GetAllocator();
  section_document.AddMember("header", header_size, allocator);
  for (const auto& pair : section_size_info) {
    section_document.AddMember(
        rapidjson::Value(BinarySectionTypeToString(pair.first).c_str(),
                         allocator),
        rapidjson::Value(pair.second), allocator);
  }
  rapidjson::StringBuffer buf;
  rapidjson::Writer<rapidjson::StringBuffer> doc_writer(buf);
  section_document.Accept(doc_writer);
  std::string section_size = buf.GetString();

  // encode vector to buffer
  std::uint32_t size = encode_result.size() + sizeof(std::uint32_t);
  if (encoder_options.generator_options_.enable_ssr_ ||
      encoder_options.generator_options_.enable_cursor_) {
    std::vector<uint8_t> suffix;
    suffix.push_back(static_cast<uint8_t>(encoder->OffsetMap().size()));
    for (const auto& pair : encoder->OffsetMap()) {
      Range range = pair.second;
      range.start += sizeof(uint32_t);
      range.end += sizeof(uint32_t);
      suffix.push_back(pair.first);
      std::vector<uint8_t> start_vec(
          (uint8_t*)(&range.start),
          (uint8_t*)(&range.start) + sizeof(uint32_t));
      std::vector<uint8_t> end_vec((uint8_t*)(&range.end),
                                   (uint8_t*)(&range.end) + sizeof(uint32_t));
      suffix.insert(suffix.end(), start_vec.begin(), start_vec.end());
      suffix.insert(suffix.end(), end_vec.begin(), end_vec.end());
    }

    uint32_t magic = template_codec::kTasmSsrSuffixMagic;
    std::vector<uint8_t> magic_vec((uint8_t*)(&magic),
                                   (uint8_t*)(&magic) + sizeof(uint32_t));
    uint32_t suffix_size = suffix.size() + 2 * sizeof(uint32_t);
    std::vector<uint32_t> suffix_size_vec(
        (uint8_t*)(&suffix_size), (uint8_t*)(&suffix_size) + sizeof(uint32_t));
    suffix.insert(suffix.end(), suffix_size_vec.begin(), suffix_size_vec.end());
    suffix.insert(suffix.end(), magic_vec.begin(), magic_vec.end());

    size += suffix.size();
    encode_result.insert(encode_result.end(), suffix.begin(), suffix.end());
  }
  std::vector<std::uint8_t> prefix(
      (std::uint8_t*)&size, (std::uint8_t*)&(size) + sizeof(std::uint32_t));
  std::string sample = std::string(prefix.begin(), prefix.end()) +
                       std::string(encode_result.begin(), encode_result.end());
  auto str = std::make_unique<std::string>(sample);
  auto u_char_arr = reinterpret_cast<unsigned const char*>(str->c_str());
  auto length = sample.size();
  std::vector<uint8_t> buffer(u_char_arr, u_char_arr + length);

  if (!encoder_options.generator_options_.silence_) {
    printf("Binary Encode success! \n");
  }
  return std::make_pair(buffer, section_size);
}

lynx::tasm::EncodeResult EncodeInner(const std::string& options_str,
                                     EncodeTracer* trace) {
  // Reset before each compilation so the output is stable. The generator is
  // thread_local, so concurrent encodes on different threads do not interfere.
  sComponentInstanceIdGenerator = 0;

  // Parse input str to json object
  rapidjson::Document options;
  {
    TASM_ENCODE_TRACE_SCOPE(trace, ParseJSON);
    options.Parse(options_str);
  }
  if (options.HasParseError()) {
    // Options may be several MB; only echo the text around the error.
    constexpr size_t kErrorContextRadius = 128;
    const size_t offset = options.GetErrorOffset();
    const size_t begin =
        offset > kErrorContextRadius ? offset - kErrorContextRadius : 0;
    const std::string_view excerpt =
        std::string_view(options_str).substr(begin, 2 * kErrorContextRadius);
    std::stringstream ss;
    ss << "Parse '" << (begin > 0 ? "..." : "") << excerpt
       << (begin + excerpt.size() < options_str.size() ? "..." : "")
       << "' error. Source is not valid json file. "
       << options.GetParseErrorMsg()
       << " Error position: " << options.GetErrorOffset()
       << " Source length: " << options_str.size();
    return CreateErrorResult(ss.str());
  }

  // step 0: get encode options
  EncoderOptions encoder_options = [&]() {
    TASM_ENCODE_TRACE_SCOPE(trace, ParseEncodeOptions);
    return MetaFactory::GetEncoderOptions(options);
  }();
  IF_FAIL_RETURN

  // step 1: parser ttss
  std::unique_ptr<CSSParser> css_parser;
  {
    TASM_ENCODE_TRACE_SCOPE(trace, ParseCSS);
    css_parser = ParserCSS(encoder_options);
  }
  IF_FAIL_RETURN

  std::unique_ptr<StyleObjectParser> style_object_parser;
  {
    TASM_ENCODE_TRACE_SCOPE(trace, ParseStyleObject);
    style_object_parser = ParserStyleObject(encoder_options);
  }
  IF_FAIL_RETURN

  // step 2: compile ttml
  auto ttml_parser = ParserTTML(css_parser.get(), encoder_options);
  IF_FAIL_RETURN

  if (encoder_options.generator_options_.skip_encode_) {
    // If skip encode, return.
    std::vector<uint8_t> buffer;
    std::string css_diagnostics = css_parser->GetCSSDiagnosticsJson();
    return CreateSuccessResult(buffer, ttml_parser->GetLepusCode(), "", nullptr,
                               css_diagnostics);
  }

  // step 3: init vm context
  runtime::ContextType ctx_type = GetContextType(encoder_options);
  std::shared_ptr<lynx::runtime::MTSRuntime> vm_context;
  if (ctx_type == runtime::ContextType::VMContextType ||
      ctx_type == runtime::ContextType::LepusNGContextType) {
    vm_context = GetVMContent(encoder_options, ctx_type);
  }

  // step 4: encode template
  std::unique_ptr<TemplateBinaryWriter> encoder;
  {
    TASM_ENCODE_TRACE_SCOPE(trace, EncodeTemplate);
    encoder = EncodeTemplate(css_parser.get(), style_object_parser.get(),
                             ttml_parser.get(), vm_context.get(),
                             encoder_options, trace);
  }

  IF_FAIL_RETURN

  // Collect CSS diagnostics after encoding (includes custom sections).
  std::string css_diagnostics = css_parser->GetCSSDiagnosticsJson();

  // step 5: generate template
  auto res = GenerateEncodeResult(encoder.get(), encoder_options);

  // step 6: return success result
  return CreateSuccessResult(std::move(res.first), ttml_parser->GetLepusCode(),
                             res.second, encoder.get(), css_diagnostics);
}

lynx::tasm::EncodeResult encode_ssr_inner(const uint8_t* ptr, size_t buf_len,
                                          const std::string& mixin_data) {
  rapidjson::Document mix_doc;
  if (mix_doc.Parse(mixin_data).HasParseError()) {
    std::stringstream ss;
    ss << "error: mixin data is not valid json format! msg: "
       << mix_doc.GetParseErrorMsg()
       << ", position: " << mix_doc.GetErrorOffset();
    return CreateSSRErrorResult(EncodeSSRError::ERR_MIX_DATA, ss.str());
  }

  auto input_stream =
      std::make_unique<lynx::lepus::ByteArrayInputStream>(ptr, buf_len);
  std::shared_ptr<lynx::runtime::MTSRuntime> vm_context(
      lynx::runtime::MTSRuntime::CreateContext(
          runtime::ContextType::VMContextType));
  RepackBinaryReader reader(vm_context.get(), std::move(input_stream));

  if (!reader.DecodeHeader() || !reader.DecodeSuffix() ||
      !reader.DecodeString()) {
    return CreateSSRErrorResult(reader.error_code(), reader.error_message_);
  }

  lepus_value page_value;
  for (auto& m : mix_doc.GetObject()) {
    if (std::string(m.name.GetString()).compare("data") == 0) {
      page_value = lynx::lepus::jsonValueTolepusValue(m.value);
    }
  }
  if (page_value.IsNil()) {
    return CreateSSRErrorResult(EncodeSSRError::ERR_DATA_EMPTY,
                                "Mix Data Empty");
  }

  RepackBinaryWriter writer(reader.context()->GetMTSContext(),
                            reader.compile_options());
  writer.EncodeValue(&page_value);
  writer.EncodeString();

  std::vector<uint8_t> new_data_vec = writer.GetDataBuffer();
  std::map<uint8_t, Range> offset_map = reader.offset_map();
  uint32_t data_gap = 0;
  Range data_range =
      reader.is_card()
          ? offset_map[BinaryOffsetType::TYPE_PAGE_DATA]
          : offset_map[BinaryOffsetType::TYPE_DYNAMIC_COMPONENT_DATA];
  data_gap = new_data_vec.size() - data_range.size();

  if (reader.is_card()) {
    PageRoute route;
    if (!reader.DecodePageRoute(route)) {
      return CreateSSRErrorResult(reader.error_code(), reader.error_message_);
    }
    route.page_ranges[0].end += data_gap;
    writer.EncodePageRoute(route);
  } else {
    DynamicComponentRoute route;
    if (!reader.DecodeDynamicComponentRoute(route)) {
      return CreateSSRErrorResult(reader.error_code(), reader.error_message_);
    }
    route.dynamic_component_ranges[0].end += data_gap;
    writer.EncodeDynamicComponentRoute(route);
  }

  std::vector<uint8_t> new_template;
  writer.AssembleNewTemplate(ptr, buf_len, reader.suffix_size(),
                             reader.string_offset(), offset_map,
                             reader.is_card(), new_template);
  uint32_t total_size = new_template.size();
  std::vector<uint8_t> prefix(
      reinterpret_cast<const uint8_t*>(&total_size),
      reinterpret_cast<const uint8_t*>(&total_size) + sizeof(total_size));
  for (auto i = 0; i < prefix.size(); ++i) {
    new_template[i] = prefix[i];
  }

  return CreateSSRSuccessResult(new_template);
}

const char* reencode_template_debug_inner(const uint8_t* ptr, uint32_t len,
                                          const char* template_debug_url,
                                          BufferPool* pool) {
  auto input_stream =
      std::make_unique<lynx::lepus::ByteArrayInputStream>(ptr, len);
  std::shared_ptr<lynx::runtime::MTSRuntime> vm_context(
      lynx::runtime::MTSRuntime::CreateContext(
          runtime::ContextType::VMContextType));
  RepackBinaryReader reader(vm_context.get(), std::move(input_stream));

  if (!reader.DecodeHeader()) {
    return strdup(reader.error_message_.c_str());
  }

  std::string res_str;
  CompileOptions compile_options = reader.compile_options();
  if (!Config::IsHigherOrEqual(compile_options.target_sdk_version_,
                               FEATURE_HEADER_EXT_INFO_VERSION)) {
    res_str = MakeErrorResult(
        "template file sdk version error, should be 1.6 or higher", "", "");
    return strdup(res_str.c_str());
  }

  if (!reader.DecodeHeaderInfo()) {
    return strdup(reader.error_message_.c_str());
  }

  compile_options.template_debug_url_ = std::string(template_debug_url);

  RepackBinaryWriter writer(reader.context()->GetMTSContext(), compile_options);
  writer.EncodeHeaderInfo(compile_options);

  std::vector<uint8_t> new_template;
  writer.AssembleTemplateWithNewHeaderInfo(
      ptr, len, reader.header_ext_info_offset(), reader.header_ext_info_size(),
      new_template);
  uint32_t total_size = new_template.size();
  std::vector<uint8_t> prefix(
      reinterpret_cast<const uint8_t*>(&total_size),
      reinterpret_cast<const uint8_t*>(&total_size) + sizeof(total_size));
  for (auto i = 0; i < prefix.size(); ++i) {
    new_template[i] = prefix[i];
  }

  res_str = MakeRepackBufferResult(std::move(new_template), pool);
  return strdup(res_str.c_str());
}

std::string quickjsCheck(const std::string& sourceFileOrigin) {
  const char* sourceFile = sourceFileOrigin.c_str();
  LEPUSRuntime* rt;
  rt = LEPUS_NewRuntime();
  LEPUSContext* ctx = LEPUS_NewContext(rt);
  int eval_flags;
  LEPUSValue obj;

  eval_flags = LEPUS_EVAL_FLAG_COMPILE_ONLY | LEPUS_EVAL_TYPE_GLOBAL;
  obj = LEPUS_Eval(ctx, sourceFile, strlen(sourceFile), "", eval_flags);

  if (LEPUS_IsException(obj)) {
    std::string err_str =
        MakeErrorResult(GetExceptionMessage(ctx).c_str(), "", "");
    LEPUS_FreeContext(ctx);
    LEPUS_FreeRuntime(rt);
    return std::string(err_str.c_str());
  }

  std::string res_str = MakeSuccessResult().c_str();

  LEPUS_FreeContext(ctx);
  LEPUS_FreeRuntime(rt);
  return std::string(res_str.c_str());
}

lynx::tasm::EncodeResult encode(const std::string& options_str) {
  return encode(options_str, false);
}

lynx::tasm::EncodeResult encode(const std::string& options_str,
                                bool enable_trace) {
  std::unique_ptr<EncodeTracer> trace;
  if (enable_trace) {
    trace = std::make_unique<EncodeTracer>();
  }

  EncodeResult result;
  try {
    result = EncodeInner(options_str, trace.get());
  } catch (const lynx::lepus::Exception& e) {
    std::string err_str = MakeErrorResult(e.message().c_str(), "", "");
    result = CreateErrorResult(err_str.c_str());
  }
  if (trace != nullptr) {
    result.trace = trace->Finish();
  }
  return result;
}

lynx::tasm::EncodeResult encode_ssr(const uint8_t* ptr, size_t buf_len,
                                    const std::string& mixin_data) {
  return encode_ssr_inner(ptr, buf_len, mixin_data);
}

}  // namespace tasm
}  // namespace lynx

extern "C" {
lynx::tasm::BufferPool* createBufferPool() {
  return new lynx::tasm::BufferPool();
}

void dropBufferPool(lynx::tasm::BufferPool* pool) { delete pool; }

const uint8_t* readBufferPool_data(const lynx::tasm::BufferPool* pool,
                                   unsigned int index) {
  if (index < pool->buffers.size())
    return &pool->buffers[index][0];
  else
    return nullptr;
}

size_t readBufferPool_len(const lynx::tasm::BufferPool* pool,
                          unsigned int index) {
  if (index < pool->buffers.size())
    return pool->buffers[index].size();
  else
    return 0;
}

const char* reencode_template_debug(const uint8_t* ptr, uint32_t len,
                                    const char* template_debug_url,
                                    lynx::tasm::BufferPool* pool) {
  if (ptr == nullptr || len == 0) {
    std::string res_str =
        lynx::tasm::MakeErrorResult("template file is null!", "", "");
    return strdup(res_str.c_str());
  }
  if (template_debug_url == nullptr) {
    std::string res_str =
        lynx::tasm::MakeErrorResult("template debug url is empty!", "", "");
    return strdup(res_str.c_str());
  }
  return lynx::tasm::reencode_template_debug_inner(ptr, len, template_debug_url,
                                                   pool);
}

// execute flag:
// 1: do lepusCheck && lepus Execute
// 2: run quickjsCheck
// else: do lepusCheck
const char* lepusCheck(const char* sourceFile, char* targetSdkVersion,
                       int execute) {
  if (execute == 2) {
    return strdup(lynx::tasm::quickjsCheck(std::string(sourceFile)).c_str());
  }
  std::shared_ptr<lynx::runtime::MTSRuntime> context =
      lynx::runtime::MTSRuntime::CreateContext(
          lynx::runtime::ContextType::VMContextType);
  context->Initialize();
  lynx::lepus::Value obj(lynx::lepus::Dictionary::Create());
  context->SetGlobalData("exports", obj);
  // TODO(songshourui.null): when exec lepusCheck, pass the arch option. If miss
  // the option, use RADON_ARCH as default.
  lynx::tasm::Renderer::RegisterBuiltin(context.get(),
                                        lynx::tasm::ArchOption::RADON_ARCH);
  std::string err_str = lynx::lepus::BytecodeGenerator::GenerateBytecode(
      context->GetMTSContext(), sourceFile, targetSdkVersion);
  if (err_str.length() > 0) {
    return strdup(err_str.c_str());
  }
  if (execute == 1) {
    context->Execute(nullptr);
  }

  std::string res_str = lynx::tasm::MakeSuccessResult().c_str();
  return strdup(res_str.c_str());
}
}
