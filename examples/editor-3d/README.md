# Editor 3D Example

Shows `std.editor.volume`: one `use` line turns the game into a scene editor.
The palette lists the two `pub template` characters. In Place mode a click puts
the chosen one where the line of sight meets the ground. In any other mode a
click selects the nearest object under the cursor and draws a box around it.

Spawned characters are height-normalized on tick: a marker trait
(`CharacterScale.normalized`) starts `false`, and a rule scales the
transform so the model's bind-pose height equals `TARGET_HEIGHT`, then sets
the flag. This runs for palette spawns and scene-authored entities alike.

## Controls

| Input                  | Action                                          |
|------------------------|-------------------------------------------------|
| F1                     | Turn edit mode on or off                        |
| Palette click          | Choose a template and enter Place mode          |
| T                      | Enter Place mode                                |
| Click (Place mode)     | Place the chosen template on the ground         |
| Click (other modes)    | Select the object under the cursor              |
| W, then drag           | Move the selected object along the ground       |
| Right or middle drag   | Orbit; with Shift, move the focus point         |
| Wheel, `-`, `=`        | Go away or come closer                          |
| F                      | Go to the selected object                       |

Build and run from the project root (asset paths resolve against the process
working directory):

```
cmake --build build --target example_editor_3d_generated
./build/example_editor_3d_generated.exe
```

## Asset attribution

| File | Source | License |
|------|--------|---------|
| `../model-renderer/art/robot.glb` (shared) | [raylib examples](https://github.com/raysan5/raylib/tree/master/examples/models/resources/models/gltf), model by [@Quaternius](https://www.patreon.com/quaternius) | CC0 1.0 (Public Domain) |
| `../model-renderer/art/Crispoly-Characters-Mini-Red-Knight.glb` (shared) | Crispoly Characters pack, shipped with the model-renderer example | see model-renderer example |
