---
name: ulincore-reusable-intent-core
description: Core rules for defining or fulfilling a reusable ULinCore Intent during Chat.
---

# ULinCore Intent — core

A reusable task is not the current answer. Current inputs are one sample.

## Values

- `inputs.*` — Intent parameters.
- `constants.*` — fixed with `defConst`.
- `variables.*` — recomputed with `defVar`.
- `steps.*` — an earlier step result.

Use `$ref` only. Never use `$param`, `{{name}}`, or `[name]`.

Use `steps.<stepId>.data.<field>` or `steps.<stepId>.content` for earlier step results.

`$ref` is resolved while executing an Intent/chain or during generation. A plain Chat tool call does **not** resolve `$ref`; pass literal values there.
Changing value → variable. Fixed value → constant.

## Chain step metadata

`defConst` runs before its step:

```json
{"caller":"chain","defConst":[{"name":"maxBytes","value":65536,"description":"fixed limit"}]}
```

`defVar` runs after its step:

```json
{"caller":"chain","defVar":[{"name":"text","type":"string","description":"content of this step","source":{"kind":"step"}}]}
```

Rules: no name collision; do not bake today’s input values into `defConst`.
`defVar` declares a **variable** (`variables.*`), which is distinct from a raw step result
(`steps.*`). When a variable has no current `value`, it is produced by inference through
the filler during generation or chain reuse.
`source` describes the evidence used to infer it, not an alias:
- `source.kind="reasoning"`: infer from the variable description and available context.
- `source.kind="step"`: `source.stepId` names the producing step whose result is evidence
  (default to the current non-null step). `source.path` may point at a relevant field
  relative to `steps.<stepId>` (for example `"path":"data.value.count"`), but the variable
  is still an inferred value, not the raw step result. To use the raw result directly,
  reference `steps.*` in arguments/output.
`defVar.value` is only the current generation sample and is removed on save. If exact text
is required, reference `inputs.*` or a step-sourced variable whose description makes that
derivation explicit. `write_file` returns write status, not the written text.

### Step conditions (`when`)

When defining a chain in `__ulincore_meta.Intent`, put optional `constraints` in the relevant step’s `metadata`. Plain Chat calls cannot carry direct `__ulincore_meta.constraints`.

If changing an input or earlier result only changes an argument, use `$ref` and omit `constraints`. If it determines whether an action may run, put the condition on that action, even if it holds for the current sample. For example, after reading an index, read details only if the index contains the requested marker:

```json
{
  "id": "readDetails",
  "intent": "read_file",
  "arguments": {"path":{"$ref":"inputs.detailPath"}},
  "metadata": {
    "caller": "chain",
    "constraints": [
      {"when":{"left":{"$ref":"steps.readIndex.content"},"op":"contains","right":{"$ref":"inputs.marker"}}}
    ]
  }
}
```

Each item requires one `when` object. Add a sibling `because` string only to explain a non-obvious reason for that condition. All conditions must pass before the step runs. By default a false condition stops the chain and reports the reason if supplied. Only a full Intent definition may put an integer `onFalse` branch index at the step’s top level (on a step with non-empty `constraints`) to continue at that branch’s first step; working calls and `__ulincore_meta` cannot carry `onFalse`.

Use literals allowed by the rules or `$ref` to inputs, constants (including this step’s `defConst`), earlier variables or earlier results. This step’s result and `defVar` are unavailable. Use `==` or `!=` for JSON equality, `contains` for substring or array membership, and `>`, `<`, `>=`, `<=` for numbers.

## Chain / native

- Use `"chain": [[step, ...]]`.
- Steps run in order; unique `id`; `metadata.caller` is `"chain"`.
- Step `arguments` may use `$ref`; resolve before execution.
- Step results are `steps.<id>.data.<field>` or `.content`. `builtin.js` results are uniformly under `data.value`: scripts return `{ value: ... }`; a legacy script return without `value` is wrapped by the executor.
- Native Intent sets `executor` and omits `chain`.
- Prompt-only Intent returns prompt content. Chain/native executes by default; use `asPrompt` only to read its prompt instead.

## Unified intent tool

`/it` is `intent`:

```json
{"name":"tool","arguments":{},"__ulincore_meta":{"tags":["save"],"Intent":{"name":"tool","description":"...","parameters":[]}}}
```

Prefer dedicated tools with business parameters at the top level. For dynamic Intents or authoring, use `intent` with business parameters in `arguments`.
During generation, both forms accept `defConst`, `defVar` and `constraints` in top-level `__ulincore_meta` alongside `stepId`.
`Intent.name` must equal the outer `name`.
`save` persists; `save` + `defineOnly` does not execute. Never mix `save` with execution tags.

During execution, `tags:["getDef"]` returns the saved Intent definition; it must be the only tag; caller may be present but is ignored, and no other metadata is allowed.

## Native JS

`builtin.js` is a native executor, not a builtin Intent. Define a Native Intent:

```json
{"name":"my_js","executor":"builtin.js","parameters":[
  {"name":"script","type":"string","default":"({ value: { ok: true } })"},
  {"name":"args","type":"object","default":{}}
]}
```

Use it for pure in-memory computation/transformation only; it has no filesystem/process/network access. It requires full access. Scripts are expressions: use `({ ... })` or an IIFE; top-level `return` is invalid. Put reusable scripts in a parameter default. If `args` is absent, top-level parameters (except `script`/`timeoutMs`) are exposed as `args`. Return `{ value: ... }`; reference the result as `steps.<id>.data.value`. A legacy return without `value` is wrapped under `data.value` by the executor.

## Check

1. Changing value is a variable, not a constant.
2. Every `$ref` is defined before use.
3. Step IDs are unique. Each step uses `metadata.caller: "chain"`.
4. Intent can be fulfilled.
5. Final answer uses the Intent result.
