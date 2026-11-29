# stdlib-render Specification

## Purpose
Define the shipped stdlib rendering surface and the current backend-backed runtime behavior for sprite, mesh, and light-related rendering features.

## Requirements

### Requirement: std.render.meshes exposes the shipped mesh, billboard, and light trait surface
The `std.render.meshes` module SHALL expose the passive 3D render and light traits currently declared in the shipped stdlib module. A light's brightness SHALL be its `color`: a light has no separate intensity field, and a channel above 1 makes the light brighter in that channel.

#### Scenario: Mesh renderer trait fields
- **WHEN** `use std.render.meshes as mesh` is imported and a unit applies `mesh.Renderer`
- **THEN** the entity has fields: `mesh: mesh_id` (let), `material: material_id` (let), `visible: bool`, `cast_shadow: bool`, `color: color`

#### Scenario: Billboard renderer trait fields
- **WHEN** `use std.render.meshes as mesh` is imported and a unit applies `mesh.BillboardRenderer`
- **THEN** the entity has fields: `texture: texture_id` (let), `size: vec2`, `color: color`, `visible: bool`

#### Scenario: PointLight trait fields
- **WHEN** `use std.render.meshes as mesh` is imported and a unit applies `mesh.PointLight`
- **THEN** the entity has fields: `color: color`, `range: float`, `enabled: bool`

#### Scenario: DirectionalLight trait fields
- **WHEN** `use std.render.meshes as mesh` is imported and a unit applies `mesh.DirectionalLight`
- **THEN** the entity has fields: `direction: vec3`, `color: color`, `enabled: bool`

#### Scenario: Intensity field rejected
- **WHEN** a unit sets `intensity = 1.5` on a `mesh.PointLight`
- **THEN** the compiler reports that `PointLight` has no field `intensity`

#### Scenario: Brighter light
- **WHEN** two enabled point lights at the same place have colors `#FFFFFFFF` and `#FFFFFFFF * 1.5`
- **THEN** the second light's frame light data is 1.5 times the first's in red, green and blue

### Requirement: std.render.meshes.Renderer color tints the resolved placeholder material
`Renderer.color` SHALL act as a multiplicative tint on the mesh's resolved material color, identically to how `BillboardRenderer.color` already tints its texture: the default `#FFFFFFFF` applies no tint, and any other value multiplies the resolved material color.

#### Scenario: Default color leaves the placeholder material color unchanged
- **WHEN** a `Renderer`-mesh entity has `Renderer.color` left at its default `#FFFFFFFF`
- **THEN** the backend renders that entity's mesh using the material's resolved color unmodified

#### Scenario: Non-default color tints the placeholder material color
- **WHEN** a `Renderer`-mesh entity has `Renderer.color` set to a non-default value
- **THEN** the backend renders that entity's mesh using the material's resolved color multiplied by `Renderer.color`

---

### Requirement: Mesh asset placeholder resolution selects sphere or cube geometry by asset id
When a `mesh` asset resolves to placeholder geometry, the backend SHALL select a placeholder sphere when the asset's declared path/id contains the substring `sphere`, and SHALL otherwise generate a placeholder cube (existing, unchanged default).

#### Scenario: Asset id containing "sphere" resolves to sphere geometry
- **WHEN** a `mesh` asset's declared path contains the substring `sphere` (for example `"models/sphere_lowpoly.mesh"`)
- **THEN** the backend generates placeholder sphere geometry for that mesh instead of a cube

#### Scenario: Asset id without "sphere" resolves to cube geometry
- **WHEN** a `mesh` asset's declared path does not contain the substring `sphere`
- **THEN** the backend generates placeholder cube geometry for that mesh, matching current behavior

---

### Requirement: std.render.meshes declares the current stdlib-owned mesh and light extern rules
The shipped `std.render.meshes` module SHALL declare the currently implemented stdlib-owned extern rules for mesh rendering and light registration.

#### Scenario: MeshRenderer declaration matches shipped stdlib
- **WHEN** `std.render.meshes` is imported
- **THEN** the module declares `extern rule MeshRenderer` with filter entries `std.transform.volume.WorldTransform` and `Renderer`

#### Scenario: PointLightRender declaration matches shipped stdlib
- **WHEN** `std.render.meshes` is imported
- **THEN** the module declares `extern rule PointLightRender` with filter entries `std.transform.volume.WorldTransform` and `PointLight`

#### Scenario: DirectionalLightRender declaration matches shipped stdlib
- **WHEN** `std.render.meshes` is imported
- **THEN** the module declares `extern rule DirectionalLightRender` with filter entry `DirectionalLight`

#### Scenario: BillboardRenderer trait is exposed without a stdlib-declared auto-included extern rule
- **WHEN** `std.render.meshes` is imported
- **THEN** the module exposes `BillboardRenderer` as a trait
- **AND** the shipped stdlib module does not declare an `extern rule BillboardRenderer`

#### Scenario: Mesh rendering is backend-backed
- **WHEN** a program imports `std.render.meshes` and the recognized `MeshRenderer` extern rule is scheduled
- **THEN** generated output binds to backend-library 3D mesh rendering behavior for entities with `std.transform.volume.WorldTransform` and mesh `Renderer`
- **AND** mesh/material handles resolve through the asset/runtime infrastructure before drawing visible meshes in the cpp-entt backend-owned 3D render pass

#### Scenario: Visible mesh is submitted
- **WHEN** a supported backend schedules `MeshRenderer` for an entity with `std.transform.volume.WorldTransform`, `Renderer.visible = true`, and resolvable mesh/material handles
- **THEN** the backend records one mesh submission for that entity using the entity's world transform and renderer asset handles

#### Scenario: Invisible mesh skips drawing
- **WHEN** mesh rendering is invoked with `Renderer.visible = false`
- **THEN** the backend does not draw that entity in the mesh pass or record a mesh submission for it

#### Scenario: Point lights are backend-backed
- **WHEN** a program imports `std.render.meshes` and the recognized `PointLightRender` extern rule is scheduled
- **THEN** generated output binds to backend-library point-light registration behavior for entities with `std.transform.volume.WorldTransform` and `PointLight`
- **AND** enabled point lights contribute a registration event through the backend runtime adapter

#### Scenario: Directional lights are backend-backed
- **WHEN** a program imports `std.render.meshes` and the recognized `DirectionalLightRender` extern rule is scheduled
- **THEN** generated output binds to backend-library directional-light registration behavior for entities with `DirectionalLight`
- **AND** enabled directional lights contribute a registration event through the backend runtime adapter

### Requirement: Backend-backed point lights contribute to backend-backed mesh shading
For supported backend-owned 3D render paths, recognized `std.render.meshes.PointLightRender` behavior SHALL provide per-frame point-light inputs consumed by backend-backed mesh rendering rather than only non-visual registration accounting.

#### Scenario: Enabled point lights affect mesh-rendering inputs
- **WHEN** a supported backend schedules `PointLightRender` and `MeshRenderer` in the same frame for enabled lights and visible meshes
- **THEN** the backend-backed mesh rendering path receives point-light data from the registered lights for that frame

#### Scenario: Disabled point lights do not affect mesh-rendering inputs
- **WHEN** a `std.render.meshes.PointLight` has `enabled = false`
- **THEN** the backend does not contribute that light to the frame's mesh-lighting inputs

### Requirement: Backend-backed directional lights contribute to backend-backed mesh and model shading
For supported backend-owned 3D render paths, recognized `std.render.meshes.DirectionalLightRender` behavior SHALL provide per-frame directional-light inputs consumed by backend-backed mesh and model rendering, rather than only non-visual registration accounting.

#### Scenario: Enabled directional light affects mesh-rendering inputs
- **WHEN** a supported backend schedules `DirectionalLightRender` and `MeshRenderer` in the same frame for an enabled light and a visible mesh
- **THEN** the backend-backed mesh rendering path receives directional-light data from the registered light for that frame

#### Scenario: Enabled directional light affects model-rendering inputs
- **WHEN** a supported backend schedules `DirectionalLightRender` and a model-rendering extern rule in the same frame for an enabled light and a visible model
- **THEN** the backend-backed model rendering path receives directional-light data from the registered light for that frame

#### Scenario: Disabled directional light does not affect mesh- or model-rendering inputs
- **WHEN** a `std.render.meshes.DirectionalLight` has `enabled = false`
- **THEN** the backend does not contribute that light to the frame's mesh- or model-lighting inputs

### Requirement: std.render.meshes point-light behavior supports representative multi-light scenes
The shipped `std.render.meshes.PointLight` surface SHALL be sufficient for representative multi-light scenes where at least two enabled point lights contribute to the same backend-backed mesh render frame.

#### Scenario: Two point lights can coexist in one frame
- **WHEN** two enabled `PointLight` entities are present in a supported backend-backed mesh scene
- **THEN** both lights are eligible to contribute to that frame's mesh-lighting behavior

---

### Requirement: current render-spec coverage reflects implemented binding and adapter tests
Current stdlib render coverage SHALL reflect the binding and runtime-adapter tests that exist in the shipped backends rather than promising broader behavioral coverage than is currently implemented.

#### Scenario: Recognized sprite and animation binding is covered in cpp-entt
- **WHEN** the cpp-entt backend test suite runs
- **THEN** it verifies that recognized sprite-renderer and animated-sprite extern rules bind to the EnTT backend runtime adapters

#### Scenario: Representative render adapter behavior is covered in runtime stdlib tests
- **WHEN** runtime stdlib tests run against the shipped backend runtime adapters
- **THEN** they verify representative sprite submission, mesh submission, point-light registration, and missing-asset diagnostics through backend adapter entry points

---

### Requirement: std.render.shapes ShapeType includes a Circle variant

The `std.render.shapes` module SHALL expose `ShapeType.Circle` alongside the existing `ShapeType.Rectangle`. `Circle` SHALL NOT require a new `Shape` trait field: a `Circle`-typed `Shape` reuses the existing `size.x` field as the circle's diameter, and `size.y` is ignored for that shape.

#### Scenario: ShapeType enum exposes Circle
- **WHEN** `use std.render.shapes as shapes` is imported
- **THEN** `shapes.ShapeType.Circle` is a valid enum value alongside `shapes.ShapeType.Rectangle`

#### Scenario: Circle shape uses size.x as diameter
- **WHEN** an entity applies `shapes.Shape` with `type = shapes.ShapeType.Circle` and `size = vec2(d, anything)`
- **THEN** the shape's effective diameter is `d`, and `size.y` has no effect on the drawn circle

### Requirement: Shape exposes an origin field for its render pivot

The `Shape` trait SHALL expose `var origin: vec2 = vec2(0.0, 0.0)`: the offset from `WorldTransform.position` to the shape's un-rotated reference point — the top-left corner for `ShapeType.Rectangle`, the center for `ShapeType.Circle`. The default `(0.0, 0.0)` SHALL reproduce this renderer's original position-is-top-left (`Rectangle`) / position-is-center (`Circle`) placement.

#### Scenario: Default origin preserves the original reference point
- **WHEN** a `Shape` entity does not set `origin`
- **THEN** its effective origin is `(0.0, 0.0)`, and its render placement matches this renderer's behavior before `origin` existed

#### Scenario: Non-default origin shifts the render placement
- **WHEN** a `Shape` entity sets `origin = size / 2`
- **THEN** a `Rectangle` shape's un-rotated top-left corner is `position - origin` (i.e. the rectangle is centered on `position`), and a `Circle` shape's center is `position - origin`

### Requirement: Entities can be hidden per viewport
`std.render.visibility` SHALL declare `pub relation HiddenIn` with `from: tv.WorldTransform` and `to: std.camera.viewport.Viewport`, stored or kept by games like any relation. While `HiddenIn` holds `(e, v)`, no stdlib 3D renderer SHALL draw `e` in viewport `v`. Every other viewport SHALL draw `e` as before. With no `HiddenIn` rows, rendering SHALL be unchanged. The stdlib 3D renderers are the mesh, model, 3D text and volume renderers. A volume is hidden through its volume entity, which then needs a `WorldTransform`.

#### Scenario: Minimap markers
- **WHEN** a keep rule keeps `HiddenIn(marker, main)` for every minimap marker and `HiddenIn(model, minimap)` for every unit model
- **THEN** the main viewport draws models and no markers, and the minimap viewport draws markers and no models

#### Scenario: No rows
- **WHEN** a program imports `std.render.visibility` and has no `HiddenIn` rows
- **THEN** every viewport draws exactly what it drew before

#### Scenario: Hidden in one of two split-screen views
- **WHEN** `HiddenIn(marker, left)` holds and the screen has viewports `left` and `right`
- **THEN** the marker is drawn in `right` only

#### Scenario: Row removed with the viewport
- **WHEN** a viewport entity is destroyed
- **THEN** its `HiddenIn` rows are removed, and nothing else changes
