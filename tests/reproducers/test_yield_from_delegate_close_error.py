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
A yield-from delegate whose close raises is raised or reported, not
dropped

A generator delegating to a Python generator closes the delegate when
it is closed. An explicit close raises the delegate's error to its
caller, as a Python generator's close does. An abandoned generator has
no caller: where an event loop is running, the loop closes it in a
task and reports the task's error; where none is, the error is handed
to sys.unraisablehook the way a finalizer error is.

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
(def outer [] (yield-from (inner)))
"""


def inner():
    try:
        yield 1
        yield 2
    finally:
        raise ValueError("delegate close failed")


async def load():
    module = new_module("yield_from_delegate_close_error")
    vars(module)["__file__"] = "<yield_from_delegate_close_error>"
    vars(module)["inner"] = inner
    await load_module_source_async(module, SRC, layout=False)
    return vars(module)


def capture(test):
    """
    Install a recording unraisable hook for the test after clearing
    garbage that has nothing to do with it
    """

    gc.collect()
    seen = []
    prior = sys.unraisablehook
    sys.unraisablehook = seen.append
    test.addCleanup(setattr, sys, "unraisablehook", prior)
    return seen


class TestYieldFromDelegateCloseError(unittest.IsolatedAsyncioTestCase):

    async def asyncSetUp(self):
        self.handled = []
        asyncio.get_running_loop().set_exception_handler(self.handle)

    def handle(self, loop, context):
        exc = context.get("exception")
        self.handled.append((context["message"], type(exc), str(exc)))

    async def test_explicit_close_raises_close_error(self):
        mod = await load()
        gen = mod["outer"]()
        self.assertEqual(await gen.__anext__(), 1)
        seen = capture(self)
        with self.assertRaisesRegex(ValueError, "delegate close failed"):
            await gen.aclose()
        self.assertEqual(seen, [])
        self.assertEqual(self.handled, [])

    async def test_abandoned_delegation_reports_close_error_to_loop(self):
        mod = await load()
        gen = mod["outer"]()
        self.assertEqual(await gen.__anext__(), 1)
        seen = capture(self)
        del gen
        gc.collect()
        # the dropped generator closes in the aclose task the running
        # loop's finalizer hook schedules; the task fails, and reports
        # to the loop once it is collected
        for _ in range(5):
            await asyncio.sleep(0)
        gc.collect()
        self.assertEqual(self.handled, [(
            "Task exception was never retrieved",
            ValueError,
            "delegate close failed")])
        self.assertEqual(seen, [])


class TestYieldFromDelegateCloseErrorNoLoop(unittest.TestCase):
    """
    The same closes with no event loop running, the generator stepped
    through its sync surface
    """

    def start(self):
        mod = asyncio.run(load())
        it = iter(mod["outer"]())
        self.assertEqual(next(it), 1)
        return it

    def test_explicit_close_raises_close_error(self):
        it = self.start()
        seen = capture(self)
        with self.assertRaisesRegex(ValueError, "delegate close failed"):
            it.close()
        self.assertEqual(seen, [])

    def test_abandoned_delegation_reports_close_error(self):
        it = self.start()
        seen = capture(self)
        del it
        gc.collect()
        self.assertEqual(len(seen), 1)
        report = seen[0]
        self.assertIsInstance(report.exc_value, ValueError)
        self.assertIn("delegate close failed", str(report.exc_value))
        if sys.version_info >= (3, 14):
            # the report names the generator in its message and passes
            # no object
            self.assertIsNone(report.object)
            self.assertTrue(report.err_msg.startswith(
                "Exception ignored while closing generator "))
            self.assertIn("outer", report.err_msg)
        else:
            self.assertEqual(report.object.__name__, "outer")


# The end.
