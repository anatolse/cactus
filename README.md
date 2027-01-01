# Cactus

A DSL for making games, and a compiler that turns it into native C++ binaries
(EnTT ECS + raylib).

**This is a for-fun side project.** I'm using it to play with AI-assisted /
agentic coding, and to test a personal thesis:

> Can a dead-simple, YAML-like game DSL — the kind you could hand a kid —
> actually compile down to high-performance native game code? Or does
> "simple and expressive" inevitably mean "slow"?

No roadmap, no stability guarantees, no promises it goes anywhere. It's a
testbed for that question, not a product.

## What it looks like

```
entity Player:
    tf.WorldTransform:
        position = vec2(100.0, 300.0)
    PlayerMotion:
        velocity = vec2(0.0, 0.0)
        move_speed = MOVE_SPEED

rule MovementSystem:
    each: tf.WorldTransform, PlayerMotion

    on tick:
        velocity = vec2(move_axis * move_speed, velocity.y)
        position = vec2(position.x + velocity.x * tick.dt, position.y)
```

Entities, traits (components), and rules (systems) are declared directly —
no loops, no manual memory management, no hand-wired ECS boilerplate. The
compiler generates all of that.

## How it works

```
.cactus source → lexer → parser → semantic analysis → decorated AST
               → C++ codegen (EnTT + raylib) → native binary
```

- `src/frontend` — lexer, parser, semantic analyzer, module system
- `src/backends/cpp-entt` — the only working backend today: generates C++
  using EnTT (ECS) and raylib (rendering / input / audio)
- `src/backends/interp` — a reference interpreter: runs a linked program by
  the rules of `spec/activation_semantics.md`, with no C++ build
- `src/backends/rust` — planned, not implemented
- `stdlib/` — math, physics, transforms, camera, UI, input, rendering,
  written in Cactus itself
- `examples/` — platformer, twin-stick shooter, split-screen, 3D model
  rendering, editor — real(ish) games doubling as compiler test fixtures

## Building

```
cmake --preset default
cmake --build build
ctest --preset default
```

See `CMakePresets.json` for MSVC / Clang / release presets.

For daily work, configure the optimized build once, then pick what to build.
Both presets share one build directory, so switching costs nothing:

```
cmake --preset clang-o3-release
cmake --build --preset compiler   # only the cactus CLI
cmake --build --preset tests      # all tests and examples
```

The [Lean proofs of state and trait updates](formal/README.md) build separately.

## Reference interpreter tests

The interpreter loads `.cactus` fixtures at run time, so a fixture edit needs
no build:

```
cmake --build build-clang-o3-release --target test_reference_interpreter
build-clang-o3-release/tests/test_reference_interpreter
```

To add a case, write `tests/fixtures/interp/<name>.cactus`, then add a
`TEST_CASE` to `tests/test_reference_interpreter.cpp` that calls
`load("<name>")`, drives it with `start()` and `activate("tick")`, and checks
`field("Entity", "Trait", "field")`. A program that uses a construct outside
the interpreter's fragment fails to load with a located diagnostic.

Every headless-behavior test also compares its fixture with the interpreter.
It runs load, 120 frames and unload in both, and compares the two world dumps
after each step. The first differing line fails the test. A fixture outside
the fragment is skipped, and the skip names the construct. A difference that a
recorded finding explains goes in `tests/reference_diff_known.txt`. Remove the
entry once the finding is fixed: a listed difference that no longer occurs
fails too.

## Status

Early and unstable. Language and compiler are evolving together as I throw
increasingly ambitious example games at it, mostly written pairing with AI.
If it breaks, it breaks — that's kind of the point.
