# Cactus — agent instructions

Use simple English. Read and follow [CLAUDE.md](CLAUDE.md) at the start of
each task. It is the shared source for project goals, design priorities,
testing, optional gates and comments. The OpenSpec scope below overrides
the exemptions in its change lifecycle for Codex.

## OpenSpec workflow

Use OpenSpec for every repository change, including Lean proofs in `formal/`,
documentation, build and configuration changes, and refactors. Check
`openspec list --json` first. Continue the matching change if it exists.
For new work, explore and propose before editing. Keep the work and its
verification in that change's tasks.

Use the local skills in `.agents/skills/` for the steps in `CLAUDE.md`.

1. **Explore** with `openspec-explore`.
2. **Propose** with `openspec-propose`. Prepare the proposal, design, specs
   and tasks.
3. **Apply** with `openspec-apply-change`. Follow the testing and benchmark
   rules in `CLAUDE.md`.
4. **Clean up** before verification. Follow the Sonnet `/simplify` step
   where available. If unavailable, review the diff for reuse, dead code
   and unnecessary complexity directly.
5. **Verify** with `openspec-verify-change`. Build `cactus_tests` before
   running CTest. For proof changes, also run `lake build` from `formal/`.
   Run the optional performance and coverage gates only on request.
   Fix findings and repeat verification before archiving.
6. **Archive** with `openspec-archive-change`. Sync the specs and move the
   completed change to `openspec/changes/archive/`.

## Scoped rules

Read the relevant files directly. Codex does not load Claude's scoped
instructions automatically.

- Before changing grammar, stdlib APIs or semantics, read
  [Language philosophy](openspec/specs/language-philosophy/spec.md) and
  [Cactus DSL specification](spec/cactus_dsl_spec.md).
- For compiler C++ and generated code, follow [src/CLAUDE.md](src/CLAUDE.md).
- For Cactus source in `stdlib/` and `examples/`, follow
  [Cactus DSL authoring rules](.claude/rules/cactus-dsl.md).
- For raylib or GLSL rendering problems, follow the
  [debug-rendering guide](.claude/skills/debug-rendering/SKILL.md).
