# Copyright 2026 The IREE Authors
#
# Licensed under the Apache License v2.0 with LLVM Exceptions.
# See https://llvm.org/LICENSE.txt for license information.
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Exercise Gemma 4 named checkpoints against a supplied text package.

Use an undrafted KV-only package with checkpoint_capacity >= 1, the matching
gemma4_replay_stride and prefix_cache_capacity = 0. A fresh request must
recompute its entire input, even when the prompt spans a prefill chunk.
"""

import argparse
import tempfile
import time
from pathlib import Path
from urllib.parse import urlsplit

from loom_serve_testing.chat import request
from loom_serve_testing.http_harness import control, running_server


def result(reply):
    usage = reply["usage"]
    return (
        reply["text"],
        reply["finish_reason"],
        usage["prompt_tokens"],
        usage["completion_tokens"],
    )


def cached(reply):
    return reply["usage"]["prompt_tokens_details"]["cached_tokens"]


def check(address, model, key, prompt, question):
    def ask(session, messages, pin=None):
        return request(address, session, messages, 128, model=model, checkpoint=pin)

    headers = {"Content-Type": "application/json", "X-Loom-Model": model}
    path = "/v1/checkpoints/test"
    messages = [{"role": "user", "content": prompt}]
    root = ask(key, messages)
    if root["finish_reason"] != "stop" or not root["text"]:
        raise AssertionError((key, "incomplete root", result(root)))
    messages.append({"role": "assistant", "content": root["text"]})
    pin = control(address, "POST", path, 201, session=key, headers=headers)
    try:
        # The package appends four empty-channel tokens at generation time.
        frontier = root["usage"]["prompt_tokens"] - 4
        expected = frontier - frontier % 4
        if expected <= 0 or pin["position"] != expected:
            raise AssertionError((key, "wrong checkpoint frontier", pin, expected))
        for index, text in enumerate((question, "Reply with only SECOND.")):
            history = messages + [{"role": "user", "content": text}]
            fresh = ask(f"fresh-{key}-{index}", history)
            branch = ask(f"branch-{key}-{index}", history, "test")
            if cached(fresh) != 0 or cached(branch) != expected:
                raise AssertionError((key, "cache", cached(fresh), cached(branch)))
            if result(fresh) != result(branch) or not fresh["text"]:
                raise AssertionError((key, "divergence", result(fresh), result(branch)))

        # The retained KV ends before the answer. Its bytes must still match.
        edited = [messages[0], {"role": "assistant", "content": root["text"] + "X"}]
        edited.append({"role": "user", "content": question})
        try:
            ask(f"edited-{key}", edited, "test")
        except RuntimeError as exc:
            if "HTTP 400:" not in str(exc) or "does not extend" not in str(exc):
                raise
        else:
            raise AssertionError((key, "accepted an edited answer"))
        print(f"{key}: two branches matched, cached={expected}, edited answer rejected")
        return frontier % 4
    finally:
        control(address, "DELETE", path, 200, headers=headers)


def run(address, model):
    tails = set()
    for i in range(4):
        prompt = "Remember the code COBALT." + " More" * i + " Reply with only READY."
        tails.add(check(address, model, f"tail-{i}", prompt, "What was the code?"))
    if tails != set(range(4)):
        raise AssertionError(f"Missing boundary coverage: {tails}")
    check(address, model, "math", "Give only the sum of 37 and 54.", "Double it.")
    check(
        address,
        model,
        "long",
        "This is background text. " * 240
        + "Remember the name Marie and number 701. Reply with only OK.",
        "Give the number followed by the name.",
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server", required=True, type=Path)
    parser.add_argument("--model", required=True, type=Path)
    parser.add_argument("--model-id", required=True)
    parser.add_argument("--device", default="amdgpu://0")
    parser.add_argument("--memory-bytes", type=int, default=35000000000)
    args = parser.parse_args()
    command = [
        str(args.server.resolve()),
        f"--model={args.model.resolve()}",
        f"--device={args.device}",
        f"--memory_bytes={args.memory_bytes}",
        "--pool_backing=elastic",
        "--workers=2",
        "--listen=127.0.0.1:0",
    ]
    with tempfile.TemporaryDirectory() as directory:
        with running_server(command, Path(directory) / "server.log") as (_, endpoint):
            address = urlsplit("http://" + endpoint)
            deadline = time.monotonic() + 180
            while time.monotonic() < deadline:
                status = control(address, "GET", "/v1/status", 200)["data"][0]["loom"]
                if "error" in status:
                    raise RuntimeError(status["error"])
                if status["registration"] == "ready":
                    run(address, args.model_id)
                    return
                time.sleep(0.2)
            raise TimeoutError("Model registration did not complete")


if __name__ == "__main__":
    main()
