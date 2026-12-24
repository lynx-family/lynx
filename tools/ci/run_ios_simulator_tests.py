#!/usr/bin/env python3
# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.
# cspell:words bootstatus testmanagerd

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys


IDE_DISCONNECT = re.compile(
    rb"\bxctest\[\d+:\d+\] \[Default\] Exiting due to IDE disconnection\."
)
FAILED_TEST_CASE = re.compile(rb"(?m)^Test Case .+ failed \(")
# XCTest can record a lost session as a test failure. A clean early exit
# also has a generic message, so require the IDE disconnect log in both cases.
INTERRUPTED_TEST_FAILURE = re.compile(
    r"Lost connection to (?:test process|the test runner|testmanagerd)\.?|"
    r"The test runner exited with code 0 before finishing running tests\."
    r"(?: This may be due to your code calling 'exit', consider adding a "
    r"symbolic breakpoint on 'exit' to debug\.)?"
)


def run_attempt(xctestrun, simulator, output_dir):
    output_dir.mkdir(parents=True)
    with (output_dir / "test.log").open("wb") as log:
        with subprocess.Popen(
            [
                "./xctestrunner",
                "--xctestrun", xctestrun,
                "--work_dir", Path.cwd(),
                "--output_dir", output_dir,
                "test", "--id", simulator, "--platform", "ios_simulator",
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
        ) as runner:
            for line in runner.stdout:
                log.write(line)
                sys.stdout.buffer.write(line)
                sys.stdout.buffer.flush()
            return runner.wait()


def should_retry(status, output_dir):
    # xctestrunner uses 11 for both failed assertions and interrupted sessions.
    if status != 11:
        return False
    log = (output_dir / "test.log").read_bytes()
    if not IDE_DISCONNECT.search(log) or FAILED_TEST_CASE.search(log):
        return False
    try:
        summary = json.loads(subprocess.check_output(
            [
                "xcrun", "xcresulttool", "get", "test-results", "summary",
                "--path", output_dir / "test.xcresult",
            ],
            timeout=30,
        ))
    except (OSError, subprocess.SubprocessError, ValueError) as error:
        print(f"Could not verify XCTest results: {error}", flush=True)
        return False
    if not isinstance(summary, dict):
        return False
    failures = summary.get("testFailures")
    failed_count = summary.get("failedTests")
    # Require an entry for each reported failure before classifying the session.
    return (
        isinstance(failures, list)
        and type(failed_count) is int
        and 0 <= failed_count <= len(failures)
        and all(
            isinstance(failure, dict)
            and isinstance(failure.get("failureText"), str)
            and INTERRUPTED_TEST_FAILURE.fullmatch(failure["failureText"])
            for failure in failures
        )
    )


def create_retry_simulator(original):
    devices = json.loads(subprocess.check_output(
        ["xcrun", "simctl", "list", "devices", "available", "-j"], timeout=30
    ))["devices"]
    for runtime, entries in devices.items():
        for device in entries:
            if device["udid"] == original:
                return subprocess.check_output(
                    [
                        "xcrun", "simctl", "create", "Lynx XCTest retry",
                        device["deviceTypeIdentifier"], runtime,
                    ],
                    text=True,
                    timeout=60,
                ).strip()
    raise ValueError(f"Could not find simulator {original} in the available runtimes")


def write_github_file(variable, message):
    path = os.environ.get(variable)
    if path:
        with Path(path).open("a", encoding="utf-8") as output:
            output.write(f"{message}\n")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("xctestrun", type=Path)
    parser.add_argument("simulator")
    parser.add_argument("results_dir", type=Path)
    args = parser.parse_args()

    first = args.results_dir / "initial"
    status = run_attempt(args.xctestrun, args.simulator, first)
    if status == 0:
        return 0
    write_github_file("GITHUB_OUTPUT", "save-test-results=true")
    if not should_retry(status, first):
        return status

    print("::warning::XCTest lost its IDE connection. Retrying on a fresh simulator.", flush=True)
    retry_simulator = None
    try:
        retry_simulator = create_retry_simulator(args.simulator)
        subprocess.run(
            ["xcrun", "simctl", "bootstatus", retry_simulator, "-b"],
            check=True,
            timeout=180,
        )
        retry_status = run_attempt(args.xctestrun, retry_simulator, args.results_dir / "retry")
        outcome = "passed" if retry_status == 0 else f"failed (exit code {retry_status})"
        write_github_file(
            "GITHUB_STEP_SUMMARY",
            f"XCTest lost its IDE connection. The retry on a fresh simulator {outcome}.",
        )
        return retry_status
    except (OSError, subprocess.SubprocessError, ValueError, KeyError) as error:
        print(f"Could not run the XCTest retry: {error}", flush=True)
        return status
    finally:
        if retry_simulator:
            try:
                subprocess.run(
                    ["xcrun", "simctl", "delete", retry_simulator], check=True, timeout=30
                )
            except (OSError, subprocess.SubprocessError) as error:
                print(f"Could not delete the retry simulator: {error}", flush=True)


if __name__ == "__main__":
    sys.exit(main())
