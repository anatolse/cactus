# entity-creation-order Specification

## Purpose

Let rules ask which of two live entities was created first, with an answer that follows from the program and never from storage.

## Requirements

### Requirement: `older` tells which of two bindings was created first
`std.core` SHALL declare `older(a: entity_id, b: entity_id) bool`. In a rule with a pair domain, `older(a, b)` over its two entity bindings SHALL be true exactly when the entity of `a` was created before the entity of `b`. It SHALL be false when both bindings hold the same entity. The result SHALL NOT depend on storage order or on the reuse of an entity handle. The call SHALL be pure and allowed in `where:`, in reducer inputs and in handler bodies.

#### Scenario: Reused handle
- **WHEN** an entity is destroyed, a new entity reuses its handle, and a pair rule compares the new entity with one that was created between them
- **THEN** the new entity is the later one

#### Scenario: Parent and child
- **WHEN** a template with a `children:` node is spawned and a pair rule joins the child with its parent
- **THEN** `older(parent, child)` is true and `older(child, parent)` is false

#### Scenario: The same entity
- **WHEN** both bindings hold the same entity
- **THEN** `older(a, b)` is false

#### Scenario: Order after a restore
- **WHEN** a saved world is restored and a pair rule compares two restored entities
- **THEN** the result is the same as before the save

### Requirement: `older` takes only the bindings of a pair rule
The compiler SHALL reject a call of `std.core.older` unless its two arguments are the two different entity bindings of the rule. The error SHALL name the argument and say that only two pair bindings are sure to be alive.

#### Scenario: Stored handle
- **WHEN** a handler writes `if older(self, i.other):` and `other` is an `entity_id` field
- **THEN** compilation fails with an error at the argument, because the stored entity can be gone

#### Scenario: Function parameters
- **WHEN** a `func` with two `entity_id` parameters returns `older(a, b)`
- **THEN** compilation fails with an error at the argument

#### Scenario: One binding twice
- **WHEN** a pair rule writes `older(a, a)`
- **THEN** compilation fails with an error at the call

### Requirement: Entities have no comparison operators for order
The compiler SHALL reject `<`, `<=`, `>` and `>=` when an operand has type `entity_id`. When both operands are the entity bindings of a pair rule, the error SHALL suggest `older`. `==` and `!=` SHALL stay allowed for every `entity_id`.

#### Scenario: Two bindings
- **WHEN** a pair rule has `where: other < item`
- **THEN** compilation fails with an error at the comparison that suggests `older(other, item)`

#### Scenario: Entity and number
- **WHEN** a handler writes `i.other < 3`
- **THEN** compilation fails with an error at the comparison, before any C++ is generated

#### Scenario: Equality stays
- **WHEN** a pair rule has `where: a != b`
- **THEN** the program compiles
