# example-cactus-dungeon Specification

## Purpose

Define Cactus Dungeon, a small real-time dungeon-management strategy game that probes whether Cactus can express a complete strategy game with genre-neutral primitives, and records the gaps it finds.

## Requirements

### Requirement: Seeded dungeon map
A new game SHALL generate an 85×85 map from a seed, as a `std.voxel.volume` drawn with `SurfaceStyle.Smooth`. Every cell SHALL be one of Rock, Earth, Gold, Infinite Gold, Floor, Water or Lava. The border SHALL be Rock. Rock and undug Earth and Gold SHALL stand as columns several layers tall, with tops of varied height, so walls read as tall rough rock; digging a tile SHALL open its whole column. No Lava cell SHALL share an edge or a corner with a Water cell. The map SHALL hold one player base and one enemy base: each is a Dungeon Heart on a claimed floor area with a fixed number of starting robots. A path of diggable or floor cells SHALL connect the two bases. The same seed SHALL produce the same map.

#### Scenario: Repeat a seed
- **WHEN** two new games use the same seed
- **THEN** their cell kinds, bases and starting units match

#### Scenario: Lava never touches water
- **WHEN** maps are generated from many seeds
- **THEN** no Lava cell has a Water cell among its eight neighbours

#### Scenario: Walls are tall and uneven
- **WHEN** a map is generated
- **THEN** solid columns are more than one layer tall and their heights vary

#### Scenario: Bases can reach each other
- **WHEN** a map is generated
- **THEN** a chain of Earth, Gold or Floor cells links the two hearts, so digging can connect them

### Requirement: Digging, mining and claiming
The player SHALL mark Earth and Gold cells for digging, and SHALL remove marks the same way. Robots SHALL dig marked Earth into Floor, mine Gold into Floor while adding gold to their owner, and mine Infinite Gold forever at a slower rate without changing the cell. Rock SHALL never be dug. Robots SHALL claim neutral Floor cells next to their owner's claimed territory. Each robot SHALL hold at most one task at a time, and each task at most one robot. Robots SHALL choose the nearest reachable free task.

#### Scenario: Dig a tunnel
- **WHEN** the player marks a line of Earth cells next to claimed floor
- **THEN** robots dig them in order of reach, the cells become Floor, and each dug column is open from floor to top

#### Scenario: No two robots on one task
- **WHEN** three robots and one marked cell exist
- **THEN** exactly one robot works on that cell, and the others take other tasks or idle

### Requirement: Marked walls glow
Every wall the player has marked SHALL show an animated highlight over its whole column until it is dug or unmarked. The enemy's marks SHALL NOT show.

#### Scenario: Marked walls glow
- **WHEN** the player marks an Earth wall
- **THEN** every cell of its column shows the animated marked texture, and the frame of that texture changes over time without changing the cell

#### Scenario: Unmarking restores the wall
- **WHEN** the player removes the mark from that wall
- **THEN** its column shows the plain Earth texture again

#### Scenario: Enemy marks stay hidden
- **WHEN** the enemy marks a wall
- **THEN** that wall shows its plain texture to the player

### Requirement: Territory is connected to the heart
Rooms SHALL be built only on claimed Floor connected to the owner's Dungeon Heart through claimed Floor or bridges. A room that loses this connection SHALL stay in place, stop working and show as inactive, and SHALL work again once the connection returns.

#### Scenario: Selling a bridge disconnects a farm
- **WHEN** the only bridge between a farm and the heart is sold
- **THEN** the farm shows as inactive and produces no food until a bridge links it again

### Requirement: Rooms are connected areas with capacity and fill
The player SHALL paint Lair, Farm and Training Room tiles on claimed connected floor, and Bridge tiles on Water or Lava next to territory. Painting SHALL cost gold per tile. A room SHALL be one connected area of tiles of one type and owner. Its capacity or output SHALL grow with its tile count. The selection panel SHALL step through the rooms of one type, showing each room's capacity and fill level. Selling a tile or area SHALL refund half its cost at once and turn room tiles into owned Floor, and bridges back into Water or Lava. Removing tiles SHALL lower capacity at once.

#### Scenario: Two lairs
- **WHEN** the player builds two separate lairs of 6 and 4 tiles
- **THEN** the panel steps between two lairs, each with its own capacity and the number of knights sleeping in it

#### Scenario: Joining two rooms
- **WHEN** the player paints the gap between the two lairs
- **THEN** they become one lair named by its oldest tile, with the combined capacity

### Requirement: Knights need food and beds and arrive when there is room
Knights SHALL eat at farms and sleep in lairs, each sleeping knight using one bed. A new knight SHALL arrive at the heart when the dungeon has a free bed and enough food. Knights SHALL train in training rooms for XP at a gold cost per period. Knights SHALL defend friendly territory against enemies on it.

#### Scenario: Recruitment
- **WHEN** a dungeon has a free bed and enough food
- **THEN** a knight arrives at its heart within a bounded time

#### Scenario: No bed, no knight
- **WHEN** every bed is taken
- **THEN** no new knight arrives

### Requirement: Units level up from 1 to 10
Robots and knights SHALL have levels 1 to 10. Robots SHALL gain XP from digging, mining, building, claiming and combat. Knights SHALL gain XP from combat and training. Each level SHALL need more XP than the previous one. Higher levels SHALL raise health and combat strength, and for robots work speed. A dead unit's XP SHALL be lost. Every unit SHALL show a health bar, an XP bar and its level above its model.

#### Scenario: Level up
- **WHEN** a knight reaches the XP threshold for level 2
- **THEN** its level shows 2, and its maximum health and attack rise to the level-2 values

### Requirement: Units walk and animate by state
Units SHALL move continuously between tiles at a speed set by kind and level, and SHALL face the way they move; a unit SHALL NOT jump a whole tile in one tick. Idle robots SHALL claim floor or wander within their territory instead of standing still. Robots SHALL use the CC0 robot model and knights the Crispoly knight model already used by `examples/model-animation`. Each unit SHALL play the clip for its state (idle, walking, working, attacking, hit, dying) and SHALL restart a clip only when its state changes. Lava, water and gold surfaces SHALL animate.

#### Scenario: Walking between tiles
- **WHEN** a robot follows a path of three tiles
- **THEN** its position passes through points between tile centers on successive ticks, and it faces its next tile

#### Scenario: Clip follows state
- **WHEN** a robot stops walking and starts digging
- **THEN** its clip changes from the walk clip to the work clip once, and stays on it while it digs

#### Scenario: Idle robot keeps busy
- **WHEN** a robot has no task for several seconds
- **THEN** it claims or moves within its territory

### Requirement: Real-time combat
Hostile units that meet SHALL fight automatically. Each unit SHALL have health, attack and defense from its kind and level. Knights SHALL be much stronger than robots of the same level. Units SHALL die at zero health. The Dungeon Heart SHALL have high health and no attack. Destroying the enemy heart SHALL win the game, and losing one's own heart SHALL lose it.

#### Scenario: Victory
- **WHEN** the player's knights bring the enemy heart's health to zero
- **THEN** the Game Over screen shows victory with an option to return to the menu

### Requirement: Tagging walls with the Hand
The player SHALL control the dungeon as in Dungeon Keeper 1, with a Hand and no unit selection or unit orders. With the Hand active, a left click on a wall that can be dug SHALL mark it, and a left click on a wall the player has marked SHALL unmark it. A left drag SHALL mark every diggable wall in the dragged rectangle, or unmark every marked wall in it when the drag starts on a marked wall. While a build or sell tool is active, a right click SHALL return to the Hand.

#### Scenario: Tag and untag
- **WHEN** the player left-clicks an Earth wall, then left-clicks it again
- **THEN** the wall is marked after the first click and unmarked after the second

#### Scenario: Drag to tag
- **WHEN** the player drags over a 3×2 area holding four Earth walls, one Rock wall and one floor tile
- **THEN** the four Earth walls are marked and nothing else is

#### Scenario: Drag to untag
- **WHEN** the player starts a drag on a marked wall and covers two more marked walls
- **THEN** all three walls are unmarked

### Requirement: Picking up and dropping units
A left click on an own unit SHALL pick it up into the Hand, which holds at most 8 units. A held unit SHALL leave the map: it SHALL not be drawn, work, walk, fight, eat, sleep or see. A right click on own walkable floor SHALL drop the most recently picked unit there, and the unit SHALL go back to its normal work from that tile. A drop on any other cell SHALL do nothing. Enemy units SHALL never be picked up.

#### Scenario: Pick up and drop
- **WHEN** the player picks up a digging robot and drops it on own floor elsewhere
- **THEN** it leaves its task while held, appears on the drop tile, and takes the nearest free task from there

#### Scenario: Last in, first out
- **WHEN** the player picks up robot A, then knight B, then right-clicks own floor once
- **THEN** knight B is dropped and robot A stays in the Hand

#### Scenario: Hand is full
- **WHEN** the Hand holds 8 units and the player left-clicks another own unit
- **THEN** that unit stays on the map

#### Scenario: Drop only on own floor
- **WHEN** the player right-clicks an enemy-owned tile, a neutral tile or a wall while holding a unit
- **THEN** the unit stays in the Hand

### Requirement: Slapping units
A right click on an own unit while the Hand is empty SHALL slap it: the unit SHALL lose a little health, play its hit clip, and work and walk faster for a while. Enemy units SHALL never be slapped.

#### Scenario: Slap
- **WHEN** the player right-clicks an own robot with an empty Hand
- **THEN** its health drops by the slap damage, and it digs and walks faster until the slap wears off

### Requirement: Enemy AI plays by the same rules
The enemy SHALL act only through the same designations the player uses: dig marks, room plans, sales and recruitment. Its only extra command is the attack request that sends its knights at a hostile heart. It SHALL dig toward gold, claim territory, build and grow rooms, recruit and train knights, defend its dungeon, and attack the player's heart once its army passes a size threshold. It SHALL see only cells it has explored. There SHALL be one difficulty.

#### Scenario: AI grows
- **WHEN** a game runs for ten game minutes with no player input
- **THEN** the enemy has dug tunnels, built at least one lair and one farm, and recruited knights

#### Scenario: AI attacks
- **WHEN** the enemy's knight count passes its attack threshold
- **THEN** its knights move toward the player's heart

### Requirement: Screen layout and minimap
The game screen SHALL show a 3D dungeon view from a close, steep camera, and SHALL also show a top bar with gold, unit counts, the number of units in the Hand and game controls; a bottom toolbar with the Hand, build, sell and recruit tools; a room panel; and a minimap. The minimap SHALL be a top-down orthographic view that shows explored cells and friendly and enemy markers, and no unit models. Clicking it SHALL move the main camera there. A cell SHALL count as explored by a player once one of that player's units has been within the sight radius of it.

#### Scenario: Unexplored stays dark
- **WHEN** no player unit has come within the sight radius of a region
- **THEN** that region is not shown on the player's minimap

#### Scenario: Edge scrolling
- **WHEN** the pointer rests at the right screen edge during play
- **THEN** the main camera moves right until the pointer leaves the edge or the map bound is reached

#### Scenario: Minimap click
- **WHEN** the player clicks a point on the minimap
- **THEN** the main camera centers on the matching map point

### Requirement: Dungeon Keeper 1 camera keys
The camera SHALL use Dungeon Keeper 1 keys: the arrow keys and the screen edges scroll, Shift scrolls faster, Delete and Page Down turn the view 90° left and right, Ctrl with Left or Right turns it too, Home and End zoom in and out within bounds, Ctrl with Up or Down zooms too, and the mouse wheel zooms. P SHALL pause and resume.

#### Scenario: Keyboard turn and zoom
- **WHEN** the player presses Delete, then holds Home
- **THEN** the view turns 90° left with easing and zooms in until the zoom bound

#### Scenario: Ctrl turns instead of scrolling
- **WHEN** the player holds Ctrl and presses Right
- **THEN** the view turns 90° right and the camera focus does not move

### Requirement: Game flow, pause and save
The game SHALL go startup → main menu (New Game, Load Game, Options, Exit) → loading (generation or load) → gameplay → game over → main menu. The player SHALL pause, save and load during gameplay with `std.persistence`, in one documented slot. A load SHALL restore the map, territory, rooms, units with their levels and tasks, the units in the Hand and their order, gold, both dungeons' state and the explored cells. Pause SHALL freeze game time, units and the AI.

#### Scenario: Save and load mid-game
- **WHEN** the player saves, changes the dungeon, and loads
- **THEN** cells, rooms, units, gold, tasks and explored cells return to the saved state, and the game continues from there

### Requirement: The probe reports what is missing
The example's README SHALL list every language, stdlib or backend gap met while building it. For each gap it SHALL give what was needed, what was done instead, and whether a change was proposed. The example SHALL NOT hide a gap behind a sentinel value, a duplicated fact or a hand-maintained copy without listing it. The README SHALL also record headless test coverage, real-GL screenshots, and full-map frame time and memory on the documented machine. The README SHALL name the measuring machine (CPU, GPU, OS), the build preset and the worker count. The workload is the full map with the fixed seed and ten minutes of AI-vs-AI play. On that machine, the `clang-o3-release` build SHALL keep the 95th-percentile frame time of every game minute at or below 16.7 ms (60 FPS), and the README SHALL list every pair rule that still runs as a full product, with the reason.

#### Scenario: Frame time names its machine
- **WHEN** the README reports full-map frame times
- **THEN** it names the CPU, GPU, OS, build preset, worker count and seed they were measured with

#### Scenario: A workaround is listed
- **WHEN** a rule uses a workaround because a feature is missing
- **THEN** the README names the rule, the missing feature and the workaround
