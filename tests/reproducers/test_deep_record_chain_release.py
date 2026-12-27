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
tests.reproducers.test_deep_record_chain_release

Dropping a long chain of coroutines or async generators -- each one's
bound frame holding the previous one as a local -- releases it with
bounded C stack. A frame returning to its function's cache releases
its locals in place, so no namespace dealloc sits between the links;
a suspended link is closed by its finalizer, which frees the next link
from inside the close. The coroutine and async generator deallocs
defer deep releases through CPython's trashcan, entered before the
finalizer; without it a chain a few tens of thousands long overflowed
the stack.

The same holds for a nest of transforms and for the other objects that
hold one of their own kind with no pair, tuple or other trashcan user
between the links: source streams, partials, bound methods, defers and
their await iterators, Code and FunctionSpec, and the Domain blocks
and Parameterize spans a context is left holding. Each of those
deallocs enters the trashcan too.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import asyncio
import contextvars
import gc
import unittest

import pytest

from koskari.lib import (
    BaseSourceStream, Code, Domain, FormalsSpec, FunctionSpec, KosMap,
    NamespaceSpec, OpCode, Parameterize, defer, demand, partial)
from koskari.module import load_module_source_async, new_module
from tests import needs_native_stack


pytestmark = pytest.mark.phase_reproducers


DEPTH = 100000

NEST_DEPTH = 300000

HOLDER_DEPTH = 1000000

DEFER_DEPTH = 500000

CODE_DEPTH = 300000

SPAN_DEPTH = 500000


SRC = """
(def coro-link [prev] prev)

(def agen-link [prev] (yield prev))

(def suspended-coro-link [prev awaitable]
  (await awaitable)
  prev)
"""


class YieldOnce:
    """
    An awaitable that suspends its awaiter once
    """

    def __await__(self):
        yield None


def load():
    module = new_module("deep_record_chain_release")
    vars(module)["__file__"] = "<deep_record_chain_release>"
    asyncio.run(load_module_source_async(module, SRC))
    return vars(module)


@needs_native_stack
class TestDeepRecordChainRelease(unittest.TestCase):

    def test_unstarted_coroutine_chain(self):
        link = load()["coro-link"]
        c = None
        for _ in range(DEPTH):
            c = link(c)
        with self.assertWarnsRegex(
                RuntimeWarning, "^coroutine 'coro-link' was never awaited$"):
            del c
            gc.collect()


    def test_unstarted_async_generator_chain(self):
        link = load()["agen-link"]
        g = None
        for _ in range(DEPTH):
            g = link(g)
        del g
        gc.collect()


    def test_suspended_coroutine_chain(self):
        link = load()["suspended-coro-link"]
        c = None
        for _ in range(DEPTH):
            c = link(c, YieldOnce())
            c.send(None)
        del c
        gc.collect()


    def test_suspended_async_generator_chain(self):
        link = load()["agen-link"]
        g = None
        for _ in range(DEPTH):
            g = link(g)
            try:
                g.__anext__().send(None)
            except StopIteration:
                pass
        del g
        gc.collect()


@needs_native_stack
class TestDeepTransformNestRelease(unittest.TestCase):
    """
    A transform over a transform over ..., each dealloc releasing the
    source that is the next, is dropped with bounded C stack
    """

    def test_unstarted_map_nest(self):
        m = iter(())
        for _ in range(NEST_DEPTH):
            m = KosMap(abs, m)
        del m
        gc.collect()


@needs_native_stack
class TestDeepHolderChainRelease(unittest.TestCase):
    """
    A chain of objects each holding the next, with no pair, tuple or
    other trashcan user between the links, is dropped with bounded C
    stack
    """

    def test_source_stream_over_source_stream(self):
        s = "pizza"
        for _ in range(HOLDER_DEPTH):
            s = BaseSourceStream(s)
        del s
        gc.collect()


    def test_partial_set_over_partial(self):
        p = partial(len)
        for _ in range(HOLDER_DEPTH):
            link = partial(len)
            link.__setstate__((p, (), {}, None))
            p = link
        del link
        del p
        gc.collect()


    def test_bound_method_bound_to_bound_method(self):
        f = demand(len)
        m = "pizza"
        for _ in range(HOLDER_DEPTH):
            m = f.__get__(m)
        del m
        gc.collect()


    def test_defer_holding_await_iterator(self):
        d = "pizza"
        for _ in range(DEFER_DEPTH):
            d = defer(lambda v=d: v).__await__()
        del d
        gc.collect()


    def test_defer_holding_bound_method(self):
        f = demand(len)
        d = "pizza"
        for _ in range(DEFER_DEPTH):
            d = defer(lambda v=d: f.__get__(v))
        del d
        gc.collect()


    def test_code_holding_function_spec(self):
        # the shape a .kio pool decodes to: each record's code names the
        # record before it
        nspec = NamespaceSpec("t", (), ())
        fspec = FormalsSpec((), ())
        spec = "pizza"
        for _ in range(CODE_DEPTH):
            code = Code(
                nspec, [[OpCode.CONST, spec], [OpCode.RETURN, 1]], "t",
                protect=False)
            spec = FunctionSpec("t", fspec, code)
        del code
        del spec
        gc.collect()


    def test_domain_blocks_left_open(self):
        def enter():
            for _ in range(CODE_DEPTH):
                Domain().__enter__()

        ctx = contextvars.copy_context()
        ctx.run(enter)
        del ctx
        gc.collect()


    def test_parameterize_spans_left_open(self):
        # handles, then the context, then the spans: the order the
        # collector clears them in, so the context lets go of the top
        # span while every span beneath is held by the one above
        handles = [Parameterize({"pizza": i}) for i in range(SPAN_DEPTH)]
        ctx = contextvars.copy_context()

        def enter():
            for h in handles:
                h.__enter__()

        ctx.run(enter)
        del ctx
        del handles
        del enter
        gc.collect()


# The end.
