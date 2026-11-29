# stdlib-flat-renderers Specification

## Purpose

Define the 2D renderers of the standard library as native Cactus drawing rules: sprites with rotation, flip and frames, sprite animation, shapes with layers, and lines.

## Requirements

### Requirement: Sprites are drawn by a Cactus drawing rule
`std.render.sprites.Renderer` SHALL keep `texture`, `size`, `color`, `visible` and `layer` and gain `flip_x`, `flip_y` (default false), `frame` (0) and `frame_count` (1). One drawing rule written in Cactus, in `layers.sprites`, SHALL draw each visible entity with a flat `WorldTransform` and `Renderer` at its `DrawnPose` through the active camera, tinted by `color` and its `DrawnColor`, by ascending `layer`, then creation order.

#### Scenario: Existing sprite
- **WHEN** an entity has `WorldTransform` and `Renderer` with only the fields that existed before
- **THEN** it is drawn with the same anchor, size, tint and layer order as before

#### Scenario: Anchor
- **WHEN** a sprite of `size` (40, 40) is at (100, 100)
- **THEN** its top-left corner is drawn at (100, 100)

#### Scenario: Rotation and scale
- **WHEN** a sprite's `WorldTransform.rotation` is a quarter turn and its scale is (2, 2)
- **THEN** it is drawn turned by a quarter turn about its top-left corner at twice its `size`

#### Scenario: Layers
- **WHEN** two overlapping sprites have `layer` 0 and 1
- **THEN** the sprite with `layer` 1 is drawn over the other

#### Scenario: Hidden
- **WHEN** a sprite has `visible = false`
- **THEN** it is not drawn

#### Scenario: Copied renderer
- **WHEN** a game declares its own drawing rule with the vertex handler of the stdlib sprite rule and a different fragment handler
- **THEN** it compiles and draws

### Requirement: Sprite frames and flips
The sprite rule SHALL read the texture as `frame_count` frames of equal width side by side and show frame `frame` modulo `frame_count`; a `frame_count` below 1 SHALL count as 1. `flip_x` and `flip_y` SHALL mirror the image.

#### Scenario: Flip
- **WHEN** `flip_x` is true
- **THEN** the image is mirrored left to right

#### Scenario: Frame
- **WHEN** `frame_count` is 4 and `frame` is 5
- **THEN** the second quarter of the texture is shown

### Requirement: Sprite animation advances the frame
`std.render.sprites` SHALL declare `pub trait Animation` with `var fps: float = 12.0` and `var playing: bool = true`. While `playing`, a Cactus rule SHALL advance the entity's `Renderer.frame` by `fps` frames per second of `tick` time, wrapping by `frame_count`, and SHALL keep the fraction of a frame between ticks. `AnimatedSprite` SHALL NOT exist.

#### Scenario: Playing
- **WHEN** an entity has `Renderer: frame_count = 4` and `Animation: fps = 10.0` for one second
- **THEN** its frame has advanced by 10 and shows frame 2

#### Scenario: Paused
- **WHEN** `playing` is false
- **THEN** `Renderer.frame` does not change

### Requirement: Shapes are drawn by a Cactus drawing rule
`std.render.shapes.Shape` SHALL keep `type`, `size`, `color`, `visible` and `origin` with their meaning and SHALL gain `var layer: int = 0`. One drawing rule written in Cactus, in `std.render.layers.shapes`, SHALL draw every visible entity with a flat `WorldTransform` and `Shape`: at its `DrawnPose` through the active camera, colored by `color` and its `DrawnColor`, in ascending `layer` and creation order within a layer.

#### Scenario: Rectangle as before
- **WHEN** an entity has a `Rectangle` shape with `origin` (0, 0)
- **THEN** it is drawn with its top-left corner at the entity's position, as before

#### Scenario: Circle
- **WHEN** an entity has a `Circle` shape with `size.x = 40`
- **THEN** a disc of diameter 40 is drawn centered on the entity's position

#### Scenario: Shape layers
- **WHEN** two overlapping shapes have `layer` 0 and 1
- **THEN** the shape with `layer` 1 is drawn over the other

#### Scenario: Hidden shape
- **WHEN** a shape has `visible = false`
- **THEN** it is not drawn

### Requirement: Lines are drawn by a Cactus drawing rule
`std.render.shapes` SHALL declare `pub trait Line` with `var end: vec2`, `var width: float = 1.0`, `var color: color = #FFFFFFFF`, `var visible: bool = true` and `var layer: int = 0`. A drawing rule written in Cactus SHALL draw every visible entity with a flat `WorldTransform` and `Line` as a straight segment of that width from its drawn position to the world point `end`, colored by `color` and its `DrawnColor`, after the shapes of the same frame.

#### Scenario: Line
- **WHEN** an entity at (100, 100) has `Line: end = vec2(300, 100)`, `width = 4.0`
- **THEN** a segment 200 long and 4 wide is drawn between the two points

#### Scenario: Hidden line
- **WHEN** a line has `visible = false`
- **THEN** it is not drawn
