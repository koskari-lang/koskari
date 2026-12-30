# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.


"""
koskari.syntax

Syntax dispatch scaffolding

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


from abc import ABC, abstractmethod
from copy import copy
from functools import wraps
from typing import Any

from koskari.bootstrap import builtin
from koskari.compile.compiler import Compiled
from koskari.exceptions import SyntaxMatchError
from koskari.hygiene import expand_template_with_hygiene, finalize_expansion
from koskari.lib import (
    Datum, ModuleNamespace, cons, demand, demand_call, gensym, nil, symbol)
from koskari.matcher import (
    BIND, CALLEDBY, FORM, LITERAL, MATCH, REST, SAME, TEST_ANY,
    Pattern,
    check_pattern_arg, first_match, parse_explicit_rule_pattern,
    repeat_capture)
from koskari.layout import apply_layout
from koskari.types import (
    fill_position, get_position, is_nil, is_pair, is_proper, is_symbol,
    strip_mark, unpack)


__all__ = (
    "BareTransform",
    "MacroTransform",
    "SpecialTransform",
    "Syntax",
    "SyntaxTransform",
    "Transform",
    "build_bare_syntax",
    "build_macro",
    "build_special",
    "build_syntax",
    "parse_syntax_rules_pattern",
    "special",
)




class Syntax(Compiled):
    """
    Ordered dispatcher over ``Transform`` clauses (compiled form). Try order
    follows ``transforms`` tuple order; use ``__add__`` to prepend clauses

    A syntax may also carry one ``BareTransform`` in its ``bare`` slot,
    outside the ordered ``transforms``. That arm expands the syntax name
    when it appears as a lone atom rather than at the head of a call form

    :param name: the form's head as source writes it, without the
        compile/ prefix it is bound under
    :param transforms: ordered transforms tried on each expansion
    :param bare: lone-atom arm, or None
    """

    def __init__(self, name, transforms=(), bare=None):
        """
        :param name: symbol or str naming this syntax object
        :param transforms: iterable of ``Transform`` instances
        :param bare: ``BareTransform`` for lone-atom use, or None
        """

        self.name = name
        self.transforms = tuple(transforms)

        # instance-level, so a syntax without documentation reports none
        # rather than inheriting this class's own docstring
        self.__doc__ = None

        for t in self.transforms:
            if not isinstance(t, Transform):
                raise TypeError("Syntax transforms must be Transform instances,"
                                f" got {t!r}")

        if bare is not None and not isinstance(bare, BareTransform):
            raise TypeError("Syntax bare must be a BareTransform instance,"
                            f" got {bare!r}")

        self.bare = bare

        # each arm's matcher function, in try order, for FIRST_MATCH
        self.matchers = tuple(t.matcher for t in self.transforms)


    def __repr__(self):
        return f"<koskari syntax {self.name}>"


    @property
    def patterns(self):
        return tuple(t.pattern for t in self.transforms)


    def match_transformer(self, form):
        """
        Match ``form`` against each arm's matcher in order through
        FIRST_MATCH; the first that matches selects its arm

        :param form: special form pair spine
        :return: ``(transform, captures)`` where ``transform`` is the
            matching transform and ``captures`` its captures, or
            (None, None)
        """

        index, captures = first_match(form, self.matchers)
        if index < 0:
            return None, None
        return self.transforms[index], captures


    def compile_impl(self, compiler, source_obj):
        """
        Try each transform in order; the first arm whose pattern matches
        expands, and its result is returned as it is

        A non-pair source is a lone-atom use, which bypasses the matchers
        entirely and goes straight to the ``bare`` arm

        A bare-only syntax (no call arms at all) used in form position is
        an alias: the head expands through the bare arm and the tail rides
        along for recompilation. A syntax that has call arms never falls
        back to its bare arm -- a form no call arm matches is a malformed
        use, and the bare arm stands in for the lone atom, not for a call

        :param compiler: active compiler instance
        :param source_obj: full special form being compiled
        :raises SyntaxMatchError: when no arm matches
        :return: compile product from the winning transform
        """

        if not is_pair(source_obj):
            # compile_symbol only routes here through find_bare_compiled,
            # handing the atom in a Datum carrying the caller-threaded
            # position; a missing bare arm means the expansion was
            # invoked directly
            pos = None
            sym = source_obj
            if isinstance(sym, Datum):
                pos = sym.position
                sym = sym.datum
            if self.bare is None:
                raise SyntaxMatchError(
                    "syntax has no bare form",
                    sym,
                    syntax=self,
                    patterns=self.patterns,
                )
            return self.bare.expand_bare(compiler, sym, pos)

        if self.bare is not None and not self.transforms:
            # bare-only: alias semantics, decided up front -- there are
            # no call arms, so there is nothing to consult the matchers
            # about
            head, tail = source_obj
            expansion = self.bare.expand_bare(
                compiler, head, get_position(source_obj))
            reemitted = cons(expansion, tail)
            fill_position(reemitted, get_position(source_obj))
            return reemitted

        tf, captures = self.match_transformer(source_obj)
        if tf is None:
            raise SyntaxMatchError(
                "no matching syntax rule",
                source_obj,
                syntax=self,
                patterns=tuple(t.pattern for t in self.transforms),
            )

        expansion = tf.handle_expand(compiler, source_obj, captures)
        if is_pair(expansion):
            # a template arm builds its output with no position; the
            # form it expands names the line, as for the bare path
            fill_position(expansion, get_position(source_obj))
        return expansion


    def __add__(self, other):
        """
        Return a new ``Syntax`` with ``other``'s transforms prepended before
        ``self``'s (``other`` is tried first at expansion time)

        A syntax carries at most one bare arm, so the bare slot is an
        either-or rather than a merge: ``other``'s wins when it has one,
        otherwise ``self``'s carries forward

        Documentation accumulates instead: ``self``'s text carries forward
        and ``other``'s is appended after it, so extending a documented
        syntax keeps the original text and lets the extension describe what
        it adds

        :param other: ``Transform`` or ``Syntax``
        :rtype: Syntax
        """

        bare = self.bare
        other_doc = None

        if isinstance(other, BareTransform):
            new_transforms = self.transforms
            bare = other
        elif isinstance(other, Transform):
            new_transforms = (other,) + self.transforms
        elif isinstance(other, Syntax):
            new_transforms = other.transforms + self.transforms
            other_doc = other.__doc__
            if other.bare is not None:
                bare = other.bare
        else:
            return NotImplemented

        syn = Syntax(self.name, new_transforms, bare)
        syn.__doc__ = _join_docs(self.__doc__, other_doc)
        return syn


    def append_doc(self, doc):
        """
        Append an extension's documentation to what this syntax already
        carries. Used by ``extend-syntax`` so an extension describes what
        it adds rather than replacing the original text

        :param doc: documentation text contributed by the extension
        :return: self
        """

        self.__doc__ = _join_docs(self.__doc__, doc)
        return self


    def without_origin(self):
        """
        A copy of this syntax whose arms record no origin on what they
        write. A transformer let-syntax makes is a rewriting rule for
        one form, and the names its templates write mean what they
        mean where they land in that form

        :rtype: Syntax
        """

        bare = self.bare
        if bare is not None:
            bare = bare.without_origin()

        syn = Syntax(
            self.name, [t.without_origin() for t in self.transforms], bare)
        syn.__doc__ = self.__doc__
        return syn


class Transform(ABC):
    """
    One clause of a ``Syntax`` dispatcher: its ``matcher`` function,
    and ``try_expand`` through it
    """

    pattern: Any
    matcher: Any


    # the name of the module that defined the arm, recorded on the
    # symbols its expansions introduce; None for one built from Python
    origin = None


    def __init__(
            self,
            pattern,
            matcher=None,
            repeat_variables=None,
            origin=None):
        """
        :param pattern: matcher pattern tree, built here when no
            matcher is given; with a matcher, the pattern's source form,
            kept for help text and errors
        :param matcher: the matcher function a module compiled from the
            pattern
        :param repeat_variables: the variables each anonymous repeat
            slot binds, when the pattern is a form and cannot say
        :param origin: the name of the defining module, or None
        """

        if matcher is None:
            if not isinstance(pattern, Pattern):
                raise TypeError(
                    "Transform pattern must be a matcher pattern,"
                    f" got {type(pattern)}")
            matcher = pattern.build()
            if repeat_variables is None:
                repeat_variables = _repeat_variables(pattern)

        self.pattern = pattern
        self.matcher = matcher
        self.repeat_variables = repeat_variables or {}
        self.origin = origin


    def without_origin(self):
        """
        A copy of this arm with no origin

        :rtype: Transform
        """

        other = copy(self)
        other.origin = None
        return other


    def try_expand(self, compiler, source_obj):
        """
        Try this arm on ``source_obj``; return compile result or ``None``

        :param compiler: active compiler instance
        :param source_obj: full special form as a proper list (pair spine)
        :return: fragment or form for ``compile_special``, or ``None`` when the
            pattern does not match
        """

        captures = demand(self.matcher)(source_obj)
        if captures is None:
            return None
        return self.handle_expand(compiler, source_obj, captures)


    @abstractmethod
    def handle_expand(self, compiler, source, captures):
        """
        When the pattern matches, handle the expansion.
        """

        ...


class SyntaxTransform(Transform):
    """
    Template arm: template expansion with a fresh mark, then finalize
    """

    def __init__(
            self,
            pattern,
            template,
            pattern_src=nil,
            matcher=None,
            repeat_variables=None,
            origin=None):
        """
        :param pattern: matcher pattern tree, or its source form with
            a matcher
        :param template: syntax-rules template form (often contains pattern vars)
        :param pattern_src: original RULE or MATCH pattern datum for errors
        :param matcher: the matcher function a module compiled from
            the pattern
        :param repeat_variables: see Transform
        :param origin: see Transform
        """

        super().__init__(pattern, matcher, repeat_variables, origin)

        self.template = template
        self.pattern_src = pattern_src


    def handle_expand(self, compiler, source, captures):
        """
        expand ``template`` with the captures

        :param compiler: active compiler
        :param source: full special form (proper list spine)
        :param captures: the captures of ``self.matcher``
        :return: expanded form after finalize
        """

        bindings = _captures_to_bindings(captures)
        bindings = _promote_repeat_frame_bindings(
            bindings, repeat_variables=self.repeat_variables)

        mark = gensym.next_mark()
        subst = expand_template_with_hygiene(
            self.template, bindings, mark,
            origin=self.origin, marked=compiler.marked_in(mark))

        return _finalize_macro_output(compiler, subst)


class BareTransform(SyntaxTransform):
    """
    Bare arm: template expansion for the syntax name used as a lone atom
    rather than at the head of a call form. The called-by symbol is the only
    capture, bound to ``slot``, so the arm has no pattern and no matcher
    """

    def __init__(self, slot, template, origin=None):
        """
        :param slot: symbol or str naming the called-by capture
        :param template: template form expanded with that single capture
        :param origin: see Transform
        """

        self.slot = str(slot)
        self.pattern = None
        self.matcher = None
        self.repeat_variables = {}
        self.origin = origin
        self.template = template
        self.pattern_src = nil


    def expand_bare(self, compiler, sym, position=None):
        """
        Expand ``template`` with ``sym`` bound to the called-by slot

        The capture carries the caller-threaded enclosing position: the
        atom itself is interned and positionless, so the enclosing form's
        position is the best available location for diagnostics

        :param compiler: active compiler instance
        :param sym: lone atom that triggered this expansion
        :param position: enclosing source position threaded by the caller
        :return: expanded form after finalize
        """

        expansion = self.handle_expand(
            compiler, sym, {self.slot: Datum(sym, position)})
        if position and is_pair(expansion):
            fill_position(expansion, position)
        return expansion


class MacroTransform(Transform):
    """
    Procedural arm: invoke handler, then mark and finalize its output
    """

    def __init__(
            self,
            pattern,
            handler,
            matcher=None,
            repeat_variables=None,
            origin=None):
        """
        :param pattern: matcher pattern tree, or its source form with
            a matcher
        :param handler:
            ``(compiler, **captures)`` procedure returning expanded form;
            ``captures`` are the string-keyed match slots
        :param matcher: the matcher function a module compiled from
            the pattern
        :param repeat_variables: see Transform
        :param origin: see Transform
        """

        if not callable(handler):
            raise TypeError("MacroTransform handler must be callable,"
                            f" got {handler!r}")

        super().__init__(pattern, matcher, repeat_variables, origin)
        self.handler = handler


    def handle_expand(self, compiler, source, captures):
        """
        Run handler, then mark and finalize the result

        :param compiler: active compiler
        :param source: full special form (proper list spine)
        :param captures: the captures of ``self.matcher``
        :return: expanded form after finalize
        """

        expanded = self.handler(
            compiler, **_captures_for_procedure(
                captures, self.repeat_variables))
        return _finalize_macro_output(
            compiler, expanded, gensym.next_mark(), self.origin)


class SpecialTransform(Transform):
    """
    Special arm: handler return is the compile result (no marking)
    """

    def __init__(
            self,
            pattern,
            handler,
            matcher=None,
            repeat_variables=None,
            origin=None):
        """
        :param pattern: matcher pattern tree, or its source form with
            a matcher
        :param handler:
            ``(compiler, source_obj, captures)`` procedure; use
            :func:`special` if you need other calling conventions
        :param matcher: the matcher function a module compiled from
            the pattern
        :param repeat_variables: see Transform
        :param origin: see Transform
        """

        if not callable(handler):
            raise TypeError("SpecialTransform handler must be callable,"
                            f" got {handler!r}")

        super().__init__(pattern, matcher, repeat_variables, origin)
        self.handler = handler


    def handle_expand(self, compiler, source, captures):
        """
        Return handler result unchanged

        :param compiler: active compiler
        :param source: full special form (proper list spine)
        :param captures: the captures of ``self.matcher``
        :return: compile product from the handler
        """

        return self.handler(compiler, source, captures)


def _join_docs(base, extra):
    """
    Combine a syntax's documentation with an extension's, base text first
    and separated by a blank line. Either side may be absent, and an
    extension repeating the text it already carries adds nothing

    :param base: existing documentation, or None
    :param extra: documentation contributed by the extension, or None
    :return: combined documentation, or None when neither side has any
    """

    if not base:
        return extra
    if not extra or extra == base:
        return base
    return f"{base}\n\n{extra}"


def _captures_to_bindings(captures):
    """
    Map string capture keys to koskari symbols for template expansion.

    Values are the matcher's captures (often ``Datum``-wrapped); they are
    stored unchanged so :func:`koskari.hygiene.expand_template_with_hygiene`
    peels at use sites. Macro handlers receive the same ``Datum``-bearing
    captures unchanged from the matcher.
    """

    return {symbol(k): v for k, v in captures.items()}


def _repeat_frames(value):
    """
    The per-iteration frame dicts a ``repeat_capture`` value holds, or None
    when the value is not that shape

    A Datum at the binding root is never the frame vector; that structure is
    always a bare, non-empty list of dicts. A Datum here is one wrapped cell
    (often a pair spine for REST or a leaf for BIND), and a flat list of
    anything else came from elsewhere
    """

    if isinstance(value, Datum):
        return None
    if not (value and isinstance(value, list)):
        return None
    if not all(isinstance(fr, dict) for fr in value):
        return None
    return value


# the anonymous slot a pair sub-pattern under an ellipsis captures into;
# its frames are promoted onto the pair's own variables, and the slot
# itself is never a template name or a procedure formal
_REPEAT_SLOT_PREFIX = "_repeat"


def _is_repeat_slot(key):
    return str(key).startswith(_REPEAT_SLOT_PREFIX + "#")


def _repeat_variables(pattern):
    """
    The variables each anonymous repeat slot of a lowered RULE pattern
    binds; empty for a pattern of the MATCH dialect, which makes no
    such slots
    """

    if isinstance(pattern, RulePattern):
        return pattern.repeat_variables
    return {}


def _captures_for_procedure(captures, repeat_variables):
    """
    The keyword arguments a procedural arm's lambda takes from a match:
    repeat frames promoted onto the pattern's variables, as the template
    arm sees them, with the anonymous repeat slots dropped since they
    are not formals

    :param repeat_variables: the variables each anonymous repeat slot
        binds, from the lowered pattern, so a slot matched zero times
        still yields each of its variables as an empty list
    """

    bindings = _promote_repeat_frame_bindings(
        _captures_to_bindings(captures), named=False,
        repeat_variables=repeat_variables)
    return {str(k): v for k, v in bindings.items()
            if not _is_repeat_slot(k)}


def _promote_repeat_frame_bindings(
        bindings,
        named=True,
        repeat_variables=None):
    """
    For each ``repeat_capture`` value (bare list of per-iteration dicts),
    copy slot columns onto template keys.

    Each frame is promoted first, so a pair sub-pattern under a further
    ellipsis, which the matcher captured as a nested frame vector inside
    the frame, becomes named columns of that frame before the frames are
    transposed. A variable under N ellipses then sits N lists deep, the
    shape template ellipsis indexing peels one level at a time.

    Keys already present in ``bindings`` are left alone so outer captures and
    the first promoted column win when names collide.

    :param named: promote a REPEAT the pattern named as well as the
        anonymous slots the rule dialect makes; a procedural arm passes
        False, since a named REPEAT is a formal whose value is its frames
    :param repeat_variables: the variables each anonymous slot binds,
        from the lowered pattern; a slot matched zero times has no
        frames to read them from, so it contributes an empty column for
        each. None promotes from the frames alone
    """

    out = dict(bindings)
    for k, v in bindings.items():
        if repeat_variables and _is_repeat_slot(k) \
           and isinstance(v, list) and not v:
            for name in repeat_variables.get(str(k), ()):
                out.setdefault(symbol(name), [])
            continue

        frames = _repeat_frames(v)
        if frames is None:
            continue
        if not named and not _is_repeat_slot(k):
            continue

        frames = [_promote_repeat_frame_bindings(fr, named, repeat_variables)
                  for fr in frames]

        # each frame maps slot names to one iteration's captures (often
        # Datum-wrapped); transpose into parallel lists for template
        # ellipsis indexing
        slot_keys = set()
        for fr in frames:
            slot_keys.update(fr.keys())
        for sk in slot_keys:
            sym = symbol(sk) if isinstance(sk, str) else sk
            if sym in out:
                continue
            col = []
            for fr in frames:
                if sk not in fr:
                    col = None
                    break
                col.append(fr[sk])
            if col is None:
                continue
            out[sym] = col
    return out


def _finalize_macro_output(compiler, form, mark=None, origin=None):
    """
    Apply layout to ``form``, mark a procedural arm's output when
    ``mark`` is given, with ``origin`` as the module that wrote it, and
    peel the ``Datum`` boxes. None is a form like any other: an
    expansion to None compiles to the constant None
    """

    form = apply_layout(form, vars(compiler.module))
    marked = None if mark is None else compiler.marked_in(mark)
    return finalize_expansion(form, mark, origin, marked)


def _normalize_special_patterns(patterns):
    """
    Accept one ``Pattern`` or an iterable of patterns for ordered disjunction
    """

    if isinstance(patterns, (list, tuple)):
        out = tuple(patterns)
    else:
        out = (patterns,)
    for i, p in enumerate(out):
        check_pattern_arg(p, f"special patterns[{i}]")
    return out


def special(form_symbol, *, patterns, unpack=None):
    """
    Build a ``Syntax`` dispatcher whose arms are ``SpecialTransform`` instances
    wrapping the decorated function. ``unpack`` selects one of three fixed
    invoke shapes at decoration time (no per-call unpack dispatch)

    :param form_symbol: the form's head as source writes it, without
        the compile/ prefix it is bound under
    :param patterns: one ``matcher.Pattern`` or an iterable (try-order)
    :param unpack: only for this decorator: ``None`` (receive
        ``compiler, source_obj``), ``match`` (receive
        ``compiler, captures_dict``), or ``kwargs`` (captures merged after
        ``compiler``). For ``match`` and ``kwargs``, ``captures_dict``
        includes only slots the matcher bound; values are matcher outputs
        (``Datum`` wrappers may be present). Not available on ``build_*``
        rule rows.
    """

    if unpack not in (None, "match", "kwargs"):
        raise ValueError(
            f"unpack must be None, 'match', or 'kwargs', got {unpack!r}")

    def deco(fn):
        """
        :param fn: Python handler implementing this special form
        :rtype: Syntax
        """

        if not callable(fn):
            raise TypeError("special decorator requires a callable,"
                            f" got {fn!r}")

        plist = _normalize_special_patterns(patterns)
        if unpack is None:
            def wrapped(compiler, source_obj, captures):
                return fn(compiler, source_obj)

        elif unpack == "match":
            def wrapped(compiler, source_obj, captures):
                return fn(compiler, captures)

        elif unpack == "kwargs":
            def wrapped(compiler, source_obj, captures):
                return fn(compiler, **captures)

        else:
            raise ValueError(f"internal: bad unpack {unpack!r}")

        transforms = [SpecialTransform(p, wrapped) for p in plist]
        syn = Syntax(form_symbol, transforms)
        doc = fn.__doc__
        if doc:
            syn.__doc__ = doc
        return syn

    return deco


class RulePattern(MATCH):
    """
    The lowered form of a RULE-dialect pattern: a MATCH spine that also
    records, for each anonymous repeat slot a pair sub-pattern under an
    ellipsis captures into, the variables that sub-pattern binds. A
    match carries those names in the slot's frames, so a slot matched
    zero times has no frames to read them from
    """

    def __init__(self, *children, repeat_variables=None):
        """
        :param children: the spine's patterns
        :param repeat_variables: anonymous slot name to the list of
            variable names its sub-pattern binds
        """

        super().__init__(*children)
        self.repeat_variables = dict(repeat_variables or {})


def parse_syntax_rules_pattern(
        pattern_expr,
        literals,
        source_ctx,
        variables=None):
    """
    Lower a syntax-rules RULE pattern (cons tree) to a ``matcher.Pattern``.

    RULE dialect only; does not implement the MATCH dialect's registry heads.
    :func:`parse_rule_pattern` calls this when lowering pattern source.

    :param pattern_expr: koskari pattern datum
    :param literals: set, frozenset, list, or tuple of literal symbols
    :param source_ctx: value recorded in error messages
    :param variables: a dict that, when given, receives each pattern
        variable's name mapped to its source symbol, in the order the
        variables are bound
    :rtype: Pattern
    """

    # a literal is named and matched by its bare spelling
    literals = frozenset(strip_mark(lit) for lit in literals)

    if variables is None:
        variables = {}

    if pattern_expr is Ellipsis:
        raise TypeError(
            f"invalid ellipsis placement in pattern: {pattern_expr!r}"
            f" (context {source_ctx!r})"
        )

    if is_symbol(pattern_expr):
        bare = strip_mark(pattern_expr)
        if bare in literals:
            return MATCH(LITERAL(bare))
        variables[str(pattern_expr)] = pattern_expr
        return RulePattern(REST(str(pattern_expr)))

    if not is_pair(pattern_expr):
        return MATCH(LITERAL(pattern_expr))

    items, tail = _spine_items(pattern_expr)
    owners = {}
    scope = object()
    specs = []

    # the head is the symbol the macro was invoked as: a CALLEDBY
    # capture under the pattern's own name for it, so a template can
    # use the invoked name; a literal head, as macro-rules and
    # special-rules write, lowers as a literal like any element
    head = items[0] if items else None
    if (is_symbol(head) and strip_mark(head) not in literals
            and not (len(items) > 1 and items[1] is Ellipsis)):
        name = str(head)
        owners[name] = scope
        variables[name] = head
        specs.append(CALLEDBY(name))
        items = items[1:]

    specs.extend(_syntax_pattern_specs(
        items, literals, source_ctx, owners, variables, scope, tail))

    # a pair sub-pattern's scope is its slot name, so the slot's
    # variables are the names that scope owns, the ones its own
    # ellipses and dotted tail bind included
    repeat_variables = {}
    for name, owner in owners.items():
        if isinstance(owner, RepeatOwner):
            owner = owner.scope
        if isinstance(owner, str):
            repeat_variables.setdefault(owner, []).append(name)
    return RulePattern(*specs, repeat_variables=repeat_variables)


def parse_match_pattern(form, source_ctx=None):
    """
    Parse a match style pattern to a Pattern.
    """

    return parse_explicit_rule_pattern(form, source_ctx)


def parse_rule_pattern(
        pattern_expr,
        literals,
        source_ctx=None,
        variables=None):
    """
    Parse a syntax-rules style pattern and literals list to a Pattern.

    :param pattern_expr: koskari pattern datum
    :param literals: the literals as a rule form writes them: a list
        of symbols, or one symbol
    :param source_ctx: value recorded in error messages
    :param variables: see parse_syntax_rules_pattern
    """

    if not literals:
        lit = frozenset()
    elif isinstance(literals, (set, frozenset, list, tuple)):
        lit = frozenset(literals)
    elif is_pair(literals) and is_proper(literals):
        lit = frozenset(unpack(literals))
    else:
        lit = frozenset((literals,))

    return parse_syntax_rules_pattern(
        pattern_expr, lit, source_ctx, variables)


class RepeatOwner(object):
    """
    The owner recorded for a variable bound by ``x ...`` or a dotted
    tail: a sequence of captures, which no later binding of the name
    can be the same as. It carries the scope the binding sits in, so
    a variable under a pair sub-pattern's slot is still one of that
    slot's variables
    """

    __slots__ = ('scope',)

    def __init__(self, scope):
        self.scope = scope


def claim_repeat_variable(sym, owners, variables, source_ctx, scope):
    """
    Record a variable bound by an ellipsis or a dotted tail in the
    given scope; a name already bound anywhere in the pattern is
    refused
    """

    name = str(sym)
    if name in owners:
        raise ValueError(
            f"pattern variable {name!r} is already bound at another"
            f" ellipsis depth (context {source_ctx!r})")
    owners[name] = RepeatOwner(scope)
    variables[name] = sym


def _syntax_elem_pattern(
        pat, literals, source_ctx, owners, variables, scope, path=()):
    """
    The matcher spec for one pattern element

    :param owners: pattern-wide map from each bound variable name to
        the scope that bound it: the top level's token, the slot name
        of one pair sub-pattern under an ellipsis, or a RepeatOwner
        over one of those for an ellipsis or dotted-tail variable
    :param variables: pattern-wide map from each bound variable name
        to its source symbol, in the order the variables are bound
    :param scope: the token of the scope being parsed
    :param path: the element's position in the pattern, the index of
        each element on the way down from the top level spine
    :raises ValueError: when a variable is bound in two scopes, where
        the second occurrence is a sequence or another iteration's
        value and equality has no meaning
    """

    if pat is Ellipsis:
        raise ValueError(
            f"invalid ellipsis placement in pattern: {pat!r}"
            f" (context {source_ctx!r})"
        )

    if is_symbol(pat):
        # a literal matches by its bare spelling; a pattern variable a
        # template introduced keeps its mark in its slot name, so the
        # marked template reference finds it and a bare use-site symbol
        # does not
        bare = strip_mark(pat)
        if bare in literals:
            return LITERAL(bare)
        name = str(pat)
        owner = owners.get(name)
        if owner is scope:
            # a repeat within one scope is an equality test
            return SAME(name)
        if owner is not None:
            raise ValueError(
                f"pattern variable {name!r} is already bound at another"
                f" ellipsis depth (context {source_ctx!r})")
        owners[name] = scope
        variables[name] = pat
        return BIND(name)

    if not is_pair(pat):
        # a keyword or other atom literal matches by its bare spelling
        return LITERAL(pat)

    items, tail = _spine_items(pat)
    return FORM(MATCH(*_syntax_pattern_specs(
        items, literals, source_ctx, owners, variables, scope, tail,
        path)))


def _spine_items(pattern):
    """
    The elements of a pattern spine and its terminator: None for a
    proper list, otherwise the datum after the dot

    :param pattern: a pair
    :return: (items, tail)
    """

    items = []
    cell = pattern
    while is_pair(cell) and not is_nil(cell):
        items.append(cell.car)
        cell = cell.cdr
    return items, (None if is_nil(cell) else cell)


def _syntax_pattern_specs(
        p_items,
        literals,
        source_ctx,
        owners,
        variables,
        scope,
        tail=None,
        path=()):
    """
    The matcher specs for a pattern spine's elements, and for its dotted
    tail when it has one: a tail symbol that is not a literal binds the
    remaining elements as a list, the REST a bare symbol pattern or a
    leading ``x ...`` lowers to; any other tail is refused

    :param owners: pattern-wide variable ownership, see
        _syntax_elem_pattern
    :param variables: the bound variables' source symbols, see
        _syntax_elem_pattern
    :param scope: the token of the scope this spine is in; a pair
        sub-pattern under an ellipsis opens a scope of its own
    :param tail: the datum after the dot, or None for a proper spine
    :param path: the spine's position in the pattern, see
        _syntax_elem_pattern
    :raises ValueError: when the dotted tail is not a pattern variable,
        or a variable is bound in two scopes
    """

    specs = []
    i = 0
    while i < len(p_items):
        if i + 1 < len(p_items) and p_items[i + 1] is Ellipsis:
            pat = p_items[i]
            if is_symbol(pat) and strip_mark(pat) not in literals:
                name = str(pat)
                claim_repeat_variable(
                    pat, owners, variables, source_ctx, scope)
                if i + 2 < len(p_items):
                    specs.append(REST(name))
                else:
                    specs.append(repeat_capture(name, TEST_ANY()))
            else:
                # the slot's name is its position, since it reaches a
                # names constant
                slot = _REPEAT_SLOT_PREFIX + "#" + ".".join(
                    str(index) for index in path + (i,))
                inner = _syntax_elem_pattern(
                    pat, literals, source_ctx, owners, variables, slot,
                    path + (i,))
                specs.append(repeat_capture(slot, inner))
            i += 2
            continue

        specs.append(_syntax_elem_pattern(
            p_items[i], literals, source_ctx, owners, variables, scope,
            path + (i,)))
        i += 1

    if tail is not None:
        if not is_symbol(tail) or strip_mark(tail) in literals \
           or tail is Ellipsis:
            raise ValueError(
                f"dotted pattern tail must be a pattern variable, got"
                f" {tail!r} (context {source_ctx!r})")
        name = str(tail)
        claim_repeat_variable(tail, owners, variables, source_ctx, scope)
        specs.append(REST(name))

    return specs


def _wrap_macro_handler(raw):
    """
    Adapt a Koskari procedure to MacroTransform ``handle_expand`` calling convention
    """

    @wraps(raw)
    def handler(compiler, **captures):
        return demand_call(raw, **captures)

    return handler


def _wrap_special_handler(raw, repeat_variables):
    """
    Adapt a Koskari procedure to SpecialTransform ``handle_expand`` calling convention

    :param repeat_variables: the variables each anonymous repeat slot of
        the arm's pattern binds, see _captures_for_procedure
    """

    @wraps(raw)
    def handler(compiler, source_obj, captures):
        return demand_call(
            raw, compiler, **_captures_for_procedure(
                captures, repeat_variables))

    return handler


def _origin_of(ns):
    """
    The origin a builder records for a defining module's globals
    namespace: the module's name, or None when the code runs over a
    namespace that is no module's
    """

    return ns.name if isinstance(ns, ModuleNamespace) else None


@builtin('build-syntax')
def build_syntax(name, origin, *pattern_template_pairs):
    """
    Koskari runtime: ``(build-syntax NAME ORIGIN ROW ...)``, each
    row a matcher function, its repeat variables, its pattern source and
    a template datum, as ``compile/syntax-rules`` and
    ``compile/syntax-match`` emit. ORIGIN is the namespace of the module
    the form is written in
    """

    origin = _origin_of(origin)
    transforms = []
    for pat, tail, matcher, repeat_variables in build_rows(
            "build-syntax", pattern_template_pairs):
        transforms.append(SyntaxTransform(
            pat, tail, pattern_src=pat,
            matcher=matcher, repeat_variables=repeat_variables,
            origin=origin))

    return Syntax(name, transforms)


def build_rows(what, args):
    """
    The rows of a build call: ``(FUNCTION REPEATS PATTERN-SRC TAIL)``
    for a matcher function the defining module compiled, REPEATS being
    the repeat variables as pairs. Yields (pattern source, tail,
    matcher, repeat_variables)
    """

    i = 0
    n = len(args)
    while i < n:
        head = args[i]
        if i + 3 >= n:
            raise ValueError(
                f"{what} requires function, repeat variables, pattern and"
                " template")
        repeat_variables = {slot: list(names) for slot, names in args[i + 1]}
        yield args[i + 2], args[i + 3], head, repeat_variables
        i += 4


@builtin('build-bare-syntax')
def build_bare_syntax(name, origin, slot, template):
    """
    Koskari runtime: ``(build-bare-syntax NAME ORIGIN SLOT TMPL)``,
    producing a ``Syntax`` carrying only a bare arm. ``SLOT`` names the
    called-by capture that ``TMPL`` refers to. Combine with ``+`` to
    attach the arm to an existing syntax
    """

    return Syntax(
        name, (), BareTransform(
            slot, template, _origin_of(origin)))


@builtin('build-macro')
def build_macro(name, origin, *pattern_and_lambdas):
    """
    Koskari runtime: ``(build-macro NAME ORIGIN PAT LAMBDA ...)``
    """

    origin = _origin_of(origin)
    transforms = []
    for pat, fn, matcher, repeat_variables in build_rows(
            "build-macro", pattern_and_lambdas):
        transforms.append(MacroTransform(
            pat, _wrap_macro_handler(fn),
            matcher=matcher, repeat_variables=repeat_variables,
            origin=origin))

    return Syntax(name, transforms)


@builtin('build-special')
def build_special(name, origin, *pattern_and_lambdas):
    """
    Koskari runtime: ``(build-special NAME ORIGIN PAT LAMBDA ...)``
    """

    origin = _origin_of(origin)
    transforms = []
    for pat, fn, matcher, repeat_variables in build_rows(
            "build-special", pattern_and_lambdas):
        transforms.append(SpecialTransform(
            pat, _wrap_special_handler(fn, repeat_variables),
            matcher=matcher, repeat_variables=repeat_variables,
            origin=origin))

    return Syntax(name, transforms)


# The end.
