#include "frontend/parser.hpp"

#include <array>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace cactus {

Parser::Parser(std::vector<Token> tokens, ErrorReporter& errors)
    : tokens_(std::move(tokens))
    , errors_(errors) {}

// ── Token Navigation ────────────────────────────────────────────────────────

const Token& Parser::peek() const {
    return tokens_[current_];
}

const Token& Parser::peek_next() const {
    if (current_ + 1 < tokens_.size()) {
        return tokens_[current_ + 1];
    }
    return tokens_.back();
}

Token Parser::advance() {
    auto tok = tokens_[current_];
    if (current_ < tokens_.size() - 1) {
        ++current_;
    }
    return tok;
}

Token Parser::consume(TokenType type, const std::string& msg) {
    if (check(type)) {
        return advance();
    }
    errors_.error(peek().location, msg + ", got " + token_type_to_string(peek().type));
    return peek();
}

bool Parser::check(TokenType type) const {
    return peek().type == type;
}

bool Parser::match(TokenType type) {
    if (check(type)) {
        advance();
        return true;
    }
    return false;
}

bool Parser::is_synchronization_point() const {
    // Recovery boundaries:
    // - NEWLINE: end of the current statement/item
    // - DEDENT: exit from the current indented block
    // - EOF: stop at end of token stream
    // - declaration keywords: safe places to resume top-level parsing
    switch (peek().type) {
        case TokenType::NEWLINE:
        case TokenType::DEDENT:
        case TokenType::EOF_TOKEN:
        case TokenType::TRAIT:
        case TokenType::RELATION:
        case TokenType::RULE:
        case TokenType::FUNC:
        case TokenType::STRUCT:
        case TokenType::ENUM:
        case TokenType::EVENT:
        case TokenType::PHASE:
        case TokenType::ENTITY:
        case TokenType::TEMPLATE:
        case TokenType::VIEW:
        case TokenType::ASSET:
        case TokenType::INPUT:
        case TokenType::MODULE:
        case TokenType::USE:
        case TokenType::CONST:
        case TokenType::PUB:
            return true;
        default:
            return false;
    }
}

void Parser::synchronize() {
    if (check(TokenType::EOF_TOKEN)) {
        return;
    }

    if (check(TokenType::NEWLINE)) {
        advance();
        skip_newlines();
        return;
    }

    while (!check(TokenType::EOF_TOKEN) && !is_synchronization_point()) {
        advance();
    }

    if (check(TokenType::NEWLINE)) {
        advance();
        skip_newlines();
    }
}

void Parser::skip_newlines() {
    while (check(TokenType::NEWLINE)) {
        advance();
    }
}

void Parser::expect_newline() {
    if (!match(TokenType::NEWLINE)) {
        // Allow EOF as implicit newline
        if (!check(TokenType::EOF_TOKEN) && !check(TokenType::DEDENT)) {
            errors_.error(peek().location, "expected newline");
        }
    }
}

void Parser::expect_indent() {
    skip_newlines();
    consume(TokenType::INDENT, "expected indented block");
}

void Parser::expect_dedent() {
    skip_newlines();
    if (!match(TokenType::DEDENT)) {
        if (!check(TokenType::EOF_TOKEN)) {
            errors_.error(peek().location, "expected dedent");
        }
    }
}

// ── Program ─────────────────────────────────────────────────────────────────

ProgramNode Parser::parse_program() {
    ProgramNode program;
    program.location = peek().location;
    skip_newlines();

    bool saw_module = false;
    if (check(TokenType::EOF_TOKEN)) {
        errors_.error(program.location, "source file must start with a module declaration");
        return program;
    }
    if (!check(TokenType::MODULE)) {
        errors_.error(peek().location, "source file must start with a module declaration");
    }

    while (!check(TokenType::EOF_TOKEN)) {
        if (check(TokenType::MODULE)) {
            if (saw_module) {
                errors_.error(peek().location, "only one module declaration is allowed");
            }
            saw_module = true;
        }
        program.declarations.push_back(parse_declaration());
        skip_newlines();
    }
    return program;
}

Declaration Parser::parse_declaration() {  // NOLINT(readability-function-cognitive-complexity)
    skip_newlines();
    const auto& tok = peek();

    if (tok.type == TokenType::MODULE) {
        return parse_module();
    }
    if (tok.type == TokenType::USE) {
        return parse_use();
    }
    if (tok.type == TokenType::CONST) {
        return parse_const_block();
    }
    if (tok.type == TokenType::STRUCT) {
        return parse_struct();
    }
    if (tok.type == TokenType::ENUM) {
        return parse_enum();
    }
    if (tok.type == TokenType::TRAIT) {
        return parse_trait();
    }
    if (at_single_modifier()) {
        return parse_single_trait(false);
    }
    if (tok.type == TokenType::RELATION) {
        return parse_relation(false);
    }
    if (tok.type == TokenType::RULE) {
        return parse_rule();
    }
    if (tok.type == TokenType::VIEW) {
        return parse_view();
    }
    if (tok.type == TokenType::EVENT) {
        return parse_event();
    }
    if (tok.type == TokenType::PHASE) {
        return parse_phase();
    }
    if (at_group_declaration()) {
        return parse_group(false);
    }
    if (at_state_declaration()) {
        return parse_state(false);
    }
    if (tok.type == TokenType::TEMPLATE) {
        return parse_template(false);
    }

    if (tok.type == TokenType::ASSET) {
        return parse_asset_decl(false);
    }
    if (tok.type == TokenType::INPUT) {
        return parse_input_decl(false);
    }

    if (tok.type == TokenType::PUB) {
        advance();
        skip_newlines();
        if (check(TokenType::TRAIT)) {
            auto t   = parse_trait();
            t.is_pub = true;
            return t;
        }
        if (at_single_modifier()) {
            return parse_single_trait(true);
        }
        if (check(TokenType::RELATION)) {
            return parse_relation(true);
        }
        if (check(TokenType::ENTITY)) {
            return parse_entity(true);
        }
        if (check(TokenType::TEMPLATE)) {
            return parse_template(true);
        }
        if (check(TokenType::FUNC)) {
            return parse_func(true);
        }
        if (check(TokenType::EXTERN)) {
            if (peek_next().type == TokenType::RULE) {
                return parse_extern_rule();
            }
            if (peek_next().type == TokenType::EVENT) {
                advance();
                return parse_event(true, true);
            }
            return parse_extern_func(true);
        }
        if (check(TokenType::ASSET)) {
            return parse_asset_decl(true);
        }
        if (check(TokenType::INPUT)) {
            return parse_input_decl(true);
        }
        if (check(TokenType::EVENT)) {
            return parse_event(true);
        }
        if (check(TokenType::PHASE)) {
            return parse_phase(true);
        }
        if (at_group_declaration()) {
            return parse_group(true);
        }
        if (at_state_declaration()) {
            return parse_state(true);
        }
        // pub enum / pub struct — visibility currently not tracked, parsed as module-private
        if (check(TokenType::ENUM)) {
            return parse_enum();
        }
        if (check(TokenType::STRUCT)) {
            return parse_struct();
        }
        errors_.error(peek().location,
                      "expected trait, relation, state, entity, template, func, extern func, asset, input, event, phase, group, "
                      "enum, or struct "
                      "after 'pub'");
    }

    if (tok.type == TokenType::ENTITY) {
        return parse_entity(false);
    }
    if (tok.type == TokenType::FUNC) {
        return parse_func(false);
    }
    if (tok.type == TokenType::EXTERN) {
        if (peek_next().type == TokenType::RULE) {
            return parse_extern_rule();
        }
        if (peek_next().type == TokenType::EVENT) {
            advance();
            return parse_event(false, true);
        }
        return parse_extern_func(false);
    }

    errors_.error(tok.location,
                  "expected declaration (module, use, const, struct, enum, trait, relation, state, entity, rule, view, event, phase, "
                  "group, func, extern, interface, asset, input)");
    advance();  // skip bad token
    return ModuleNode{.name = "<error>", .location = tok.location};
}

// ── Helpers ─────────────────────────────────────────────────────────────────

std::string Parser::parse_field_name_or_keyword_error(const char* error_msg) {
    if (check(TokenType::IDENTIFIER)) {
        return advance().value;
    }
    const auto& tok = peek();
    // Check if the token is a reserved keyword (any keyword token, not structural/punctuation).
    // Structural tokens like NEWLINE, DEDENT, COLON, etc. are handled by the caller's error recovery.
    auto tok_type = tok.type;
    bool is_kw = (tok_type != TokenType::NEWLINE && tok_type != TokenType::DEDENT && tok_type != TokenType::EOF_TOKEN &&
                  tok_type != TokenType::COLON && tok_type != TokenType::INDENT && tok_type != TokenType::COMMA &&
                  tok_type != TokenType::DOT && tok_type != TokenType::LPAREN && tok_type != TokenType::RPAREN &&
                  tok_type != TokenType::LBRACKET && tok_type != TokenType::RBRACKET && tok_type != TokenType::LBRACE &&
                  tok_type != TokenType::RBRACE && tok_type != TokenType::ASSIGN && tok_type != TokenType::ARROW &&
                  tok_type != TokenType::FAT_ARROW && tok_type != TokenType::PLUS_ASSIGN &&
                  tok_type != TokenType::MINUS_ASSIGN && tok_type != TokenType::STAR_ASSIGN &&
                  tok_type != TokenType::SLASH_ASSIGN && tok_type != TokenType::EQUALS &&
                  tok_type != TokenType::NOT_EQUALS && tok_type != TokenType::LESS && tok_type != TokenType::GREATER &&
                  tok_type != TokenType::LESS_EQ && tok_type != TokenType::GREATER_EQ && tok_type != TokenType::PLUS &&
                  tok_type != TokenType::MINUS && tok_type != TokenType::STAR && tok_type != TokenType::SLASH &&
                  tok_type != TokenType::PERCENT && tok_type != TokenType::AMPERSAND && tok_type != TokenType::PIPE &&
                  tok_type != TokenType::CARET && tok_type != TokenType::TILDE && tok_type != TokenType::IDENTIFIER &&
                  tok_type != TokenType::INT_LITERAL && tok_type != TokenType::FLOAT_LITERAL &&
                  tok_type != TokenType::DURATION_LITERAL &&
                  tok_type != TokenType::STRING_LITERAL && tok_type != TokenType::HEX_COLOR && !tok.value.empty());
    if (is_kw) {
        errors_.error(tok.location, "'" + tok.value + "' is a reserved keyword and cannot be used as a field name");
        return advance().value;
    }
    // Not a keyword: fall back to generic error
    errors_.error(tok.location, std::string(error_msg) + ", got " + token_type_to_string(tok.type));
    return "<error>";
}

std::string Parser::parse_dotted_name() {
    // Helper: consume an IDENTIFIER or any keyword token as a name segment.
    // This allows module paths that include keyword-named components (e.g. `std.input`).
    auto consume_name_segment = [&](const std::string& msg) -> std::string {
        if (check(TokenType::IDENTIFIER)) {
            return advance().value;
        }
        // Accept any keyword whose value is non-empty (e.g. INPUT -> "input")
        const auto& t = peek();
        if (t.type != TokenType::NEWLINE && t.type != TokenType::EOF_TOKEN && t.type != TokenType::DOT &&
            t.type != TokenType::COLON && t.type != TokenType::INDENT && t.type != TokenType::DEDENT &&
            !t.value.empty()) {
            return advance().value;
        }
        errors_.error(t.location, msg + ", got " + token_type_to_string(t.type));
        return "<error>";
    };

    auto name = consume_name_segment("expected name");
    while (check(TokenType::DOT)) {
        advance();
        name += ".";
        name += consume_name_segment("expected name after '.'");
    }
    return name;
}

// ── Module & Use ────────────────────────────────────────────────────────────

ModuleNode Parser::parse_module() {
    auto loc = peek().location;
    consume(TokenType::MODULE, "expected 'module'");
    auto name = parse_dotted_name();
    expect_newline();
    return {.name = name, .location = loc};
}

UseNode Parser::parse_use() {
    auto loc = peek().location;
    consume(TokenType::USE, "expected 'use'");
    auto name = parse_dotted_name();
    std::optional<std::string> alias;
    if (match(TokenType::AS)) {
        alias = consume(TokenType::IDENTIFIER, "expected alias name").value;
    }
    expect_newline();
    return {.module_name = name, .alias = alias, .location = loc};
}

// ── Const Block ─────────────────────────────────────────────────────────────

ConstBlockNode Parser::parse_const_block() {
    auto loc = peek().location;
    consume(TokenType::CONST, "expected 'const'");
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    ConstBlockNode node;
    node.location = loc;

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        auto assign_loc         = peek().location;
        auto name               = consume(TokenType::IDENTIFIER, "expected constant name").value;
        std::optional<TypeRef> type;
        if (match(TokenType::COLON)) {
            type = parse_type_ref();
        }
        consume(TokenType::ASSIGN, "expected '='");
        auto value = parse_expression();
        expect_statement_end(*value);
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        ConstAssignment assign;
        assign.name     = name;
        assign.type     = std::move(type);
        assign.value    = std::move(value);
        assign.location = assign_loc;
        node.assignments.push_back(std::move(assign));
    }

    expect_dedent();
    return node;
}

// ── Struct ──────────────────────────────────────────────────────────────────

StructNode Parser::parse_struct() {
    auto loc = peek().location;
    consume(TokenType::STRUCT, "expected 'struct'");
    auto name = consume(TokenType::IDENTIFIER, "expected struct name").value;
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    StructNode node;
    node.name     = name;
    node.location = loc;

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        if (reject_dimension()) {
            continue;
        }
        auto error_count_before = errors_.error_count();
        // Struct fields: name: type (no let/var modifiers)
        auto field_loc  = peek().location;
        auto field_name = parse_field_name_or_keyword_error("expected field name");
        consume(TokenType::COLON, "expected ':'");
        auto type = parse_type_ref();
        expect_newline();
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        FieldNode field;
        field.name     = field_name;
        field.type     = std::move(type);
        field.location = field_loc;
        node.fields.push_back(std::move(field));
    }

    expect_dedent();
    return node;
}

// ── Enum ────────────────────────────────────────────────────────────────────

EnumNode Parser::parse_enum() {
    auto loc = peek().location;
    consume(TokenType::ENUM, "expected 'enum'");
    auto name = consume(TokenType::IDENTIFIER, "expected enum name").value;
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    EnumNode node;
    node.name     = name;
    node.location = loc;

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        auto var_loc            = peek().location;
        auto var_name           = consume(TokenType::IDENTIFIER, "expected variant name").value;
        std::optional<int> val;
        if (match(TokenType::ASSIGN)) {
            val = std::stoi(consume(TokenType::INT_LITERAL, "expected integer value").value);
        }
        expect_newline();
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        node.variants.push_back({.name = var_name, .value = val, .location = var_loc});
    }

    expect_dedent();
    return node;
}

// ── Trait ────────────────────────────────────────────────────────────────────

// `single` is contextual: a declaration modifier only directly before `trait` or `state`.
bool Parser::at_single_modifier() const {
    if (!check(TokenType::IDENTIFIER) || peek().value != "single") {
        return false;
    }
    const auto& next = peek_next();
    return next.type == TokenType::TRAIT || (next.type == TokenType::IDENTIFIER && next.value == "state");
}

Declaration Parser::parse_single_trait(bool is_pub) {
    const auto single = advance().location;
    if (at_state_declaration()) {
        errors_.error(single, "only a trait can be single, not a state");
        return parse_state(is_pub);
    }
    auto node      = parse_trait();
    node.is_pub    = is_pub;
    node.is_single = true;
    return node;
}

TraitNode Parser::parse_trait() {
    auto loc = peek().location;
    consume(TokenType::TRAIT, "expected 'trait'");
    auto name = consume(TokenType::IDENTIFIER, "expected trait name").value;

    TraitNode node;
    node.name     = name;
    node.location = loc;

    // Marker trait: no colon, no body (e.g., `trait Persistent`)
    if (!check(TokenType::COLON)) {
        expect_newline();
        return node;
    }

    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        if (check(TokenType::ON)) {
            errors_.error(peek().location, "event handlers are not allowed in trait bodies; declare a rule instead");
            parse_event_handler();  // consume to avoid cascading errors
        } else if (check(TokenType::FUNC)) {
            errors_.error(peek().location,
                          "func declarations are not allowed in trait bodies; use a top-level func instead");
            parse_func(false);  // consume to avoid cascading errors
        } else if (at_dimension()) {
            node.dimensions.push_back(parse_dimension());
        } else {
            node.fields.push_back(parse_field());
        }
        if (errors_.error_count() > error_count_before) {
            synchronize();
        }
    }

    expect_dedent();
    return node;
}

// ── Relation ────────────────────────────────────────────────────────────────

RelationNode Parser::parse_relation(bool is_pub) {
    RelationNode node;
    node.is_pub   = is_pub;
    node.location = peek().location;
    consume(TokenType::RELATION, "expected 'relation'");
    node.name = consume(TokenType::IDENTIFIER, "expected relation name").value;
    if (match(TokenType::ASSIGN)) {
        node.derivation = parse_relation_derivation(node.name);
        return node;
    }
    consume(TokenType::COLON, "expected ':' after relation name");
    expect_newline();
    expect_indent();

    bool seen_from = false;
    bool seen_to   = false;
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        const auto error_count_before = errors_.error_count();
        if (check(TokenType::FROM)) {
            parse_relation_end(node, node.from, "from", seen_from);
        } else if (check(TokenType::TO)) {
            parse_relation_end(node, node.to, "to", seen_to);
        } else if (reject_dimension()) {
        } else {
            const auto location = peek().location;
            auto field          = parse_field();
            if (field.modifiers.is_var) {
                errors_.error(location,
                              "relation fields are `let`; to change a row, replace it with `add " + node.name +
                                  "(a, b):`");
            }
            if (field.modifiers.is_persist) {
                errors_.error(location, "relation fields can't be `persist`; a stored row is saved with its ends");
            }
            node.fields.push_back(std::move(field));
        }
        if (errors_.error_count() > error_count_before) {
            synchronize();
        }
    }
    expect_dedent();
    for (const auto& [seen, label] : {std::pair{seen_from, "from"}, std::pair{seen_to, "to"}}) {
        if (!seen) {
            errors_.error(node.location, "relation '" + node.name + "' needs a `" + label + ":` end");
        }
    }
    return node;
}

// `closure(R)`, `shortest(R, by = f)` or `components(R)`, up to the end of the line.
RelationDerivationNode Parser::parse_relation_derivation(const std::string& relation) {
    RelationDerivationNode derivation;
    derivation.location           = peek().location;
    const auto error_count_before = errors_.error_count();
    parse_derived_form(relation, derivation);
    if (errors_.error_count() > error_count_before) {
        synchronize();
    } else {
        expect_newline();
    }
    return derivation;
}

void Parser::parse_derived_form(const std::string& relation, RelationDerivationNode& derivation) {
    static constexpr std::array kKinds{DerivationKind::Closure, DerivationKind::Shortest, DerivationKind::Components};
    const auto kind = std::ranges::find(kKinds, std::string_view(peek().value), derivation_form);
    if (!check(TokenType::IDENTIFIER) || kind == kKinds.end()) {
        errors_.error(peek().location,
                      "expected `closure`, `shortest` or `components` after `relation " + relation + " =`");
        return;
    }
    const auto name = std::string(derivation_form(*kind));
    derivation.kind = *kind;
    advance();
    if (!match(TokenType::LPAREN)) {
        errors_.error(peek().location, "expected '(' after `" + name + "`");
        return;
    }
    if (!check(TokenType::IDENTIFIER)) {
        errors_.error(peek().location, "expected a relation name in `" + name + "(...)`");
        return;
    }
    derivation.source_name = parse_dotted_name();
    const bool shortest    = derivation.kind == DerivationKind::Shortest;
    if (match(TokenType::COMMA)) {
        if (!shortest) {
            errors_.error(peek().location, "`" + name + "` takes one relation");
            return;
        }
        if (!check(TokenType::IDENTIFIER) || peek().value != "by") {
            errors_.error(peek().location, "expected `by = <field>` after the relation in `shortest(...)`");
            return;
        }
        advance();
        consume(TokenType::ASSIGN, "expected '=' after `by`");
        derivation.cost_field = consume(TokenType::IDENTIFIER, "expected a field name after `by =`").value;
    }
    consume(TokenType::RPAREN, "expected ')' to close `" + name + "(...)`");
    if (shortest && !derivation.cost_field.has_value()) {
        errors_.error(derivation.location,
                      "`shortest` needs a cost field: `shortest(" + derivation.source_name + ", by = <field>)`");
    }
}

// `from: Trait [one]` or `to: Trait [one]`.
void Parser::parse_relation_end(RelationNode& node, RelationEndNode& end, const char* label, bool& seen) {
    const auto location = advance().location;
    if (seen) {
        errors_.error(location, "relation '" + node.name + "' declares `" + label + ":` twice");
    }
    seen = true;
    consume(TokenType::COLON, std::string("expected ':' after '") + label + "'");
    if (!check(TokenType::IDENTIFIER)) {
        errors_.error(peek().location, std::string("expected a trait name after `") + label + ":`");
        return;
    }
    end.location   = location;
    end.trait_name = parse_dotted_name();
    if (check(TokenType::IDENTIFIER) && peek().value == "one") {
        advance();
        end.one = true;
    }
    if (check(TokenType::COMMA)) {
        errors_.error(peek().location, "an end names exactly one trait");
        return;
    }
    expect_newline();
}

// ── Field ───────────────────────────────────────────────────────────────────

FieldModifiers Parser::parse_field_modifiers() {
    FieldModifiers mods;
    while (true) {
        if (check(TokenType::PERSIST)) {
            advance();
            mods.is_persist = true;
        } else if (check(TokenType::PUB)) {
            advance();
            mods.is_pub = true;
        } else {
            break;
        }
    }
    return mods;
}

FieldNode Parser::parse_field() {
    auto loc  = peek().location;
    auto mods = parse_field_modifiers();

    if (check(TokenType::LET)) {
        advance();
        mods.is_let = true;
    } else if (check(TokenType::VAR)) {
        advance();
        mods.is_var = true;
    } else {
        errors_.error(peek().location, "expected 'let' or 'var'");
    }

    auto name = parse_field_name_or_keyword_error("expected field name");
    consume(TokenType::COLON, "expected ':'");
    auto type = parse_type_ref();

    std::optional<FieldRange> range;
    if (check(TokenType::IN)) {
        range = parse_field_range();
    }
    std::optional<FieldClamp> clamp;
    if (check(TokenType::IDENTIFIER) && peek().value == "clamped") {
        clamp = parse_field_clamp();
    }
    std::optional<std::unique_ptr<ExprNode>> default_val;
    if (match(TokenType::ASSIGN)) {
        default_val = parse_expression();
    }
    expect_newline();

    FieldNode field;
    field.modifiers     = mods;
    field.name          = name;
    field.type          = std::move(type);
    field.default_value = std::move(default_val);
    field.location      = loc;
    field.range         = std::move(range);
    field.clamp         = std::move(clamp);
    return field;
}

std::optional<FieldClamp> Parser::parse_field_clamp() {
    FieldClamp clamp{.min = nullptr, .max = nullptr, .location = advance().location};
    consume(TokenType::LPAREN, "expected '(' after 'clamped'");
    while (!check(TokenType::RPAREN) && !check(TokenType::NEWLINE) && !check(TokenType::EOF_TOKEN)) {
        const auto& side = peek();
        if (!check(TokenType::IDENTIFIER) || (side.value != "min" && side.value != "max")) {
            errors_.error(side.location, "expected 'min = ...' or 'max = ...' in 'clamped(...)'");
            return std::nullopt;
        }
        const bool is_min = advance().value == "min";
        auto& bound       = is_min ? clamp.min : clamp.max;
        if (bound != nullptr) {
            errors_.error(side.location, std::string{"'clamped' names '"} + (is_min ? "min" : "max") + "' twice");
        }
        consume(TokenType::ASSIGN, "expected '=' after the clamped bound's name");
        bound = parse_expression();
        if (!match(TokenType::COMMA)) {
            break;
        }
    }
    consume(TokenType::RPAREN, "expected ')' after the clamped bounds");
    return clamp;
}

std::optional<FieldRange> Parser::parse_field_range() {
    const auto location = advance().location;
    if (!check(TokenType::IDENTIFIER) || peek().value != "range") {
        errors_.error(peek().location, "expected 'range' after 'in' in a field declaration");
        return std::nullopt;
    }
    advance();
    consume(TokenType::LPAREN, "expected '(' after 'range'");
    FieldRange range{.lo = parse_expression(), .hi = nullptr, .location = location};
    if (!match(TokenType::COMMA)) {
        errors_.error(peek().location, "a field range needs two bounds: range(lo, hi)");
        return std::nullopt;
    }
    range.hi = parse_expression();
    if (check(TokenType::COMMA)) {
        errors_.error(peek().location, "a field range takes no step; write range(lo, hi)");
        return std::nullopt;
    }
    consume(TokenType::RPAREN, "expected ')' after the range bounds");
    return range;
}

bool Parser::at_dimension() const {
    return check(TokenType::IDENTIFIER) && peek().value == "dim" && peek_next().type == TokenType::IDENTIFIER &&
           current_ + 2 < tokens_.size() && tokens_[current_ + 2].type == TokenType::COLON;
}

DimensionNode Parser::parse_dimension() {
    DimensionNode dimension;
    dimension.location = advance().location;
    dimension.name     = advance().value;
    consume(TokenType::COLON, "expected ':'");
    dimension.type = parse_type_ref();
    if (check(TokenType::IN)) {
        dimension.range = parse_field_range();
    }
    expect_newline();
    return dimension;
}

bool Parser::reject_dimension() {
    if (!at_dimension()) {
        return false;
    }
    errors_.error(peek().location, "`dim` is allowed only in a trait body");
    synchronize();
    return true;
}

namespace {
bool is_event_field_modifier_token(TokenType type) {
    switch (type) {
        case TokenType::LET:
        case TokenType::VAR:
        case TokenType::PERSIST:
        case TokenType::PUB:
            return true;
        default:
            return false;
    }
}
}  // namespace

// ── Lifecycle Event Name Helper ─────────────────────────────────────────────

std::string Parser::parse_lifecycle_event_name() {
    // Triggers participate in ordinary name resolution and may be local,
    // alias-qualified, or canonically module-qualified. parse_dotted_name()
    // also preserves support for contextual lifecycle spellings such as
    // input/fixed_tick/late_tick.
    return parse_dotted_name();
}

LocatedName Parser::parse_located_name() {
    const auto location = peek().location;
    return LocatedName{.spelling = parse_dotted_name(), .location = location};
}

// ── Event Handler ───────────────────────────────────────────────────────────

EventHandlerNode Parser::parse_event_handler() {
    auto loc = peek().location;
    consume(TokenType::ON, "expected 'on'");
    auto trigger_form = HandlerTriggerForm::Event;
    if (check(TokenType::IDENTIFIER) && peek_next().type == TokenType::IDENTIFIER &&
        (peek().value == "added" || peek().value == "removed" || peek().value == "lost")) {
        const auto word = advance().value;
        trigger_form    = word == "added"     ? HandlerTriggerForm::Added
                          : word == "removed" ? HandlerTriggerForm::Removed
                                              : HandlerTriggerForm::Lost;
    }
    const auto trigger_location = peek().location;
    auto event_name             = parse_lifecycle_event_name();

    // Optional 'as alias' clause
    std::optional<std::string> alias;
    if (match(TokenType::AS)) {
        alias = consume(TokenType::IDENTIFIER, "expected alias name after 'as'").value;
    }

    consume(TokenType::COLON, "expected ':'");
    expect_newline();

    expect_indent();
    std::vector<HandlerReferenceNode> after_handlers;
    skip_newlines();
    if (check(TokenType::AFTER)) {
        after_handlers = parse_handler_order_block();
    }

    std::vector<std::unique_ptr<StmtNode>> body;
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        if (check(TokenType::AFTER)) {
            errors_.error(peek().location, "handler after: clause must be the first entry in the handler body");
            parse_handler_order_block();
            continue;
        }
        auto error_count_before = errors_.error_count();
        auto stmt               = parse_statement();
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        body.push_back(std::move(stmt));
    }
    expect_dedent();

    EventHandlerNode handler;
    handler.trigger_form     = trigger_form;
    handler.event_name       = event_name;
    handler.trigger_location = trigger_location;
    handler.alias            = alias;
    handler.after_handlers   = std::move(after_handlers);
    handler.body             = std::move(body);
    handler.location         = loc;
    return handler;
}

std::vector<HandlerReferenceNode> Parser::parse_handler_order_block() {
    const auto location = advance().location;
    consume(TokenType::COLON, "expected ':'");
    std::vector<HandlerReferenceNode> references;
    parse_clause_list(location, "handler after: block must contain at least one exact handler reference", [&] {
        const auto reference_location = peek().location;
        auto rule                     = parse_located_name();
        consume(TokenType::SLASH, "expected '/' before handler trigger");
        consume(TokenType::ON, "expected 'on' after '/' in handler reference");
        auto trigger = parse_located_name();
        references.push_back(HandlerReferenceNode{
            .rule = std::move(rule), .trigger = std::move(trigger), .location = reference_location});
    });
    return references;
}

std::vector<LocatedName> Parser::parse_name_block(TokenType keyword, const char* clause_name) {
    const auto location = advance().location;
    consume(TokenType::COLON, "expected ':'");
    std::vector<LocatedName> names;
    parse_clause_list(
        location,
        std::string(clause_name) + ": block must contain at least one entry",
        [&] { names.push_back(parse_located_name()); },
        keyword != TokenType::FROM);
    return names;
}

std::vector<HandlerCommandNode> Parser::parse_command_block() {
    const auto location = advance().location;
    consume(TokenType::COLON, "expected ':'");
    std::vector<HandlerCommandNode> commands;
    parse_clause_list(location, "commands: block must contain at least one command", [&] {
        HandlerCommandNode command;
        command.location = peek().location;
        if (match(TokenType::SPAWN)) {
            command.kind   = HandlerCommandKind::Spawn;
            command.target = parse_located_name();
        } else if (match(TokenType::DESTROY)) {
            command.kind = HandlerCommandKind::Destroy;
        } else if (match(TokenType::ADD)) {
            command.kind   = HandlerCommandKind::Add;
            command.target = parse_located_name();
        } else if (match(TokenType::REMOVE)) {
            command.kind   = HandlerCommandKind::Remove;
            command.target = parse_located_name();
        } else if (check(TokenType::IDENTIFIER) && peek().value == "set") {
            advance();
            command.kind   = HandlerCommandKind::Set;
            command.target = parse_located_name();
        } else {
            errors_.error(peek().location,
                          "expected command form: spawn Template, destroy, add Trait, remove Trait, or set Trait");
            return;
        }
        commands.push_back(std::move(command));
    });
    return commands;
}

ExternHandlerNode Parser::parse_extern_handler() {
    const auto loc = peek().location;
    consume(TokenType::ON, "expected 'on'");
    const auto trigger_location = peek().location;
    auto trigger_name           = parse_dotted_name();
    std::optional<std::string> alias;
    if (match(TokenType::AS)) {
        alias = consume(TokenType::IDENTIFIER, "expected alias name after 'as'").value;
    }
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    ExternHandlerNode handler;
    handler.trigger_name     = std::move(trigger_name);
    handler.trigger_location = trigger_location;
    handler.alias            = std::move(alias);
    handler.location         = loc;

    bool saw_non_after_clause = false;
    std::unordered_set<TokenType> seen_clauses;
    const auto at_clause = [this, &seen_clauses](TokenType type, const char* spelling) {
        if (!check(type) && !(check(TokenType::IDENTIFIER) && peek().value == spelling)) {
            return false;
        }
        if (!seen_clauses.emplace(type).second) {
            errors_.error(peek().location, std::string("duplicate ") + spelling + ": clause");
        }
        return true;
    };
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        if (check(TokenType::AFTER)) {
            if (saw_non_after_clause || !handler.after_handlers.empty()) {
                errors_.error(peek().location, "handler after: clause must be the first and only after: clause");
            }
            handler.after_handlers = parse_handler_order_block();
        } else if (at_clause(TokenType::READS, "reads")) {
            saw_non_after_clause = true;
            auto entries         = parse_name_block(TokenType::READS, "reads");
            handler.reads.insert(
                handler.reads.end(), std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
        } else if (at_clause(TokenType::WRITES, "writes")) {
            saw_non_after_clause = true;
            auto entries         = parse_name_block(TokenType::WRITES, "writes");
            handler.writes.insert(
                handler.writes.end(), std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
        } else if (at_clause(TokenType::PROJECTS, "projects")) {
            saw_non_after_clause = true;
            auto entries         = parse_name_block(TokenType::PROJECTS, "projects");
            handler.projects.insert(handler.projects.end(),
                                    std::make_move_iterator(entries.begin()),
                                    std::make_move_iterator(entries.end()));
        } else if (at_clause(TokenType::EMITS, "emits")) {
            saw_non_after_clause = true;
            auto entries         = parse_name_block(TokenType::EMITS, "emits");
            handler.emits.insert(
                handler.emits.end(), std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
        } else if (at_clause(TokenType::COMMANDS, "commands")) {
            saw_non_after_clause = true;
            auto commands        = parse_command_block();
            handler.commands.insert(handler.commands.end(),
                                    std::make_move_iterator(commands.begin()),
                                    std::make_move_iterator(commands.end()));
        } else if (at_clause(TokenType::EFFECTS, "effects")) {
            saw_non_after_clause = true;
            auto entries         = parse_name_block(TokenType::EFFECTS, "effects");
            handler.effects.insert(handler.effects.end(),
                                   std::make_move_iterator(entries.begin()),
                                   std::make_move_iterator(entries.end()));
        } else {
            errors_.error(
                peek().location,
                "expected external handler clause (after, reads, writes, projects, emits, commands, effects)");
            // `synchronize()` intentionally preserves declaration-start tokens for
            // top-level recovery. Inside a handler body that can otherwise leave
            // us parked on a reserved declaration keyword forever, so consume the
            // offending token before seeking the next line boundary.
            advance();
            synchronize();
        }
    }
    expect_dedent();
    return handler;
}

// ── Type Reference ──────────────────────────────────────────────────────────

TypeRef Parser::parse_type_ref() {
    auto loc  = peek().location;
    auto name = consume(TokenType::IDENTIFIER, "expected type name").value;
    TypeRef ref;
    ref.location = loc;
    // Support qualified type names: alias ("rand.Rng") or canonical module
    // path ("std.random.Rng") plus the symbol.
    while (match(TokenType::DOT)) {
        name += "." + consume(TokenType::IDENTIFIER, "expected type name after '.'").value;
    }
    ref.name = name;
    if (match(TokenType::LBRACKET)) {
        ref.param = std::make_unique<TypeRef>(parse_type_ref());
        consume(TokenType::RBRACKET, "expected ']'");
    }
    return ref;
}

// ── Parameters ──────────────────────────────────────────────────────────────

FuncParam Parser::parse_param() {
    auto loc = peek().location;
    auto name = consume(TokenType::IDENTIFIER, "expected parameter name").value;
    consume(TokenType::COLON, "expected ':'");
    auto type = parse_type_ref();
    return {.name = name, .type = std::move(type), .location = loc};
}

std::vector<FuncParam> Parser::parse_param_list() {
    std::vector<FuncParam> params;
    if (!check(TokenType::RPAREN)) {
        params.push_back(parse_param());
        while (match(TokenType::COMMA)) {
            params.push_back(parse_param());
        }
    }
    return params;
}

FieldAssignment Parser::parse_field_assignment() {
    auto loc  = peek().location;
    auto name = consume(TokenType::IDENTIFIER, "expected field name").value;
    consume(TokenType::ASSIGN, "expected '='");
    auto value = parse_expression();
    expect_statement_end(*value);
    FieldAssignment assign;
    assign.name     = name;
    assign.value    = std::move(value);
    assign.location = loc;
    return assign;
}

std::vector<FieldAssignment> Parser::parse_field_assignment_block() {
    expect_newline();
    expect_indent();
    std::vector<FieldAssignment> assignments;
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        auto assignment         = parse_field_assignment();
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        assignments.push_back(std::move(assignment));
    }
    expect_dedent();
    return assignments;
}

ArchetypeTraitEntry Parser::parse_archetype_trait_entry() {
    auto loc        = peek().location;
    auto trait_name = parse_dotted_name();

    ArchetypeTraitEntry entry;
    entry.trait_name = trait_name;
    entry.location   = loc;

    if (check(TokenType::COLON)) {
        advance();
        entry.assignments = parse_field_assignment_block();
        return entry;
    }

    expect_newline();
    return entry;
}

ArchetypeTemplateUseEntry Parser::parse_archetype_template_use_entry() {
    auto loc = peek().location;
    consume(TokenType::USE, "expected 'use'");
    auto template_name = parse_dotted_name();
    auto arguments = parse_template_arguments();
    expect_newline();
    return {.template_name = template_name, .location = loc, .arguments = std::move(arguments)};
}

void Parser::skip_template_list_spacing() {
    while (check(TokenType::NEWLINE) || check(TokenType::INDENT) || check(TokenType::DEDENT)) {
        advance();
    }
}

// After a template reference and its optional arguments, only a colon opens an override block.
bool Parser::opens_override_block() const {
    return check(TokenType::COLON);
}

TemplateArguments Parser::parse_template_arguments() {
    TemplateArguments arguments;
    arguments.has_parentheses = match(TokenType::LPAREN);
    if (!arguments.has_parentheses) {
        return arguments;
    }
    skip_template_list_spacing();
    while (!check(TokenType::RPAREN) && !check(TokenType::EOF_TOKEN)) {
        const auto location = peek().location;
        if (!check(TokenType::IDENTIFIER) || peek_next().type != TokenType::ASSIGN) {
            errors_.error(location, "template arguments must be named: name = expression");
            parse_expression();
        } else {
            auto name = advance().value;
            advance();
            arguments.values.push_back({.name = std::move(name), .value = parse_expression(), .location = location});
        }
        skip_template_list_spacing();
        if (!match(TokenType::COMMA)) {
            break;
        }
        skip_template_list_spacing();
    }
    consume(TokenType::RPAREN, "expected ')' after template arguments");
    return arguments;
}

bool Parser::at_named_argument(std::size_t index) const {
    while (index < tokens_.size() &&
           (tokens_[index].type == TokenType::NEWLINE || tokens_[index].type == TokenType::INDENT ||
            tokens_[index].type == TokenType::DEDENT)) {
        ++index;
    }
    return index + 1 < tokens_.size() && tokens_[index].type == TokenType::IDENTIFIER &&
           tokens_[index + 1].type == TokenType::ASSIGN;
}

void Parser::parse_call_arguments(CallExpr& call) {
    skip_template_list_spacing();
    while (!check(TokenType::RPAREN) && !check(TokenType::EOF_TOKEN)) {
        std::string name;
        if (at_named_argument(current_)) {
            name = advance().value;
            advance();
        }
        call.args.push_back(parse_expression());
        call.arg_names.push_back(std::move(name));
        skip_template_list_spacing();
        if (!match(TokenType::COMMA)) {
            break;
        }
        skip_template_list_spacing();
    }
    consume(TokenType::RPAREN, "expected ')'");
    if (!call.has_named_args()) {
        call.arg_names.clear();
    }
}

std::vector<FieldNode> Parser::parse_template_parameters() {
    std::vector<FieldNode> parameters;
    if (!match(TokenType::LPAREN)) {
        return parameters;
    }
    skip_template_list_spacing();
    while (!check(TokenType::RPAREN) && !check(TokenType::EOF_TOKEN)) {
        FieldNode parameter;
        parameter.location = peek().location;
        parameter.modifiers.is_let = true;
        parameter.name = consume(TokenType::IDENTIFIER, "expected template parameter name").value;
        consume(TokenType::COLON, "expected ':' after template parameter name");
        parameter.type = parse_type_ref();
        if (match(TokenType::ASSIGN)) {
            parameter.default_value = parse_expression();
        }
        parameters.push_back(std::move(parameter));
        skip_template_list_spacing();
        if (!match(TokenType::COMMA)) {
            break;
        }
        skip_template_list_spacing();
    }
    consume(TokenType::RPAREN, "expected ')' after template parameters");
    return parameters;
}

// `children:` is contextual inside archetype bodies: an identifier named
// `children` directly followed by ':'. Neither `child` nor `children` is a
// reserved keyword elsewhere.
bool Parser::at_children_block() const {
    return check(TokenType::IDENTIFIER) && peek().value == "children" && peek_next().type == TokenType::COLON;
}

Parser::ParsedArchetypeBody Parser::parse_archetype_body_entries(ChildBlockMode child_mode) {
    ParsedArchetypeBody body;
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        if (check(TokenType::USE)) {
            auto use_entry = parse_archetype_template_use_entry();
            if (errors_.error_count() > error_count_before) {
                synchronize();
                continue;
            }
            body.entries.push_back({.kind     = ArchetypeBodyEntry::Kind::TemplateUse,
                                    .index    = body.template_uses.size(),
                                    .location = use_entry.location});
            body.template_uses.push_back(std::move(use_entry));
            continue;
        }

        if (at_children_block()) {
            advance();  // 'children'
            advance();  // ':'
            if (child_mode == ChildBlockMode::Overrides) {
                auto overrides = parse_children_override_block();
                body.child_overrides.insert(body.child_overrides.end(),
                                            std::make_move_iterator(overrides.begin()),
                                            std::make_move_iterator(overrides.end()));
            } else {
                auto children = parse_children_declaration_block();
                for (auto& child : children) {
                    body.children.push_back(std::move(child));
                }
            }
            continue;
        }

        auto trait_entry = parse_archetype_trait_entry();
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        body.entries.push_back(
            {.kind = ArchetypeBodyEntry::Kind::Trait, .index = body.traits.size(), .location = trait_entry.location});
        body.traits.push_back(std::move(trait_entry));
    }
    return body;
}

std::vector<ChildArchetypeNode> Parser::parse_children_declaration_block() {
    expect_newline();
    expect_indent();
    std::vector<ChildArchetypeNode> children;
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        auto child              = parse_child_declaration();
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        children.push_back(std::move(child));
    }
    expect_dedent();
    return children;
}

ChildArchetypeNode Parser::parse_child_declaration() {
    auto loc = peek().location;
    consume(TokenType::ENTITY, "expected 'entity' to declare a child archetype");

    ChildArchetypeNode node;
    node.location = loc;
    node.role     = consume(TokenType::IDENTIFIER, "expected child role name").value;

    if (match(TokenType::FROM)) {
        node.template_ref = parse_dotted_name();
        node.arguments = parse_template_arguments();
    }
    if (node.template_ref.has_value() && !opens_override_block()) {
        expect_newline();
        return node;
    }

    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    // A `from`-template child body overrides the template, so its nested
    // `children:` entries address existing roles; a plain child declares them.
    auto body            = parse_archetype_body_entries(node.template_ref.has_value() ? ChildBlockMode::Overrides
                                                                                      : ChildBlockMode::Declarations);
    node.body_entries    = std::move(body.entries);
    node.template_uses   = std::move(body.template_uses);
    node.traits          = std::move(body.traits);
    node.children        = std::move(body.children);
    node.child_overrides = std::move(body.child_overrides);

    skip_newlines();
    expect_dedent();
    return node;
}

std::vector<ChildOverrideNode> Parser::parse_children_override_block() {
    expect_newline();
    expect_indent();
    std::vector<ChildOverrideNode> overrides;
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        auto override_node      = parse_child_override();
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        overrides.push_back(std::move(override_node));
    }
    expect_dedent();
    return overrides;
}

ChildOverrideNode Parser::parse_child_override() {
    auto loc = peek().location;

    ChildOverrideNode node;
    node.location = loc;
    node.role     = consume(TokenType::IDENTIFIER, "expected child role name").value;
    consume(TokenType::COLON, "expected ':' after child role name");
    expect_newline();
    expect_indent();

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        if (at_children_block()) {
            advance();  // 'children'
            advance();  // ':'
            auto nested = parse_children_override_block();
            for (auto& nested_node : nested) {
                node.children.push_back(std::move(nested_node));
            }
            continue;
        }
        auto trait_entry = parse_archetype_trait_entry();
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        node.traits.push_back(std::move(trait_entry));
    }
    expect_dedent();
    return node;
}

// Spawn-site override block: trait override entries plus an optional
// contextual `children:` block of nested child overrides.
Parser::ParsedOverrideBody Parser::parse_archetype_override_block() {
    expect_newline();
    expect_indent();
    ParsedOverrideBody body;
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        if (at_children_block()) {
            advance();  // 'children'
            advance();  // ':'
            auto overrides = parse_children_override_block();
            for (auto& override_node : overrides) {
                body.child_overrides.push_back(std::move(override_node));
            }
            continue;
        }
        auto entry = parse_archetype_trait_entry();
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        body.traits.push_back(std::move(entry));
    }
    expect_dedent();
    return body;
}

// ── Entity ───────────────────────────────────────────────────────────────────

EntityNode Parser::parse_entity(bool is_pub) {
    auto loc = peek().location;
    consume(TokenType::ENTITY, "expected 'entity'");
    auto name = consume(TokenType::IDENTIFIER, "expected entity name").value;

    EntityNode node;
    node.name     = name;
    node.is_pub   = is_pub;
    node.location = loc;

    if (match(TokenType::FROM)) {
        node.template_ref = parse_dotted_name();
        node.arguments = parse_template_arguments();
    }
    if (node.template_ref.has_value() && !opens_override_block()) {
        expect_newline();
        return node;
    }

    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    // Template-backed entity bodies override the template, so their
    // `children:` entries address existing roles; plain entities declare them.
    auto body            = parse_archetype_body_entries(node.template_ref.has_value() ? ChildBlockMode::Overrides
                                                                                      : ChildBlockMode::Declarations);
    node.body_entries    = std::move(body.entries);
    node.template_uses   = std::move(body.template_uses);
    node.traits          = std::move(body.traits);
    node.children        = std::move(body.children);
    node.child_overrides = std::move(body.child_overrides);

    skip_newlines();
    expect_dedent();
    return node;
}

// Task 4.1: Template declaration parser
TemplateNode Parser::parse_template(bool is_pub) {
    auto loc = peek().location;
    consume(TokenType::TEMPLATE, "expected 'template'");
    auto name = consume(TokenType::IDENTIFIER, "expected template name").value;
    auto parameters = parse_template_parameters();
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    TemplateNode node;
    node.name     = name;
    node.is_pub   = is_pub;
    node.location = loc;
    node.parameters = std::move(parameters);

    auto body          = parse_archetype_body_entries(ChildBlockMode::Declarations);
    node.body_entries  = std::move(body.entries);
    node.template_uses = std::move(body.template_uses);
    node.traits        = std::move(body.traits);
    node.children      = std::move(body.children);

    skip_newlines();
    expect_dedent();
    return node;
}

// ── Rule ────────────────────────────────────────────────────────────────────

RuleNode Parser::parse_rule() {
    auto loc = peek().location;
    consume(TokenType::RULE, "expected 'rule'");
    auto name = consume(TokenType::IDENTIFIER, "expected rule name").value;
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    RuleNode node;
    node.name     = name;
    node.location = loc;

    bool saw_pairs = false;

    skip_newlines();
    if (at_pairs_clause()) {
        saw_pairs  = true;
        node.pairs = parse_pairs_clause();
    }

    // A pairs: rule selects tuples, not a single-entity filter, so it cannot
    // also carry an each:/without: clause meant for that model. order by: is
    // exempt — a pairs: rule may declare it (dsl-pair-relations).
    auto common      = parse_common_rule_clauses([&](const SourceLocation& clause_loc, const char* clause_name) {
        const std::string clause(clause_name);
        if (saw_pairs && clause != "order by:") {
            errors_.error(clause_loc,
                          "'" + clause + "' cannot be combined with 'pairs:' on the same rule" +
                              (clause == "without:" ? "; put `without:` under the binding it filters" : ""));
        }
    });
    node.filter      = std::move(common.filter);
    node.exclude     = std::move(common.exclude);
    node.order_by    = std::move(common.order_by);
    node.group_ref    = std::move(common.group_ref);
    node.after_rules  = std::move(common.after_rules);
    node.before_rules = std::move(common.before_rules);

    skip_newlines();
    if (at_where_clause()) {
        node.where_clause = parse_where_clause();
    }

    skip_newlines();
    if (check(TokenType::REDUCE)) {
        parse_reduce_and_order_by(node);
    }

    parse_rule_late_clauses(node);

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        if (!check(TokenType::ON)) {
            errors_.error(peek().location, "expected rule clause or handler");
            const auto before = current_;
            synchronize();
            if (current_ == before) {
                break;
            }
            continue;
        }
        auto error_count_before = errors_.error_count();
        auto handler            = parse_event_handler();
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        node.handlers.push_back(std::move(handler));
    }

    expect_dedent();
    return node;
}

// The clauses between `reduce:` and the handlers: keep, limit:, when: and repeat:.
void Parser::parse_rule_late_clauses(RuleNode& node) {
    skip_newlines();
    if (at_keep_clause()) {
        auto error_count_before = errors_.error_count();
        node.keep               = parse_keep_clause();
        if (errors_.error_count() > error_count_before) {
            synchronize();
        }
    }

    skip_newlines();
    if (at_limit_clause()) {
        auto error_count_before = errors_.error_count();
        node.limit              = parse_limit_clause();
        if (errors_.error_count() > error_count_before) {
            synchronize();
        }
    }

    skip_newlines();
    if (at_when_clause()) {
        node.when_clause = parse_when_clause();
    }

    skip_newlines();
    if (at_contextual_clause("repeat")) {
        node.repeat = parse_repeat_clause();
    }
}

// Shared by parse_rule/parse_extern_rule (task 4.1). See parser.hpp for the
// on_clause_parsed hook's contract.
Parser::CommonRuleClauses
Parser::parse_common_rule_clauses(  // NOLINT(readability-function-cognitive-complexity) -- the single consolidated home
                                    // for what used to be duplicated across parse_rule/parse_extern_rule
    const std::function<void(const SourceLocation&, const char*)>& on_clause_parsed) {
    CommonRuleClauses result;

    bool saw_positive = false;
    bool saw_negative = false;
    skip_newlines();
    const auto at_positive = [this] { return at_contextual_clause("each") || at_contextual_clause("filter"); };
    const auto at_negative = [this] { return at_contextual_clause("without") || at_contextual_clause("exclude"); };
    while (at_positive() || at_negative()) {
        const auto location = peek().location;
        const bool positive = at_positive();
        if (peek().value == "filter" || peek().value == "exclude") {
            errors_.error(location,
                          "`" + peek().value + ":` was renamed to `" + (positive ? "each:" : "without:") + "`");
        }
        auto clause          = parse_selection_clause(positive);
        const bool duplicate = positive ? saw_positive : saw_negative;
        if (duplicate) {
            errors_.error(location, positive ? "duplicate each: clause" : "duplicate without: clause");
        } else if (positive && saw_negative) {
            errors_.error(location, "each: must precede without:");
        } else if (positive) {
            result.filter = std::move(clause);
        } else {
            result.exclude = std::move(clause);
        }
        (positive ? saw_positive : saw_negative) = true;
        if (on_clause_parsed) {
            on_clause_parsed(location, positive ? "each:" : "without:");
        }
        skip_newlines();
    }

    skip_newlines();
    if (at_order_by_clause()) {
        auto order_loc  = peek().location;
        result.order_by = parse_order_by_clause();
        if (on_clause_parsed) {
            on_clause_parsed(order_loc, "order by:");
        }
    }

    skip_newlines();
    if (at_contextual_clause("group")) {
        const auto group_loc = advance().location;
        consume(TokenType::COLON, "expected ':'");
        result.group_ref = parse_dotted_name();
        if (check(TokenType::COMMA)) {
            errors_.error(group_loc, "a rule joins at most one group");
            synchronize();
        } else {
            expect_newline();
        }
    }

    skip_newlines();
    if (check(TokenType::AFTER)) {
        result.after_rules = parse_rule_order_block("after: block must contain at least one rule name");
    }

    skip_newlines();
    if (at_contextual_clause("before")) {
        result.before_rules = parse_rule_order_block("before: block must contain at least one rule or group name");
    }

    return result;
}

std::vector<std::string> Parser::parse_rule_order_block(const char* empty_block_message) {
    const auto location = advance().location;
    consume(TokenType::COLON, "expected ':'");
    std::vector<std::string> names;
    parse_clause_list(location, empty_block_message, [&] { names.push_back(parse_dotted_name()); });
    return names;
}

void Parser::skip_invalid_list_continuation() {
    skip_newlines();
    if (!check(TokenType::INDENT)) {
        return;
    }
    errors_.error(peek().location, "an inline list cannot have an indented continuation");
    advance();
    int depth = 1;
    while (depth > 0 && !check(TokenType::EOF_TOKEN)) {
        if (match(TokenType::INDENT)) {
            ++depth;
        } else if (match(TokenType::DEDENT)) {
            --depth;
        } else {
            advance();
        }
    }
}

void Parser::skip_list_line() {
    while (!check(TokenType::NEWLINE) && !check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        advance();
    }
}

bool Parser::parse_clause_list_entry(const std::function<void()>& parse_entry, bool block) {
    if (check(TokenType::COMMA)) {
        errors_.error(peek().location, "expected a list entry before ','");
        skip_list_line();
        expect_newline();
        return block;
    }
    const auto error_count = errors_.error_count();
    parse_entry();
    if (errors_.error_count() != error_count) {
        skip_list_line();
    }
    if (!block && match(TokenType::COMMA)) {
        return true;
    }
    if (!check(TokenType::NEWLINE) && !check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        errors_.error(peek().location, block ? "expected newline" : "expected ',' or newline after list entry");
        skip_list_line();
    }
    expect_newline();
    return block;
}

void Parser::parse_clause_list(const SourceLocation& location,
                               const std::string& empty_message,
                               const std::function<void()>& parse_entry,
                               bool allow_inline) {
    const bool block = match(TokenType::NEWLINE);
    if (block) {
        skip_newlines();
        if (!match(TokenType::INDENT)) {
            errors_.error(location, empty_message);
            return;
        }
    } else if (!allow_inline) {
        errors_.error(location, "expected an indented block");
    }
    bool parsed_entry = false;
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        if (block) {
            skip_newlines();
        }
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN) || check(TokenType::NEWLINE)) {
            break;
        }
        parsed_entry = true;
        if (!parse_clause_list_entry(parse_entry, block)) {
            skip_invalid_list_continuation();
            return;
        }
    }
    if (!parsed_entry) {
        errors_.error(location, empty_message);
    }
    if (block) {
        expect_dedent();
        return;
    }
    expect_newline();
    skip_invalid_list_continuation();
}

FilterEntry Parser::parse_filter_entry(bool allow_alias) {
    FilterEntry entry;
    entry.location = peek().location;
    if (allow_alias && check(TokenType::IDENTIFIER) && peek_next().type == TokenType::IN) {
        entry.alias          = advance().value;
        entry.cell           = true;
        entry.qualified_name = parse_cell_source(*entry.alias);
        return entry;
    }
    entry.qualified_name = parse_dotted_name();
    if (allow_alias && match(TokenType::AS)) {
        entry.alias = consume(TokenType::IDENTIFIER, "expected alias name").value;
    }
    return entry;
}

// The trait after `binding in`.
std::string Parser::parse_cell_source(const std::string& binding) {
    advance();  // 'in'
    if (!check(TokenType::IDENTIFIER)) {
        errors_.error(peek().location, "expected a trait after '" + binding + " in'");
        return {};
    }
    return parse_dotted_name();
}

namespace {
void append_filter_entry(FilterClause& clause, FilterEntry entry) {
    const auto dot = entry.qualified_name.rfind('.');
    clause.trait_names.push_back(dot == std::string::npos ? entry.qualified_name
                                                          : entry.qualified_name.substr(dot + 1));
    clause.entries.push_back(std::move(entry));
}
}  // namespace

FilterClause Parser::parse_selection_clause(bool allow_alias) {
    FilterClause clause;
    clause.location = advance().location;
    consume(TokenType::COLON, "expected ':'");
    if (check(TokenType::LBRACKET)) {
        errors_.error(peek().location, "use an inline comma-separated list or an indented block, not brackets");
    }
    parse_clause_list(clause.location, "expected an inline comma-separated list or an indented block", [&] {
        append_filter_entry(clause, parse_filter_entry(allow_alias));
    });
    return clause;
}

bool Parser::at_contextual_clause(const char* clause_name) const {
    return check(TokenType::IDENTIFIER) && peek().value == clause_name && peek_next().type == TokenType::COLON;
}

bool Parser::at_pairs_clause() const {
    return at_contextual_clause("pairs");
}

PairClause Parser::parse_pairs_clause() {
    auto loc = peek().location;
    advance();  // consume contextual 'pairs' identifier
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    PairClause clause;
    clause.location = loc;

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        clause.bindings.push_back(parse_pair_binding());
    }
    expect_dedent();

    if (clause.bindings.size() != 2) {
        errors_.error(loc, "pairs: block must declare exactly two bindings");
    }

    return clause;
}

PairBindingNode Parser::parse_pair_binding() {
    PairBindingNode binding;
    binding.location = peek().location;
    binding.name     = consume(TokenType::IDENTIFIER, "expected pair binding name").value;
    if (check(TokenType::IN)) {
        parse_cell_pair_binding(binding);
        return binding;
    }
    consume(TokenType::COLON, "expected ':'");
    const bool block = check(TokenType::NEWLINE);
    bool saw_without = false;
    const auto inline_without = [&] {
        const auto location = peek().location;
        const auto excluded = parse_binding_exclusion();
        std::string help    = "        " + binding.name + ":\n";
        for (const auto& entry : binding.traits) {
            help += "            " + entry.qualified_name + "\n";
        }
        std::string names;
        for (const auto& entry : excluded.entries) {
            names += (names.empty() ? "" : ", ") + entry.qualified_name;
        }
        help += "            without: " + names;
        errors_.error(location, "`without:` needs the block form of pair binding '" + binding.name + "':\n" + help);
    };
    parse_clause_list(binding.location, "pair binding must declare at least one trait", [&] {
        if (at_contextual_clause("without")) {
            if (block) {
                parse_block_without(binding, saw_without);
            } else {
                inline_without();
                saw_without = true;
            }
            return;
        }
        if (saw_without) {
            errors_.error(peek().location,
                          "trait entries of pair binding '" + binding.name + "' must precede `without:`");
            return;
        }
        binding.traits.push_back(parse_filter_entry(true));
        if (const auto& entry = binding.traits.back(); entry.cell) {
            errors_.error(entry.location,
                          "write the cell binding as '" + *entry.alias + " in " + entry.qualified_name +
                              "' in place of '" + binding.name + ":'");
        }
        if (!block && at_contextual_clause("without")) {
            inline_without();
        }
    });

    if (binding.traits.empty()) {
        errors_.error(binding.location, "pair binding '" + binding.name + "' must declare at least one trait");
    }
    return binding;
}

// `name in T`, or `name in T:` with one indented `without:` line.
void Parser::parse_cell_pair_binding(PairBindingNode& binding) {
    binding.cell = true;
    FilterEntry entry;
    entry.location       = peek_next().location;
    entry.qualified_name = parse_cell_source(binding.name);
    if (!entry.qualified_name.empty()) {
        binding.traits.push_back(std::move(entry));
    }
    if (!match(TokenType::COLON)) {
        if (!check(TokenType::NEWLINE)) {
            errors_.error(peek().location, "expected newline or ':' after cell binding '" + binding.name + "'");
            skip_list_line();
        }
        expect_newline();
        return;
    }
    bool saw_without = false;
    parse_clause_list(
        binding.location,
        "cell binding '" + binding.name + "' opens a block for one `without:` line",
        [&] {
            if (!at_contextual_clause("without")) {
                errors_.error(peek().location, "a cell binding's block holds only `without:`");
                return;
            }
            parse_block_without(binding, saw_without);
        },
        false);
}

// The `without:` line of a pair binding block.
void Parser::parse_block_without(PairBindingNode& binding, bool& saw_without) {
    if (saw_without) {
        errors_.error(peek().location, "duplicate `without:` in pair binding '" + binding.name + "'");
    } else {
        binding.exclude = parse_binding_exclusion();
    }
    saw_without = true;
}

// `without: A, B` inside a pair binding block; the list stays on its line.
FilterClause Parser::parse_binding_exclusion() {
    FilterClause clause;
    clause.location = advance().location;
    consume(TokenType::COLON, "expected ':'");
    for (bool more = true; more; more = match(TokenType::COMMA)) {
        auto entry = parse_filter_entry(true);
        if (entry.alias.has_value()) {
            errors_.error(entry.location, entry.cell ? "an excluded trait takes no cell binding"
                                                     : "an excluded trait takes no alias");
        }
        append_filter_entry(clause, std::move(entry));
    }
    return clause;
}

bool Parser::at_where_clause() const {
    return at_contextual_clause("where");
}

WhereClause Parser::parse_where_clause() {
    WhereClause clause;
    clause.location   = peek().location;
    advance();  // consume contextual 'where' identifier
    clause.predicates = parse_predicate_block(clause.location, "where");
    return clause;
}

bool Parser::at_when_clause() const {
    return at_contextual_clause("when");
}

WhenClause Parser::parse_when_clause() {
    WhenClause clause;
    clause.location   = peek().location;
    advance();  // consume contextual 'when' identifier
    clause.predicates = parse_predicate_block(clause.location, "when");
    return clause;
}

std::vector<std::unique_ptr<ExprNode>> Parser::parse_predicate_block(const SourceLocation& loc,
                                                                     const char* clause_name) {
    consume(TokenType::COLON, "expected ':'");
    std::vector<std::unique_ptr<ExprNode>> predicates;
    parse_clause_list(loc, std::string(clause_name) + ": block must contain at least one predicate", [&] {
        predicates.push_back(parse_expression());
    });
    return predicates;
}

bool Parser::at_limit_clause() const {
    return at_contextual_clause("limit");
}

// `limit: <expression> [per <binding> [, <expression> per <binding>]]` — a
// single inline line rather than an indented block, since unlike where:/order
// by: a rule carries at most one limit. `per` is contextual, so an expression
// the author ended with a bare identifier can't be confused for it: the count
// is parsed first and `per` only recognized when it is followed by the binding.
LimitClause Parser::parse_limit_clause() {
    auto loc = peek().location;
    advance();  // consume contextual 'limit' identifier
    consume(TokenType::COLON, "expected ':'");

    LimitClause clause;
    clause.location = loc;
    auto count      = parse_expression();
    while (check(TokenType::IDENTIFIER) && peek().value == "per") {
        LimitPart part{.count = std::move(count), .location = advance().location};
        if (clause.parts.size() >= 2) {
            errors_.error(part.location, "limit: at most two partition keys are allowed");
        }
        auto key = parse_binding_key("limit:");
        part.binding = std::move(key.spelling);
        part.from_endpoint = key.from_endpoint;
        if (!check(TokenType::COMMA) && !check(TokenType::NEWLINE) && !check(TokenType::EOF_TOKEN)) {
            errors_.error(peek().location, "limit: endpoint key must be a direct binding.from or binding.to");
        }
        clause.parts.push_back(std::move(part));
        if (!match(TokenType::COMMA)) {
            break;
        }
        count = parse_expression();
        if (!check(TokenType::IDENTIFIER) || peek().value != "per") {
            errors_.error(count->location, "each part of a two-sided `limit:` needs `per <binding>`");
        }
    }
    if (clause.parts.empty()) {
        clause.count = std::move(count);
    }
    expect_newline();
    return clause;
}

RepeatClause Parser::parse_repeat_clause() {
    RepeatClause clause;
    clause.location = advance().location;  // contextual 'repeat'
    consume(TokenType::COLON, "expected ':'");
    clause.count = parse_expression();
    expect_newline();
    return clause;
}

bool Parser::at_order_by_clause() const {
    return check(TokenType::IDENTIFIER) && peek().value == "order" && peek_next().type == TokenType::IDENTIFIER &&
           peek_next().value == "by";
}

// After `reduce:`, `order by:` ranks aggregate rows, so it is written there.
void Parser::parse_reduce_and_order_by(RuleNode& node) {
    node.reduce = parse_reduce_clause();
    if (!node.order_by.empty()) {
        errors_.error(node.order_by.front().location, "with 'reduce:', 'order by:' goes after 'reduce:'");
    }
    skip_newlines();
    if (!at_order_by_clause()) {
        return;
    }
    node.order_by = parse_order_by_clause();
}

ReduceClause Parser::parse_reduce_clause() {
    ReduceClause clause;
    clause.location = peek().location;
    advance();  // consume 'reduce'
    if (check(TokenType::IDENTIFIER) && peek().value == "per") {
        clause.per_location = advance().location;
        clause.per_binding  = match(TokenType::SELF)
                                  ? std::string("self")
                                  : consume(TokenType::IDENTIFIER, "expected binding name after 'per'").value;
    }
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    if (!check(TokenType::INDENT)) {
        errors_.error(clause.location, "reduce: block must declare at least one reducer");
        return clause;
    }
    expect_indent();
    skip_newlines();
    if (at_contextual_clause("per")) {
        const auto location = advance().location;
        advance();
        auto binding = consume(TokenType::IDENTIFIER, "expected binding name after 'per:'").value;
        errors_.error(location, "`per:` inside `reduce:` was removed; write `reduce per " + binding + ":`");
        // Group anyway so later keep/write checks don't cascade from the removed spelling.
        if (!clause.per_binding.has_value()) {
            clause.per_location = location;
            clause.per_binding  = std::move(binding);
        }
        expect_newline();
    }
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        auto reducer            = parse_reducer_decl();
        if (reducer.has_value()) {
            clause.reducers.push_back(std::move(*reducer));
        }
        if (errors_.error_count() > error_count_before) {
            synchronize();
        }
    }
    expect_dedent();
    if (clause.reducers.empty()) {
        errors_.error(clause.location, "reduce: block must declare at least one reducer");
    }
    return clause;
}

bool Parser::at_keep_clause() const {
    return check(TokenType::IDENTIFIER) && peek().value == "keep" && peek_next().type == TokenType::IDENTIFIER;
}

// `keep T [on b] [if c]`, then a field block after `:` or a newline for no fields.
KeepArgument Parser::parse_binding_key(const std::string& context) {
    const auto name = consume(TokenType::IDENTIFIER, context + " expected a binding name");
    KeepArgument argument{.spelling = name.value, .location = name.location};
    if (!match(TokenType::DOT)) {
        return argument;
    }
    if (match(TokenType::FROM)) {
        argument.from_endpoint = true;
    } else if (match(TokenType::TO)) {
        argument.from_endpoint = false;
    } else {
        errors_.error(peek().location, context + " endpoint key must end in 'from' or 'to'");
        advance();
    }
    return argument;
}

KeepClause Parser::parse_keep_clause() {
    KeepClause clause;
    clause.location   = advance().location;  // consume 'keep'
    clause.target_name = parse_dotted_name();
    if (check(TokenType::LPAREN)) {
        const auto open = advance().location;
        for (bool more = true; more; more = match(TokenType::COMMA)) {
            clause.arguments.push_back(parse_binding_key("keep:"));
        }
        consume(TokenType::RPAREN, "expected ')' after the relation's bindings");
        if (clause.arguments.size() != 2) {
            errors_.error(open, "`keep " + clause.target_name + "(a, b)` names the rule's two pair bindings");
        }
    }
    if (check(TokenType::ON)) {
        clause.binding_location = advance().location;
        clause.binding = match(TokenType::SELF) ? "self"
                                                : consume(TokenType::IDENTIFIER, "expected a binding name after 'on'").value;
    }
    if (match(TokenType::IF)) {
        clause.condition = parse_expression();
    }
    if (match(TokenType::COLON)) {
        clause.fields = parse_field_assignment_block();
    } else {
        expect_newline();
    }
    return clause;
}

// `name = kind(args)`: parsed as an ordinary call, then taken apart, so the
// argument grammar (including `default = v`) is the call grammar.
std::optional<ReducerDecl> Parser::parse_reducer_decl() {
    ReducerDecl reducer;
    reducer.location = peek().location;
    reducer.name     = consume(TokenType::IDENTIFIER, "expected reducer name").value;
    consume(TokenType::ASSIGN, "expected '=' after reducer name");
    auto value = parse_expression();
    expect_newline();

    auto* call         = std::get_if<CallExpr>(&value->expr);
    const auto* callee = call == nullptr ? nullptr : std::get_if<IdentExpr>(&call->callee->expr);
    if (callee == nullptr) {
        errors_.error(value->location, "expected a reducer call: count, sum, product, min, max, any, first_hit or best");
        return std::nullopt;
    }
    static const std::unordered_map<std::string, ReducerKind> kinds{{"count", ReducerKind::Count},
                                                                    {"sum", ReducerKind::Sum},
                                                                    {"product", ReducerKind::Product},
                                                                    {"min", ReducerKind::Min},
                                                                    {"max", ReducerKind::Max},
                                                                    {"any", ReducerKind::Any},
                                                                    {"first_hit", ReducerKind::FirstHit},
                                                                    {"best", ReducerKind::Best}};
    const auto kind = kinds.find(callee->name);
    if (kind == kinds.end()) {
        errors_.error(
            call->location,
            "unknown reducer '" + callee->name + "'; expected count, sum, product, min, max, any, first_hit or best");
        return std::nullopt;
    }
    reducer.kind = kind->second;

    const bool bounded = reducer_accepts_default(reducer.kind);
    for (std::size_t i = 0; i < call->args.size(); ++i) {
        const auto& name = i < call->arg_names.size() ? call->arg_names[i] : std::string{};
        if (name.empty() && reducer.input == nullptr) {
            reducer.input = std::move(call->args[i]);
        } else if (name == "default" && bounded && reducer.default_value == nullptr) {
            reducer.default_value = std::move(call->args[i]);
        } else if (name == "by" && reducer.kind == ReducerKind::Best && reducer.key == nullptr) {
            reducer.key = std::move(call->args[i]);
        } else {
            errors_.error(call->args[i]->location, "unexpected argument to reducer '" + callee->name + "'");
            return std::nullopt;
        }
    }
    if (reducer.input == nullptr && reducer.kind != ReducerKind::Count) {
        errors_.error(call->location, "reducer '" + callee->name + "' needs an input expression");
        return std::nullopt;
    }
    return reducer;
}

std::vector<SortKey> Parser::parse_order_by_clause() {
    const auto location = advance().location;
    advance();
    consume(TokenType::COLON, "expected ':'");
    std::vector<SortKey> keys;
    parse_clause_list(location, "order by: block must contain at least one sort key", [&] {
        const auto key_location = peek().location;
        auto expression         = parse_expression();

        bool descending = false;
        if (check(TokenType::IDENTIFIER) && (peek().value == "asc" || peek().value == "desc")) {
            descending = advance().value == "desc";
        }
        keys.push_back(
            SortKey{.expression = std::move(expression), .descending = descending, .location = key_location});
    });
    return keys;
}

// ── View ────────────────────────────────────────────────────────────────────

ViewNode Parser::parse_view() {
    auto loc = peek().location;
    consume(TokenType::VIEW, "expected 'view'");
    auto name = consume(TokenType::IDENTIFIER, "expected view name").value;
    consume(TokenType::LPAREN, "expected '('");
    auto params = parse_param_list();
    consume(TokenType::RPAREN, "expected ')'");
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    ViewNode node;
    node.name     = name;
    node.params   = std::move(params);
    node.location = loc;

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        const auto start        = current_;
        auto element            = parse_view_element();
        if (errors_.error_count() > error_count_before) {
            synchronize();
            // synchronize() stops at a synchronization point without consuming it.
            if (current_ == start) {
                advance();
            }
            continue;
        }
        node.elements.push_back(std::move(element));
    }

    expect_dedent();
    return node;
}

ViewElement Parser::parse_view_element() {
    auto loc = peek().location;
    auto tag = consume(TokenType::IDENTIFIER, "expected element tag").value;
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    ViewElement elem;
    elem.tag_name = tag;
    elem.location = loc;

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        const auto start        = current_;

        // Check if this is a nested element (identifier followed by colon then newline)
        // or a property (identifier = expression)
        if (check(TokenType::IDENTIFIER) && peek_next().type == TokenType::COLON) {
            // Could be nested element or property with type — peek further
            // If after COLON there's NEWLINE, it's a nested element
            // Save position and check
            auto saved = current_;
            advance();  // skip identifier
            advance();  // skip colon
            if (check(TokenType::NEWLINE) || check(TokenType::INDENT)) {
                current_ = saved;
                elem.children.push_back(parse_view_element());
            } else {
                current_ = saved;
                // It's a property: name = expr
                auto prop_loc  = peek().location;
                auto prop_name = advance().value;
                consume(TokenType::ASSIGN, "expected '='");
                auto value = parse_expression();
                expect_newline();
                FieldAssignment prop;
                prop.name     = prop_name;
                prop.value    = std::move(value);
                prop.location = prop_loc;
                elem.props.push_back(std::move(prop));
            }
        } else if (check(TokenType::IDENTIFIER) && peek_next().type == TokenType::ASSIGN) {
            auto prop_loc  = peek().location;
            auto prop_name = advance().value;
            consume(TokenType::ASSIGN, "expected '='");
            auto value = parse_expression();
            expect_newline();
            FieldAssignment prop;
            prop.name     = prop_name;
            prop.value    = std::move(value);
            prop.location = prop_loc;
            elem.props.push_back(std::move(prop));
        } else {
            errors_.error(peek().location, "expected property or nested element in view");
        }

        if (errors_.error_count() > error_count_before) {
            synchronize();
            if (current_ == start) {
                advance();
            }
            continue;
        }
    }

    expect_dedent();
    return elem;
}

// ── Event Declaration ───────────────────────────────────────────────────────

EventNode Parser::parse_event(bool is_pub, bool is_external) {
    auto loc = peek().location;
    consume(TokenType::EVENT, "expected 'event'");
    auto name = parse_lifecycle_event_name();

    EventNode node;
    node.name        = name;
    node.is_pub      = is_pub;
    node.is_external = is_external;
    node.location    = loc;

    // Marker event: no colon, no body (e.g., `pub event spawn`)
    if (!check(TokenType::COLON)) {
        expect_newline();
        return node;
    }

    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        if (reject_dimension()) {
            continue;
        }
        auto error_count_before = errors_.error_count();
        auto field_loc          = peek().location;
        if (is_event_field_modifier_token(peek().type)) {
            errors_.error(peek().location,
                          "event fields use bare `name: type` syntax; trait field modifiers are not allowed in event "
                          "declarations");
            while (is_event_field_modifier_token(peek().type)) {
                advance();
            }
        }

        auto field_name = parse_field_name_or_keyword_error("expected event field name");
        consume(TokenType::COLON, "expected ':'");
        auto field_type = parse_type_ref();

        std::optional<std::unique_ptr<ExprNode>> default_val;
        if (match(TokenType::ASSIGN)) {
            default_val = parse_expression();
        }
        expect_newline();

        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        FieldNode field;
        field.name          = field_name;
        field.type          = std::move(field_type);
        field.default_value = std::move(default_val);
        field.location      = field_loc;
        node.fields.push_back(std::move(field));
    }

    expect_dedent();
    return node;
}

void Parser::parse_phase_expression_clause(std::optional<std::unique_ptr<ExprNode>>& clause,
                                           const std::string& name) {
    const auto clause_loc = advance().location;
    consume(TokenType::COLON, "expected ':'");
    if (clause.has_value()) {
        errors_.error(clause_loc, "duplicate " + name + ": clause in phase");
    }
    clause = parse_expression();
    expect_newline();
}

PhaseNode Parser::parse_phase(bool is_pub) {
    const auto loc = peek().location;
    consume(TokenType::PHASE, "expected 'phase'");
    auto name = parse_dotted_name();
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    PhaseNode node;
    node.name     = std::move(name);
    node.is_pub   = is_pub;
    node.location = loc;

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        if (check(TokenType::FROM)) {
            auto entries = parse_name_block(TokenType::FROM, "from");
            node.from_sources.insert(node.from_sources.end(),
                                     std::make_move_iterator(entries.begin()),
                                     std::make_move_iterator(entries.end()));
            continue;
        }
        if (check(TokenType::AFTER)) {
            auto entries = parse_name_block(TokenType::AFTER, "after");
            node.after_phases.insert(node.after_phases.end(),
                                     std::make_move_iterator(entries.begin()),
                                     std::make_move_iterator(entries.end()));
            continue;
        }
        if (check(TokenType::EVERY) || (check(TokenType::IDENTIFIER) && peek().value == "every")) {
            parse_phase_expression_clause(node.every, "every");
            continue;
        }
        if (check(TokenType::MAX) || (check(TokenType::IDENTIFIER) && peek().value == "max")) {
            parse_phase_expression_clause(node.max, "max");
            continue;
        }
        if (at_contextual_clause("rate")) {
            parse_phase_expression_clause(node.rate, "rate");
            continue;
        }

        const auto field_loc = peek().location;
        auto field_name      = parse_field_name_or_keyword_error("expected phase field or phase clause");
        consume(TokenType::COLON, "expected ':'");
        auto type = parse_type_ref();
        consume(TokenType::ASSIGN, "phase fields require an initializer");
        auto initializer = parse_expression();
        expect_newline();
        node.fields.push_back({.name        = std::move(field_name),
                               .type        = std::move(type),
                               .initializer = std::move(initializer),
                               .location    = field_loc});
    }
    expect_dedent();
    return node;
}

// ── Group ───────────────────────────────────────────────────────────────────

bool Parser::at_group_declaration() const {
    return check(TokenType::IDENTIFIER) && peek().value == "group" && peek_next().type == TokenType::IDENTIFIER;
}

GroupNode Parser::parse_group(bool is_pub) {
    GroupNode node;
    node.is_pub   = is_pub;
    node.location = advance().location;  // consume 'group'
    node.name     = consume(TokenType::IDENTIFIER, "expected group name").value;
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    skip_newlines();
    const auto report_missing_phase = [&] {
        if (!node.phase.has_value()) {
            errors_.error(node.location, "group '" + node.name + "' is missing a 'phase:' entry");
        }
    };
    if (!match(TokenType::INDENT)) {
        report_missing_phase();
        return node;
    }
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        if (check(TokenType::AFTER)) {
            node.after_groups = parse_rule_order_block("after: block must contain at least one group name");
            continue;
        }
        if (!check(TokenType::PHASE)) {
            errors_.error(peek().location, "group body only accepts 'phase:' and 'after:' entries");
            advance();
            synchronize();
            continue;
        }
        const auto entry_loc = advance().location;
        consume(TokenType::COLON, "expected ':'");
        if (node.phase.has_value()) {
            errors_.error(entry_loc, "duplicate phase: entry in group '" + node.name + "'");
        }
        node.phase = parse_located_name();
        expect_newline();
    }
    expect_dedent();
    report_missing_phase();
    return node;
}

// ── State ───────────────────────────────────────────────────────────────────

bool Parser::at_state_declaration() const {
    return check(TokenType::IDENTIFIER) && peek().value == "state" && peek_next().type == TokenType::IDENTIFIER;
}

StateNode Parser::parse_state(bool is_pub) {
    StateNode node;
    node.is_pub   = is_pub;
    node.location = advance().location;  // consume 'state'
    node.name     = consume(TokenType::IDENTIFIER, "expected state name").value;
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    skip_newlines();
    if (!match(TokenType::INDENT)) {
        return node;
    }
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        const auto error_count_before = errors_.error_count();
        node.variants.push_back(parse_state_variant());
        if (errors_.error_count() > error_count_before) {
            synchronize();
        }
    }
    expect_dedent();
    return node;
}

StateVariantNode Parser::parse_state_variant() {
    StateVariantNode variant;
    variant.location = peek().location;
    variant.name     = consume(TokenType::IDENTIFIER, "expected state variant name").value;
    // `final` and arrows may come in either order, so semantic analysis can reject the pair at the variant.
    while (true) {
        if (check(TokenType::IDENTIFIER) && peek().value == "final") {
            advance();
            variant.is_final = true;
            continue;
        }
        if (!match(TokenType::ARROW)) {
            break;
        }
        for (bool more = true; more; more = match(TokenType::COMMA)) {
            const auto& target = consume(TokenType::IDENTIFIER, "expected a variant name after '->'");
            variant.exits.push_back(StateExit{.variant = target.value, .location = target.location});
        }
    }
    if (!match(TokenType::COLON)) {
        expect_newline();
        return variant;
    }
    expect_newline();
    expect_indent();
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        if (reject_dimension()) {
            continue;
        }
        if (!is_event_field_modifier_token(peek().type)) {
            errors_.error(peek().location, "a state variant body can contain only field declarations");
            synchronize();
            continue;
        }
        const auto error_count_before = errors_.error_count();
        variant.fields.push_back(parse_field());
        if (errors_.error_count() > error_count_before) {
            synchronize();
        }
    }
    expect_dedent();
    return variant;
}

// ── Func ────────────────────────────────────────────────────────────────────

FuncNode Parser::parse_func(bool is_pub) {
    auto loc = peek().location;
    consume(TokenType::FUNC, "expected 'func'");
    auto name = consume(TokenType::IDENTIFIER, "expected function name").value;
    consume(TokenType::LPAREN, "expected '('");
    auto params = parse_param_list();
    consume(TokenType::RPAREN, "expected ')'");

    std::optional<TypeRef> return_type;

    if (check(TokenType::ARROW)) {
        errors_.error(peek().location, "unexpected '->'; return type follows ')' directly");
        advance();  // consume and skip the arrow
    }
    if (check(TokenType::IDENTIFIER)) {
        return_type = parse_type_ref();
    }

    consume(TokenType::COLON, "expected ':'");
    expect_newline();

    auto body = parse_block();

    FuncNode node;
    node.name        = name;
    node.is_pub      = is_pub;
    node.params      = std::move(params);
    node.return_type = std::move(return_type);
    node.body        = std::move(body);
    node.location    = loc;
    return node;
}

// ── Extern Func ──────────────────────────────────────────────────────────────

FuncNode Parser::parse_extern_func(bool is_pub) {
    auto loc = peek().location;
    consume(TokenType::EXTERN, "expected 'extern'");
    consume(TokenType::FUNC, "expected 'func' after 'extern'");
    auto name = consume(TokenType::IDENTIFIER, "expected function name").value;
    consume(TokenType::LPAREN, "expected '('");
    auto params = parse_param_list();
    consume(TokenType::RPAREN, "expected ')'");

    // Return type directly follows ')', no arrow, no colon, no body
    std::optional<TypeRef> return_type;
    if (check(TokenType::ARROW)) {
        errors_.error(peek().location, "unexpected '->'; return type follows ')' directly");
        advance();  // consume and skip the arrow
    }
    if (check(TokenType::IDENTIFIER)) {
        return_type = parse_type_ref();
    }

    expect_newline();

    FuncNode node;
    node.name        = name;
    node.is_pub      = is_pub;
    node.is_extern   = true;
    node.params      = std::move(params);
    node.return_type = std::move(return_type);
    // body intentionally empty for extern
    node.location = loc;
    return node;
}

// ── Statements ──────────────────────────────────────────────────────────────

std::vector<std::unique_ptr<StmtNode>> Parser::parse_block() {
    expect_indent();
    std::vector<std::unique_ptr<StmtNode>> stmts;
    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        auto stmt               = parse_statement();
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        stmts.push_back(std::move(stmt));
    }
    expect_dedent();
    return stmts;
}

AddTraitStmt Parser::parse_add_trait_stmt() {
    auto loc = peek().location;
    consume(TokenType::ADD, "expected 'add'");
    auto trait_name = parse_dotted_name();

    AddTraitStmt stmt;
    stmt.trait_name = trait_name;
    stmt.location   = loc;

    if (match(TokenType::TO)) {
        stmt.target_expr = parse_expression();
    }

    if (check(TokenType::COLON)) {
        advance();
        stmt.args = parse_field_assignment_block();
    } else {
        expect_newline();
    }

    return stmt;
}

ProjectTraitStmt Parser::parse_project_trait_stmt() {
    auto loc = peek().location;
    consume(TokenType::PROJECT, "expected 'project'");
    auto trait_name = parse_dotted_name();

    ProjectTraitStmt stmt;
    stmt.trait_name = trait_name;
    stmt.location   = loc;

    if (match(TokenType::TO)) {
        stmt.target_expr = parse_expression();
    }

    if (check(TokenType::COLON)) {
        advance();
        stmt.args = parse_field_assignment_block();
    } else {
        expect_newline();
    }

    return stmt;
}

bool Parser::at_indented_block() const {
    auto index = current_;
    while (index < tokens_.size() && tokens_[index].type == TokenType::NEWLINE) {
        ++index;
    }
    return index < tokens_.size() && tokens_[index].type == TokenType::INDENT;
}

SetTraitStmt Parser::parse_set_trait_stmt() {
    SetTraitStmt stmt;
    stmt.location = advance().location;
    stmt.trait_name = parse_dotted_name();

    if (match(TokenType::ON)) {
        stmt.target_expr = parse_expression();
    } else {
        errors_.error(peek().location, "'set' requires an 'on <entity>' target");
    }

    consume(TokenType::COLON, "expected ':' after set target");
    if (!at_indented_block()) {
        errors_.error(stmt.location, "'set' needs at least one field assignment");
        expect_newline();
        return stmt;
    }
    stmt.args = parse_field_assignment_block();
    if (stmt.args.empty()) {
        errors_.error(stmt.location, "'set' needs at least one field assignment");
    }
    return stmt;
}

ForeachStmt Parser::parse_foreach_stmt() {
    auto loc = peek().location;
    consume(TokenType::FOR, "expected 'for'");
    auto var_name = consume(TokenType::IDENTIFIER, "expected loop variable name").value;
    consume(TokenType::IN, "expected 'in' after loop variable");
    auto iterable = parse_expression();
    consume(TokenType::COLON, "expected ':' after foreach iterable");
    expect_newline();

    ForeachStmt stmt;
    stmt.var_name = var_name;
    stmt.iterable = std::move(iterable);
    stmt.body     = parse_block();
    stmt.location = loc;
    return stmt;
}

// `add R(...)` / `remove R(...)`: a dotted name directly followed by `(`.
bool Parser::at_relation_row_command() const {
    for (auto index = current_ + 1; index + 1 < tokens_.size(); index += 2) {
        if (tokens_[index].type != TokenType::IDENTIFIER) {
            return false;
        }
        const auto next = tokens_[index + 1].type;
        if (next == TokenType::LPAREN) {
            return true;
        }
        if (next != TokenType::DOT) {
            return false;
        }
    }
    return false;
}

void Parser::parse_relation_row(const std::string& relation,
                                std::unique_ptr<ExprNode>& from,
                                std::unique_ptr<ExprNode>& to) {
    const auto location = consume(TokenType::LPAREN, "expected '('").location;
    std::vector<std::unique_ptr<ExprNode>> args;
    for (bool more = !check(TokenType::RPAREN); more; more = match(TokenType::COMMA)) {
        args.push_back(parse_expression());
    }
    consume(TokenType::RPAREN, "expected ')' after the relation row");
    if (args.size() != 2) {
        errors_.error(location, "a relation row takes two entities: `" + relation + "(from, to)`");
        return;
    }
    from = std::move(args[0]);
    to   = std::move(args[1]);
}

AddRelationStmt Parser::parse_add_relation_stmt() {
    AddRelationStmt stmt;
    stmt.location      = advance().location;  // consume 'add'
    stmt.relation_name = parse_dotted_name();
    parse_relation_row(stmt.relation_name, stmt.from, stmt.to);
    if (match(TokenType::COLON)) {
        stmt.args = parse_field_assignment_block();
    } else {
        expect_newline();
    }
    return stmt;
}

RemoveRelationStmt Parser::parse_remove_relation_stmt() {
    RemoveRelationStmt stmt;
    stmt.location      = advance().location;  // consume 'remove'
    stmt.relation_name = parse_dotted_name();
    parse_relation_row(stmt.relation_name, stmt.from, stmt.to);
    expect_newline();
    return stmt;
}

RemoveTraitStmt Parser::parse_remove_trait_stmt() {
    auto loc = peek().location;
    consume(TokenType::REMOVE, "expected 'remove'");
    auto trait_name = parse_dotted_name();

    RemoveTraitStmt stmt;
    stmt.trait_name = trait_name;
    stmt.location   = loc;

    if (match(TokenType::FROM)) {
        stmt.target_expr = parse_expression();
    }

    expect_newline();
    return stmt;
}

MatchStmt Parser::parse_match_stmt() {
    auto loc = peek().location;
    consume(TokenType::MATCH, "expected 'match'");

    MatchStmt stmt;
    stmt.location = loc;
    stmt.subject  = parse_expression();

    consume(TokenType::COLON, "expected ':' after match subject");
    expect_newline();
    expect_indent();

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }

        MatchStmtArm arm;
        arm.location = peek().location;
        arm.pattern  = parse_match_pattern();
        if (match(TokenType::AS)) {
            arm.alias = consume(TokenType::IDENTIFIER, "expected alias name after 'as'").value;
        }
        consume(TokenType::FAT_ARROW, "expected '=>' after match arm pattern");
        expect_newline();
        arm.body = parse_block();
        stmt.arms.push_back(std::move(arm));
    }

    expect_dedent();
    return stmt;
}

std::unique_ptr<ExprNode> Parser::parse_match_pattern() {
    auto loc = peek().location;
    const auto literal = [&](LiteralExpr::Kind kind, std::string value) {
        return std::make_unique<ExprNode>(
            ExprNode::Variant{LiteralExpr{.kind = kind, .value = std::move(value), .location = loc}}, loc);
    };
    if (check(TokenType::MINUS) && peek_next().type == TokenType::INT_LITERAL) {
        advance();
        return literal(LiteralExpr::Kind::Int, "-" + advance().value);
    }
    if (check(TokenType::INT_LITERAL)) {
        return literal(LiteralExpr::Kind::Int, advance().value);
    }
    if (check(TokenType::TRUE_LIT) || check(TokenType::FALSE_LIT)) {
        return literal(LiteralExpr::Kind::Bool, advance().type == TokenType::TRUE_LIT ? "true" : "false");
    }
    if (!check(TokenType::IDENTIFIER)) {
        errors_.error(loc, "expected a match pattern: a name, an `int` or `bool` literal, or `_`");
        advance();
        return std::make_unique<ExprNode>(ExprNode::Variant{IdentExpr{.name = "_", .location = loc}}, loc);
    }
    auto pattern = std::make_unique<ExprNode>(ExprNode::Variant{IdentExpr{.name = advance().value, .location = loc}},
                                              loc);
    while (check(TokenType::DOT) && peek_next().type == TokenType::IDENTIFIER) {
        advance();
        MemberExpr member{.object = std::move(pattern), .member = advance().value, .location = loc};
        pattern = std::make_unique<ExprNode>(ExprNode::Variant{std::move(member)}, loc);
    }
    return pattern;
}

void Parser::expect_statement_end(const ExprNode& last_expr) {
    const auto* spawn = std::get_if<SpawnExpr>(&last_expr.expr);
    const bool ends_with_block =
        std::holds_alternative<MatchExpr>(last_expr.expr) ||
        (spawn != nullptr && (!spawn->arguments.has_parentheses || !spawn->overrides.empty() ||
                              !spawn->child_overrides.empty()));
    if (!ends_with_block) {
        expect_newline();
    }
}

LetStmt Parser::parse_let_stmt() {
    auto loc              = peek().location;
    const bool is_mutable = check(TokenType::VAR);
    advance();
    auto name = consume(TokenType::IDENTIFIER, "expected binding name").value;
    std::optional<TypeRef> type;
    if (match(TokenType::COLON)) {
        type = parse_type_ref();
    }
    consume(TokenType::ASSIGN, "expected '='");
    auto value = parse_expression();
    expect_statement_end(*value);
    LetStmt let_stmt;
    let_stmt.name       = name;
    let_stmt.is_mutable = is_mutable;
    let_stmt.type       = std::move(type);
    let_stmt.value      = std::move(value);
    let_stmt.location   = loc;
    return let_stmt;
}

EmitStmt Parser::parse_emit_stmt() {
    auto loc = peek().location;
    consume(TokenType::EMIT, "expected 'emit'");
    // Dotted so cross-module events (imports stay namespace-qualified —
    // "Oberon policy", see SemanticAnalyzer::resolve_name) can be emitted,
    // not just same-module ones. Mirrors on <trigger>: (parse_lifecycle_event_name),
    // which already accepts dotted/alias-qualified event references.
    auto event_name = parse_dotted_name();
    std::optional<std::unique_ptr<ExprNode>> target;
    if (match(TokenType::TO)) {
        target = parse_expression();
    }
    EmitStmt emit;
    emit.event_name = event_name;
    emit.target     = std::move(target);
    // The field block is optional: a zero-field event (e.g. std.ui.StartBump)
    // has nothing to assign, and the indentation-sensitive lexer only ever
    // emits an INDENT token ahead of actual indented content, so
    // parse_field_assignment_block's mandatory expect_indent() can't accept
    // an "empty" block — `emit Event` / `emit Event to target` with no
    // trailing ':' is how an author spells "no payload".
    if (check(TokenType::COLON)) {
        advance();
        emit.payload = parse_field_assignment_block();
    } else {
        expect_newline();
    }
    emit.location = loc;
    return emit;
}

ReturnStmt Parser::parse_return_stmt() {
    auto loc = peek().location;
    consume(TokenType::RETURN, "expected 'return'");
    std::optional<std::unique_ptr<ExprNode>> value;
    if (!check(TokenType::NEWLINE) && !check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        value = parse_expression();
    }
    if (value.has_value()) {
        expect_statement_end(**value);
    } else {
        expect_newline();
    }
    ReturnStmt ret;
    ret.value    = std::move(value);
    ret.location = loc;
    return ret;
}

IfStmt Parser::parse_if_stmt() {
    auto loc = peek().location;
    consume(TokenType::IF, "expected 'if'");
    auto condition = parse_expression();
    consume(TokenType::COLON, "expected ':'");

    // Check if inline (expression follows on same line) or block (newline + indent)
    if (check(TokenType::NEWLINE) || check(TokenType::INDENT)) {
        expect_newline();
        auto then_body = parse_block();

        std::vector<ElseIfBranch> else_if_branches;
        skip_newlines();
        while (check(TokenType::ELSE) && peek_next().type == TokenType::IF) {
            auto branch_loc = peek().location;
            advance();  // 'else'
            advance();  // 'if'
            auto branch_condition = parse_expression();
            consume(TokenType::COLON, "expected ':'");
            expect_newline();
            ElseIfBranch branch;
            branch.condition = std::move(branch_condition);
            branch.body      = parse_block();
            branch.location  = branch_loc;
            else_if_branches.push_back(std::move(branch));
            skip_newlines();
        }

        std::vector<std::unique_ptr<StmtNode>> else_body;
        if (match(TokenType::ELSE)) {
            consume(TokenType::COLON, "expected ':'");
            expect_newline();
            else_body = parse_block();
        }
        IfStmt if_stmt;
        if_stmt.condition        = std::move(condition);
        if_stmt.then_body        = std::move(then_body);
        if_stmt.else_if_branches = std::move(else_if_branches);
        if_stmt.else_body        = std::move(else_body);
        if_stmt.location         = loc;
        return if_stmt;
    }
    // Inline if: if cond: stmt
    auto inner = parse_statement();
    std::vector<std::unique_ptr<StmtNode>> then_body;
    then_body.push_back(std::move(inner));
    IfStmt if_stmt;
    if_stmt.condition = std::move(condition);
    if_stmt.then_body = std::move(then_body);
    if_stmt.location  = loc;
    return if_stmt;
}

SpawnStmt Parser::parse_spawn_stmt() {
    auto loc = peek().location;
    consume(TokenType::SPAWN, "expected 'spawn'");
    auto template_name = parse_dotted_name();
    SpawnStmt spawn_stmt;
    spawn_stmt.template_name = template_name;
    spawn_stmt.location      = loc;
    spawn_stmt.arguments = parse_template_arguments();
    if (!opens_override_block()) {
        expect_newline();
        return spawn_stmt;
    }
    consume(TokenType::COLON, "expected ':'");
    auto overrides             = parse_archetype_override_block();
    spawn_stmt.overrides       = std::move(overrides.traits);
    spawn_stmt.child_overrides = std::move(overrides.child_overrides);
    return spawn_stmt;
}

// Task 4.7: destroy statement
DestroyStmt Parser::parse_destroy_stmt() {
    auto loc = peek().location;
    consume(TokenType::DESTROY, "expected 'destroy'");
    DestroyStmt destroy;
    if (!check(TokenType::NEWLINE)) {
        destroy.target_expr = parse_expression();
    }
    expect_newline();
    destroy.location = loc;
    return destroy;
}

// Task 4.8: load statement — load module.name
LoadStmt Parser::parse_load_stmt() {
    auto loc = peek().location;
    consume(TokenType::LOAD, "expected 'load'");
    auto module_name = parse_dotted_name();
    expect_newline();
    LoadStmt load;
    load.module_name = module_name;
    load.location    = loc;
    return load;
}

// The identifier or `self` an assignment target starts with.
std::string Parser::parse_assignment_root() {
    const bool on_self = check(TokenType::SELF);
    auto name          = advance().value;
    return on_self ? std::string("self") : name;
}

bool Parser::at_assignment_operator() const {
    return check(TokenType::ASSIGN) || check(TokenType::PLUS_ASSIGN) || check(TokenType::MINUS_ASSIGN) ||
           check(TokenType::STAR_ASSIGN) || check(TokenType::SLASH_ASSIGN);
}

std::unique_ptr<StmtNode> Parser::parse_assignment(VarAssign assign) {
    assign.op    = advance().value;
    assign.value = parse_expression();
    expect_statement_end(*assign.value);
    const auto location = assign.location;
    return std::make_unique<StmtNode>(StmtNode::Variant{std::move(assign)}, location);
}

std::unique_ptr<StmtNode> Parser::parse_assign_or_expr_stmt() {
    auto loc = peek().location;
    if (check(TokenType::IDENTIFIER) || (check(TokenType::SELF) && peek_next().type == TokenType::LBRACKET)) {
        auto saved_pos = current_;
        auto name      = parse_assignment_root();
        std::vector<std::string> path;
        // A relation row's `.from`/`.to` lex as keywords.
        while (check(TokenType::DOT) && (peek_next().type == TokenType::IDENTIFIER ||
                                         peek_next().type == TokenType::FROM || peek_next().type == TokenType::TO)) {
            advance();  // '.'
            path.push_back(advance().value);
        }
        if (at_assignment_operator()) {
            return parse_assignment(VarAssign{.name = name, .path = std::move(path), .location = loc});
        }
        if (check(TokenType::LBRACKET) && !at_query_filter_call()) {
            current_    = saved_pos;
            auto target = parse_postfix_expr();
            if (at_assignment_operator()) {
                auto fields = trait_field_path(*target);
                if (!fields.has_value() || fields->second.empty()) {
                    errors_.error(loc, "an assignment through a trait access needs a field after the brackets");
                }
                return parse_assignment(VarAssign{.name     = name,
                                                  .path     = fields.has_value() ? std::move(fields->second) : path,
                                                  .location = loc,
                                                  .target   = std::move(target)});
            }
        }
        current_ = saved_pos;
    }

    // Expression statement
    auto expr = parse_expression();
    expect_statement_end(*expr);
    ExprStmt expr_stmt;
    expr_stmt.expr     = std::move(expr);
    expr_stmt.location = loc;
    return std::make_unique<StmtNode>(StmtNode::Variant{std::move(expr_stmt)}, loc);
}

std::unique_ptr<StmtNode> Parser::parse_statement() {
    auto loc = peek().location;

    if (check(TokenType::LET) || check(TokenType::VAR)) {
        return std::make_unique<StmtNode>(StmtNode::Variant{parse_let_stmt()}, loc);
    }
    if (check(TokenType::EMIT)) {
        return std::make_unique<StmtNode>(StmtNode::Variant{parse_emit_stmt()}, loc);
    }
    if (check(TokenType::RETURN)) {
        return std::make_unique<StmtNode>(StmtNode::Variant{parse_return_stmt()}, loc);
    }
    if (check(TokenType::IF)) {
        return std::make_unique<StmtNode>(StmtNode::Variant{parse_if_stmt()}, loc);
    }
    if (check(TokenType::MATCH)) {
        auto match_stmt = parse_match_stmt();
        return std::make_unique<StmtNode>(StmtNode::Variant{std::move(match_stmt)}, loc);
    }
    if (check(TokenType::FOR)) {
        auto foreach_stmt = parse_foreach_stmt();
        return std::make_unique<StmtNode>(StmtNode::Variant{std::move(foreach_stmt)}, loc);
    }
    if (check(TokenType::SPAWN)) {
        return std::make_unique<StmtNode>(StmtNode::Variant{parse_spawn_stmt()}, loc);
    }
    if (check(TokenType::DESTROY)) {
        return std::make_unique<StmtNode>(StmtNode::Variant{parse_destroy_stmt()}, loc);
    }
    if (check(TokenType::LOAD)) {
        return std::make_unique<StmtNode>(StmtNode::Variant{parse_load_stmt()}, loc);
    }
    if (check(TokenType::ADD) && at_relation_row_command()) {
        return std::make_unique<StmtNode>(StmtNode::Variant{parse_add_relation_stmt()}, loc);
    }
    if (check(TokenType::REMOVE) && at_relation_row_command()) {
        return std::make_unique<StmtNode>(StmtNode::Variant{parse_remove_relation_stmt()}, loc);
    }
    if (check(TokenType::ADD)) {
        auto add = parse_add_trait_stmt();
        return std::make_unique<StmtNode>(StmtNode::Variant{std::move(add)}, loc);
    }
    if (check(TokenType::REMOVE)) {
        auto remove = parse_remove_trait_stmt();
        return std::make_unique<StmtNode>(StmtNode::Variant{std::move(remove)}, loc);
    }
    if (check(TokenType::PROJECT)) {
        auto project = parse_project_trait_stmt();
        return std::make_unique<StmtNode>(StmtNode::Variant{std::move(project)}, loc);
    }
    // `set` is contextual: two adjacent identifiers are never a valid expression.
    if (check(TokenType::IDENTIFIER) && peek().value == "set" && peek_next().type == TokenType::IDENTIFIER) {
        auto set = parse_set_trait_stmt();
        return std::make_unique<StmtNode>(StmtNode::Variant{std::move(set)}, loc);
    }

    return parse_assign_or_expr_stmt();
}

// ── Expressions ─────────────────────────────────────────────────────────────

std::unique_ptr<ExprNode> Parser::parse_expression() {
    return parse_or_expr();
}

std::unique_ptr<ExprNode> Parser::parse_or_expr() {
    auto left = parse_and_expr();
    while (check(TokenType::OR)) {
        auto loc = peek().location;
        advance();
        auto right = parse_and_expr();
        BinaryExpr bin;
        bin.op       = "or";
        bin.left     = std::move(left);
        bin.right    = std::move(right);
        bin.location = loc;
        left         = std::make_unique<ExprNode>(ExprNode::Variant{std::move(bin)}, loc);
    }
    return left;
}

std::unique_ptr<ExprNode> Parser::parse_and_expr() {
    auto left = parse_equality_expr();
    while (check(TokenType::AND)) {
        auto loc = peek().location;
        advance();
        auto right = parse_equality_expr();
        BinaryExpr bin;
        bin.op       = "and";
        bin.left     = std::move(left);
        bin.right    = std::move(right);
        bin.location = loc;
        left         = std::make_unique<ExprNode>(ExprNode::Variant{std::move(bin)}, loc);
    }
    return left;
}

std::unique_ptr<ExprNode> Parser::parse_equality_expr() {
    auto left = parse_comparison_expr();
    while (check(TokenType::EQUALS) || check(TokenType::NOT_EQUALS)) {
        auto loc   = peek().location;
        auto op    = advance().value;
        auto right = parse_comparison_expr();
        BinaryExpr bin;
        bin.op       = op;
        bin.left     = std::move(left);
        bin.right    = std::move(right);
        bin.location = loc;
        left         = std::make_unique<ExprNode>(ExprNode::Variant{std::move(bin)}, loc);
    }
    return left;
}

std::unique_ptr<ExprNode> Parser::parse_comparison_expr() {
    auto left = parse_additive_expr();
    while (check(TokenType::LESS) || check(TokenType::GREATER) || check(TokenType::LESS_EQ) ||
           check(TokenType::GREATER_EQ)) {
        auto loc   = peek().location;
        auto op    = advance().value;
        auto right = parse_additive_expr();
        BinaryExpr bin;
        bin.op       = op;
        bin.left     = std::move(left);
        bin.right    = std::move(right);
        bin.location = loc;
        left         = std::make_unique<ExprNode>(ExprNode::Variant{std::move(bin)}, loc);
    }
    return left;
}

std::unique_ptr<ExprNode> Parser::parse_additive_expr() {
    auto left = parse_multiplicative_expr();
    while (check(TokenType::PLUS) || check(TokenType::MINUS)) {
        auto loc   = peek().location;
        auto op    = advance().value;
        auto right = parse_multiplicative_expr();
        BinaryExpr bin;
        bin.op       = op;
        bin.left     = std::move(left);
        bin.right    = std::move(right);
        bin.location = loc;
        left         = std::make_unique<ExprNode>(ExprNode::Variant{std::move(bin)}, loc);
    }
    return left;
}

std::unique_ptr<ExprNode> Parser::parse_multiplicative_expr() {
    auto left = parse_unary_expr();
    while (check(TokenType::STAR) || check(TokenType::SLASH) || check(TokenType::PERCENT)) {
        auto loc   = peek().location;
        auto op    = advance().value;
        auto right = parse_unary_expr();
        BinaryExpr bin;
        bin.op       = op;
        bin.left     = std::move(left);
        bin.right    = std::move(right);
        bin.location = loc;
        left         = std::make_unique<ExprNode>(ExprNode::Variant{std::move(bin)}, loc);
    }
    return left;
}

std::unique_ptr<ExprNode> Parser::parse_unary_expr() {
    if (check(TokenType::NOT)) {
        auto loc = peek().location;
        advance();
        auto operand = parse_unary_expr();
        UnaryExpr un;
        un.op       = "not";
        un.operand  = std::move(operand);
        un.location = loc;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(un)}, loc);
    }
    if (check(TokenType::MINUS)) {
        auto loc = peek().location;
        advance();
        auto operand = parse_unary_expr();
        UnaryExpr un;
        un.op       = "-";
        un.operand  = std::move(operand);
        un.location = loc;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(un)}, loc);
    }
    return parse_postfix_expr();
}

std::string Parser::parse_named_arg_name() {
    if (check(TokenType::IDENTIFIER)) {
        return advance().value;
    }
    const auto& tok     = peek();
    const auto tok_type = tok.type;
    bool is_usable =
        !tok.value.empty() && tok_type != TokenType::NEWLINE && tok_type != TokenType::DEDENT &&
        tok_type != TokenType::EOF_TOKEN && tok_type != TokenType::COLON && tok_type != TokenType::INDENT &&
        tok_type != TokenType::COMMA && tok_type != TokenType::DOT && tok_type != TokenType::LPAREN &&
        tok_type != TokenType::RPAREN && tok_type != TokenType::LBRACKET && tok_type != TokenType::RBRACKET &&
        tok_type != TokenType::ASSIGN && tok_type != TokenType::EQUALS && tok_type != TokenType::NOT_EQUALS;
    if (is_usable) {
        return advance().value;
    }
    errors_.error(tok.location, std::string("expected argument name, got ") + token_type_to_string(tok.type));
    return "<error>";
}

std::string Parser::parse_member_name() {
    if (check(TokenType::IDENTIFIER)) {
        return advance().value;
    }
    const auto& tok = peek();
    if (tok.type != TokenType::NEWLINE && tok.type != TokenType::DEDENT && tok.type != TokenType::EOF_TOKEN &&
        tok.type != TokenType::COLON && tok.type != TokenType::INDENT && tok.type != TokenType::COMMA &&
        tok.type != TokenType::DOT && tok.type != TokenType::LPAREN && tok.type != TokenType::RPAREN &&
        tok.type != TokenType::LBRACKET && tok.type != TokenType::RBRACKET && tok.type != TokenType::LBRACE &&
        tok.type != TokenType::RBRACE && tok.type != TokenType::ASSIGN && tok.type != TokenType::ARROW &&
        tok.type != TokenType::FAT_ARROW && tok.type != TokenType::PLUS_ASSIGN && tok.type != TokenType::MINUS_ASSIGN &&
        tok.type != TokenType::STAR_ASSIGN && tok.type != TokenType::SLASH_ASSIGN && tok.type != TokenType::EQUALS &&
        tok.type != TokenType::NOT_EQUALS && tok.type != TokenType::LESS && tok.type != TokenType::GREATER &&
        tok.type != TokenType::LESS_EQ && tok.type != TokenType::GREATER_EQ && tok.type != TokenType::PLUS &&
        tok.type != TokenType::MINUS && tok.type != TokenType::STAR && tok.type != TokenType::SLASH &&
        tok.type != TokenType::PERCENT && tok.type != TokenType::AMPERSAND && tok.type != TokenType::PIPE &&
        tok.type != TokenType::CARET && tok.type != TokenType::TILDE && !tok.value.empty()) {
        return advance().value;
    }
    return consume(TokenType::IDENTIFIER, "expected member name").value;
}

std::vector<QueryFilterPredicate> Parser::parse_query_filters() {
    std::vector<QueryFilterPredicate> filters;
    while (!check(TokenType::RBRACKET) && !check(TokenType::EOF_TOKEN)) {
        QueryFilterPredicate predicate;
        predicate.location   = peek().location;
        predicate.negated    = match(TokenType::NOT);
        predicate.trait_name = parse_dotted_name();
        filters.push_back(std::move(predicate));
        if (!check(TokenType::RBRACKET)) {
            consume(TokenType::COMMA, "expected ',' or ']' in query filter");
        }
    }
    consume(TokenType::RBRACKET, "expected ']' after query filter");
    return filters;
}

std::unique_ptr<ExprNode> Parser::parse_query_call(std::unique_ptr<ExprNode> callee, const SourceLocation& location) {
    QueryCallExpr call;
    call.callee         = std::move(callee);
    call.location       = location;
    const bool filtered = match(TokenType::LBRACKET);
    if (filtered) {
        call.filters = parse_query_filters();
    }
    consume(TokenType::LPAREN, "expected '(' after query filter");
    if (!filtered) {
        skip_template_list_spacing();
    }
    while (!check(TokenType::RPAREN) && !check(TokenType::EOF_TOKEN)) {
        const auto arg_location = peek().location;
        auto name               = parse_named_arg_name();
        consume(TokenType::ASSIGN, "expected '='");
        auto value = parse_expression();
        call.named_args.push_back(
            FieldAssignment{.name = std::move(name), .value = std::move(value), .location = arg_location});
        if (!filtered) {
            skip_template_list_spacing();
        }
        if (!check(TokenType::RPAREN)) {
            consume(TokenType::COMMA, "expected ',' or ')'");
            if (!filtered) {
                skip_template_list_spacing();
            }
        }
    }
    consume(TokenType::RPAREN, "expected ')'");
    return std::make_unique<ExprNode>(ExprNode::Variant{std::move(call)}, location);
}

std::size_t Parser::matching_bracket_end(std::size_t index) const {
    std::size_t depth = 0;
    for (; index < tokens_.size(); ++index) {
        const auto type = tokens_[index].type;
        if (type == TokenType::NEWLINE || type == TokenType::EOF_TOKEN) {
            break;
        }
        if (type == TokenType::LBRACKET) {
            ++depth;
        } else if (type == TokenType::RBRACKET && --depth == 0) {
            return index + 1;
        }
    }
    return tokens_.size();
}

bool Parser::at_query_filter_call() const {
    const auto end = matching_bracket_end(current_);
    return end < tokens_.size() && tokens_[end].type == TokenType::LPAREN;
}

bool Parser::at_bracketed_name() const {
    auto index = current_ + 1;
    while (index + 1 < tokens_.size() && tokens_[index].type == TokenType::IDENTIFIER) {
        if (tokens_[index + 1].type == TokenType::RBRACKET) {
            return true;
        }
        if (tokens_[index + 1].type != TokenType::DOT) {
            return false;
        }
        index += 2;
    }
    return false;
}

void Parser::parse_cell_keys(TraitAccessExpr& access) {
    const auto location = peek().location;
    advance();  // '['
    access.cell = true;
    if (check(TokenType::RBRACKET)) {
        errors_.error(location, "a cell access needs one value per dimension");
    }
    while (!check(TokenType::RBRACKET) && !check(TokenType::NEWLINE) && !check(TokenType::EOF_TOKEN)) {
        access.cell_keys.push_back(parse_expression());
        if (!match(TokenType::COMMA)) {
            break;
        }
    }
    consume(TokenType::RBRACKET, "expected ']' after the cell's dimension values");
}

std::unique_ptr<ExprNode> Parser::parse_trait_access(std::unique_ptr<ExprNode> object) {
    const auto location = peek().location;
    if (auto* inner = std::get_if<TraitAccessExpr>(&object->expr); inner != nullptr && !inner->cell) {
        parse_cell_keys(*inner);
        return object;
    }
    TraitAccessExpr access;
    access.object   = std::move(object);
    access.location = location;
    // `T[k...]`: the short form of a single trait's cell; a lone name is decided by semantic analysis.
    if (!at_bracketed_name()) {
        parse_cell_keys(access);
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(access)}, location);
    }
    advance();  // '['
    access.trait_name = parse_dotted_name();
    advance();  // ']'
    return std::make_unique<ExprNode>(ExprNode::Variant{std::move(access)}, location);
}

std::unique_ptr<ExprNode> Parser::parse_postfix_expr() {
    auto expression           = parse_primary_expr();
    const auto takes_brackets = [](const ExprNode& node) {
        const auto* access = std::get_if<TraitAccessExpr>(&node.expr);
        return std::holds_alternative<IdentExpr>(node.expr) || std::holds_alternative<MemberExpr>(node.expr) ||
               std::holds_alternative<SelfExpr>(node.expr) || (access != nullptr && !access->cell);
    };
    while (check(TokenType::DOT) || check(TokenType::LPAREN) ||
           (check(TokenType::LBRACKET) && takes_brackets(*expression))) {
        const auto location = peek().location;
        if (check(TokenType::LBRACKET)) {
            expression = at_query_filter_call() ? parse_query_call(std::move(expression), location)
                                                : parse_trait_access(std::move(expression));
            continue;
        }
        if (match(TokenType::DOT)) {
            MemberExpr member;
            member.object   = std::move(expression);
            member.member   = parse_member_name();
            member.location = location;
            expression      = std::make_unique<ExprNode>(ExprNode::Variant{std::move(member)}, location);
            if (check(TokenType::LPAREN) && at_named_argument(current_ + 1)) {
                expression = parse_query_call(std::move(expression), location);
                continue;
            }
            if (!check(TokenType::LPAREN)) {
                continue;
            }
        }
        advance();
        CallExpr call;
        parse_call_arguments(call);
        call.callee   = std::move(expression);
        call.location = location;
        expression    = std::make_unique<ExprNode>(ExprNode::Variant{std::move(call)}, location);
    }
    return expression;
}

std::unique_ptr<ExprNode> Parser::parse_spawn_expr() {
    auto loc = peek().location;
    consume(TokenType::SPAWN, "expected 'spawn'");

    SpawnExpr spawn;
    spawn.template_name = parse_dotted_name();
    spawn.location      = loc;
    spawn.arguments     = parse_template_arguments();
    if (!opens_override_block()) {
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(spawn)}, loc);
    }

    consume(TokenType::COLON, "expected ':'");
    auto overrides        = parse_archetype_override_block();
    spawn.overrides       = std::move(overrides.traits);
    spawn.child_overrides = std::move(overrides.child_overrides);
    return std::make_unique<ExprNode>(ExprNode::Variant{std::move(spawn)}, loc);
}

std::unique_ptr<ExprNode> Parser::parse_primary_expr() {
    auto loc = peek().location;

    if (check(TokenType::SPAWN)) {
        return parse_spawn_expr();
    }

    // Integer literal
    if (check(TokenType::INT_LITERAL)) {
        auto val = advance().value;
        LiteralExpr lit;
        lit.kind     = LiteralExpr::Kind::Int;
        lit.value    = val;
        lit.location = loc;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(lit)}, loc);
    }

    // Float literal
    if (check(TokenType::FLOAT_LITERAL)) {
        auto val = advance().value;
        LiteralExpr lit;
        lit.kind     = LiteralExpr::Kind::Float;
        lit.value    = val;
        lit.location = loc;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(lit)}, loc);
    }

    if (check(TokenType::DURATION_LITERAL)) {
        auto val = advance().value;
        LiteralExpr lit;
        lit.kind     = LiteralExpr::Kind::Duration;
        lit.value    = val;
        lit.location = loc;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(lit)}, loc);
    }

    // String literal
    if (check(TokenType::STRING_LITERAL)) {
        auto val = advance().value;
        LiteralExpr lit;
        lit.kind     = LiteralExpr::Kind::String;
        lit.value    = val;
        lit.location = loc;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(lit)}, loc);
    }

    // Hex color
    if (check(TokenType::HEX_COLOR)) {
        auto val = advance().value;
        LiteralExpr lit;
        lit.kind     = LiteralExpr::Kind::HexColor;
        lit.value    = val;
        lit.location = loc;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(lit)}, loc);
    }

    // Boolean literals
    if (check(TokenType::TRUE_LIT)) {
        advance();
        LiteralExpr lit;
        lit.kind     = LiteralExpr::Kind::Bool;
        lit.value    = "true";
        lit.location = loc;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(lit)}, loc);
    }
    if (check(TokenType::FALSE_LIT)) {
        advance();
        LiteralExpr lit;
        lit.kind     = LiteralExpr::Kind::Bool;
        lit.value    = "false";
        lit.location = loc;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(lit)}, loc);
    }

    // Parenthesized expression
    if (check(TokenType::LPAREN)) {
        advance();
        auto expr = parse_expression();
        consume(TokenType::RPAREN, "expected ')'");
        return expr;
    }

    // List literal
    if (check(TokenType::LBRACKET)) {
        advance();
        ListExpr list;
        list.location = loc;
        skip_template_list_spacing();
        while (!check(TokenType::RBRACKET) && !check(TokenType::EOF_TOKEN)) {
            list.elements.push_back(parse_expression());
            skip_template_list_spacing();
            if (!match(TokenType::COMMA)) {
                break;
            }
            skip_template_list_spacing();
        }
        consume(TokenType::RBRACKET, "expected ']'");
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(list)}, loc);
    }

    // Contextual lifecycle/phase spellings may be expression roots, for
    // example `input.axis(MoveX)` and `fixed_tick.alpha` in phase fields.
    if (check(TokenType::INPUT) || check(TokenType::FIXED_TICK) || check(TokenType::LATE_TICK)) {
        auto name = advance().value;
        IdentExpr ident;
        ident.name     = name;
        ident.location = loc;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(ident)}, loc);
    }

    if (check(TokenType::SELF)) {
        advance();
        SelfExpr self_expr;
        self_expr.location = loc;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(self_expr)}, loc);
    }

    if (check(TokenType::IDENTIFIER)) {
        auto name = advance().value;
        IdentExpr ident;
        ident.name     = name;
        ident.location = loc;
        return std::make_unique<ExprNode>(ExprNode::Variant{std::move(ident)}, loc);
    }

    // Match expression
    if (check(TokenType::MATCH)) {
        return std::make_unique<ExprNode>(ExprNode::Variant{parse_match_expr()}, loc);
    }

    // If expression (inline): if cond: expr else: expr
    if (check(TokenType::IF)) {
        return std::make_unique<ExprNode>(ExprNode::Variant{parse_if_expr()}, loc);
    }

    errors_.error(loc, "expected expression");
    // Advance past the unrecognised token to prevent infinite error loops
    if (!check(TokenType::NEWLINE) && !check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        advance();
    }
    IdentExpr err;
    err.name     = "<error>";
    err.location = loc;
    return std::make_unique<ExprNode>(ExprNode::Variant{std::move(err)}, loc);
}

MatchExpr Parser::parse_match_expr() {
    auto loc = peek().location;
    consume(TokenType::MATCH, "expected 'match'");
    auto subject = parse_expression();
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    MatchExpr match_expr;
    match_expr.subject  = std::move(subject);
    match_expr.location = loc;

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        auto error_count_before = errors_.error_count();
        auto arm_loc            = peek().location;
        auto pattern            = parse_match_pattern();
        consume(TokenType::FAT_ARROW, "expected '=>'");
        auto body = parse_expression();
        expect_statement_end(*body);
        if (errors_.error_count() > error_count_before) {
            synchronize();
            continue;
        }
        MatchArm arm;
        arm.pattern  = std::move(pattern);
        arm.body     = std::move(body);
        arm.location = arm_loc;
        match_expr.arms.push_back(std::move(arm));
    }

    expect_dedent();
    return match_expr;
}

// If expression (inline): if cond: expr { else if cond: expr } else: expr
IfExpr Parser::parse_if_expr() {
    auto loc = peek().location;
    consume(TokenType::IF, "expected 'if'");
    IfExpr if_expr;
    if_expr.location  = loc;
    if_expr.condition = parse_expression();
    consume(TokenType::COLON, "expected ':'");
    if_expr.then_expr = parse_expression();
    if (!check(TokenType::ELSE)) {
        errors_.error(peek().location, "an `if` expression requires an `else`");
        if_expr.else_expr = std::make_unique<ExprNode>(
            ExprNode::Variant{IdentExpr{.name = "<error>", .location = loc}}, loc);
        return if_expr;
    }
    advance();
    if (check(TokenType::IF)) {
        auto else_loc     = peek().location;
        if_expr.else_expr = std::make_unique<ExprNode>(ExprNode::Variant{parse_if_expr()}, else_loc);
        return if_expr;
    }
    consume(TokenType::COLON, "expected ':'");
    if_expr.else_expr = parse_expression();
    return if_expr;
}

ExternRuleNode Parser::parse_extern_rule() {
    auto loc = peek().location;
    consume(TokenType::EXTERN, "expected 'extern'");
    consume(TokenType::RULE, "expected 'rule' after 'extern'");
    auto name = consume(TokenType::IDENTIFIER, "expected rule name").value;
    consume(TokenType::COLON, "expected ':'");
    expect_newline();
    expect_indent();

    ExternRuleNode node;
    node.name     = name;
    node.location = loc;

    skip_newlines();
    if (at_pairs_clause()) {
        auto pairs_loc          = peek().location;
        parse_pairs_clause();  // parsed and discarded; pair domains are regular-rule-only
        errors_.error(pairs_loc, "pair domains are regular-rule-only; 'extern rule' cannot declare 'pairs:'");
    }

    auto common      = parse_common_rule_clauses();
    node.filter      = std::move(common.filter);
    node.exclude     = std::move(common.exclude);
    node.order_by    = std::move(common.order_by);
    node.group_ref    = std::move(common.group_ref);
    node.after_rules  = std::move(common.after_rules);
    node.before_rules = std::move(common.before_rules);

    skip_newlines();
    if (at_where_clause()) {
        auto where_loc          = peek().location;
        parse_where_clause();  // parsed and discarded; where: is regular-rule-only
        errors_.error(where_loc, "'where:' is not valid on external rules");
    }

    skip_newlines();
    if (check(TokenType::REDUCE)) {
        auto reduce_loc = peek().location;
        parse_reduce_clause();  // parsed and discarded; reduce: is regular-rule-only
        errors_.error(reduce_loc, "'reduce:' is not valid on external rules");
    }

    skip_newlines();
    if (at_keep_clause()) {
        auto keep_loc = peek().location;
        parse_keep_clause();  // parsed and discarded; keep is regular-rule-only
        errors_.error(keep_loc, "'keep' is not valid on external rules");
        synchronize();
    }

    skip_newlines();
    if (at_limit_clause()) {
        auto limit_loc          = peek().location;
        auto error_count_before = errors_.error_count();
        parse_limit_clause();  // parsed and discarded; limit: is regular-rule-only
        errors_.error(limit_loc, "'limit:' is not valid on external rules");
        if (errors_.error_count() > error_count_before) {
            synchronize();
        }
    }

    skip_newlines();
    if (at_when_clause()) {
        auto when_loc = peek().location;
        parse_when_clause();  // parsed and discarded; when: is regular-rule-only
        errors_.error(when_loc, "'when:' is only allowed on regular rules");
    }

    skip_newlines();
    if (at_contextual_clause("repeat")) {
        const auto repeat = parse_repeat_clause();  // parsed and discarded; repeat: is regular-rule-only
        errors_.error(repeat.location, "'repeat:' is not valid on external rules");
    }

    while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
        skip_newlines();
        if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
            break;
        }
        if (check(TokenType::ON)) {
            node.handlers.push_back(parse_extern_handler());
            continue;
        }
        errors_.error(peek().location, "expected extern rule clause or contracted handler");
        synchronize();
    }

    expect_dedent();
    return node;
}

// ── Asset Declaration ────────────────────────────────────────────────────────

AssetDeclNode Parser::parse_asset_decl(bool is_pub) {
    auto loc = peek().location;
    consume(TokenType::ASSET, "expected 'asset'");
    auto name = consume(TokenType::IDENTIFIER, "expected asset name").value;
    consume(TokenType::COLON, "expected ':'");

    // Parse asset type: mesh | model | texture | sound | music | font | material
    AssetKind kind = AssetKind::Mesh;
    if (check(TokenType::IDENTIFIER)) {
        auto type_val = peek().value;
        if (type_val == "mesh") {
            advance();
            kind = AssetKind::Mesh;
        } else if (type_val == "model") {
            advance();
            kind = AssetKind::Model;
        } else if (type_val == "texture") {
            advance();
            kind = AssetKind::Texture;
        } else if (type_val == "sound") {
            advance();
            kind = AssetKind::Sound;
        } else if (type_val == "music") {
            advance();
            kind = AssetKind::Music;
        } else if (type_val == "font") {
            advance();
            kind = AssetKind::Font;
        } else if (type_val == "material") {
            advance();
            kind = AssetKind::Material;
        } else {
            errors_.error(
                peek().location,
                "expected asset type (mesh, model, texture, sound, music, font, material), got '" + type_val + "'");
            advance();
        }
    } else {
        errors_.error(peek().location, "expected asset type after ':'");
    }

    consume(TokenType::ASSIGN, "expected '='");
    auto path_tok = consume(TokenType::STRING_LITERAL, "expected resource path string literal");

    expect_newline();

    AssetDeclNode node;
    node.name       = name;
    node.is_pub     = is_pub;
    node.asset_kind = kind;
    node.path       = path_tok.value;
    node.location   = loc;
    return node;
}

// ── Input Declaration ────────────────────────────────────────────────────────

InputDeclNode Parser::parse_input_decl(bool is_pub) {
    auto loc = peek().location;
    consume(TokenType::INPUT, "expected 'input'");
    auto name = consume(TokenType::IDENTIFIER, "expected input action name").value;
    consume(TokenType::COLON, "expected ':'");

    // Parse input kind: button | axis
    InputKind kind = InputKind::Button;
    if (check(TokenType::IDENTIFIER)) {
        auto kind_val = peek().value;
        if (kind_val == "button") {
            advance();
            kind = InputKind::Button;
        } else if (kind_val == "axis") {
            advance();
            kind = InputKind::Axis;
        } else {
            errors_.error(peek().location, "expected 'button' or 'axis' after ':', got '" + kind_val + "'");
            advance();
        }
    } else {
        errors_.error(peek().location, "expected 'button' or 'axis' after ':'");
    }

    expect_newline();

    // Parse indented property block (optional — may be empty)
    InputDeclNode node;
    node.name       = name;
    node.is_pub     = is_pub;
    node.input_kind = kind;
    node.location   = loc;

    // Check if there's an indented body
    skip_newlines();
    if (check(TokenType::INDENT)) {
        advance();  // consume INDENT
        while (!check(TokenType::DEDENT) && !check(TokenType::EOF_TOKEN)) {
            skip_newlines();
            if (check(TokenType::DEDENT) || check(TokenType::EOF_TOKEN)) {
                break;
            }
            auto error_count_before = errors_.error_count();
            auto prop_loc           = peek().location;
            auto key                = consume(TokenType::IDENTIFIER, "expected property key").value;
            consume(TokenType::ASSIGN, "expected '='");
            auto value = parse_expression();
            expect_newline();
            if (errors_.error_count() > error_count_before) {
                synchronize();
                continue;
            }
            InputPropNode prop;
            prop.key      = key;
            prop.value    = std::move(value);
            prop.location = prop_loc;
            node.props.push_back(std::move(prop));
        }
        expect_dedent();
    }

    return node;
}

}  // namespace cactus
