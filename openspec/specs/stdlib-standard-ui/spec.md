# stdlib-standard-ui Specification

## Purpose

Define the shipped ECS-backed Standard UI surface, authored layout behavior, deterministic painter semantics, animation, and backend-rendered window presentation without adding UI-specific core-language constructs.

## Requirements

### Requirement: Standard node traits expose the most recent layout
`std.ui` SHALL expose `Node` (visible, enabled, z_index, clip_children), `Visual` (scale, opacity), `PreferredSize`, `Anchors`, `DesiredSize` and `ComputedLayout`. Authored `project` statements SHALL produce the last two under standard projection rules. `ComputedLayout` SHALL hold window-space logical bounds, inherited visibility, enabled state and opacity, ancestor clip bounds and deterministic painter order.

#### Scenario: Standard layout traits are importable
- **WHEN** authored code imports `std.ui as ui`
- **THEN** it can apply `ui.Node`, `ui.Visual`, `ui.PreferredSize`, and `ui.Anchors` and can filter on projected `ui.DesiredSize` and `ui.ComputedLayout`

#### Scenario: Render and the following input share a layout
- **WHEN** the standard arrangement rule projects `ComputedLayout` in `late_tick` of a frame
- **THEN** render handlers of that frame and pointer handlers of the next frame observe that value, and the next frame's arrangement replaces it

### Requirement: non-UI structural parents provide the window root rectangle
A `Node` whose direct parent is absent, stale, or does not carry `Node` SHALL be a root of the UI forest and SHALL receive the complete current window rectangle as its parent-provided slot. A non-`Node` structural parent SHALL NOT itself be measured, arranged, rendered, or hit-tested by Standard UI.

#### Scenario: Non-Node entity owns a UI subtree
- **WHEN** an ordinary entity without `Node` has a child carrying `Node`
- **THEN** the child resolves its layout against the complete window rectangle while the ordinary parent remains outside the UI painter and pointer domains

#### Scenario: Parentless Node is window-rooted
- **WHEN** a live `Node` has no direct parent
- **THEN** it resolves against the complete window rectangle

### Requirement: `std.ui` exposes visual widget traits
The `std.ui` module SHALL expose `Panel`, `Text`, `Image`, and `Button` traits. `Panel` SHALL provide background, border color, and border width. `Text` SHALL provide text value, font size, color, and alignment. `Image` SHALL provide texture, tint, and `Stretch`, `Contain`, or `Cover` fitting. `Button` SHALL provide label, normal, hover, pressed, disabled, and text colors plus internal padding.

Standard UI text SHALL participate in measurement, effective visibility and opacity, clipping, and the unified painter order rather than using the independent low-level `ScreenLabel` overlay path.

#### Scenario: Standard text participates in layout
- **WHEN** a `Node` has `Text` and no larger authored minimum size
- **THEN** its measured desired size includes the text metrics for its value and font size

#### Scenario: Existing screen label remains available
- **WHEN** a program continues to use `std.render.text.ScreenLabel`
- **THEN** that low-level label remains valid and does not require conversion to `std.ui.Text`

### Requirement: `std.ui` containers are the variants of one state
The `std.ui` module SHALL expose a state `Container` with the variants `Stack`, `Grid` and `Overlay`, and the trait `GridItem`. Each variant SHALL provide symmetric content padding; `Stack` SHALL provide axis, gap and cross-axis alignment; `Grid` SHALL provide columns, cell size and two-axis gap; `GridItem` SHALL provide cell and span placement; `Overlay` SHALL allocate its content rectangle to each direct child.

#### Scenario: Two containers on one node do not compile
- **WHEN** one entity names both `ui.Container.Stack` and `ui.Container.Grid`
- **THEN** compilation fails with an error that names the entity and the state

### Requirement: A node without a container overlays its children
A node without `Container` SHALL allocate its own rectangle, with no padding, to each direct child.

#### Scenario: A plain node overlays its children
- **WHEN** a Node without `Container` has two direct children without `Anchors`
- **THEN** both children fill the node's rectangle

### Requirement: Container child order is creation order
Layout order within `Stack` and automatic `Grid` placement SHALL use stable entity creation order and SHALL NOT be changed by `z_index`.

#### Scenario: Vertical stack uses stable child order
- **WHEN** a vertical `Container.Stack` has three direct Node children created in source order
- **THEN** their slots are allocated top-to-bottom in that creation order regardless of their `z_index` values

### Requirement: Standard UI measurement is authored in Cactus
The shipped `std.ui` module SHALL implement measurement through ordinary Cactus rules that walk the UI forest from the children to the parents and project `DesiredSize`. They SHALL call no world query. The backend SHALL provide intrinsic metric facts but SHALL NOT hardcode Stack, Grid, Overlay, anchor, or widget sizing policy.

Leaf measurement SHALL combine intrinsic widget size with `PreferredSize` as a component-wise minimum. Container measurement SHALL reduce already-measured direct-child sizes: Stack along its configured axis, Grid from its cells/spans, and Overlay by component-wise child maxima, including padding and gaps.

#### Scenario: Child is measured before parent
- **WHEN** a Stack contains a Text child
- **THEN** the walk projects the child's DesiredSize before reducing that value into the Stack's DesiredSize

#### Scenario: Preferred size is a minimum
- **WHEN** intrinsic text metrics are smaller than the Node's PreferredSize on either axis
- **THEN** DesiredSize on that axis is at least the corresponding PreferredSize value

#### Scenario: Container policy remains authored
- **WHEN** the shipped Stack gap or padding policy is inspected
- **THEN** that calculation is present in ordinary `std.ui` Cactus rule bodies rather than only in a backend implementation

### Requirement: Standard UI arrangement is authored in Cactus
The shipped `std.ui` module SHALL implement arrangement through ordinary Cactus rules that project `ComputedLayout` to each Node: first to the UI roots, then in a walk from the parents to the children. They SHALL call no world query except `stacking_order`. Stack, Grid, and Overlay SHALL allocate child slots, after which explicit Anchors resolve within each slot.

When a child has no `Anchors`, it SHALL fill the slot allocated by its parent container. Stack cross-axis alignment MAY reduce and position that filled slot according to the Stack alignment. Explicit anchors SHALL override this implicit slot occupation.

#### Scenario: Arbitrarily nested UI arranges in one pass
- **WHEN** a UI forest contains a Stack, a child Grid, and a grandchild Button
- **THEN** arrangement computes the Stack before the Grid and the Grid before the Button without a fixed hierarchy-depth limit

#### Scenario: Unanchored Grid child fills its cell
- **WHEN** a Grid child has no Anchors
- **THEN** its logical bounds occupy the assigned cell or span

### Requirement: anchors resolve fixed and stretched axes inside allocated slots
`Anchors` SHALL define normalized `min` and `max`, `pivot`, local `offset`, and minimum/maximum margins. For each axis where `min == max`, the child SHALL use DesiredSize on that axis and position it at the normalized anchor plus offset relative to pivot. For each axis where `min != max`, the child SHALL stretch between the normalized endpoints after applying margins; pivot SHALL NOT alter stretched logical bounds.

Invalid resolved negative sizes SHALL clamp to zero. `Visual.scale` SHALL use pivot for presentation but SHALL NOT alter logical layout or pointer hit bounds.

#### Scenario: Centered fixed-size dialog
- **WHEN** a Node uses equal anchors at 0.5, pivot 0.5, and DesiredSize 420 by 320
- **THEN** it is centered in its allocated slot with logical size 420 by 320

#### Scenario: Stretched content uses margins
- **WHEN** a Node anchors from 0 to 1 and supplies 20-pixel minimum and maximum margins
- **THEN** its logical bounds fill the slot minus those margins

#### Scenario: Visual bump retains logical hit bounds
- **WHEN** a button's Visual scale animates from 0.8 to 1.0
- **THEN** its ComputedLayout size and pointer hit rectangle remain unchanged

### Requirement: z-index creates sibling-local stacking contexts
`Node.z_index` SHALL order only direct siblings. Direct siblings SHALL be painted by ascending `z_index` with stable creation ordinal as the final tie-breaker, and each child's complete subtree SHALL remain atomic relative to the next sibling subtree. The resulting recursive traversal SHALL assign a monotonic `ComputedLayout.draw_order` used consistently by rendering and window-space pointer picking.

#### Scenario: Descendant cannot escape ancestor stacking context
- **WHEN** sibling A has `z_index = 0`, sibling B has `z_index = 1`, and A has a child with `z_index = 1000`
- **THEN** A's complete subtree is painted before B and the high-z descendant does not paint or receive window hits above B

#### Scenario: Creation ordinal breaks sibling tie
- **WHEN** two overlapping siblings have equal z-index
- **THEN** their stable creation ordinals deterministically choose paint and reverse-hit order

### Requirement: inherited state and clipping propagate through the UI tree
Arrangement SHALL compute effective visibility and enabled state by logical conjunction with ancestors, effective opacity by multiplication with ancestor opacity, and effective clip bounds by intersecting ancestor clip rectangles when `clip_children` is enabled. Invisible Nodes SHALL not render or participate in pointer hits; disabled Nodes SHALL not activate pointer behavior; clipped pixels SHALL not render or hit outside the effective clip.

#### Scenario: Hidden parent hides descendants
- **WHEN** a parent Node has `visible = false`
- **THEN** no descendant visual is rendered or selected by window-space pointer picking

#### Scenario: Nested clips intersect
- **WHEN** two clipping ancestors have partially overlapping content rectangles
- **THEN** a descendant is rendered and hit-tested only inside their rectangle intersection

### Requirement: Standard UI renders as one ordered window-space painter pass
Standard UI SHALL render Panel, Image, Text, and Button visuals in the order represented by `ComputedLayout.draw_order`, with nested clipping and effective opacity. The pass SHALL render after viewport/world content and SHALL use the same logical bounds and ordering consumed by pointer picking.

Within one entity, the standard primitive order SHALL be background, image, button fill, text or button label, then border. `ImageFit.Cover` SHALL crop to the destination bounds, while `Contain` SHALL preserve the complete image inside them.

Effective opacity SHALL scale each drawn color's alpha channel, and the resulting 8-bit alpha SHALL be rounded to the nearest integer, not truncated.

#### Scenario: Visual topmost matches pointer topmost
- **WHEN** two enabled sibling buttons overlap
- **THEN** the button painted last is also the first window-space pointer candidate at their overlap

#### Scenario: UI overlays world rendering
- **WHEN** a window-space Panel overlaps a rendered world object
- **THEN** the Panel is drawn after the world content

#### Scenario: Half opacity rounds alpha
- **WHEN** an opaque Panel background (alpha 255) is drawn with effective opacity 0.5
- **THEN** the drawn background alpha is 128

### Requirement: Standard UI provides frame and visual animation traits
The `std.ui` module SHALL expose `FrameAnimation` for image frame progression and `BumpAnimation` plus a targeted `StartBump` event for reusable Visual scale animation. The shipped animation policy SHALL be authored as ordinary Cactus rules. Frame animation SHALL use a documented horizontal-strip frame convention in the initial capability, clamp invalid frame counts to one, and leave non-playing animations unchanged.

#### Scenario: Targeted bump affects one entity
- **WHEN** `StartBump` is emitted to one entity carrying Visual and BumpAnimation
- **THEN** only that targeted entity restarts its bump state and scale animation

#### Scenario: Frame animation advances deterministically
- **WHEN** a playing FrameAnimation has positive fps and sufficient elapsed tick time for one frame
- **THEN** its frame advances modulo the effective frame count

### Requirement: Standard UI lays out once per frame before rendering
The standard graph SHALL measure and arrange UI once per frame, in `late_tick`, after tick animation, and render it in the render phase. The layout of a frame SHALL be the one that frame draws.

#### Scenario: Tick animation is visible the same frame
- **WHEN** a tick animation changes Visual presentation
- **THEN** that frame's layout and render use the updated presentation

#### Scenario: One layout pass per frame
- **WHEN** a frame runs with a Standard UI tree
- **THEN** measurement and arrangement each visit the tree once

### Requirement: Pointer routing hits the drawn layout
Pointer routing in the `early_input` phase SHALL read the `ComputedLayout` of the previous frame, which is the layout that frame drew. Render and the following `early_input` SHALL use the same bounds for a surviving eligible window target because no arrangement runs between them. A node first laid out in a frame SHALL become eligible for layout-based hit testing in the next frame. World collider queries retain their current-position semantics.

#### Scenario: A click hits what was drawn
- **WHEN** frame N draws a button at one place, and an `early_input` handler of frame N+1 changes its anchors before pointer routing runs
- **THEN** the click in frame N+1 is routed against the place frame N drew

#### Scenario: A new button is not clickable before it is drawn
- **WHEN** a button is spawned in `tick` of frame N
- **THEN** it is drawn in frame N and can receive a click from frame N+1 on

### Requirement: Standard UI presents above world content once per frame
Standard UI SHALL paint in window space after every viewport has drawn its world content for the frame, so world geometry never covers it. When several viewports draw the same frame, each Standard UI primitive SHALL be painted once. Debug overlay drawing is outside this requirement.

#### Scenario: A first-person HUD over terrain
- **WHEN** a 3D viewport fills the window and a Standard UI toolbar overlaps its terrain
- **THEN** the toolbar paints after the terrain geometry

#### Scenario: Two viewports draw one frame
- **WHEN** two viewports are active in a frame that renders a Standard UI panel
- **THEN** the panel is painted once

### Requirement: A pass computes all draw orders with one traversal
When an arrangement pass calls `std.ui.stacking_order` and cannot write `Node.z_index` or project `Node`, all draw orders it reads SHALL come from one traversal of the UI forest, made the first time the pass asks. Later calls in the same pass SHALL take constant time, and once warmed the pass SHALL make no heap allocation for draw orders. The orders SHALL equal those of the sibling-local stacking rule.

#### Scenario: Large HUD arranges in linear time
- **WHEN** a HUD of 2,000 nodes is arranged
- **THEN** the arrangement pass traverses the forest once for draw orders, not once per node

#### Scenario: Steady-state arrangement allocates nothing
- **WHEN** an unchanged HUD is arranged on consecutive frames
- **THEN** after the first frame neither draw-order computation nor child iteration makes a heap allocation

#### Scenario: Draw order is an ordinary call
- **WHEN** a rule contains `std.ui.stacking_order(self)`
- **THEN** the program compiles, and its contract reads `Node.z_index`

#### Scenario: The named form is gone
- **WHEN** a rule contains `std.ui.stacking_order(of = self)`
- **THEN** the compiler reports that named arguments are only allowed when constructing a struct

### Requirement: Layout cost grows with the number of nodes
The work of one Standard UI layout SHALL grow linearly with the number of nodes, besides sorting. It SHALL NOT grow with the square of the number of children of one container.

#### Scenario: A long stack
- **WHEN** a Stack has 800 children, and then 1600
- **THEN** the second layout does at most about twice the work of the first

### Requirement: One group holds the layout rules
All rules that measure or arrange nodes SHALL be in the public group `std.ui.layout` of `late_tick`. A rule that lists the group in `after:` SHALL run after the whole layout of the frame, and one that lists it in `before:` SHALL run before it.

#### Scenario: A rule writes a node after the layout
- **WHEN** a `late_tick` rule has `after: ui.layout` and writes `Node.visible` and `GridItem.column`
- **THEN** the program compiles, and the writes change the layout of the next frame, not of this one
