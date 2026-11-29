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
A generator closed again from a local's finalizer while it is torn down

A generator whose cleanup suspends cannot honor a close, and its frame
is then freed without the rest of the cleanup. A local of that frame
whose __del__ closes the same generator through another iterator runs
inside that teardown. While the generator is still being torn down
the second close is refused, as Python refuses a generator that is
already running; once it is finished the second close does nothing,
as closing a finished generator does. The first close completes
either way.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import gc
import sys
import unittest

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
def yields_in_cleanup [obj]:
    try:
        (yield 1)
    finally:
        (yield 2)

def yields_twice_in_cleanup [obj]:
    try:
        (yield 1)
    finally:
        try:
            (yield 2)
        finally:
            (yield 3)

def awaits_in_cleanup [obj]:
    try:
        (await (Suspend))
        (yield 1)
    finally:
        (await (Suspend))
"""


class Suspend:
    def __await__(self):
        yield "suspended"


class Dropper:
    """
    Closes the iterator its holder names when it is finalized, and
    records how that close ended
    """

    def __init__(self, holder, log):
        self.holder = holder
        self.log = log

    def __del__(self):
        other = self.holder.pop("other", None)
        if other is None:
            return
        try:
            other.close()
        except BaseException as exc:
            self.log.append(type(exc).__name__)
        else:
            self.log.append("closed")


async def load():
    module = new_module("generator_close_from_local_del")
    vars(module)["__file__"] = "<generator_close_from_local_del>"
    vars(module)["Suspend"] = Suspend
    await load_module_source_async(module, SRC)
    return vars(module)


class TestGeneratorCloseFromLocalDel(unittest.IsolatedAsyncioTestCase):

    async def test_cleanup_that_yields(self):
        mod = await load()
        holder = {}
        log = []
        gen = mod["yields_in_cleanup"](Dropper(holder, log))
        step = iter(gen)
        holder["other"] = iter(gen)

        self.assertEqual(next(step), 1)
        with self.assertRaisesRegex(RuntimeError, "ignored GeneratorExit"):
            step.close()
        self.assertEqual(log, ["RuntimeError"])

        del gen, step
        gc.collect()

    async def test_cleanup_that_yields_twice(self):
        mod = await load()
        holder = {}
        log = []
        gen = mod["yields_twice_in_cleanup"](Dropper(holder, log))
        step = iter(gen)
        holder["other"] = iter(gen)

        # the teardown's own close is refused by the second yield, and
        # has no caller to raise into
        seen = []
        self.addCleanup(setattr, sys, "unraisablehook", sys.unraisablehook)
        sys.unraisablehook = seen.append

        self.assertEqual(next(step), 1)
        with self.assertRaisesRegex(RuntimeError, "ignored GeneratorExit"):
            step.close()
        self.assertEqual(log, ["RuntimeError"])
        self.assertEqual(
            [str(unraisable.exc_value) for unraisable in seen],
            ["async generator ignored GeneratorExit"])

        del gen, step
        gc.collect()

    async def test_cleanup_that_awaits(self):
        mod = await load()
        holder = {}
        log = []
        gen = mod["awaits_in_cleanup"](Dropper(holder, log))
        step = gen.__anext__()
        holder["other"] = iter(gen)

        # the abandoned step finishes the generator before its chain
        # is freed, so the second close finds nothing to close
        self.assertEqual(step.send(None), "suspended")
        with self.assertRaisesRegex(RuntimeError, "ignored GeneratorExit"):
            step.close()
        self.assertEqual(log, ["closed"])

        del gen, step
        gc.collect()


# The end.
