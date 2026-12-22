// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_CONSTANTS_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_CONSTANTS_H_

namespace lynx::shell {

// Shared field and View property keys across C++ hooks and bridge code.
inline constexpr char kHostScriptKeyRequest[] = "request";
inline constexpr char kHostScriptKeyViewId[] = "viewId";
inline constexpr char kHostScriptKeyUrl[] = "url";
inline constexpr char kHostScriptKeyBytes[] = "bytes";

// Shared error code strings reported across Host Script runtime modules.
inline constexpr char kHostScriptErrInvalidArgument[] = "INVALID_ARGUMENT";
inline constexpr char kHostScriptErrInvalidState[] = "INVALID_STATE";
inline constexpr char kHostScriptErrObservationUnsupported[] =
    "OBSERVATION_UNSUPPORTED";
inline constexpr char kHostScriptErrObservationUnavailable[] =
    "OBSERVATION_UNAVAILABLE";
inline constexpr char kHostScriptErrObservationTooLarge[] =
    "OBSERVATION_TOO_LARGE";
inline constexpr char kHostScriptErrUnsupportedCommand[] =
    "UNSUPPORTED_COMMAND";
inline constexpr char kHostScriptErrHsrDebugDisabled[] = "HSR_DEBUG_DISABLED";
inline constexpr char kHostScriptErrInvalidDomain[] = "INVALID_DOMAIN";
inline constexpr char kHostScriptErrInvalidScriptSource[] =
    "INVALID_SCRIPT_SOURCE";
inline constexpr char kHostScriptErrRuntimeShutdown[] = "RUNTIME_SHUTDOWN";
inline constexpr char kHostScriptErrRuntimeNotRunning[] = "RUNTIME_NOT_RUNNING";
inline constexpr char kHostScriptErrRuntimeNotReady[] = "RUNTIME_NOT_READY";
inline constexpr char kHostScriptErrRuntimeLoading[] = "RUNTIME_LOADING";
inline constexpr char kHostScriptErrRuntimeAllocationFailed[] =
    "RUNTIME_ALLOCATION_FAILED";
inline constexpr char kHostScriptErrRuntimeBindingsAttachFailed[] =
    "RUNTIME_BINDINGS_ATTACH_FAILED";
inline constexpr char kHostScriptErrRuntimeBindingsActivationFailed[] =
    "RUNTIME_BINDINGS_ACTIVATION_FAILED";
inline constexpr char kHostScriptErrThreadBindingsAttachFailed[] =
    "HOST_SCRIPT_THREAD_BINDINGS_ATTACH_FAILED";
inline constexpr char kHostScriptErrFrameworkInitFailed[] =
    "FRAMEWORK_INITIALIZATION_FAILED";
inline constexpr char kHostScriptErrSourceRuntimeDetached[] =
    "SOURCE_RUNTIME_DETACHED";
inline constexpr char kHostScriptErrTargetRuntimeDetached[] =
    "TARGET_RUNTIME_DETACHED";
inline constexpr char kHostScriptErrReentrantEvaluation[] =
    "REENTRANT_EVALUATION";
inline constexpr char kHostScriptErrAsyncResultUnsupported[] =
    "ASYNC_RESULT_UNSUPPORTED";
inline constexpr char kHostScriptErrResultNotJsonSerializable[] =
    "RESULT_NOT_JSON_SERIALIZABLE";
inline constexpr char kHostScriptErrJavaScriptCallFailed[] =
    "JAVASCRIPT_CALL_FAILED";
inline constexpr char kHostScriptErrResourcePlatformUnsupported[] =
    "RESOURCE_PLATFORM_UNSUPPORTED";
inline constexpr char kHostScriptErrResourceRootUnavailable[] =
    "RESOURCE_ROOT_UNAVAILABLE";
inline constexpr char kHostScriptErrResourceNotFound[] = "RESOURCE_NOT_FOUND";
inline constexpr char kHostScriptErrResourceReadFailed[] =
    "RESOURCE_READ_FAILED";
inline constexpr char kHostScriptErrResourceTooLarge[] = "RESOURCE_TOO_LARGE";
inline constexpr char kHostScriptErrInvalidUtf8[] = "INVALID_UTF8";

}  // namespace lynx::shell

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_HOST_SCRIPT_CONSTANTS_H_
