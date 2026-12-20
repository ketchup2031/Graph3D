# Graph3D workflows

## New parametric part

1. Ask for missing dimensions only when the requested geometry cannot be determined. If the user permits invented dimensions, choose readable round millimetre values and state them.
2. Make a closed sketch on the required plane, then add an `extrude` or `revolve` operation.
3. Add booleans and holes after the primary solid exists. Query `planar_faces` before each face-based hole.
4. Inspect the tree, measure the target body, and preview it. Save a new `.graph3d` project.

## Edit an existing project

Open the project and inspect it first. Match the user's request to existing operation IDs. Prefer parameter edits or variables because they preserve the feature tree and dependent drawings. Rebuild, inspect diagnostics, measure, and save under a new name. Mention if an imported body has no editable history.

## Batch release

For a family project, use:

```powershell
graph3d-cli batch-export --input examples/bushing-family.graph3d --output build/bushing-export
```

Add `--variant Name` once per selected variant. Add `--base` when the base configuration is also required. Check the JSON report and the process exit code. Code `0` means all requested releases succeeded, code `2` means one or more variants failed, and code `1` means the command or input failed.

## Exchange check

Export the Graph3D source with `exchange-export`, obtain a file saved by the other CAD system, and compare them with `graph3d-cli compare`. Report geometric differences, unsupported properties, and `inconclusive` results separately. STEP preserves geometry and selected assembly metadata, while native Graph3D history, formulas, and mates are not reconstructed from a generic exchange file.
