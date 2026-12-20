---
name: graph3d-cad
description: "Build, inspect, edit, validate, and export parametric Graph3D CAD models through the local Graph3D MCP server or CLI. Use for Graph3D parts, assemblies, variants, drawings, STEP/PDF release, and model diagnostics."
---

# Graph3D CAD

Use this skill when the user asks the AI to create or change a Graph3D model, inspect its feature tree, produce a preview, or release STEP/PDF files. Read [references/mcp-tools.md](references/mcp-tools.md) when constructing an MCP tool call or when an operation schema matters. Read [references/workflows.md](references/workflows.md) for complete modeling and release patterns.

## Connection and workspace

- Prefer the installed `graph3d-mcp` server for CAD operations. It keeps a model in one MCP session and writes only inside the workspace passed to `--workspace`.
- Discover the executable instead of assuming a fixed installation path. On Windows it is beside `Graph3D.exe`, commonly `%LOCALAPPDATA%/Programs/Graph3D/graph3d-mcp.exe`. On Linux it is usually `/usr/bin/graph3d-mcp`.
- Use an absolute workspace path. Inside tool arguments use workspace-relative paths with `/`, for example `parts/flange.graph3d`.
- MCP sessions do not control the model currently open in the Graph3D GUI. If the user needs the open tab changed, use the built-in Graph3D chat or explicitly save a new file and ask them to open it.
- The server refuses to overwrite an existing project or export. Choose a new destination or inspect the workspace before saving.

## Modeling loop

1. Start with `new_model` for a new part or `open_model` for an existing `.graph3d` file.
2. Call `inspect_model` before editing. Use its `next_id`, operation list, variables, variants, diagnostics, and recent changes as the source of truth.
3. Plan dependent operations in one `apply_operations` batch. The batch is atomic and rolls back if any operation fails.
4. Use millimetres for lengths and degrees for angles. IDs come from `inspect_model.next_id`. Sketch and constraint indices start at zero.
5. Call `inspect_model` again after the batch. Resolve failed operations before saving.
6. Validate the requested result with `measure_body`. Use `planar_faces` before placing a hole on a face and use `preview_body` when the user needs visual confirmation.
7. Save the editable project with `save_model` under a new `.graph3d` path. Export STEP or PDF with `export_body` only after inspection and measurement.

Prefer an existing editable operation when a request is a parameter change. Use `edit_extrude`, `edit_revolve`, `edit_hole`, `edit_entity`, `edit_constraint`, or `set_variable` before rebuilding the whole model. For variants, set `active_variant_only` only when the change belongs to the active named variant. Keep the requested operation history and report the IDs changed.

For holes, supply `body`, a point on the selected planar face, its outward unit normal, and `diameter_mm`. Omit `depth_mm` for a through hole. Do not guess face orientation when `planar_faces` can provide it.

## Validation and response

- Check solid count, bounding-box size, volume, operation diagnostics, and the preview when those values matter to the request.
- State the saved and exported workspace-relative paths, body ID, key measurements, and any unresolved diagnostics.
- If a batch fails, inspect the error, correct the dependent IDs or geometry, and retry a corrected batch. Do not claim a model was saved until `save_model` returns successfully.
- Keep user files intact. Use new output names and avoid destructive filesystem operations unless the user explicitly requests them.

## Release and exchange

For all variants, use `graph3d-cli batch-export` instead of manually repeating exports. Use `--variant` for selected variants and `--base` for the base configuration. For STEP, DXF, or DWG compatibility checks, use `graph3d-cli exchange-export` and `graph3d-cli compare`, then report the exchange report's losses and inconclusive checks.
