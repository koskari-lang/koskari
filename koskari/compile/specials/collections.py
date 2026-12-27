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
koskari.compile.specials.collections

Special form handlers for compile/#tuple, compile/#values,
compile/#list, and compile/#list-append.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


from ...bootstrap import builtin
from ...exceptions import SpecialError
from ...lib import OpCode
from ...matcher import CALLEDBY, MATCH, REST, SYMBOL, VALUE
from ...syntax import special
from ...types import get_position, is_nil, is_pair, is_symbol
from ..helpers import (
    call_form_reroute, const_only_expr, effects_follow, gather_parameters,
    partition_collection_runs)
from .call import CallRows, emit_call


_DEFAULT_LIST_PATTERNS = (MATCH(CALLEDBY(), REST("rest")),)

# The most elements a list literal of mixed constants and expressions
# pushes to build in one instruction. A frame's stack has 8 inline
# slots and the literal may sit above operands already there, so the
# bound leaves half of them free.
SMALL_LIST = 4


@builtin("compile/#tuple")
@special("#tuple", patterns=_DEFAULT_LIST_PATTERNS)
def special_build_tuple(compiler, source):
    """
    Build a Python tuple from evaluated elements.

    An all-constant literal reduces to one pooled CONST. A literal of
    constants and expressions pushes every element in order, each
    constant as its own CONST (the peephole folds a run into one
    instruction), and builds once with BUILD_ARGS. Only a splat, whose
    length the compiler cannot know, assembles the tuple with
    COMBINE_ARGS over the chunks.
    """

    called_by, body = source

    frag = compiler.fragment(called_by)

    if is_nil(body):
        frag.instruction(OpCode.BUILD_ARGS, 0)
        return frag

    args_seq, kwds_seq = gather_parameters(body, source=body)
    if kwds_seq:
        # keyword / **: arguments cannot be assembled inline; defer to the
        # runtime builtin via the call special
        return call_form_reroute(called_by, body)

    frag.position_of(body)
    chunks = partition_collection_runs(compiler, args_seq)

    if len(chunks) == 1 and chunks[0][0] == "const":
        frag.instruction(OpCode.CONST, chunks[0][1])
        return frag

    if not any(kind == "splat" for kind, _ in chunks):
        count = 0
        for kind, data in chunks:
            if kind == "const":
                for value in data:
                    frag.instruction(OpCode.CONST, value)
            else:
                for elem in data:
                    frag.merge(elem)
            count += len(data)
        frag.instruction(OpCode.BUILD_ARGS, count)
        return frag

    # Elements are evaluated left to right, and a splat is iterated
    # where it is written: one with code still to run after it is
    # settled at once by COMBINE_ARGS 1, into a tuple the closing combine
    # joins without running anything.
    settle = effects_follow([
        kind == "expr" or (kind == "splat" and not const_only_expr(data)[0])
        for kind, data in chunks])

    for (kind, data), follow in zip(chunks, settle):
        if kind == "const":
            frag.instruction(OpCode.CONST, data)
        elif kind == "splat":
            frag.merge(data)
            if follow:
                frag.instruction(OpCode.COMBINE_ARGS, 1)
        else:
            for elem in data:
                frag.merge(elem)
            frag.instruction(OpCode.BUILD_ARGS, len(data))

    # A lone splat leaves the raw iterable on the stack; COMBINE_ARGS coerces
    # it to a fresh tuple. Several chunks around a splat always combine.
    frag.instruction(OpCode.COMBINE_ARGS, len(chunks))

    return frag


# the terminal rows of a values form: no callee, the names in the row,
# and a star row that takes its tuple and dict built
VALUES_ROWS = CallRows(
    plain=(lambda n: (OpCode.BUILD_VALUES, (n, (), 0, 0)),) * 2,
    names=(lambda kw, n: (OpCode.BUILD_VALUES, (n, kw, 0, 0)),) * 2,
    star=(lambda opa: (OpCode.BUILD_VALUES_STAR, opa),) * 2,
    built=True)


@builtin("compile/#values")
@special("#values", patterns=_DEFAULT_LIST_PATTERNS)
def special_build_values(compiler, source):
    """
    Build a values object from the arguments of a call: positionals,
    keywords, *: and **:.

    The arguments are evaluated left to right and the object is built
    by BUILD_VALUES, or by BUILD_VALUES_STAR over a tuple and a dict
    when an argument is a splat. The values class is not read from
    the namespace, so the form is the same in a scope that declares
    the name values.
    """

    called_by, body = source

    frag = compiler.fragment(called_by)
    frag.position_of(source)
    emit_call(
        compiler, frag, body, get_position(source), False, VALUES_ROWS)
    return frag


@builtin("compile/#list")
@special("#list", patterns=_DEFAULT_LIST_PATTERNS)
def special_build_list(compiler, source):
    """
    Build a Python list from evaluated elements.

    Elements are partitioned into constant runs and dynamic expressions. A
    fresh list is seeded from the first chunk, then extended in place: constant
    runs come straight from the pool (BUILD_LIST_EXTEND_CONST /
    BUILD_LIST_APPEND_CONST) and dynamic runs are appended from the stack
    (BUILD_LIST_APPEND). An all-constant literal reduces to one
    BUILD_LIST_CONST. A literal of at most SMALL_LIST elements with no
    splat pushes them all and builds once with BUILD_LIST.
    """

    called_by, body = source

    frag = compiler.fragment(called_by)

    if is_nil(body):
        frag.instruction(OpCode.BUILD_LIST, 0)
        return frag

    args_seq, kwds_seq = gather_parameters(body, source=body)
    if kwds_seq:
        # keyword / **: arguments cannot be assembled inline; defer to the
        # runtime builtin via the call special
        return call_form_reroute(called_by, body)

    frag.position_of(body)
    chunks = partition_collection_runs(compiler, args_seq)

    # How long the literal is decides how it is built.
    #
    # A single run is one instruction whatever its length: constants
    # are a pooled tuple copied by BUILD_LIST_CONST, expressions are
    # pushed for one BUILD_LIST. It is left to the seeding below.
    #
    # A literal that mixes the two can be built either way. Pushed, it
    # is one BUILD_LIST that allocates the list at its final size, but
    # every element takes a stack slot at once, and each constant takes
    # a push of its own. Seeded and joined, a constant run costs one
    # instruction however long, but the list is grown at each join.
    #
    # Pushing wins while the elements fit in the frame's 8 inline
    # stack slots, beside whatever is already there; past that the
    # stack moves to the heap and grows, which costs more than the
    # joins save. SMALL_LIST is that bound. A splat's length is not
    # known here, so a literal with one is always seeded and joined.
    splat = any(kind == "splat" for kind, _ in chunks)
    count = 0 if splat else sum(len(data) for _, data in chunks)
    if len(chunks) > 1 and not splat and count <= SMALL_LIST:
        for kind, data in chunks:
            if kind == "const":
                for value in data:
                    frag.instruction(OpCode.CONST, value)
            else:
                for elem in data:
                    frag.merge(elem)
        frag.instruction(OpCode.BUILD_LIST, count)
        return frag

    # Seed a fresh list from the first chunk.
    first_kind, first_data = chunks[0]
    if first_kind == "const":
        frag.instruction(OpCode.BUILD_LIST_CONST, first_data)
    elif first_kind == "splat":
        frag.instruction(OpCode.BUILD_LIST, 0)
        frag.merge(first_data)
        frag.instruction(OpCode.BUILD_LIST_EXTEND, 0)
    else:
        for elem in first_data:
            frag.merge(elem)
        frag.instruction(OpCode.BUILD_LIST, len(first_data))

    # Extend / append the remaining chunks in place.
    for kind, data in chunks[1:]:
        if kind == "const":
            if len(data) == 1:
                frag.instruction(OpCode.BUILD_LIST_APPEND_CONST, data[0])
            else:
                frag.instruction(OpCode.BUILD_LIST_EXTEND_CONST, data)
        elif kind == "splat":
            frag.merge(data)
            frag.instruction(OpCode.BUILD_LIST_EXTEND, 0)
        else:
            for elem in data:
                frag.merge(elem)
            frag.instruction(OpCode.BUILD_LIST_APPEND, len(data))

    return frag


_LIST_APPEND_PATTERNS = [
    MATCH(CALLEDBY(), SYMBOL("sym"), VALUE("expr")),
    MATCH(CALLEDBY(), VALUE("list_expr"), VALUE("expr")),
]


@builtin("compile/#list-append")
@special("#list-append", patterns=_LIST_APPEND_PATTERNS, unpack="match")
def special_list_append(compiler, caps):
    """
    Append the value of EXPR to a list binding or list expression. A
    binding appends through VAR_LIST_APPEND, which reads the variable
    itself; a list expression is evaluated, then EXPR, and joined by
    OBJECT_APPEND. The form's value is None either way.
    """

    called_by = caps["called-by"].datum
    expr = caps["expr"].datum
    frag = compiler.fragment(called_by)

    if "sym" in caps:
        sym = caps["sym"].datum
        if not is_symbol(sym):
            raise SpecialError("#list-append name must be a symbol", caps.source)

        pos = caps["sym"].position or caps["called-by"].position
        frag.request_for_write(sym, position=pos)
        if not is_pair(expr):
            frag.position(pos)

        frag.merge(compiler.full_compile(expr))
        frag.instruction(OpCode.VAR_LIST_APPEND, sym)
        frag.instruction(OpCode.CONST, None)
        return frag

    list_expr = caps["list_expr"].datum
    frag.merge(compiler.full_compile(list_expr))
    if not is_pair(expr):
        frag.position_of(called_by)

    frag.merge(compiler.full_compile(expr))
    frag.instruction(OpCode.OBJECT_APPEND, 0)
    frag.instruction(OpCode.CONST, None)
    return frag


# The end.
