# viewport-surfaces Specification

## Purpose

Define off-screen pictures: a viewport that draws into a surface, drawing rules that read a surface, the order in which viewports draw, and how an entity is limited to one viewport.

## Requirements

### Requirement: A viewport with Surface draws off screen
`std.camera.viewport` SHALL declare `pub trait Surface` with `var scale: float = 1.0`. An active viewport that carries `Surface` SHALL clear and draw exactly what it would draw on screen, into an off-screen picture, and SHALL put nothing on the screen. The picture's size in pixels SHALL be the screen size times the viewport's `width` and `height` times `scale`, rounded, at least 1 by 1, and SHALL follow changes of the screen size and of these fields.

#### Scenario: Nothing on screen
- **WHEN** the only viewport of a program carries `Surface`
- **THEN** the screen shows no part of the scene

#### Scenario: Half size
- **WHEN** the screen is 800 by 600 and a full-rectangle viewport has `Surface: scale = 0.5`
- **THEN** its picture is 400 by 300 pixels

#### Scenario: Resize
- **WHEN** the window is resized
- **THEN** the picture has the new size from the next frame

### Requirement: A drawing rule reads a surface
`std.render.textures` SHALL provide `pub extern func sample_surface(surface: Surface, uv: vec2) color`, callable from a fragment handler, and an error elsewhere. `uv` (0, 0) SHALL be the picture's top-left and (1, 1) its bottom-right, clamped to that range. The `surface` argument MAY come from a named entity, a link of the rule's row, or the row itself.

#### Scenario: Whole-scene effect
- **WHEN** the game viewport carries `Surface` and a full-screen drawing rule in a later viewport assigns `f.frag_color = textures.sample_surface(GameView[vp.Surface], f.uv + shift)`
- **THEN** the screen shows the scene displaced by `shift`

#### Scenario: Wrong place
- **WHEN** an ordinary rule calls `sample_surface`
- **THEN** the compiler reports an error saying it belongs to a fragment stage

#### Scenario: Surface used for anything else in a stage
- **WHEN** a fragment handler passes `GameView[vp.Surface]` to a `func` of its own
- **THEN** the compiler reports an error saying a stage uses a surface only in `textures.sample_surface`

### Requirement: Viewport order decides which picture is read
Active viewports SHALL draw in ascending `depth`, ties in creation order. A `sample_surface` of a surface whose viewport has already drawn in this frame SHALL read this frame's picture. Any other read, including a viewport reading its own surface, SHALL read the surface's last completed picture, which is the viewport's clear color before its first frame.

#### Scenario: Earlier viewport
- **WHEN** a mask viewport has `depth = -1`, the main viewport has `depth = 0`, and a rule drawn in the main viewport reads the mask
- **THEN** it reads the mask drawn this frame

#### Scenario: Later viewport
- **WHEN** a rule drawn in a viewport of `depth = 0` reads the surface of a viewport of `depth = 1`
- **THEN** it reads that surface's picture from the previous frame

#### Scenario: Feedback
- **WHEN** a rule drawn in a surface viewport reads that same surface, dimmed
- **THEN** each frame shows the previous frame faded, so a moving quad leaves a trail

### Requirement: An entity can be limited to one viewport
`std.camera.viewport` SHALL declare `pub trait OnlyIn` with a required link `let viewport: Viewport`, and the marker `pub trait Exclusive`. An entity that carries `OnlyIn` SHALL be drawn only in the viewport it names. A viewport that carries `Exclusive` SHALL draw only entities whose `OnlyIn` names it. Both SHALL apply to every stdlib renderer that draws per viewport (sprites, shapes, text, meshes, models, volumes) and to every drawing rule, flat and volume, world space and screen space; lights, screen labels and standard UI SHALL ignore them. When the named viewport is destroyed, the entity SHALL lose `OnlyIn`. `HiddenIn` SHALL keep its meaning.

#### Scenario: Lamps only in the mask
- **WHEN** lamp entities carry `OnlyIn: view = LightView` and `LightView` carries `Exclusive`
- **THEN** `LightView` draws the lamps and nothing else, and no other viewport draws the lamps

#### Scenario: Overlay in one of two views
- **WHEN** a full-screen drawing rule's row carries `OnlyIn` for the left viewport of a split screen
- **THEN** the overlay is drawn in the left viewport only

#### Scenario: Viewport gone
- **WHEN** the viewport an entity's `OnlyIn` names is destroyed
- **THEN** the entity has no `OnlyIn` and is drawn in every non-exclusive viewport

#### Scenario: No selection used
- **WHEN** a program uses neither `OnlyIn` nor `Exclusive`
- **THEN** every viewport draws as before this capability existed
