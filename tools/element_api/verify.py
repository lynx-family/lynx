# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

"""Check the handwritten edges of the generated Fiber registry."""

import re

from contract import ROOT, check

RUNTIME = ROOT / "core/runtime"
BINDINGS = RUNTIME / "lepus/bindings"
REGISTRY = RUNTIME / "lepusng/bindings/renderer_ng.cc"


def verify_registration(source):
    # Restrict the two existing registration paths. Flag a new path for review
    # even if it would overwrite an existing name rather than add one.
    def compact(text):
        return re.sub(r"//[^\n]*|/\*.*?\*/|\s+", "", text, flags=re.DOTALL)

    code = compact(source)
    registry = """
        Renderer::GetBuiltinFunctionsForFiber(int32_t& size) {
          constexpr static runtime::RenderBindingFunction kFuncs[] = {
            #include "core/runtime/element_api/fiber_registry.inc"
          };
          size = sizeof(kFuncs) / sizeof(kFuncs[0]);
          return kFuncs;
        }
    """
    check(compact(registry) in code, "handwritten Fiber registry or incorrect size")
    fast_path = "RegisterFiberFastPathFunctions(runtime::MTSRuntime* context) { (void)context; }"
    check(compact(fast_path) in code, "unreviewed Fiber fast path")
    dispatch = """
        case ArchOption::FIBER_ARCH:
          funcs = GetBuiltinFunctionsForFiber(size);
          break;
        default:
          funcs = GetBuiltinFunctionsForRadon(size);
      }
      context->RegisterGlobalFunction(funcs, size);
      if (option == ArchOption::FIBER_ARCH && enable_element_api_new_registration) {
        RegisterFiberFastPathFunctions(context);
      }
    }
    """
    check(
        code.count("RegisterGlobalFunction(") == 1 and compact(dispatch) in code,
        "unreviewed global registration",
    )


def native_guards(source):
    # Capture only direct count checks. A handler may validate additional
    # constraints later or in another function. Do not infer types from C++.
    source = re.sub(r"//[^\n]*|/\*.*?\*/", "", source, flags=re.DOTALL)
    bodies = re.findall(
        r"^(?:RENDERER_FUNCTION_CC\((\w+)\)|lepus::Value RendererFunctions::(\w+)"
        r"\([^)]*\))\s*\{([^\n}]*\}|.*?^\})",
        source,
        re.DOTALL | re.MULTILINE,
    )
    result = {}
    for macro, method, body in bodies:
        match = re.search(r"CHECK_ARGC_(EQ|GE)\(\s*\w+,\s*(\d+)\)", body)
        exact = re.search(r"\bargc\s*!=\s*(\d+)\s*\|\|", body)
        if match:
            result[macro or method] = match[1] + match[2]
        elif exact:
            result[macro or method] = "EQ" + exact[1]
        else:
            result[macro or method] = "-"
    return result


def verify(groups):
    verify_registration(REGISTRY.read_text(encoding="utf-8"))
    guards = native_guards(
        "\n".join(
            (BINDINGS / f).read_text(encoding="utf-8")
            for f in ("renderer_functions.cc", "custom_layout_binding.cc")
        )
    )
    for name, ops in groups.items():
        impl = ops[0].name
        check(impl in guards, f"{name}: missing implementation {impl}")
    return guards
