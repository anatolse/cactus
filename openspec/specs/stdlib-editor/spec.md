# Spec: std.editor module

## Purpose

Define what the in-game editor does: how edit mode starts and ends, how objects are selected, moved and
placed, the template palette, the editor's camera, and how editor controls stay hidden from the game. One import of
`std.editor.flat` or `std.editor.volume` gives a game the whole editor, written in Cactus.

## Requirements

### Requirement: One import gives the whole editor
`use std.editor.flat` SHALL add the complete editor to a 2D game, and `use std.editor.volume` SHALL add it to a 3D game. The game SHALL need no other declaration, rule, template marker or `after:` clause for selection, placement, movement, the camera, the palette or the mode text. The game's own rules SHALL compile unchanged, also when they read input, spawn on `load`, spawn from `input` rules or react to `on removed`.

#### Scenario: A 2D game adds one line
- **WHEN** a game with a flat camera, shapes and two `pub template`s adds `use std.editor.flat` and nothing else
- **THEN** it compiles without errors or warnings, and the palette shows both templates

#### Scenario: A 3D game adds one line
- **WHEN** a game with a volume camera and models adds `use std.editor.volume` and nothing else
- **THEN** it compiles without errors or warnings, and the editor starts in 3D

#### Scenario: The game spawns too
- **WHEN** the game has one rule that spawns on `load`, one that spawns from `input` and one on `removed` of a trait
- **THEN** adding the editor gives no order conflict

### Requirement: EditorState holds the state of the editor
`std.editor` SHALL declare `pub entity Editor` with `EditorState`: `active: bool` (default `true`), `mode: GizmoMode` (default `Select`) and `active_template: string` (default `""`). `GizmoMode` SHALL have `Select`, `Translate`, `Rotate`, `Scale` and `Place`. In edit mode W, E, R and T SHALL choose `Translate`, `Rotate`, `Scale` and `Place`. `Rotate` and `Scale` SHALL draw their handles only.

#### Scenario: Keys choose the mode
- **WHEN** edit mode is on and W is pressed
- **THEN** `EditorState.mode` is `Translate`

#### Scenario: Keys do nothing outside edit mode
- **WHEN** edit mode is off and W is pressed
- **THEN** `EditorState.mode` keeps its value and the game sees the key

### Requirement: EditorState.active switches edit mode
Edit mode SHALL follow `EditorState.active`, whoever writes it. F1 SHALL flip it. The camera, palette and border SHALL appear and disappear together in the first `early_input` activation that sees the new value.

#### Scenario: Edit mode is on at the start
- **WHEN** the game starts with the defaults
- **THEN** the first drawn frame shows the editor

#### Scenario: The game starts without the editor
- **WHEN** a `load` rule sets `Editor[EditorState].active = false`
- **THEN** the editor never appears until F1 is pressed

#### Scenario: Leaving and coming back
- **WHEN** F1 is pressed twice
- **THEN** the editor closes and opens again with one button for each template

### Requirement: Edit mode starts with the game's view
On entry the editor's camera SHALL take the pose and zoom of the active game camera with the lowest `Viewport.depth`, also on the first frame. With no game camera it SHALL use a default one.

#### Scenario: The view does not jump in 2D
- **WHEN** the game camera has zoom 64 and offset (0, 0) and the game starts in edit mode
- **THEN** the editor's camera has zoom 64 and offset (0, 0)

#### Scenario: The view does not jump in 3D
- **WHEN** the game camera stands at (0, 7, 10) and looks down at the ground
- **THEN** the editor's camera stands at (0, 7, 10) with the same direction

### Requirement: Only one side has active viewports
In edit mode only the editor's viewport SHALL be active, also when the game creates a camera during it. On exit the viewports that the editor turned off SHALL be active again, and those the game had turned off SHALL stay off. The editor SHALL NOT change any other field of a game camera. These writes SHALL be in the contracts of the rules that make them.

#### Scenario: A viewport that was off stays off
- **WHEN** the game has one active and one inactive viewport, and edit mode is entered and left
- **THEN** only the first is active

#### Scenario: A camera made during edit mode waits
- **WHEN** the game spawns an entity with an active `Viewport` during edit mode
- **THEN** that viewport is inactive until edit mode ends

#### Scenario: A reader of the viewport is ordered
- **WHEN** a game rule on `early_input` reads `Viewport.active` and nothing orders it against the editor
- **THEN** the write is visible to the scheduler, which orders the pair or reports it

### Requirement: Clicks select objects
A left press in any mode but `Place` SHALL give `EditorSelected` to the object under the pointer and take it from all others. A press on empty space SHALL clear the selection. `EditorLocked` objects SHALL be skipped. A press over a pointer target, such as a palette button or a scene object with `PointerTarget`, SHALL go to that target and SHALL NOT select.

#### Scenario: Locked objects are skipped
- **WHEN** the object under the pointer carries `EditorLocked`
- **THEN** it is not selected

#### Scenario: Selection can be observed
- **WHEN** a game rule has `on added EditorSelected`
- **THEN** it runs once for the object that was selected

### Requirement: Picking uses the size of the object
In 2D the box of an object SHALL come from its `Shape`, sprite `Renderer` or `BoxCollider`, and the oldest hit SHALL win. In 3D it SHALL come from the bounds of its model, else be one unit wide, both scaled by the transform. The nearest hit SHALL win, and a box that contains the camera SHALL be skipped.

#### Scenario: Click on a shape without a collider
- **WHEN** the user clicks a 2D object that has a `Shape` and no `BoxCollider`
- **THEN** it carries `EditorSelected`

#### Scenario: Click on a model
- **WHEN** two models lie under the pointer
- **THEN** the nearer one carries `EditorSelected`

#### Scenario: The game's camera does not catch the click
- **WHEN** edit mode has just started, so the editor's camera is inside the box of the game's camera, and the user clicks a model
- **THEN** the model is selected

### Requirement: Dragging moves the selected object
In `Translate` mode, an object pressed with the left button SHALL follow the pointer until the button is released or edit mode ends. In 2D it SHALL move by the pointer's step in world units. In 3D it SHALL move in the horizontal plane through its position. The editor SHALL write `LocalTransform.position` when the object has one, else `WorldTransform.position`.

#### Scenario: Drag in 2D
- **WHEN** zoom is 64 and the user drags an object at (3, 0) by (-128, 64) pixels
- **THEN** it is at (1, 1)

#### Scenario: Drag in 3D
- **WHEN** the user drags a model on the ground
- **THEN** its x and z change and its y does not

#### Scenario: Closing ends the drag
- **WHEN** F1 closes the editor while the button is held, and the pointer moves
- **THEN** the object stays

#### Scenario: Other modes do not move
- **WHEN** the mode is `Select` and the user drags an object
- **THEN** it stays

### Requirement: Clicks place the chosen template
In `Place` mode a left press SHALL create the object named by `active_template` and select it. In 2D it SHALL stand at the point under the pointer. In 3D it SHALL stand where the pointer's ray meets the plane y = 0; when the ray misses, nothing is created.

#### Scenario: Place in 2D
- **WHEN** `Box` is chosen and the user clicks the world point (-2, -2)
- **THEN** a new `Box` stands at (-2, -2) and is the only selected object

#### Scenario: Place in 3D
- **WHEN** a template is chosen and the user clicks the ground
- **THEN** a new object stands at that point with y = 0

#### Scenario: Click at the sky
- **WHEN** the pointer's ray does not meet the ground
- **THEN** no object is created

### Requirement: The palette lists the public templates
In edit mode the palette SHALL show one labelled button for each name of `template_names`, in declaration order. A click SHALL store its name in `active_template` and set the mode to `Place`. The editor SHALL also show a border and the mode text with the key list.

#### Scenario: Labels are readable
- **WHEN** edit mode is on with templates `Box` and `Ball`
- **THEN** two buttons with the texts "Box" and "Ball" are drawn, the first above the second

#### Scenario: Choose a template
- **WHEN** the user clicks "Box"
- **THEN** `active_template` is `"Box"`, the mode is `Place`, and the click creates no object

### Requirement: The editor's camera can be moved
Dragging with the right or middle button SHALL pan in 2D and orbit in 3D; with Shift it SHALL pan in 3D. The wheel and the `-` and `=` keys SHALL zoom. F SHALL center the selected object. With no selection F SHALL do nothing.

#### Scenario: Pan in 2D
- **WHEN** zoom is 64 and the user drags right by 64 pixels
- **THEN** the camera's offset moves by (-1, 0)

#### Scenario: Orbit keeps the focus
- **WHEN** the user drags with the right button in 3D
- **THEN** the camera moves around its focus point at the same distance

### Requirement: The selected object is outlined
In edit mode the selected object SHALL have an outline of its real box and the handles of the mode. In 3D a ground grid of 20 by 20 units SHALL be drawn. Outside edit mode nothing of the editor SHALL be drawn.

#### Scenario: The outline fits
- **WHEN** a 2D object with a shape of size (1, 1) at (1, 1) is selected
- **THEN** the outline goes from (1, 1) to (2, 2)

#### Scenario: Nothing is left after exit
- **WHEN** an object is selected and F1 closes the editor
- **THEN** no outline, grid, button, border or text is drawn

### Requirement: Editor controls are hidden from the game
In edit mode the game's `input` queries SHALL NOT see the controls of the editor, on press, hold and release. The editor itself SHALL see them. F1 SHALL always be hidden. The game SHALL see all its controls again after exit.

#### Scenario: A click in edit mode does not shoot
- **WHEN** a game rule counts presses of the left button and the user selects, drags and places in edit mode
- **THEN** the count is 0

#### Scenario: A click after exit shoots
- **WHEN** edit mode is off and the user clicks once
- **THEN** the count is 1

### Requirement: The editor is ordinary Cactus code
Except for `template_names` and `spawn_template`, the editor SHALL have no `extern func` and no `extern rule` of its own, and the compiler SHALL have no case that depends on another editor name.

#### Scenario: Only two native functions
- **WHEN** the modules `std.editor`, `std.editor.flat` and `std.editor.volume` are searched for `extern`
- **THEN** only `template_names` and `spawn_template` are found

### Requirement: A restore during edit mode keeps one view
After a successful restore, edit mode SHALL agree with `EditorState.active`, and exactly one side, the editor or the game, SHALL have active viewports. The restored value of `EditorState.active` SHALL decide which one. The entities of the editor SHALL be part of every save. No entity SHALL be selected or dragged.

#### Scenario: Restore while editing
- **WHEN** a save is restored during edit mode and the first `early_input` after it has run
- **THEN** the palette has one button for each template, only the editor's viewport is active, and F1 brings the game's cameras back
