# Graph3D MCP tool reference

The MCP server exposes nine tools. Tool arguments are JSON objects. The server uses millimetres and degrees, stores paths relative to its workspace, rejects overwrites, and applies `apply_operations` atomically.

## Session tools

- `new_model` — `{}`. Clears the in-memory session.
- `open_model` — `{ "path": "parts/input.graph3d" }`. Opens an existing workspace-relative project.
- `inspect_model` — `{}`. Returns objects, operations, parameters, variables, variants, diagnostics, `next_id`, and recent changes.
- `save_model` — `{ "path": "parts/result.graph3d" }`. Saves an editable project under a new path.

## Inspection and export tools

- `planar_faces` — `{ "body": 2 }`. Returns face reference points and outward normals.
- `measure_body` — `{ "body": 2 }`. Returns `solid_count`, `min_mm`, `max_mm`, `size_mm`, and `volume_mm3`.
- `preview_body` — `{ "body": 2 }`. Returns an A4 orthographic PNG image.
- `export_body` — `{ "body": 2, "path": "release/result.step", "format": "step" }`. `format` is `step` or `pdf`. The path may end in `.step` or `.stp` for STEP output.

## `apply_operations`

Call it with `{ "operations": [ ... ] }`. Supported operation objects are:

```json
{"op":"sketch","plane":"XY","entities":[
  {"type":"circle","center":[0,0],"radius_mm":50}
]}
{"op":"extrude","sketch":1,"distance_mm":15}
{"op":"revolve","sketch":1,"axis":"U","offset_mm":0,"angle_deg":360}
{"op":"boolean","first":2,"second":3,"mode":"difference"}
{"op":"hole","body":2,"center_mm":[0,0,15],"outward":[0,0,1],"diameter_mm":10}
{"op":"edit_extrude","id":2,"distance_mm":20}
{"op":"edit_revolve","id":2,"axis":"U","offset_mm":0,"angle_deg":180}
{"op":"edit_hole","id":3,"diameter_mm":12}
{"op":"edit_entity","id":1,"entity_index":0,"geometry":{"type":"line","from":[0,0],"to":[20,0]}}
{"op":"edit_constraint","id":1,"constraint_index":0,"value":25}
{"op":"set_variable","name":"thickness","value":20}
{"op":"set_variable","name":"thickness","value":20,"active_variant_only":true}
{"op":"rebuild"}
```

Entity forms are `line` with `from` and `to` 2D points, `rectangle` with `from` and `to`, or `circle` with `center` and `radius_mm`. Sketch planes are `XY`, `XZ`, and `YZ`. Boolean modes are `union`, `difference`, and `intersection`. A batch can contain at most 32 operations and a sketch can contain at most 128 entities.

## Recommended call order

```text
new_model/open_model
inspect_model
apply_operations
inspect_model
planar_faces        # before a face hole
measure_body
preview_body        # when visual review is requested
save_model
export_body         # only after the saved result is validated
```

The server's MCP initialization response includes the same operational invariant. Treat a returned error or failed diagnostic as a failed CAD result, even if an earlier operation in the batch succeeded.
