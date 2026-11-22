"""CyToolsCore host for the native CyTextLab analysis engine."""

import argparse
from contextlib import ExitStack
import ctypes
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
from threading import Event, Thread

from cytools_core import CyToolError, Runtime, load_manifest
from cytools_core.communication import register_operations
from cytools_core.model_hub import ModelHubClient, register_model_hub
from cytools_core.shared_installation import InstallationStorage, register_operations as register_storage_operations
from cytools_core.transports.cli import run_cli


ROOT = Path(__file__).resolve().parent
BIN = ROOT.parent
PACKAGE = BIN.parent
AI_TOOLS = {"ai.almanach", "ai.detectrl_x"}


class TextLabRuntime(Runtime):
    def close(self, timeout=10):
        # An in-flight C++ call can only check cancellation when it returns.
        # Keep its engine and workspace alive until Core confirms shutdown.
        while True:
            try:
                super().close(timeout=timeout)
                return
            except CyToolError as error:
                if error.code != "Busy":
                    raise


class NativeEngine:
    def __init__(self, plugins, cache):
        try:
            self.library = ctypes.CDLL(str(BIN / "CyTextLabEngine.dll"))
        except OSError as error:
            raise CyToolError("MissingDependency", "Cannot load the CyTextLab native engine") from error
        library = self.library
        library.cytextlab_open.argtypes = [ctypes.c_wchar_p, ctypes.c_wchar_p]
        library.cytextlab_open.restype = ctypes.c_void_p
        library.cytextlab_invoke.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p]
        library.cytextlab_invoke.restype = ctypes.c_void_p
        library.cytextlab_free.argtypes = [ctypes.c_void_p]
        library.cytextlab_free.restype = None
        library.cytextlab_close.argtypes = [ctypes.c_void_p]
        library.cytextlab_close.restype = None
        self.cache = Path(cache).resolve() if cache else PACKAGE / "data" / "models"
        self.handle = library.cytextlab_open(str(self.cache), plugins)
        if not self.handle:
            raise CyToolError("InitializationFailed", "Cannot initialize the CyTextLab native engine")

    def invoke(self, operation, parameters):
        request = json.dumps(parameters, allow_nan=False, ensure_ascii=False).encode("utf-8")
        pointer = self.library.cytextlab_invoke(self.handle, operation.encode("ascii"), request)
        if not pointer:
            raise CyToolError("AnalysisFailed", "The native engine returned no result")
        try:
            response = json.loads(ctypes.string_at(pointer))
        finally:
            self.library.cytextlab_free(pointer)
        if "error" in response:
            error = response["error"]
            raise CyToolError(error["code"], error["message"])
        return response["result"]

    def close(self):
        self.library.cytextlab_close(self.handle)


def create_runtime(data_dir, engine, lifetime):
    descriptor = load_manifest(ROOT / "CyTool.json")
    runtime = TextLabRuntime(descriptor, data_dir)

    def handler(operation):
        def run(context, parameters):
            context.cancellation.check()
            result = engine.invoke(operation, parameters)
            context.cancellation.check()
            return result

        return run

    def estimate_tool(parameters, _backend, _model):
        if parameters["tool"] in AI_TOOLS:
            return {"ramBytes": 3 * 1024**3, "cpuThreads": 1}
        return {"ramBytes": 128 * 1024**2, "cpuThreads": 1}

    for operation in descriptor["operations"]:
        name = operation["id"]
        if name == "cytextlab_run_tool":
            runtime.register(name, handler(name), estimate=estimate_tool)
        else:
            runtime.register(name, handler(name))

    register_operations(runtime)
    register_storage_operations(runtime, PACKAGE)
    tools = engine.invoke("cytextlab_list_tools", {})["tools"]
    if any(tool["id"] in AI_TOOLS for tool in tools):
        hub = lifetime.enter_context(ModelHubClient(start_service=False, request_timeout_ms=3000))
        register_model_hub(runtime, client=hub, local_models=lambda: engine.invoke("local_models", {}))
    return runtime


def install_model(engine, storage, name, ca_bundle, progress=None, pause=None):
    model = engine.invoke("model_installation", {"name": name})
    if model["installed"]:
        return model["installed"]
    storage.apply_environment()
    if ca_bundle:
        certificates = Path(ca_bundle).resolve()
        if not certificates.is_file():
            raise CyToolError("MissingDependency", "The specified TLS certificate bundle was not found")
        os.environ["SSL_CERT_FILE"] = str(certificates)

    def check_pause():
        if pause and pause.is_set():
            raise CyToolError("Paused", "Download paused. Select Download or resume to continue.", recoverable=True)

    # The native store publishes a revision after verifying the copied files.
    complete, last_report = 0, 0
    files = {}
    for artifact in model["artifacts"]:
        check_pause()
        def report(received, _size):
            nonlocal last_report
            total = complete + received
            if progress and (total < last_report or total - last_report >= 1024 * 1024):
                progress({"phase": "downloading", "bytes": total})
                last_report = total

        result = storage.download(artifact["url"], sha256=artifact["sha256"], size=artifact["size"],
                                  revision=model["revision"], progress=report, pause=pause)
        check_pause()
        if result["state"] != "Completed":
            raise CyToolError(result["state"], result.get("action", "The model download could not complete."),
                              recoverable=True)
        files[artifact["filename"]] = result["path"]
        complete += artifact["size"]
        if progress:
            progress({"phase": "downloading", "bytes": complete})
            last_report = complete

    check_pause()
    target = engine.cache
    target.mkdir(parents=True, exist_ok=True)
    if shutil.disk_usage(target).free < complete:
        raise CyToolError("InsufficientDiskSpace", f"Free {complete:,} bytes in {target} to install the model.")
    if progress:
        progress({"phase": "installing", "bytes": complete})
    return engine.invoke("install_model", {"name": name, "artifacts": files})


def emit(message):
    print(json.dumps(message, ensure_ascii=True), flush=True)


def main(arguments):
    parser = argparse.ArgumentParser(add_help=False, allow_abbrev=False)
    parser.add_argument("--plugins", default=str(BIN / "plugins"))
    parser.add_argument("--model-cache")
    parser.add_argument("--install-model", choices=("almanach", "detectrl-x"))
    parser.add_argument("--ca-bundle")
    parser.add_argument("--stdio", action="store_true")
    parser.add_argument("--install-progress", action="store_true")
    storage_actions = parser.add_mutually_exclusive_group()
    storage_actions.add_argument("--storage-status", action="store_true")
    storage_actions.add_argument("--storage-mode", choices=("local", "shared"))
    parser.add_argument("--shared-root")
    settings, command = parser.parse_known_args(arguments)
    actions = [settings.install_model, settings.stdio, settings.storage_status, settings.storage_mode]
    if sum(map(bool, actions)) > 1 or (any(actions) and command):
        parser.error("Select only one command")
    if settings.ca_bundle and not settings.install_model:
        parser.error("--ca-bundle requires --install-model")
    if settings.install_progress and not settings.install_model:
        parser.error("--install-progress requires --install-model")
    if settings.shared_root and settings.storage_mode != "shared":
        parser.error("--shared-root requires --storage-mode shared")

    storage = InstallationStorage(PACKAGE)
    if settings.storage_status or settings.storage_mode:
        if settings.storage_mode:
            emit(storage.configure(download_mode=settings.storage_mode, shared_root=settings.shared_root))
        else:
            emit(storage.status())
        return 0

    with ExitStack() as lifetime:
        if settings.install_model:
            engine = NativeEngine(settings.plugins, settings.model_cache)
            lifetime.callback(engine.close)
            pause = None
            if settings.install_progress:
                pause = Event()
                def wait_for_pause():
                    os.read(sys.stdin.fileno(), 1)
                    pause.set()
                Thread(target=wait_for_pause, daemon=True).start()
            path = install_model(engine, storage, settings.install_model, settings.ca_bundle,
                                 emit if settings.install_progress else None, pause)
            if settings.install_progress:
                emit({"installed": path})
            else:
                sys.stdout.buffer.write((path + "\n").encode("utf-8"))
            return 0

        command = command or ["mcp"]
        if "--data-dir" not in command:
            if "mcp" in command and "--connect" not in command:
                data_dir = lifetime.enter_context(tempfile.TemporaryDirectory(prefix="cytextlab-mcp-"))
            else:
                data_dir = Path(os.environ.get("LOCALAPPDATA") or tempfile.gettempdir()) / "CyTextLab" / "cytools"
            command = ["--data-dir", str(data_dir), *command]

        try:
            storage.apply_environment()
        except (CyToolError, OSError, ValueError) as error:
            print(f"CyTextLab installation storage: {error}", file=sys.stderr)

        def factory(data_dir):
            engine = NativeEngine(settings.plugins, settings.model_cache)
            lifetime.callback(engine.close)
            return create_runtime(data_dir, engine, lifetime)

        return run_cli(factory, command)


if __name__ == "__main__":
    try:
        raise SystemExit(main(sys.argv[1:]))
    except (CyToolError, OSError, ValueError) as error:
        details = error.to_dict() if isinstance(error, CyToolError) else {"code": "InstallationError", "message": str(error)}
        print(json.dumps({"error": details}, ensure_ascii=True), file=sys.stderr)
        raise SystemExit(1)
