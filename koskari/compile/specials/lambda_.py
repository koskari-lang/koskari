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
koskari.compile.specials.lambda_

Special form handler for compile/lambda.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


from ...bootstrap import builtin
from ...hygiene import function_constant
from ...lib import FormalsSpec, OpCode
from ...matcher import (
    BODY, CALLEDBY, FORMALS, LITERAL_KW, MATCH, SYMBOL, VALUE)
from ...syntax import special
from ...types import strip_mark
from ..compiler import ByteCodeFragment
from ..helpers import (
    NO_DEFAULT, discover_docstring, gather_formals, helper_begin)


def helper_function(compiler, caps, selfref):
    """
    Helper for compile/function and compile/lambda.

    :param compiler: Compiler instance
    :param caps: the special's captures
    :param selfref: Whether to add a self-reference to the function
    :return: ByteCodeFragment
    """

    called_by = caps["called-by"].datum

    named = caps.get("name")
    if named is not None:
        named = named.datum

    return_type_mr = caps.get("return_type")
    return_type_src = return_type_mr.datum if return_type_mr else None

    pos, defaults, kwonly, star, starstar, ann, by_refs = gather_formals(
        caps["formals"])

    body_src = caps["body"].datum

    # the binding keeps the symbol as given, mark and all; the code and
    # the function are named by the plain name, which is what reaches a
    # traceback, __name__, and the .kio
    proper_name = str(named.base) if named else None
    fragment_name = proper_name or "<lambda>"

    # each formal has two names. The symbol as written, mark and all,
    # is declared in the body and names the formal's slot. The plain
    # name is what the FormalsSpec presents and a caller passes it by.
    # A keyword formal's symbol is the one its keyword names
    pre_kwd = []
    pre_kwd_syms = [k.symbol for k, _ in defaults]
    kwonly_syms = [k.symbol for k, _ in kwonly]
    pos_syms = list(pos)
    pos = [str(strip_mark(k)) for k in pos]
    star_sym = star or None
    star = str(strip_mark(star)) if star else None
    starstar_sym = starstar or None
    starstar = str(strip_mark(starstar)) if starstar else None

    # annotation expressions evaluate in the defining scope, before the
    # keyword defaults. A str literal is the forward-reference form and
    # stays a constant; anything else compiles as an expression.
    ann_exprs = [(name, bundle['type'])
                 for name, bundle in ann.items() if 'type' in bundle]
    if return_type_src is not None:
        ann_exprs.append(('return', return_type_src))

    frag = compiler.fragment(called_by)

    ann_names = []
    for name, expr in ann_exprs:
        ann_names.append(name)
        if isinstance(expr, str):
            frag.instruction(OpCode.CONST, expr)
        else:
            frag.merge(compiler.full_compile(expr))

    for k, expr in defaults:
        pre_kwd.append(str(k))
        frag.merge(compiler.full_compile(expr))

    defnames = list(pre_kwd)
    for k, expr in kwonly:
        if expr is not NO_DEFAULT:
            defnames.append(str(k))
            frag.merge(compiler.full_compile(expr))

    lamb = compiler.fragment(fragment_name)
    lamb.declare_vars(pos_syms)
    lamb.declare_vars(pre_kwd_syms)
    if star_sym:
        lamb.declare_var(star_sym)
    lamb.declare_vars(kwonly_syms)
    if starstar_sym:
        lamb.declare_var(starstar_sym)

    # the names in the frame, in slot order, when any differs from the
    # name its formal is passed by
    kwonly_names = tuple(str(k) for k, _ in kwonly)
    outer = [*pos, *pre_kwd]
    inner = [*pos_syms, *pre_kwd_syms]
    if star_sym:
        outer.append(star)
        inner.append(star_sym)
    outer.extend(kwonly_names)
    inner.extend(kwonly_syms)
    if starstar_sym:
        outer.append(starstar)
        inner.append(starstar_sym)
    inner = tuple(str(s) for s in inner)
    if inner == tuple(outer):
        inner = None

    # a named lambda binds itself, a function never does, so a function
    # can refer to a wrapped definition of itself, such as through a
    # decorator. The self name becomes a local only when the body
    # references it and no formal shadows it, settled at completion
    if selfref and named is not None:
        lamb.self_ref = named

    lamb.doc = discover_docstring(body_src)

    with compiler.resolution_scope(lamb, function=True):
        lamb = helper_begin(lamb, body_src)
    # a body referencing a marked name completes when the enclosing
    # fragment does; until then the CONST row holds it in the
    # FunctionSpec's place
    frag.instruction(OpCode.CONST, function_constant(
        compiler, frag, lamb, proper_name, FormalsSpec(
            tuple(pos), (), tuple(pre_kwd),
            kwonly_names, star, starstar, by_refs, inner)))
    frag.instruction(
        OpCode.BUILD_FUNCTION,
        (tuple(defnames), tuple(ann_names), 0, 0))

    return frag


_FUNCTION_PATTERNS = (
    MATCH(
        CALLEDBY(),
        SYMBOL("name"),
        LITERAL_KW("::"),
        VALUE("return_type"),
        FORMALS("formals"),
        BODY("body")),
    MATCH(
        CALLEDBY(),
        SYMBOL("name"),
        LITERAL_KW("type:"),
        VALUE("return_type"),
        FORMALS("formals"),
        BODY("body")),
    MATCH(
        CALLEDBY(),
        SYMBOL("name"),
        FORMALS("formals"),
        BODY("body")),
)


@builtin("compile/function")
@special("function", patterns=_FUNCTION_PATTERNS, unpack="match")
def special_function(compiler, caps) -> ByteCodeFragment:
    """
    Compile (function name [args] body). The name is required.

    Unlike lambda, function does not implicitly bind the function
    object into its own scope. This allows a function to refer to an
    outer definition of itself, which may be wrapped such as via
    decorators.
    """

    return helper_function(compiler, caps, selfref=False)


_LAMBDA_PATTERNS = (
    MATCH(
        CALLEDBY(),
        SYMBOL("name"),
        LITERAL_KW("::"),
        VALUE("return_type"),
        FORMALS("formals"),
        BODY("body")),
    MATCH(
        CALLEDBY(),
        SYMBOL("name"),
        LITERAL_KW("type:"),
        VALUE("return_type"),
        FORMALS("formals"),
        BODY("body")),
    MATCH(
        CALLEDBY(),
        LITERAL_KW("::"),
        VALUE("return_type"),
        FORMALS("formals"),
        BODY("body")),
    MATCH(
        CALLEDBY(),
        LITERAL_KW("type:"),
        VALUE("return_type"),
        FORMALS("formals"),
        BODY("body")),
    MATCH(
        CALLEDBY(),
        SYMBOL("name"),
        FORMALS("formals"),
        BODY("body")),
    MATCH(
        CALLEDBY(),
        FORMALS("formals"),
        BODY("body")),
)


@builtin("compile/lambda")
@special("lambda", patterns=_LAMBDA_PATTERNS, unpack="match")
def special_lambda(compiler, caps) -> ByteCodeFragment:
    """
    Compile (lambda [args] body) or (lambda name [args] body).

    The named form binds name in the function scope for self-reference,
    unless a formal of the same name shadows it.
    """

    return helper_function(compiler, caps, selfref=True)


# The end.
