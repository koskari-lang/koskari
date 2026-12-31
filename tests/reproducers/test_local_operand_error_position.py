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
tests.reproducers.test_local_operand_error_position

An error raised while a function reads its locals reports the line
of the form that raised, not the line of the form before it: an
unbound local among a call's arguments, an unorderable comparison of
two locals, a missing attribute of a local, and an in-place update of
a local's attribute that fails after earlier updates succeeded.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import traceback
import unittest

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


FILENAME = "/nonexistent/local_operand_error_position.ki"


SOURCE = '''class Box [object]:
    def __init__ [self]:
        set! self.tacos 100


def packed [pizza]:
    var seen (list)

    var out (max pizza
                 beer)
    var beer 2
    out


def ordered [pizza beer]:
    var seen (list)

    if (< pizza beer):
        1
        2


def missing [box]:
    var seen (list)

    box.beer


def divide [box n]:
    var seen (list)

    set! box.tacos (// box.tacos n)
    box.tacos
'''


def trace_lines(exc):
    entries = [frame.f_globals.get("__koskari_trace__")
               for frame, _ in traceback.walk_tb(exc.__traceback__)]
    return [e.get("line") for e in entries if isinstance(e, dict)]


class TestLocalOperandErrorPosition(unittest.IsolatedAsyncioTestCase):

    async def asyncSetUp(self):
        self.module = new_module("local_operand_error_position")
        vars(self.module)["__file__"] = FILENAME
        await load_module_source_async(self.module, SOURCE)


    async def error_from(self, exc_type, fn, *args):
        # caught here rather than by assertRaises, which clears the
        # traceback the lines are read from
        try:
            await fn(*args)
        except exc_type as exc:
            return exc
        self.fail(f"{exc_type.__name__} not raised")


    async def test_unbound_local_among_call_arguments(self):
        err = await self.error_from(NameError, self.module.packed, 1)
        self.assertEqual([9], sorted(set(trace_lines(err))))


    async def test_unorderable_locals(self):
        err = await self.error_from(
            TypeError, self.module.ordered, 1, "pizza")
        self.assertEqual([18], sorted(set(trace_lines(err))))


    async def test_missing_attribute_of_a_local(self):
        err = await self.error_from(
            AttributeError, self.module.missing, self.module.Box())
        self.assertEqual([26], sorted(set(trace_lines(err))))


    async def test_in_place_update_failing_after_successes(self):
        box = self.module.Box()
        for _ in range(8):
            self.assertEqual(100, await self.module.divide(box, 1))
        err = await self.error_from(
            ZeroDivisionError, self.module.divide, box, 0)
        self.assertEqual([32], sorted(set(trace_lines(err))))


# The end.
