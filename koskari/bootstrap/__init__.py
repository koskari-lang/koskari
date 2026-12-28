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
koskari.bootstrap

Registration hooks for names merged into the Koskari builtins dict, and
the assembly of the builtins from the Python registry and the bootstrap
.ki sources.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


import inspect
import operator as _op
from decimal import Decimal as decimal
from fractions import Fraction as fraction
from importlib import import_module
from os.path import dirname, join
from types import FunctionType
from typing import Any, Dict

from ..lib import (
    AttributeRef, ConstantRef, Datum, DynamicRef, ItemRef, KosFilter, KosMap,
    KosPartial, KosProperty, KosZip, MemoizedRef, Module, ModuleNamespace,
    ParamRef, Ref, bracket_nil, constantly, defer, demand, function,
    getattr_star, getitem_star, hasattr_star, hasitem_star,
    iter as iter_acquire, iter_close, iter_next, iter_send, iter_throw,
    keyword, nil, pair, symbol, values)
from ..types import (
    TypePredicate, bracket_splice, build_proper, is_nil, is_None, is_proper,
    is_recursive, unpack)


__all__ = (
    'builtin',
    'add_builtin',
    'add_builtin_type',
    'builtins_namespace',
    'make_bootstrap',
    'make_builtins',
    'make_builtins_demand',
)


# registry filled via the `@builtin` decorator
_BUILTIN_REGISTRY: Dict[str, Any] = {}


# order-specific sources for constructing the builtins
_BUILTINS_SOURCES = (
    # baseline define-syntax meta-macros
    '_define_syntax.ki',

    # decorator expansion
    # requires: _define_syntax.ki
    '_decorator.ki',

    # conditional expressions
    '_conditionals.ki',

    # loops, comprehensions
    '_iter.ki',

    # assignment, refs, bindings
    # requires: _iter.ki
    '_variables.ki',

    # help
    '_help.ki',

    # pairs
    # requires: _variables.ki
    '_pairs.ki',

    # function composition
    # requires: _iter.ki
    '_functions.ki',

    # classes
    '_class.ki',

    # pragmas
    # requires: _iter.ki, _help.ki
    '_pragma.ki',

    # assert
    # requires: _define_syntax.ki, _conditionals.ki, _pragma.ki
    '_assert.ki',

    # requires: _define_syntax.ki, _pragma.ki
    '_control.ki',

    # fences
    # requires: _define_syntax.ki, _conditionals.ki
    '_fences.ki',

    # runtime reflection API (get-compiler, macroexpand, compile,
    # evaluate, inline-macro) and print, loaded last
    'basics.ki',
)


class Helper:
    """
    Display help for a name or an object through the system pager.

    Given a name, shows every form bound under it: the function, the
    special form or macro, the layout and the fence. Called with no
    argument inside a form, as (help), it shows help on help itself.
    Shown bare at the prompt, it says how to ask.

    :param element: the name or object to describe
    :param namespace: where to resolve a name, if not the builtins
    """

    # koskari.help is written in Koskari and cannot load while the
    # bootstrap builtins are still being assembled, so the call imports
    # it on first use


    def __kos_repr__(self):
        return ("Use (help name) for help on name,"
                " or (help) for help on help itself")


    def __kos_help__(self, formatter):
        # an instance has no function help of its own, so the signature
        # and the docstring are laid out as a function's are
        doc = inspect.getdoc(self)
        body = "\n".join(
            f"    {line}" if line else "" for line in doc.splitlines())
        formatter.raw(f"help{inspect.signature(self)}\n{body}")


    def __call__(self, element, namespace=None):
        """
        Display help for element in namespace via the system pager

        :param element: the name or object to describe
        :param namespace: where to resolve a name, if not the builtins
        :return: the result of koskari.help.kos_help
        """

        from ..help import kos_help
        return kos_help(element, namespace)


def make_bootstrap():
    """
    Assemble the minimal Python-only bootstrap builtins dict.

    Returns a plain dict of primitives, specials, layouts, and exceptions
    sufficient to load and execute .ki source. The bootstrap .ki sources
    in BOOTSTRAP_SOURCES, basics.ki last, are then loaded on top of it to
    compose the full builtins.

    :return: dict of builtin name -> value
    """

    # delayed imports to avoid circular dependencies, but we do need to ensure
    # they're loaded. Each has decorated builtins that self-register into
    # the _BUILTIN_REGISTRY, except fences, imported for its own setup.

    from .. import asyncio as _koskari_asyncio  # noqa: F401
    from .. import exceptions as _koskari_exceptions  # noqa: F401
    from .. import fences as _koskari_fences  # noqa: F401
    from .. import syntax as _koskari_syntax  # noqa: F401
    from .. import layout as _koskari_layout  # noqa: F401
    from ..compile import specials as _koskari_compile_specials  # noqa: F401


    bltns = {}

    def _bind(name, val):
        bltns[name] = val

    def _bindattr(name, source, origin=None):
        _bind(name, getattr(source, origin or name))

    def _ty(name, typeobj):
        _bind(name, typeobj)
        _bind(name + '?', TypePredicate(name + '?', typeobj))

    _ty('Ref', Ref)
    _ty('AttributeRef', AttributeRef)
    _ty('ItemRef', ItemRef)
    _ty('DynamicRef', DynamicRef)
    _ty('ConstantRef', ConstantRef)
    _ty('MemoizedRef', MemoizedRef)
    _ty('ParamRef', ParamRef)
    _bind('ref?', TypePredicate('ref?', Ref))

    # types from koskari.lib
    _ty('constantly', constantly)
    _ty('defer', defer)
    _ty('filter', KosFilter)
    _ty('map', KosMap)
    _ty('zip', KosZip)
    _ty('demand', demand)
    _ty('partial', KosPartial)
    _ty('keyword', keyword)
    _ty('pair', pair)
    _ty('symbol', symbol)
    _ty('values', values)
    _ty('datum', Datum)

    # functions from koskari.lib, which holds each under the name it is
    # bound as here
    import koskari.lib as kl
    _bindattr('apply', kl)
    _bindattr('car', kl)
    _bindattr('cdr', kl)
    _bindattr('cons', kl)
    _bindattr('bracket-cons', kl)
    _bindattr('demand-apply', kl)
    _bindattr('demand-call', kl)
    _bindattr('demand-iter', kl)
    _bindattr('deref', kl)
    _bindattr('gensym', kl)
    _bindattr('identity', kl)
    _bindattr('parameter', kl)
    _bindattr('repr', kl)
    _bindattr('set-car', kl)
    _bindattr('set-cdr', kl)
    _bind('nil', nil)
    _bind('bracket-nil', bracket_nil)

    # builders
    _bindattr('#dict', kl)
    _bindattr('#list', kl)
    _bindattr('#list-append', kl)
    _bindattr('#set', kl)
    _bindattr('#str', kl)
    _bindattr('#tuple', kl)

    # Python standard types available by default
    _ty('bool', bool)
    _ty('bytearray', bytearray)
    _ty('bytes', bytes)
    _ty('classmethod', classmethod)
    _ty('complex', complex)
    _ty('decimal', decimal)
    _ty('dict', dict)
    _ty('float', float)
    _ty('fraction', fraction)
    _ty('frozenset', frozenset)
    _ty('int', int)
    _ty('list', list)
    _ty('memoryview', memoryview)
    _ty('object', object)
    _ty('property', KosProperty)
    _ty('range', range)
    _ty('set', set)
    _ty('staticmethod', staticmethod)
    _ty('slice', slice)
    _ty('str', str)
    _ty('tuple', tuple)
    _ty('type', type)

    # These are parsed as literals, not as named references, similar
    # to numbers and strings.
    _bind('None', None)
    _bind('True', True)
    _bind('False', False)
    _bind('Ellipsis', Ellipsis)
    _bind('...', ...)

    # utils from koskari.types
    _bind('nil?', is_nil)
    _bind('None?', is_None)
    _bind('proper?', is_proper)
    _bind('recursive?', is_recursive)
    _bind('build-proper', build_proper)
    _bind('bracket-splice', bracket_splice)
    _bind('unpack', unpack)

    # common Python builtins
    _bind('abs', abs)
    _bind('all?', all)
    _bind('any?', any)
    _bind('ascii', ascii)
    _bind('bin', bin)
    _bind('callable?', callable)
    _bind('chr', chr)
    _bind('dir', dir)
    _bind('enumerate', enumerate)
    _ty('py-filter', filter)
    _bind('format', format)
    _bind('getattr', getattr)
    _bind('getattr*', getattr_star)
    _bind('getitem*', getitem_star)
    _bind('hasattr?', hasattr)
    _bind('hasattr*', hasattr_star)
    _bind('hasitem*', hasitem_star)
    _bind('hash', hash)
    _bind('hex', hex)
    _bind('id', id)
    _bind('input', input)
    _bind('iter', iter_acquire)
    _bind('iter-close', iter_close)
    _bind('iter-next', iter_next)
    _bind('iter-send', iter_send)
    _bind('iter-throw', iter_throw)
    _bind('len', len)
    _ty('py-map', map)
    _bind('max', max)
    _bind('min', min)
    _bind('next', iter_next)
    _bind('NotImplemented', NotImplemented)
    _bind('oct', oct)
    _bind('open', open)
    _bind('ord', ord)
    _bind('py-print', print)
    # _bind('py-help', help)  # help comes from site; absent under python -S
    _bind('py-repr', repr)
    _bind('reversed', reversed)
    _bind('round', round)
    _bind('setattr', setattr)
    _bind('sorted', sorted)
    _bind('super', super)
    _bind('sum', sum)
    _bind('vars', vars)
    _ty('py-zip', zip)

    _bind('koskari-vars', kl.koskari_vars)

    # operators, each comparison also under its predicate name
    _bindattr('*', kl)
    _bindattr('+', kl)
    _bindattr('-', kl)
    _bindattr('/', kl)
    _bindattr('//', kl)
    _bindattr('@', kl)
    _bindattr('**', kl)
    _bindattr('&', kl)
    _bindattr('|', kl)
    _bindattr('^', kl)
    _bindattr('==', kl)
    _bindattr('equal?', kl, '==')
    _bindattr('!=', kl)
    _bindattr('not-equal?', kl, '!=')
    _bindattr('<', kl)
    _bindattr('lt?', kl, '<')
    _bindattr('<=', kl)
    _bindattr('le?', kl, '<=')
    _bindattr('>', kl)
    _bindattr('gt?', kl, '>')
    _bindattr('>=', kl)
    _bindattr('ge?', kl, '>=')
    _bindattr('in', kl)
    _bindattr('in?', kl, 'in')
    _bindattr('not-in', kl)
    _bindattr('not-in?', kl, 'not-in')
    _bindattr('instance?', kl)
    _bindattr('subclass?', kl)

    _bind("is?", _op.is_)
    _bind("is-not?", _op.is_not)
    _bind('<<', _op.lshift)
    _bind('>>', _op.rshift)
    _bind('itemgetter', _op.itemgetter)
    _bind('attrgetter', _op.attrgetter)

    for sym, fn in _BUILTIN_REGISTRY.items():
        _bind(sym, fn)

    _bind('help', Helper())

    # Python's builtins, exceptions (all subclasses of BaseException)
    import builtins as py_builtins
    for name in dir(py_builtins):
        val = getattr(py_builtins, name)
        if isinstance(val, type) and issubclass(val, BaseException):
            _bind(name, val)

    return bltns


# the namespace the builtins are assembled in, set as the first
# assembly starts
_builtins_ns = None


def builtins_namespace():
    """
    The namespace the core macros were defined in, whose bindings are
    the builtins. While the builtins load it is the one being filled.
    vars(koskari.builtins) is a plain dict of what it holds

    :rtype: ModuleNamespace
    """

    if _builtins_ns is None:
        import_module("koskari.builtins")
    return _builtins_ns


def _init_ns():
    """
    Create a ModuleNamespace pre-filled with the Python bootstrap registry
    """

    global _builtins_ns

    bootstrap = make_bootstrap()
    ns = ModuleNamespace("koskari.builtins", {})
    if _builtins_ns is None:
        _builtins_ns = ns

    for name, val in bootstrap.items():
        ns[name] = val

    ns['__name__'] = 'koskari.builtins'
    ns['__package__'] = 'koskari'

    return ns


def process_builtin_names(ns):
    """
    Rename the functions Koskari owns in a builtins namespace to the
    names they are bound under, in place, and give them koskari.builtins
    as their module.

    Python functions defined under the koskari package and Koskari
    functions are renamed. A function that already carries one of its
    bound names keeps it; any other takes the first name it is bound
    under. Builtin functions, classes and objects from outside the
    package are left as they are.

    :param ns: the builtins namespace, fully loaded
    """

    owned = {}
    for name, val in ns.items():
        if name.startswith('__'):
            continue
        if isinstance(val, FunctionType):
            mod = val.__module__ or ''
            if mod != 'koskari' and not mod.startswith('koskari.'):
                continue
        elif not isinstance(val, function):
            continue
        owned.setdefault(id(val), (val, []))[1].append(name)

    for val, names in owned.values():
        if val.__name__ not in names:
            val.__name__ = names[0]
        val.__qualname__ = val.__name__
        val.__module__ = 'koskari.builtins'


async def make_builtins():
    """
    Assemble the full builtins module (bootstrap registry plus basics.ki)

    Uses load_module_async to evaluate basics.ki.  Prefer importing
    koskari.builtins for normal use; this helper remains for callers that
    need a koskari Module handle assembled on the async path.

    :return: koskari Module with bootstrap and basics.ki bindings in its namespace
    """

    from ..module import detach_module_load_facets, load_module_async

    ns = _init_ns()
    module = Module(ns)

    # the builtins are one module loaded in installments: each file
    # runs with seal and detach deferred, so every load reuses the same
    # pragma, compiler, and reader facets
    for src in _BUILTINS_SOURCES:
        ns['__file__'] = join(dirname(__file__), src)
        await load_module_async(module, seal=False, detach=False)

    process_builtin_names(ns)

    # one seal for the whole assembly: the shared compiler's allocator
    # stays open across every file, so the builtins' function code
    # fills one set of arena chunks, sealed together here. Code a later
    # file displaced keeps its bytes in its chunk unless it was the
    # newest block there when it died
    ns['__compiler__'].seal()
    detach_module_load_facets(module)

    return module


def make_builtins_demand():
    """
    Assemble the full builtins module (bootstrap registry plus basics.ki)

    Same as make_builtins but uses load_module_demand so no event loop or
    await is required.  koskari.builtins calls this at import time via
    _setup().

    :return: koskari Module with bootstrap and basics.ki bindings in its namespace
    """

    from ..module import detach_module_load_facets, load_module_demand

    ns = _init_ns()
    module = Module(ns)

    # one module loaded in installments through shared facets, sealed
    # once at the end; see make_builtins
    for src in _BUILTINS_SOURCES:
        ns['__file__'] = join(dirname(__file__), src)
        load_module_demand(module, seal=False, detach=False)

    process_builtin_names(ns)

    ns['__compiler__'].seal()
    detach_module_load_facets(module)

    return module


def builtin(name: str, *aliases: str):
    """
    Register the decorated object under explicit builtin name strings

    Each name must be the bootstrap string for that binding (no inference).

    :param name: the builtin name string
    :param aliases: further names bound to the same object
    :return: decorator that registers ``obj`` and returns it unchanged
    """

    def decorator(obj):
        _BUILTIN_REGISTRY[name] = obj
        for alias in aliases:
            _BUILTIN_REGISTRY[alias] = obj
        return obj

    return decorator


def add_builtin(name: str, obj: Any):
    _BUILTIN_REGISTRY[name] = obj


def add_builtin_type(name: str, typeobj: Any):
    add_builtin(name, typeobj)
    add_builtin(name + '?', TypePredicate(name + '?', typeobj))


# The end.
