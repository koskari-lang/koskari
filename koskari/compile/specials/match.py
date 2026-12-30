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
koskari.compile.specials.match

The compile/match special: a subject matched against case patterns
lowered through the runtime case-pattern dialect, with a clause body
compiled per pattern and an optional else clause.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


from ...bootstrap import builtin
from ...exceptions import SpecialError
from ...hygiene import extern_atoms
from ...lib import OpCode, keyword, symbol
from ...matcher import (
    BODY, CALLEDBY, FORM, MATCH, VALUE, parse_case_pattern, repeat_capture)
from ...matcher.analysis import analyse, arm_gate
from ...matcher.emitter import lower_arm
from ...matcher.tables import TableBuilder
from ...syntax import special
from ...types import is_pair, strip_mark
from ..helpers import helper_begin


_keyword_else = keyword("else")
_keyword_when = keyword("when")
_keyword_unless = keyword("unless")

# the subject-less arm exists to carry its own diagnostic: a corpus
# record asserts the message, which a match failure would replace
_MATCH_PATTERNS = [
    MATCH(CALLEDBY("called_by")),
    MATCH(
        CALLEDBY("called_by"),
        VALUE("subject"),
        repeat_capture(
            "clauses", FORM(MATCH(VALUE("pattern"), BODY("body"))))),
]


@builtin("compile/match")
@special("match", patterns=_MATCH_PATTERNS, unpack="match")
def special_match(compiler, caps):
    """
    Compile (compile/match SUBJECT [[PATTERN] BODY...] ... [else: BODY...]).
    Evaluates SUBJECT once, then tries each arm's pattern in order. The
    first matching arm binds its captured names and runs its body, whose
    value is the result. An [else: BODY...] arm always matches; with no
    else and no match the form yields None. Each arm's pattern rides in
    its own delimiter list ahead of the body and is classified by the
    case-pattern dialect (see docs/guide/match-patterns.md).

    A clause may carry a guard between the pattern and the body:
    [[PATTERN] when: COND BODY...] runs the body only when COND is
    truthy after the pattern matches and binds; unless: inverts the
    sense. A failed guard advances to the next arm with the subject
    intact, and the bound captures persist.
    """

    called_by = caps["called_by"]

    if "subject" not in caps:
        raise SpecialError(
            "match requires a subject", called_by.datum,
            position=called_by.position)

    fragment = compiler.fragment(called_by.datum)

    gen_label = compiler.gen_label
    done = gen_label()

    # each arm's pattern, lowered ahead of emission, and the names its
    # captures bind in order, each with the first arm that binds it
    clauses = caps["clauses"]
    arms = []
    bound = {}
    remaining = len(clauses)
    for clause in clauses:
        remaining -= 1
        patcap = clause["pattern"]
        pattern = patcap.datum
        body = clause["body"].datum
        clause_pos = patcap.position

        if strip_mark(pattern) is _keyword_else:
            if remaining:
                raise SpecialError(
                    "else: must be last clause", pattern,
                    position=clause_pos)
            arms.append(
                (None, None, None, None, None, None, body, clause_pos))
            break

        guard_kw = None
        guard_expr = None
        if is_pair(body) and (strip_mark(body.car) is _keyword_when
                              or strip_mark(body.car) is _keyword_unless):
            guard_kw, tail = body
            if not tail:
                raise SpecialError(
                    "match guard requires an expression", body,
                    position=clause_pos)
            guard_expr, body = tail

        # the case-pattern dialect classifies the delimiter's content
        # by head symbol or marker; the special makes no shape
        # decisions of its own
        try:
            arm = MATCH(parse_case_pattern(pattern))
        except ValueError as exc:
            raise SpecialError(
                str(exc), pattern, position=clause_pos) from exc
        try:
            tables = TableBuilder().lower(arm)
            analysis = analyse(tables, arm=True)
        except (TypeError, ValueError) as exc:
            raise SpecialError(
                f"invalid match pattern: {exc}", pattern, position=clause_pos)
        # only the root scope's slots become variables; a name inside
        # a group or REPEAT is reached through its value
        for n in analysis.scopes[0].names:
            bound.setdefault(symbol(n), clause_pos)
        atoms = extern_atoms(pattern, tables[1])
        arms.append((
            pattern, tables, analysis, atoms, guard_kw, guard_expr, body,
            clause_pos))

    # ONEOF branches and other arms may bind the same name; it is
    # declared once, at the first arm
    for name, pos in bound.items():
        fragment.declare_var(name, position=pos)

    def gate_of(arm):
        """
        The arm's gate (arm_gate) with a TYPE's extern as the atom the
        pattern wrote, so two arms naming one variable compare equal;
        None for the else arm or an arm with no gate
        """

        _pattern, tables, _analysis, atoms, *_rest = arm
        gate = None if tables is None else arm_gate(tables)
        if gate is not None and gate[0] == 'TYPE':
            gate = ('TYPE', atoms.get(gate[1]) or symbol(gate[1]))
        return gate

    # the label after each arm, where the next one starts. An arm whose
    # gate misses goes past every following arm whose gate must then
    # miss too: a type test of the same kind on the same core type or
    # variable, nothing running between the two. An arm that misses
    # after its CORE gate passed goes past the next arm's same CORE,
    # which an object's type keeps passing
    gates = [gate_of(arm) for arm in arms]
    after = [gen_label() for _arm in arms]
    gate_miss = list(after)
    later_miss = list(after)
    after_gate = [None] * len(arms)
    for k in range(len(arms) - 2, -1, -1):
        gate, following = gates[k], gates[k + 1]
        if gate is None or following is None or gate[0] != following[0]:
            continue
        # a CORE names its type by ordinal, a TYPE by the atom
        if gate[1] != following[1] if gate[0] == 'CORE' \
                else gate[1] is not following[1]:
            continue
        gate_miss[k] = gate_miss[k + 1]
        if gate[0] == 'CORE':
            after_gate[k + 1] = gen_label()
            later_miss[k] = after_gate[k + 1]

    # every extern (a user type, a predicate, a mapping key) is a name
    # the pattern wrote: requested from the scope the tests run in, so
    # a closure captures it, and read by the match instructions from
    # the slot it lowers to. The extern table names each by its base
    # spelling; the request is the atom the pattern wrote, so a name a
    # template binds resolves to it
    for _pattern, tables, _analysis, atoms, *_rest in arms:
        if tables is None:
            continue
        for extern in tables[1]:
            fragment.request_var(atoms.get(extern) or symbol(extern))

    # the subject stays on the stack across the arm chain; a hit
    # consumes it and runs the body in place, and a miss leaves it for
    # the next arm
    fragment.merge(compiler.full_compile(caps["subject"].datum))
    for k, arm in enumerate(arms):
        (_pattern, tables, analysis, atoms, guard_kw, guard_expr, body,
         clause_pos) = arm
        if tables is None:
            fragment.position(clause_pos)
            fragment.instruction(OpCode.POP, 1)
            helper_begin(fragment, body)
            fragment.instruction(OpCode.JUMP, done)
            break

        # the arm's tests against the subject on top of the stack, the
        # guard after its captures bind; a pass falls through with the
        # subject consumed, a miss jumps with the subject still on the
        # stack, to the arm whose outcome is not yet known
        fragment.position(clause_pos)
        guarded = guard_kw is not None
        miss = later_miss[k]
        if gates[k] is None:
            fail_entries = lower_arm(
                compiler, fragment, tables, analysis, atoms, miss, guarded,
                follow=after[k])
        else:
            fail_entries = lower_arm(
                compiler, fragment, tables, analysis, atoms, miss, guarded,
                gate_miss[k], after_gate[k], after[k])
        if guarded:
            # a guarded arm's walk keeps the subject for the guard's
            # miss; the pass pops it
            fragment.merge(compiler.full_compile(guard_expr))
            fragment.instruction(
                OpCode.JUMP_FALSE if strip_mark(guard_kw) is _keyword_when
                else OpCode.JUMP_TRUE,
                miss)
            fragment.instruction(OpCode.POP, 1)

        helper_begin(fragment, body)
        fragment.instruction(OpCode.JUMP, done)
        if fail_entries is not None:
            # after the body, so the hit path jumps over nothing; an
            # entry going on to the next arm falls into it
            fragment.position(clause_pos)
            fail_entries()
        fragment.instruction(OpCode.LABEL, after[k])
    else:
        fragment.instruction(OpCode.POP, 1)
        fragment.instruction(OpCode.CONST, None)
    fragment.instruction(OpCode.LABEL, done)
    return fragment


# The end.
