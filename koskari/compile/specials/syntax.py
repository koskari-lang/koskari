# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.

"""
koskari.compile.specials.syntax

Special forms for use with syntax, macro, and special rules. Lowers from
convenience syntax to runtime call forms of builder functions.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


from ...bootstrap import builtin
from ...exceptions import SpecialError
from ...hygiene import (
    check_template_ellipses, extern_atoms, function_constant,
    name_template_variables)
from ...lib import FormalsSpec, OpCode, cons, keyword, nil, symbol
from ...matcher import (
    BIND, BODY, CALLEDBY, LIST, MATCH, REPEAT, SYMBOL, VALUE,
    parse_explicit_rule_pattern, repeat_capture)
from ...matcher.analysis import analyse
from ...matcher.build import matcher_body
from ...matcher.tables import TableBuilder
from ...syntax import _repeat_variables, parse_rule_pattern, special
from ...types import (
    build_proper, is_nil, is_pair, is_proper, is_symbol, strip_mark, unpack)


_sym_quote_syntax = symbol("quote-syntax")


def lower_rule(pattern, pattern_src):
    """
    Lower a rule pattern once: the names of its top-level slots in
    declaration order, for the formals of a procedural arm, the tables
    and analysis its matcher function is built from, and the ellipsis
    depth of each pattern variable, for checking a template

    :param pattern: the lowered pattern
    :param pattern_src: the pattern's source form, for errors
    :return: ``(slot_names, tables, analysis, depths)``, depths keyed
        by the variable's symbol as a template names it
    :raises SpecialError: when the pattern is one the core refuses
    """

    builder = TableBuilder()
    try:
        tables = builder.lower(pattern)
        analysis = analyse(tables)
    except (TypeError, ValueError) as exc:
        raise SpecialError(f"invalid rule pattern: {exc}", pattern_src)
    depths = {symbol(name): depth
              for name, depth in builder.ellipsis_depths.items()}
    return builder.formal_slot_names, tables, analysis, depths


def matcher_function(compiler, parent, tables, analysis, pattern_src, name):
    """
    The matcher of a rule as a function constant of the defining
    module: the pattern's tables lowered through the match compiler's
    inline target into a lambda body whose one formal is the subject,
    every extern the pattern names requested from the module through
    the closure apparatus under the atom the pattern wrote, and the
    body completed as any lambda's is, marks included

    :param compiler: the compiler
    :param parent: the fragment the CONST row is emitted into
    :param tables: the pattern's tables, from lower_rule
    :param analysis: the tables' analysis, from lower_rule
    :param pattern_src: the pattern's source form
    :param name: the function's name
    :return: the function constant
    """

    atoms = extern_atoms(pattern_src, tables[1])
    body, subject = matcher_body(compiler, tables, analysis, atoms, name)
    return function_constant(
        compiler, parent, body, name, FormalsSpec((str(subject),)))


def begin_build(compiler, called_by, name_str):
    """
    The arguments every build builtin takes first: the transformer
    name and the namespace of the module the form is written in

    :return: the fragment holding them, two values on the stack
    """

    frag = compiler.fragment(called_by)
    frag.instruction(OpCode.CONST, name_str)
    frag.instruction(OpCode.GLOBALS, 0)
    return frag


def end_build(frag, builtin_name, count):
    """
    Close a build call: call the builtin over count stacked arguments
    """

    sym = symbol(builtin_name)
    frag.request_var(sym)
    frag.instruction(OpCode.CALL_VAR, (sym, count, 0, 0))
    return frag


def emit_build(compiler, called_by, builtin_name, name_str, rows):
    """
    The call of a build builtin: the arguments of begin_build, then per
    rule the matcher function built in the module, the repeat variables
    as pairs, the quoted pattern source for help text and errors, and
    the rule's tail, then the call

    :param rows: per rule ``(pattern, pattern_src, lowered, tail_form)``,
        lowered being lower_rule's result and tail_form the quoted
        template or the lambda form
    """

    frag = begin_build(compiler, called_by, name_str)
    for pattern, pattern_src, lowered, tail_form in rows:
        tables, analysis = lowered[1:3]
        constant = matcher_function(
            compiler, frag, tables, analysis, pattern_src, name_str)
        frag.instruction(OpCode.CONST, constant)
        frag.instruction(OpCode.BUILD_FUNCTION, ((), (), 0, 0))
        repeat_items = tuple(
            (slot, tuple(names))
            for slot, names in _repeat_variables(pattern).items())
        frag.instruction(OpCode.CONST, repeat_items)
        frag.merge(compiler.full_compile(quoted(pattern_src)))
        frag.merge(compiler.full_compile(tail_form))
    return end_build(frag, builtin_name, 2 + 4 * len(rows))


def quoted(form):
    """
    The form (quote-syntax FORM)
    """

    return cons(_sym_quote_syntax, form, nil)


# Opaque one-cell rows for compile-time parsing of ``syntax-rules`` /
# ``macro-rules`` / ``syntax-match`` surfaces (Koskari rules are not
# always two-element ``(pattern template)`` lists), split later by
# _syntax_rules_row_pattern_and_template.
_RULE_ROWS = repeat_capture("rules", REPEAT(BIND("rule"), min_count=1))

# Rows of ``(PATTERN BODY...)`` for the match-dialect surfaces
_MATCH_RULE_ROWS = repeat_capture(
    "rules",
    REPEAT(LIST(BIND("pattern"), BODY("body")), min_count=1))

# Rows of ``((COMPILER-FORMAL PATTERN) BODY...)`` for the special
# surfaces, whose pattern column names the compiler parameter
_SPECIAL_RULE_ROWS = repeat_capture(
    "rules",
    REPEAT(
        LIST(LIST(SYMBOL("compiler"), VALUE("pattern")), BODY("body")),
        min_count=1))


def _syntax_rules_row_pattern_and_template(raw_rule):
    """
    Split one syntax-rules row into pattern and template datums.

    Rows from the reader layout are normally ``(pattern-column template)`` of
    length two (same shape ``compile/syntax-rules`` expects). Koskari sources
    can also supply longer proper lists; then the
    template is the last top-level form and the forms before it are grouped
    as the pattern.
    """

    if not is_pair(raw_rule):
        raise SpecialError("invalid syntax-rules rule", raw_rule)
    if not is_proper(raw_rule):
        raise SpecialError("syntax-rules rule must be a proper list", raw_rule)
    rule_parts = list(unpack(raw_rule))
    if len(rule_parts) < 2:
        raise SpecialError(
            "syntax-rules rule must have pattern and template", raw_rule)
    if len(rule_parts) == 2:
        pattern_src, template_expr = rule_parts[0], rule_parts[1]
    else:
        pattern_src = cons(*rule_parts[:-1], nil)
        template_expr = rule_parts[-1]
    return pattern_src, template_expr



_SYNTAX_RULES_PATTERNS = [
    MATCH(
        CALLEDBY("called_by"),
        SYMBOL("name"),
        BIND("literals"),
        _RULE_ROWS),
]


@builtin("compile/syntax-rules")
@special("syntax-rules", patterns=_SYNTAX_RULES_PATTERNS,
         unpack="kwargs")
def special_compile_syntax_rules(compiler, called_by, name, literals, rules):
    """
    Compile (compile/syntax-rules NAME LITERALS RULES...).

    Each rule's pattern is parsed here and lowered to a matcher
    function, a lambda of this module whose externs close over the
    module's bindings; the form lowers to a call of ``build-syntax``
    with, per rule, that function, its repeat variables, the quoted
    pattern and the quoted template. ``LITERALS`` is the literals list
    form from the source; the macro name is not a literal. The head of
    each pattern lowers to a CALLEDBY capture under its own name,
    binding the symbol the macro was invoked as, so a template may use
    it. The built
    transformer is the value of the expression; use
    ``(compile/define NAME ...)`` to bind it.
    """

    namesym = name.datum
    literals_expr = literals.datum

    rows = []
    for res in rules:
        raw_rule = res["rule"].datum
        pattern_src, template_expr = _syntax_rules_row_pattern_and_template(
            raw_rule)
        pattern = rules_rule_pattern(pattern_src, literals_expr, raw_rule)
        lowered = lower_rule(pattern, pattern_src)
        template_expr = name_template_variables(template_expr, lowered[3])
        check_template_ellipses(template_expr, lowered[3])
        rows.append((
            pattern, pattern_src, lowered, quoted(template_expr)))

    return emit_build(compiler, called_by, "build-syntax", str(namesym), rows)


_BARE_SYNTAX_PATTERNS = [
    MATCH(
        CALLEDBY("called_by"),
        SYMBOL("name"),
        SYMBOL("slot"),
        VALUE("template")),
]


@builtin("compile/bare-syntax")
@special("bare-syntax", patterns=_BARE_SYNTAX_PATTERNS,
         unpack="kwargs")
def special_compile_bare_syntax(compiler, called_by, name, slot, template):
    """
    Compile (compile/bare-syntax NAME SLOT TEMPLATE).

    A bare arm expands the syntax name where it appears as a lone atom
    rather than at the head of a call form. ``SLOT`` names the called-by
    capture, the only binding ``TEMPLATE`` may refer to.

    Lowers to a call of ``build-bare-syntax`` with the slot name and the
    quoted template. The result is a ``Syntax`` carrying only that arm;
    use ``(compile/define NAME ...)`` to bind it, or ``extend-syntax``
    to attach it to an existing syntax.
    """

    depths = {symbol(str(slot.datum)): 0}
    template_expr = name_template_variables(template.datum, depths)
    check_template_ellipses(template_expr, depths)
    frag = begin_build(compiler, called_by, str(name.datum))
    frag.instruction(OpCode.CONST, str(slot.datum))
    frag.merge(compiler.full_compile(quoted(template_expr)))
    return end_build(frag, "build-bare-syntax", 4)


@builtin("compile/macro-rules")
@special("macro-rules", patterns=_SYNTAX_RULES_PATTERNS,
         unpack="kwargs")
def special_compile_macro_rules(compiler, called_by, name, literals, rules):
    """
    Compile (compile/macro-rules NAME LITERALS RULES...).

    Rules are ``(PATTERN BODY...)``; the patterns are parsed here and
    lowered to matcher functions of this module. Lowers to a call of
    ``build-macro`` with, per rule, the function, its repeat variables,
    the quoted pattern and ``(lambda FORMALS . BODY)``, the formals
    being the pattern's variables. The built transformer is the value of the
    expression; use ``(compile/define NAME ...)`` to bind it.
    """

    namesym = name.datum
    literals_expr = literals.datum
    raw_rules = [res["rule"].datum for res in rules]

    rows = []
    for pattern, pattern_src, formals, body_forms in parse_macro_rules_rows(
            literals_expr, raw_rules):
        rows.append((
            pattern, pattern_src, lower_rule(pattern, pattern_src),
            cons(symbol("lambda"),
                 build_proper(*slot_formals(str(v) for v in formals)),
                 body_forms)))

    return emit_build(compiler, called_by, "build-macro", str(namesym), rows)


_SYNTAX_MATCH_PATTERNS = [
    MATCH(CALLEDBY("called_by"), SYMBOL("name"), _RULE_ROWS),
]


@builtin("compile/syntax-match")
@special("syntax-match", patterns=_SYNTAX_MATCH_PATTERNS,
         unpack="kwargs")
def special_compile_syntax_match(compiler, called_by, name, rules):
    """
    Compile (compile/syntax-match NAME RULE ...).

    Rule rows are ``(PATTERN TEMPLATE)``; each pattern is lowered here
    through :func:`koskari.matcher.parse_explicit_rule_pattern` to a
    matcher function of this module. Lowers to a call of
    ``build-syntax`` with, per rule, the function, its repeat variables,
    the quoted pattern and the quoted template. The built transformer is
    the value of the expression; use ``(compile/define NAME ...)`` to
    bind it.
    """

    namesym = name.datum
    rows = []
    for res in rules:
        raw_rule = res["rule"].datum
        pattern_src, template_expr = _syntax_rules_row_pattern_and_template(
            raw_rule)
        pattern = match_rule_pattern(pattern_src, namesym)
        lowered = lower_rule(pattern, pattern_src)
        template_expr = name_template_variables(template_expr, lowered[3])
        check_template_ellipses(template_expr, lowered[3])
        rows.append((
            pattern, pattern_src, lowered, quoted(template_expr)))

    return emit_build(compiler, called_by, "build-syntax", str(namesym), rows)


_MACRO_MATCH_PATTERNS = [
    MATCH(CALLEDBY("called_by"), SYMBOL("name"), _MATCH_RULE_ROWS),
]


@builtin("compile/macro-match")
@special("macro-match", patterns=_MACRO_MATCH_PATTERNS,
         unpack="kwargs")
def special_compile_macro_match(compiler, called_by, name, rules):
    """
    Compile (compile/macro-match NAME RULE ...).

    Rule rows are ``(PATTERN BODY...)``; each pattern is lowered here
    through :func:`koskari.matcher.parse_explicit_rule_pattern` to a
    matcher function of this module, and its slot order gives the
    generated formals. Lowers to a call of ``build-macro`` with, per
    rule, the function, its repeat variables, the quoted pattern and
    ``(lambda FORMALS . BODY)``. The built transformer is the value of
    the expression; use ``(compile/define NAME ...)`` to bind it.
    """

    namesym = name.datum
    rows = []
    for sub_res in rules:
        pattern_src = sub_res["pattern"].datum
        body_src = sub_res["body"].datum
        pattern = match_rule_pattern(pattern_src, namesym)
        lowered = lower_rule(pattern, pattern_src)
        rows.append((
            pattern, pattern_src, lowered,
            cons(symbol("lambda"), build_proper(*slot_formals(lowered[0])),
                 body_src)))

    return emit_build(compiler, called_by, "build-macro", str(namesym), rows)


_SPECIAL_RULES_PATTERNS = [
    MATCH(
        CALLEDBY("called_by"),
        SYMBOL("name"),
        BIND("literals"),
        _SPECIAL_RULE_ROWS),
]


@builtin("compile/special-rules")
@special("special-rules", patterns=_SPECIAL_RULES_PATTERNS,
         unpack="kwargs")
def special_compile_special_rules(compiler, called_by, name, literals, rules):
    """
    Compile (compile/special-rules NAME LITERALS RULES...).

    Each rule pattern column is ``(compiler-formal pattern)``: the first
    subform names the compiler parameter (any symbol), the second is
    the nested RULE pattern, lowered here with
    :func:`rules_rule_pattern` to a matcher function of this
    module. Lowers to a call of ``build-special`` with, per rule, the
    function, its repeat variables, the quoted pattern and
    ``(lambda ...)``. The macro name is not a literal: the inner
    pattern's head is a formal of the arm bound to the symbol the
    special was invoked as. The built transformer is the value of the
    expression; use ``(compile/define NAME ...)`` to bind it.
    """

    namesym = name.datum
    literals_expr = literals.datum

    rows = []
    for res in rules:
        compiler_formal = res["compiler"].datum
        inner = res["pattern"].datum
        body_forms = res["body"].datum
        variables = {}
        pattern = rules_rule_pattern(inner, literals_expr, inner, variables)
        rows.append((
            pattern, inner, lower_rule(pattern, inner),
            cons(symbol("lambda"),
                 build_proper(
                     compiler_formal,
                     *slot_formals(str(v) for v in variables.values())),
                 body_forms)))

    return emit_build(
        compiler, called_by, "build-special", str(namesym), rows)


_SPECIAL_MATCH_PATTERNS = [
    MATCH(CALLEDBY("called_by"), SYMBOL("name"), _SPECIAL_RULE_ROWS),
]


@builtin("compile/special-match")
@special("special-match", patterns=_SPECIAL_MATCH_PATTERNS,
         unpack="kwargs")
def special_compile_special_match(compiler, called_by, name, rules):
    """
    Compile (compile/special-match NAME RULE ...).

    Each rule pattern column is ``(compiler-formal pattern)``: the first
    subform names the compiler parameter (any symbol), the second is
    the nested MATCH pattern for parse_explicit_rule_pattern, lowered
    here to a matcher function of this module. Lowers to a call of
    ``build-special`` with, per rule, the function, its repeat
    variables, the quoted pattern and ``(lambda ...)``, as
    ``compile/macro-match`` does. The built transformer is the value of
    the expression; use ``(compile/define NAME ...)`` to bind it.
    """

    namesym = name.datum
    rows = []
    for res in rules:
        compiler_formal = res["compiler"].datum
        inner = res["pattern"].datum
        body_src = res["body"].datum
        if is_symbol(inner):
            inner = cons(cons(symbol("REST"), inner, nil), nil)
        pattern = match_rule_pattern(inner, namesym)
        lowered = lower_rule(pattern, inner)
        rows.append((
            pattern, inner, lowered,
            cons(symbol("lambda"),
                 build_proper(compiler_formal, *slot_formals(lowered[0])),
                 body_src)))

    return emit_build(
        compiler, called_by, "build-special", str(namesym), rows)


def slot_formals(slot_names):
    """
    The formals a procedural arm takes for its captures: each slot
    once, in slot-table order, as a keyword formal defaulting to None.
    The formal is named by the slot's whole spelling, marks included,
    which is the name the matcher captures under and the symbol the
    arm's body reads. An explicit pattern's captures are sparse, so a
    slot behind TAIL or an unmatched ONEOF branch arrives as None, and
    a slot the table lists once per branch (BINDINGS) is one formal

    :param slot_names: the pattern's top-level slot names, from
        lower_rule
    :return: the formals list items, keyword and default alternating
    """

    out = []
    for name in dict.fromkeys(slot_names):
        out.append(keyword(name))
        out.append(None)
    return out


def rules_rule_pattern(
        pattern_src,
        literals_expr,
        source_ctx,
        variables=None):
    """
    The RULE-dialect pattern of one rule, lowered through
    parse_rule_pattern

    :param pattern_src: the rule's pattern datum
    :param literals_expr: the literals as the form wrote them: a list
        of symbols, or one symbol
    :param source_ctx: value recorded in the refusal's message
    :param variables: a dict that, when given, receives each pattern
        variable's name mapped to its source symbol, in the order the
        variables are bound
    :return: Pattern instance
    :raises SpecialError: when the pattern does not lower
    """

    try:
        return parse_rule_pattern(
            pattern_src, literals_expr, source_ctx, variables)
    except (TypeError, ValueError) as exc:
        raise SpecialError(f"invalid rule pattern: {exc}", pattern_src)


def match_rule_pattern(pattern_src, namesym):
    """
    The MATCH-dialect pattern of one rule. A head spelling the macro's
    own name lowers to a CALLEDBY capture under that name, a slot bound
    to the symbol the macro was invoked as, with the rest of the spine
    lowered cell by cell; any other pattern lowers whole through
    parse_explicit_rule_pattern

    :param pattern_src: the rule's pattern datum
    :param namesym: the macro's name symbol
    :return: Pattern instance
    :raises SpecialError: when a cell of the pattern does not lower
    """

    try:
        if is_pair(pattern_src) and not is_nil(pattern_src) \
           and is_proper(pattern_src):
            head, rest = pattern_src
            if is_symbol(head) and strip_mark(head) == strip_mark(namesym):
                specs = [CALLEDBY(str(head))]
                while not is_nil(rest):
                    cell, rest = rest
                    specs.append(
                        parse_explicit_rule_pattern(cell, pattern_src))
                return MATCH(*specs)

        return parse_explicit_rule_pattern(pattern_src)

    except (TypeError, ValueError) as exc:
        raise SpecialError(f"invalid rule pattern: {exc}", pattern_src)


def parse_macro_rules_rows(literals_expr, raw_rules):
    """
    Parse macro-rules literals and rules tail into matchers and body datums

    No ``lambda`` or ``build-macro`` source is emitted here; compile
    specials lower that from the returned rows. The macro name is not a
    literal: the pattern head lowers to a CALLEDBY capture under its own
    name, a formal of the arm bound to the symbol the macro was invoked
    as, the way syntax-rules binds it for a template.

    :param literals_expr: literals list expression (same position as in
        ``(macro-rules LITERALS RULE ...)``)
    :param raw_rules: the rule row datums, in source order
    :return: the rows, each ``(pattern_matcher, pattern_src,
        formals_tuple, list of body forms)``
    :raises SpecialError: when the rules are not valid macro-rules rows
    """

    rows = []
    for raw_rule in raw_rules:
        if not is_pair(raw_rule):
            raise SpecialError("invalid macro-rules rule", raw_rule)

        if not is_proper(raw_rule):
            raise SpecialError("macro-rules rule must be a proper list", raw_rule)

        pattern_src, body_forms = raw_rule
        if not body_forms:
            raise SpecialError("macro-rules rule requires a body", raw_rule)

        variables = {}
        pattern = rules_rule_pattern(
            pattern_src, literals_expr, raw_rule, variables)
        rows.append(
            (pattern, pattern_src, tuple(variables.values()), body_forms))

    return tuple(rows)


# The end.
