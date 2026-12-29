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
tests.reproducers.test_list_cleared_under_read

A finalizer clears a list while an instruction is reading it. A star
unpack raises ValueError, as Python's does. The rest of a sequence
pattern is read within the list's live size, so it is empty. A
wildcard import binds the names it had reached, as Python's does.

Before 3.12 an allocation runs a collection itself, so the finalizer
of a garbage cycle can run inside the allocation an instruction makes
between taking the list's length and reading its items. From 3.12 a
collection waits for the interpreter's loop and those two tests have
no way to place one there.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import gc
import os
import sys
import types
import unittest

import pytest

from koskari.cli.host import run_file_async
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers


_SCRIPTS = os.path.join(os.path.dirname(__file__), 'scripts')


class Wiper:
    """
    Clears the list it watches when it is finalized
    """

    def __init__(self, target):
        self.target = target

    def __del__(self):
        self.target.clear()


def drop_cycle(target):
    """
    Leaves a Wiper over target as an unreachable cycle
    """

    wiper = Wiper(target)
    wiper.me = wiper


class TestListClearedByCollection(unittest.IsolatedAsyncioTestCase):

    async def asyncSetUp(self):
        mod = new_module('list_cleared_under_read')
        await run_file_async(
            mod, os.path.join(_SCRIPTS, 'list_cleared_under_read.ki'))
        self.calls = vars(mod)

        # the script's functions enable the collector themselves, so
        # the next allocation that can collect is the instruction's
        thresholds = gc.get_threshold()
        self.addCleanup(gc.enable)
        self.addCleanup(gc.set_threshold, *thresholds)
        gc.disable()
        gc.set_threshold(1)

    @unittest.skipIf(
        sys.version_info >= (3, 12),
        "an allocation runs no collection")
    async def test_star_unpack(self):
        order = ["pizza", "beer", "tacos"]
        drop_cycle(order)

        with self.assertRaises(ValueError):
            await self.calls['split'](order)

    @unittest.skipIf(
        sys.version_info >= (3, 12),
        "an allocation runs no collection")
    async def test_sequence_pattern_rest(self):
        order = ["pizza", "beer", "tacos"] * 10
        drop_cycle(order)

        self.assertEqual((), await self.calls['rest-of'](order))


class TestWildcardImportAllCleared(unittest.IsolatedAsyncioTestCase):

    async def test_names_bound_up_to_the_clear(self):
        names = ["pizza", "beer", "tacos"]
        stand = types.ModuleType('tacostand')
        stand.__all__ = names
        stand.pizza = "margherita"
        stand.beer = "stout"
        stand.tacos = "al pastor"
        sys.modules['tacostand'] = stand
        self.addCleanup(sys.modules.pop, 'tacostand')

        # storing the imported pizza releases this one
        mod = new_module('wildcard_import_all_cleared')
        vars(mod)['pizza'] = Wiper(names)
        await run_file_async(
            mod, os.path.join(_SCRIPTS, 'wildcard_import_all_cleared.ki'))

        self.assertEqual("margherita", vars(mod)['pizza'])
        self.assertEqual([], names)


# The end.
