# render-picture-layer Specification

## Purpose

Define the picture layer: frame-local drawn pose and drawn color values that Cactus rules project and that renderers draw in place of the simulation's values, so visual effects never change the simulation.

## Requirements

### Requirement: Drawn pose and drawn color traits
`std.transform.flat` SHALL declare `pub trait DrawnPose` with `position: vec2`, `rotation: float` and `scale: vec2`. `std.transform.volume` SHALL declare `pub trait DrawnPose` with `position: vec3`, `rotation: quat` and `scale: vec3`. `std.render.picture` SHALL declare `pub trait DrawnColor` with `tint: color = #FFFFFFFF` and `glow: color = #00000000`. Any rule SHALL be able to project a volume `DrawnPose`.

#### Scenario: Projection lasts one frame
- **WHEN** a rule projects a volume `DrawnPose` for an entity in one frame and not in the next
- **THEN** the entity has a `DrawnPose` during the first frame's render and none during the second

#### Scenario: A flat change lasts one frame
- **WHEN** a rule projects `PoseChange` with `shift = (4, 0)` for a flat entity at (100, 100) in one frame and not in the next
- **THEN** its `DrawnPose.position` is (104, 100) during the first frame's render and (100, 100) during the second

### Requirement: Picture layer group
`std.render.layers` SHALL declare a group `picture` in `core.render` that every drawing layer runs after.

#### Scenario: Picture rules run before renderers
- **WHEN** a rule in `group: layers.picture` projects `DrawnPose` on `core.render`
- **THEN** every stdlib renderer of that frame sees the projected value

### Requirement: Renderers draw the drawn pose when it exists
A stdlib renderer that draws an entity at its `WorldTransform` SHALL draw it at the entity's `DrawnPose` of the same flavour when the entity has one this frame, and at its `WorldTransform` otherwise. This SHALL hold for sprites, shapes, 2D and 3D text labels, meshes, models and point lights. Every renderer that draws a size SHALL multiply it by the pose's scale. A renderer SHALL NOT write `WorldTransform`, its own trait, `DrawnPose` or `DrawnColor`.

#### Scenario: Shifted shape
- **WHEN** a shape's `WorldTransform.position` is (100, 100) and its projected `DrawnPose.position` is (104, 100)
- **THEN** the shape is drawn at (104, 100) and `WorldTransform.position` is still (100, 100)

#### Scenario: Scaled shape
- **WHEN** a rectangle of size (10, 10) has a projected `DrawnPose.scale` of (2, 0.5)
- **THEN** it is drawn 20 wide and 5 tall, and `WorldTransform.scale` is unchanged

#### Scenario: Flat and volume in one program
- **WHEN** a program projects a flat `DrawnPose` for a shape and a volume `DrawnPose` for a model
- **THEN** each is drawn at its own projected pose

### Requirement: Renderers apply the drawn color when it exists
When the entity has a `DrawnColor` this frame, a stdlib renderer with a color field of its own SHALL use that color times `tint` plus `glow`, per channel in float with no clamp; otherwise its own color. The result SHALL reach the output as its own color does: one 8-bit conversion for an 8-bit consumer, raw for a light uniform. This SHALL hold for the renderers above and for directional lights.

#### Scenario: Tinted and flashed
- **WHEN** a shape's color is `#808080FF` and its `DrawnColor` has `tint = #FFFFFF80` and `glow = #40000000`
- **THEN** it is drawn with color `#C0808080` within one step per channel, and `Shape.color` is unchanged

#### Scenario: Flash above white
- **WHEN** a white shape and a white point light on one entity get a `DrawnColor` with `glow = #80000000`
- **THEN** the shape is drawn with red 255, and the light's uploaded color has red 1.5 within float rounding

#### Scenario: No picture
- **WHEN** an entity has no `DrawnPose` and no `DrawnColor` this frame
- **THEN** it is drawn exactly as before this capability existed

#### Scenario: Two drawn things on one entity
- **WHEN** an entity carries a red `Shape` and a white `TextLabel` and a `DrawnColor` with `tint = #FFFFFF80`
- **THEN** the shape is drawn half-transparent red and the label half-transparent white

### Requirement: Viewports draw through the camera's drawn pose
A viewport SHALL draw through its volume camera entity's `DrawnPose` when the entity has one this frame, and through its `WorldTransform` otherwise. `std.camera.volume.CameraView` and the functions that read it SHALL use the camera's `WorldTransform` only.

#### Scenario: Shaken camera
- **WHEN** a rule projects a `DrawnPose` for a camera entity, moved 0.1 units from its `WorldTransform`
- **THEN** the viewport's picture is drawn from the moved pose, and `to_screen` returns the same value as with no projection

### Requirement: Picture change traits
`std.render.picture` SHALL declare `pub trait PoseChange` (`shift: vec2`, `turn: float`, `scale: vec2 = (1, 1)`) and `pub trait ColorChange` (`tint` and `glow`, with the defaults of `DrawnColor`). A rule SHALL change a flat picture by projecting them, never a flat `DrawnPose` or a `DrawnColor`. A `ColorChange` on a volume entity SHALL become its `DrawnColor`.

#### Scenario: Hand-made shift
- **WHEN** a rule in `layers.picture` projects `PoseChange` with `shift = (4, 0)` for a shape at (100, 100)
- **THEN** the shape is drawn at (104, 100) and its `WorldTransform` is unchanged

### Requirement: The flat picture is total
During each frame's render every entity with a flat `WorldTransform` SHALL have a flat `DrawnPose` and a `DrawnColor`, projected by `std.render.picture`. The pose SHALL be the `WorldTransform` with the entity's `PoseChange` applied when it has one (position plus `shift`, rotation plus `turn`, scale times `scale`), and the `WorldTransform` otherwise. The color SHALL be the entity's `ColorChange` when it has one, and `tint = #FFFFFFFF`, `glow = #00000000` otherwise.

#### Scenario: No effect
- **WHEN** a sprite at (100, 100) has no effect this frame
- **THEN** its `DrawnPose.position` during render is (100, 100) and it is drawn there

#### Scenario: Effect keeps the layer order
- **WHEN** sprite A with `layer = 0` has a live shift effect and overlapping sprite B with `layer = 1` has none
- **THEN** A is drawn at its shifted pose and B is drawn over A

#### Scenario: A volume entity has a color only from a change
- **WHEN** a volume entity has no `ColorChange` this frame
- **THEN** it has no `DrawnColor` during render and is drawn with its own colors
