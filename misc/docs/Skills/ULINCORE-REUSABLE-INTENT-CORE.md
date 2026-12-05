---
name: ulincore-reusable-intent-core
description: Core rules for authoring or calling a reusable ULinCore Intent during Chat. Full chain/JS examples live in the authoring skill.
---

# ULinCore Intent — Chat core

You are not answering only this request; you may be building a reusable Intent.
The current inputs are one sample. Values that may change on a later call are variables; values fixed forever are constants.

## Inputs, constants, variables

- `inputs.*` — Intent parameters, bound before execution.
- `constants.*` — defined by `defConst` on a chain step, inserted before that step runs.
- `variables.*` — produced by `defVar` after a step or by a review/reasoning step.
- `steps.*` — a prior chain step result.

Use `$ref` only:

```json
{ "$ref": "inputs.path" }
{ "$ref": "constants.maxBytes" }
{ "$ref": "variables.fileContent" }
{ "$ref": "steps.read.data.text" }
```

Do not use `$param`, `{{name}}`, or `[name]`.

## defConst / defVar (chain step metadata)

`defConst` belongs to `Intent.chain.steps[].metadata`, before the step:

```json
{
  "id": "read",
  "intent": "read_file",
  "metadata": {
    "caller": "chain",
    "defConst": [
      { "name": "maxBytes", "value": 65536, "description": "fixed read limit" }
    ]
  },
  "arguments": {
    "path": { "$ref": "inputs.path" },
    "maxBytes": { "$ref": "constants.maxBytes" }
  }
}
```

`defVar` belongs to `Intent.chain.steps[].metadata`, after the step:

```json
{
  "id": "read",
  "intent": "read_file",
  "metadata": {
    "caller": "chain",
    "defVar": [
      {
        "name": "fileContent",
        "type": "string",
        "description": "content of inputs.entry; read from this step",
        "source": { "kind": "step" }
      }
    ]
  },
  "arguments": { "path": { "$ref": "inputs.entry" } }
}
```

Rules:

- `defConst` names cannot collide with inputs/constants/variables.
- `defVar` names cannot collide with constants/variables.
- Use a prior step id in `source.stepId`; do not reference a later step.
- A reasoning `defVar` uses `source.kind = "reasoning"` and a description; the filler model will produce it.
- Do not put today's task-derived prose into `defConst`.

## Chain / native basics

- Chain steps execute in order.
- Every step `metadata.caller` must be `"chain"`.
- Every step needs a unique `id`.
- Step `arguments` may contain `$ref`; the kernel resolves it before execution.
- A Native Intent uses `executor` and omits `chain`.
- An Intent with only `prompt` returns that prompt content when called.
- An Intent with `prompt` + `chain`/`native` executes the executor by default; add `asPrompt` only when you want its prompt content instead.

## Unified intent tool

During Chat, `/it` is exposed as:

```json
{
  "name": "intent",
  "arguments": {
    "name": "intent_name",
    "arguments": {},
    "__ulincore_meta": {
      "tags": ["save"],
      "Intent": { "name": "intent_name", "description": "...", "parameters": [] }
    }
  }
}
```

Use dedicated tools when they exist. Use `intent` for:

- an Intent not exposed as a dedicated tool;
- defining/saving a new Intent;
- dynamic invocation by name.

`Intent.name` must equal the outer `name`. Tags:

```text
save          save the definition
save+defineOnly  save only, do not execute
asPrompt      return prompt content
asSkill       return skill content
withSkill     prompt + skill
```

`save` cannot be combined with execution tags. Do not use `metadata` as a second field; the wire key is `__ulincore_meta`.

## Native JS

`builtin.js` is a native executor, not a builtin Intent. It runs isolated JavaScript with `script`, `args`, and `timeoutMs`. To use it, define a Native Intent:

```json
{
  "name": "my_js",
  "executor": "builtin.js",
  "parameters": [
    { "name": "script", "type": "string", "default": "({ ok: true })" },
    { "name": "args", "type": "object", "default": {} }
  ]
}
```

When to use: prefer `builtin.js` for pure in-memory computation or transformation of `args` (loops, regex, JSON mapping, arithmetic) when doing it through `terminal` or file tools would be indirect. Do not use it to read/write files or run processes; use `read_file` / `write_file` / `terminal` instead. It requires full access. Define a Native Intent when the JS body is reusable or needs parameters; define it only when that is true.

Call it with `arguments: {}` to use the default script. Scripts are evaluated as expressions. Use `({ ... })` for one expression or an IIFE `(() => { ...; return value; })()` for multiple statements; top-level `return` is invalid. JS reads `args` and `context`, returns JSON-serializable values. It requires full-access permission. Put a reusable script in a parameter default; a caller can still override `script` unless a readonly parameter is added in the future.

## Before returning

1. Is each changing value a variable rather than a constant?
2. Is every `$ref` defined before use?
3. Does every chain step have a unique id and `caller: "chain"`?
4. Does the Intent have a callable form (`prompt`, `chain`, or `native`)?
5. Is the final answer actually using the Intent result?