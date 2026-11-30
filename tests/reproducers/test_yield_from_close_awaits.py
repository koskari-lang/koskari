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
tests.reproducers.test_yield_from_close_awaits

Closing a generator that is delegating with yield-from closes its
delegate as part of that close, before the delegating generator's own
finally runs. The delegate's close runs in the evaluator that is
closing the delegating generator: a cleanup that awaits completes, and
what a cleanup raises is raised from the close in place of being
reported as unraisable. A delegating generator dropped with nothing to
close it closes its delegate without awaiting: a delegate cleanup that
awaits is refused at the await, the delegating generator's own finally
still runs, and the close is reported as an ignored GeneratorExit

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import asyncio
import gc
import sys
import unittest

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
import-from asyncio sleep

def inner [col]:
    try:
        (yield 1)
        (yield 2)
    finally:
        (col.append "inner finally")

def inner_waits [col]:
    try:
        (yield 1)
        (yield 2)
    finally:
        (await (sleep 0))
        (col.append "inner finally")

def inner_yields [col]:
    try:
        (yield 1)
    finally:
        (col.append "inner finally")
        (yield 99)

def outer [delegate col]:
    try:
        (yield-from delegate)
    finally:
        (col.append "outer finally")
"""


async def py_waits(col):
    try:
        yield 1
        yield 2
    finally:
        await asyncio.sleep(0)
        col.append("inner finally")


def py_fails(col):
    try:
        yield 1
        yield 2
    finally:
        col.append("inner finally")
        raise ValueError("delegate close failed")


async def load(name):
    module = new_module(name)
    vars(module)["__file__"] = f"<{name}>"
    await load_module_source_async(module, SRC)
    return vars(module)


class TestYieldFromCloseAwaits(unittest.IsolatedAsyncioTestCase):
    """
    aclose of the delegating generator, with a loop running
    """

    def capture(self):
        """
        Install a recording unraisable hook after clearing garbage that
        has nothing to do with the test
        """

        gc.collect()
        seen = []
        prior = sys.unraisablehook
        sys.unraisablehook = seen.append
        self.addCleanup(setattr, sys, "unraisablehook", prior)
        return seen

    async def test_koskari_delegate_cleanup_that_awaits_completes(self):
        m = await load("yf_close_awaits_koskari")
        col = []
        gen = m["outer"](m["inner_waits"](col), col)
        self.assertEqual(await gen.__anext__(), 1)
        seen = self.capture()
        self.assertIsNone(await gen.aclose())
        self.assertEqual(col, ["inner finally", "outer finally"])
        self.assertEqual(seen, [])

    async def test_python_async_delegate_has_its_aclose_awaited(self):
        m = await load("yf_close_awaits_python")
        col = []
        gen = m["outer"](py_waits(col), col)
        self.assertEqual(await gen.__anext__(), 1)
        seen = self.capture()
        self.assertIsNone(await gen.aclose())
        self.assertEqual(col, ["inner finally", "outer finally"])
        self.assertEqual(seen, [])

    async def test_delegate_cleanup_error_is_raised_from_the_close(self):
        m = await load("yf_close_raises")
        col = []
        gen = m["outer"](py_fails(col), col)
        self.assertEqual(await gen.__anext__(), 1)
        seen = self.capture()
        with self.assertRaises(ValueError) as caught:
            await gen.aclose()
        self.assertEqual(str(caught.exception), "delegate close failed")
        self.assertEqual(col, ["inner finally", "outer finally"])
        self.assertEqual(seen, [])

    async def test_delegate_that_yields_under_the_close_is_an_error(self):
        m = await load("yf_close_yields")
        col = []
        gen = m["outer"](m["inner_yields"](col), col)
        self.assertEqual(await gen.__anext__(), 1)
        with self.assertRaises(RuntimeError) as caught:
            await gen.aclose()
        self.assertEqual(
            str(caught.exception), "async generator ignored GeneratorExit")
        self.assertEqual(col, ["inner finally", "outer finally"])


class TestYieldFromCloseWithNoLoop(unittest.TestCase):
    """
    A delegating generator dropped with no loop running
    """

    def capture(self):
        """
        Install a recording unraisable hook after clearing garbage that
        has nothing to do with the test
        """

        gc.collect()
        seen = []
        prior = sys.unraisablehook
        sys.unraisablehook = lambda u: seen.append(
            (type(u.exc_value), str(u.exc_value)))
        self.addCleanup(setattr, sys, "unraisablehook", prior)
        return seen

    def test_dropped_delegating_generator_closes_its_delegate(self):
        m = asyncio.run(load("yf_close_no_loop"))
        col = []
        g = iter(m["outer"](m["inner"](col), col))
        self.assertEqual(next(g), 1)
        del g
        gc.collect()
        self.assertEqual(col, ["inner finally", "outer finally"])

    def test_koskari_delegate_cleanup_that_awaits_is_refused(self):
        m = asyncio.run(load("yf_close_no_loop_koskari_waits"))
        col = []
        delegate = m["inner_waits"](col)
        g = iter(m["outer"](delegate, col))
        self.assertEqual(next(g), 1)
        seen = self.capture()
        del g
        gc.collect()
        self.assertEqual(col, ["outer finally"])
        self.assertEqual(
            seen, [(RuntimeError, "async generator ignored GeneratorExit")])
        with self.assertRaises(StopIteration):
            next(iter(delegate))

    def test_python_delegate_cleanup_that_awaits_is_refused(self):
        m = asyncio.run(load("yf_close_no_loop_python_waits"))
        col = []
        g = iter(m["outer"](py_waits(col), col))
        self.assertEqual(next(g), 1)
        seen = self.capture()
        del g
        gc.collect()
        self.assertEqual(col, ["outer finally"])
        self.assertEqual(
            seen, [(RuntimeError, "async generator ignored GeneratorExit")])


# The end.
