"""A plain OpenAI tool-calling agent used as the non-ULinCore control arm.

This is intentionally a normal ReAct-style agent, not a ULinCore wrapper:
it keeps a single chat history, calls the configured OpenAI-compatible
endpoint, executes file/Python tools in its own workspace, and returns text.
It has no Intent definitions, parameter references, saved chains or guard
metadata. It may preserve reusable work by writing ordinary helper files
inside the same workspace, just as a general coding agent can.
"""

from __future__ import annotations

import json
import os
import atexit
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path


SYSTEM_PROMPT = """You are a general-purpose tool-using agent working in a workspace.
Use the available tools to inspect inputs, perform calculations, write requested files and verify your result.
You may run Python for precise computation. Do not use the network unless the user asks for it.
If the user asks you to make a procedure reusable for later requests, you may save ordinary helper scripts or notes in the workspace.
Do not claim success unless the requested output and files actually exist and match the task."""


def _tool(name: str, description: str, properties: dict, required: list[str]) -> dict:
    return {
        "type": "function",
        "function": {
            "name": name,
            "description": description,
            "parameters": {
                "type": "object",
                "properties": properties,
                "required": required,
                "additionalProperties": False,
            },
        },
    }


TOOLS = [
    _tool(
        "read_file",
        "Read a UTF-8 text file in the workspace.",
        {"path": {"type": "string", "description": "Path relative to the workspace."}},
        ["path"],
    ),
    _tool(
        "write_file",
        "Write UTF-8 text to a file in the workspace, creating parent directories.",
        {
            "path": {"type": "string", "description": "Path relative to the workspace."},
            "content": {"type": "string", "description": "Exact text to write."},
        },
        ["path", "content"],
    ),
    _tool(
        "list_dir",
        "List files and directories under a workspace directory.",
        {"path": {"type": "string", "description": "Directory relative to the workspace; default is dot."}},
        [],
    ),
    _tool(
        "search_text",
        "Search UTF-8 files under a workspace directory for a literal substring.",
        {
            "pattern": {"type": "string", "description": "Literal text to search for."},
            "path": {"type": "string", "description": "Directory relative to the workspace; default is dot."},
        },
        ["pattern"],
    ),
    _tool(
        "run_python",
        "Run Python code with the workspace as current directory. Use it for exact calculations, JSON handling, or generating requested files. Standard library is available. Returned text is stdout/stderr.",
        {"code": {"type": "string", "description": "Python source code to execute."}},
        ["code"],
    ),
]


_PYTHON_SHIM_DIR: str | None = None


def _ensure_python_command() -> None:
    """Make `python3` and `python` resolve to the interpreter running this harness.

    Tool-using models commonly launch helper scripts with subprocess
    `['python3', ...]`. On this Windows host only the bundled `python.exe`
    exists, so expose a private copy named python3.exe and put its directory
    at the front of PATH. This is a harness environment fix, not a hint to the
    model and not a ULinCore feature.
    """
    global _PYTHON_SHIM_DIR
    if _PYTHON_SHIM_DIR is None:
        _PYTHON_SHIM_DIR = tempfile.mkdtemp(prefix="baseline-python3-")
        shutil.copy2(sys.executable, os.path.join(_PYTHON_SHIM_DIR, "python3.exe"))
        atexit.register(shutil.rmtree, _PYTHON_SHIM_DIR, True)
    python_dir = os.path.dirname(os.path.abspath(sys.executable))
    parts = [p for p in os.environ.get("PATH", "").split(os.pathsep) if p]
    wanted = [_PYTHON_SHIM_DIR, python_dir]
    os.environ["PATH"] = os.pathsep.join(wanted + [p for p in parts if p not in wanted])
    os.environ.setdefault("PYTHONHOME", sys.base_prefix)


class BaselineAgent:
    def __init__(self, workspace: str | Path, model_config: dict, max_rounds_per_turn: int | None = None):
        self.workspace = Path(workspace).resolve()
        self.workspace.mkdir(parents=True, exist_ok=True)
        self.model_config = model_config
        self.max_rounds_per_turn = max_rounds_per_turn
        self.messages: list[dict] = [{"role": "system", "content": SYSTEM_PROMPT}]
        self.total_usage = {"prompt_tokens": 0, "completion_tokens": 0, "total_tokens": 0}
        self.api_calls = 0
        _ensure_python_command()

    # -- workspace tools -------------------------------------------------
    def _path(self, value: str) -> Path:
        raw = Path(value)
        path = raw.resolve() if raw.is_absolute() else (self.workspace / raw).resolve()
        try:
            path.relative_to(self.workspace)
        except ValueError as exc:
            raise ValueError(f"path is outside workspace: {value}") from exc
        return path

    def _read_file(self, path: str) -> str:
        p = self._path(path)
        if not p.is_file():
            return f"ERROR: file not found: {path}"
        text = p.read_text(encoding="utf-8")
        if len(text) > 20000:
            return text[:20000] + f"\n[... truncated, total {len(text)} chars]"
        return text

    def _write_file(self, path: str, content: str) -> str:
        p = self._path(path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content, encoding="utf-8", newline="")
        return f"wrote {len(content)} chars to {path}"

    def _list_dir(self, path: str = ".") -> str:
        p = self._path(path or ".")
        if not p.is_dir():
            return f"ERROR: directory not found: {path}"
        rows = []
        for child in sorted(p.iterdir(), key=lambda x: x.name.lower()):
            try:
                rel = child.relative_to(self.workspace).as_posix()
            except ValueError:
                rel = child.name
            rows.append(rel + ("/" if child.is_dir() else ""))
        return "\n".join(rows) if rows else "(empty)"

    def _search_text(self, pattern: str, path: str = ".") -> str:
        p = self._path(path or ".")
        matches: list[str] = []
        if p.is_file():
            files = [p]
        else:
            files = sorted(p.rglob("*"))
        for file_path in files:
            if not file_path.is_file() or file_path.stat().st_size > 500000:
                continue
            try:
                text = file_path.read_text(encoding="utf-8")
            except (UnicodeDecodeError, OSError):
                continue
            for number, line in enumerate(text.splitlines(), 1):
                if pattern in line:
                    rel = file_path.relative_to(self.workspace).as_posix()
                    matches.append(f"{rel}:{number}: {line[:300]}")
                    if len(matches) >= 80:
                        return "\n".join(matches) + "\n[... truncated]"
        return "\n".join(matches) if matches else "(no matches)"

    def _run_python(self, code: str) -> str:
        handle = tempfile.NamedTemporaryFile("w", suffix=".py", delete=False, encoding="utf-8")
        script_path = handle.name
        try:
            handle.write(code)
            handle.close()
            env = os.environ.copy()
            env["PYTHONUTF8"] = "1"
            env["PYTHONHOME"] = sys.base_prefix
            completed = subprocess.run(
                [sys.executable, script_path],
                cwd=str(self.workspace),
                env=env,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=60,
            )
            output = completed.stdout or ""
            if completed.stderr:
                output += ("\n" if output else "") + "[stderr]\n" + completed.stderr
            if len(output) > 8000:
                output = output[:8000] + "\n[... truncated]"
            return f"exit_code={completed.returncode}\n{output}"
        except subprocess.TimeoutExpired:
            return "ERROR: Python execution timed out after 60 seconds"
        finally:
            try:
                os.unlink(script_path)
            except OSError:
                pass

    def _execute_tool(self, name: str, arguments: dict) -> str:
        try:
            if name == "read_file":
                return self._read_file(arguments.get("path", ""))
            if name == "write_file":
                return self._write_file(arguments.get("path", ""), arguments.get("content", ""))
            if name == "list_dir":
                return self._list_dir(arguments.get("path", "."))
            if name == "search_text":
                return self._search_text(arguments.get("pattern", ""), arguments.get("path", "."))
            if name == "run_python":
                return self._run_python(arguments.get("code", ""))
            return f"ERROR: unknown tool: {name}"
        except Exception as exc:  # Report tool failures to the model, like a normal agent loop.
            return f"ERROR: {type(exc).__name__}: {exc}"

    # -- model loop ------------------------------------------------------
    def _post_chat(self) -> tuple[dict, dict, int]:
        base_url = self.model_config["baseUrl"].rstrip("/")
        url = base_url + "/chat/completions"
        body = {
            "model": self.model_config["model"],
            "messages": self.messages,
            "tools": TOOLS,
            "tool_choice": "auto",
            "temperature": self.model_config.get("temperature", 0.2),
            "stream": False,
        }
        if int(self.model_config.get("maxTokens", 0) or 0) > 0:
            body["max_tokens"] = int(self.model_config["maxTokens"])
        raw = json.dumps(body, ensure_ascii=False).encode("utf-8")
        request = urllib.request.Request(
            url,
            data=raw,
            headers={
                "Content-Type": "application/json",
                "Authorization": "Bearer " + self.model_config["apiKey"],
            },
            method="POST",
        )
        started = time.perf_counter()
        last_error = None
        for attempt in range(3):
            try:
                with urllib.request.urlopen(request, timeout=300) as response:
                    payload = json.loads(response.read().decode("utf-8"))
                elapsed_ms = int((time.perf_counter() - started) * 1000)
                return payload, payload.get("usage", {}), elapsed_ms
            except Exception as exc:
                last_error = exc
                if attempt < 2:
                    time.sleep(2 * (attempt + 1))
        raise RuntimeError(f"model request failed: {last_error}")

    def send_turn(self, user_text: str) -> dict:
        started = time.perf_counter()
        self.messages.append({"role": "user", "content": user_text})
        record = {
            "user": user_text,
            "assistant_texts": [],
            "tool_calls": [],
            "usage": {"prompt_tokens": 0, "completion_tokens": 0, "total_tokens": 0},
            "api_calls": 0,
            "iterations": 0,
            "finish_reasons": [],
            "error": "",
            "wall_ms": 0,
        }
        while self.max_rounds_per_turn is None or record["iterations"] < self.max_rounds_per_turn:
            record["iterations"] += 1
            try:
                payload, usage, elapsed_ms = self._post_chat()
            except Exception as exc:
                record["error"] = str(exc)
                break
            record["api_calls"] += 1
            self.api_calls += 1
            for key in ("prompt_tokens", "completion_tokens", "total_tokens"):
                value = int(usage.get(key, 0) or 0)
                record["usage"][key] += value
                self.total_usage[key] += value
            choices = payload.get("choices") or []
            if not choices:
                record["error"] = f"no choices: {payload}"
                break
            choice = choices[0]
            message = choice.get("message") or {}
            finish_reason = choice.get("finish_reason")
            record["finish_reasons"].append(finish_reason)
            assistant_text = message.get("content") or ""
            if assistant_text:
                record["assistant_texts"].append(assistant_text)
            tool_calls = message.get("tool_calls") or []
            assistant_message = {
                "role": "assistant",
                "content": assistant_text,
            }
            if tool_calls:
                assistant_message["tool_calls"] = tool_calls
            self.messages.append(assistant_message)
            if not tool_calls:
                break
            for call in tool_calls:
                function = call.get("function") or {}
                name = function.get("name", "")
                raw_arguments = function.get("arguments", "{}")
                try:
                    arguments = json.loads(raw_arguments) if isinstance(raw_arguments, str) else raw_arguments
                except json.JSONDecodeError as exc:
                    arguments = {}
                    tool_result = f"ERROR: invalid JSON arguments: {exc}"
                else:
                    tool_result = self._execute_tool(name, arguments if isinstance(arguments, dict) else {})
                record["tool_calls"].append(
                    {
                        "id": call.get("id"),
                        "name": name,
                        "arguments": arguments if isinstance(arguments, dict) else {},
                        "result": tool_result,
                    }
                )
                self.messages.append(
                    {
                        "role": "tool",
                        "tool_call_id": call.get("id"),
                        "content": tool_result,
                    }
                )
            if finish_reason == "length":
                record["error"] = "model response hit max_tokens"
                break
        else:
            record["error"] = f"max tool rounds ({self.max_rounds_per_turn}) exceeded"
        record["wall_ms"] = int((time.perf_counter() - started) * 1000)
        record["final_text"] = record["assistant_texts"][-1] if record["assistant_texts"] else ""
        return record
