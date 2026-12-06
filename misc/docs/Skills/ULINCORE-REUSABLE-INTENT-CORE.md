---
name: ulincore-reusable-intent-core
description: Core rules for defining or calling a reusable ULinCore Intent during Chat.
---

# ULinCore Intent — core

A reusable task is not the current answer. Current inputs are one sample.

## Values

- `inputs.*` — Intent parameters.
- `constants.*` — fixed with `defConst`.
- `variables.*` — recomputed with `defVar`.
- `steps.*` — an earlier step result.

Use `$ref` only. Never use `$param`, `{{name}}`, or `[name]`.

Step outputs inside a saved chain are addressed as `steps.<stepId>.data.<field>` (or `.content`). A step's `$ref` key is its `id` / `metadata.stepId`.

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

Rules: no name collision; `defVar` references a prior/current step; reasoning uses `source.kind="reasoning"`; do not bake today’s input values into `defConst`.

## Chain / native

- Steps run in order; unique `id`; `metadata.caller` is `"chain"`.
- Step `arguments` may use `$ref`; resolve before execution.
- Native Intent sets `executor` and omits `chain`.
- Prompt-only Intent returns prompt content. Chain/native executes by default; use `asPrompt` only to read its prompt instead.

## Unified intent tool

`/it` is `intent`:

```json
{"name":"tool","arguments":{},"__ulincore_meta":{"tags":["save"],"Intent":{"name":"tool","description":"...","parameters":[]}}}
```

Use a dedicated tool when it exists. Use `intent` for dynamic Intents or authoring.
`Intent.name` must equal the outer `name`.
`save` persists; `save` + `defineOnly` does not execute. Never mix `save` with execution tags.

During execution, `tags:["getDef"]` returns the saved Intent definition; it must be the only tag; caller may be present but is ignored, and no other metadata is allowed.

## Native JS

`builtin.js` is a native executor, not a builtin Intent. Define a Native Intent:

```json
{"name":"my_js","executor":"builtin.js","parameters":[
  {"name":"script","type":"string","default":"({ ok: true })"},
  {"name":"args","type":"object","default":{}}
]}
```

Use it for pure in-memory computation/transformation only; it has no filesystem/process/network access. It requires full access. Scripts are expressions: use `({ ... })` or an IIFE; top-level `return` is invalid. Put reusable scripts in a parameter default. If `args` is absent, top-level parameters (except `script`/`timeoutMs`) are exposed as `args`.

## Check

1. Changing value is a variable, not a constant.
2. Every `$ref` is defined before use.
3. Chain ids unique; caller is `chain`.
4. Intent has a callable form.
5. Final answer uses the Intent result.