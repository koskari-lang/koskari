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
tests.reproducers.test_values_forms

return and yield with keyword arguments in functions that declare
the name values

Each builds its values object without reading the name, so a formal
or a var called values is only ever the value the program gave it. A
*: argument alone gives a tuple, and a *: over a generator written in
Koskari takes its elements on the evaluator that runs the form: a
step that awaits suspends the caller.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import os
import unittest

import pytest

from koskari.cli.host import run_file_async
from koskari.lib import demand_call, values
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'values_forms.ki')


class TestValuesForms(unittest.IsolatedAsyncioTestCase):

    async def load(self):
        mod = new_module('tests.reproducers.values_forms')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    async def test_return_with_a_formal_named_values(self):
        ns = await self.load()
        self.assertEqual(
            await ns['order-formal']("beer"),
            values(dish="pizza", drink="beer"))


    async def test_return_with_a_var_named_values(self):
        ns = await self.load()
        self.assertEqual(
            await ns['order-var'](), values(dish="pizza", drink="beer"))


    async def test_return_with_no_such_declaration(self):
        ns = await self.load()
        self.assertEqual(
            await ns['order-plain']("beer"),
            values(dish="pizza", drink="beer"))


    async def test_yield_with_a_formal_named_values(self):
        ns = await self.load()
        gen = ns['menu-formal']("beer")
        self.assertEqual(
            [v async for v in gen], [values(dish="tacos", drink="beer")])


    async def test_splat_of_a_generator_that_awaits(self):
        ns = await self.load()
        nap = ns['nap']
        result = await ns['spread-return'](nap)
        self.assertIs(type(result), tuple)
        self.assertEqual(result, ("pizza", "beer", "tacos"))
        self.assertEqual(
            await ns['spread-return-after'](nap),
            ("first", "pizza", "beer", "tacos"))
        self.assertEqual(
            [v async for v in ns['spread-yield'](nap)],
            [("pizza", "beer", "tacos")])
        self.assertEqual(
            await ns['spread-values'](nap),
            values("pizza", "beer", "tacos", count=3))
        self.assertEqual(
            await ns['spread-return-keyword'](nap),
            values("pizza", "beer", "tacos", count=3))


    async def test_splat_of_a_generator_on_demand(self):
        ns = await self.load()
        idle = ns['idle']
        result = demand_call(ns['spread-return'], idle)
        self.assertIs(type(result), tuple)
        self.assertEqual(result, ("pizza", "beer", "tacos"))
        self.assertEqual(
            demand_call(ns['spread-values'], idle),
            values("pizza", "beer", "tacos", count=3))


# The end.
