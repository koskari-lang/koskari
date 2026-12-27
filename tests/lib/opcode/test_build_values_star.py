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
tests.lib.opcode.test_build_values_star

BUILD_VALUES_STAR pushes the values object over a built tuple of
positionals and a built dict of keywords, each present per its flag.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import sys

import pytest

from koskari.lib import values
from tests import make_callable
from tests.lib.opcode import CevalTest, build_expr


pytestmark = pytest.mark.phase_lib


class TestBuildValuesStar(CevalTest):

    async def run_rows(self, rows):
        code, ns = build_expr(rows)
        return await make_callable(code, ns)()


    async def test_neither(self):
        result = await self.run_rows([
            ["BUILD_VALUES_STAR", 0],
            ["RETURN", 1],
        ])
        self.assertIs(type(result), values)
        self.assertEqual(result, values())


    async def test_positionals_only(self):
        result = await self.run_rows([
            ["CONST", ("pizza", "beer")],
            ["BUILD_VALUES_STAR", 1],
            ["RETURN", 1],
        ])
        self.assertIs(type(result), values)
        self.assertEqual(result, values("pizza", "beer"))


    async def test_keywords_only(self):
        result = await self.run_rows([
            ["CONST", 1],
            ["BUILD_KWDS_NAMES", ("tacos",)],
            ["BUILD_VALUES_STAR", 2],
            ["RETURN", 1],
        ])
        self.assertEqual(result, values(tacos=1))


    async def test_both(self):
        result = await self.run_rows([
            ["CONST", "pizza"],
            ["BUILD_ARGS", 1],
            ["CONST", 2],
            ["BUILD_KWDS_NAMES", ("beer",)],
            ["BUILD_VALUES_STAR", 3],
            ["RETURN", 1],
        ])
        self.assertEqual(result, values("pizza", beer=2))


    async def test_positionals_from_a_constant_tuple(self):
        toppings = ("pizza", "beer", "tacos")
        code, ns = build_expr([
            ["CONST", toppings],
            ["BUILD_VALUES_STAR", 1],
            ["RETURN", 1],
        ])
        result = await make_callable(code, ns)()
        self.assertEqual(tuple(result), toppings)


    async def test_non_str_key_is_the_class_error(self):
        held = object()
        before = sys.getrefcount(held)
        code, ns = build_expr([
            ["CONST", 7],
            ["CONST", held],
            ["BUILD_KWDS", 1],
            ["BUILD_VALUES_STAR", 2],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        with self.assertRaisesRegex(TypeError, "keywords must be strings"):
            await fn()
        del fn, code, ns
        self.assertEqual(sys.getrefcount(held), before)


    async def test_operands_are_released_once(self):
        pos = object()
        kwd = object()
        before = (sys.getrefcount(pos), sys.getrefcount(kwd))
        code, ns = build_expr([
            ["CONST", pos],
            ["BUILD_ARGS", 1],
            ["CONST", kwd],
            ["BUILD_KWDS_NAMES", ("tacos",)],
            ["BUILD_VALUES_STAR", 3],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        result = await fn()
        self.assertIs(result[0], pos)
        self.assertIs(result["tacos"], kwd)
        del result, fn, code, ns
        self.assertEqual(
            (sys.getrefcount(pos), sys.getrefcount(kwd)), before)


    async def test_stack_underrun(self):
        code, ns = build_expr([
            ["BUILD_VALUES_STAR", 3],
            ["RETURN", 1],
        ])
        with self.assertRaises(RuntimeError):
            await make_callable(code, ns)()


# The end.
