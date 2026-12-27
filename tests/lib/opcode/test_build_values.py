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
tests.lib.opcode.test_build_values

BUILD_VALUES pops its positionals and its keyword values and pushes
the values object over them, the keyword values under the names its
row carries.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import sys

import pytest

from koskari.lib import values
from tests import make_callable
from tests.lib.opcode import CevalTest, build_expr


pytestmark = pytest.mark.phase_lib


class TestBuildValues(CevalTest):

    async def run_rows(self, rows):
        code, ns = build_expr(rows)
        return await make_callable(code, ns)()


    async def test_no_operands(self):
        result = await self.run_rows([
            ["BUILD_VALUES", (0, (), 0, 0)],
            ["RETURN", 1],
        ])
        self.assertIs(type(result), values)
        self.assertEqual(result, values())


    async def test_positionals_in_order(self):
        result = await self.run_rows([
            ["CONST", "pizza"],
            ["CONST", "beer"],
            ["CONST", "tacos"],
            ["BUILD_VALUES", (3, (), 0, 0)],
            ["RETURN", 1],
        ])
        self.assertIs(type(result), values)
        self.assertEqual(result, values("pizza", "beer", "tacos"))


    async def test_keywords_under_their_names(self):
        result = await self.run_rows([
            ["CONST", 1],
            ["CONST", 2],
            ["BUILD_VALUES", (0, ("pizza", "beer"), 0, 0)],
            ["RETURN", 1],
        ])
        self.assertEqual(result, values(pizza=1, beer=2))
        self.assertEqual(list(result.keys()), ["pizza", "beer"])


    async def test_positionals_then_keywords(self):
        result = await self.run_rows([
            ["CONST", "pizza"],
            ["CONST", "beer"],
            ["CONST", 3],
            ["BUILD_VALUES", (2, ("tacos",), 0, 0)],
            ["RETURN", 1],
        ])
        self.assertEqual(result, values("pizza", "beer", tacos=3))


    async def test_leaves_the_stack_beneath(self):
        result = await self.run_rows([
            ["CONST", "under"],
            ["CONST", 1],
            ["CONST", 2],
            ["BUILD_VALUES", (1, ("beer",), 0, 0)],
            ["RETURN", 2],
        ])
        self.assertEqual(result, ("under", values(1, beer=2)))


    async def test_operands_are_released_once(self):
        """
        The positionals move into the values object and the keyword
        values are held by it alone, so a held operand's refcount
        returns to where it started once the result is dropped
        """

        pos = object()
        kwd = object()
        before = (sys.getrefcount(pos), sys.getrefcount(kwd))
        code, ns = build_expr([
            ["CONST", pos],
            ["CONST", kwd],
            ["BUILD_VALUES", (1, ("tacos",), 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        result = await fn()
        self.assertIs(result[0], pos)
        self.assertIs(result["tacos"], kwd)
        del result, fn, code, ns
        self.assertEqual(
            (sys.getrefcount(pos), sys.getrefcount(kwd)), before)


    async def test_non_str_name_is_the_class_error(self):
        """
        A name that is no str is refused as the values class refuses
        it, and the operands are released once
        """

        held = object()
        before = sys.getrefcount(held)
        code, ns = build_expr([
            ["CONST", held],
            ["BUILD_VALUES", (0, (7,), 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        with self.assertRaisesRegex(TypeError, "keywords must be strings"):
            await fn()
        del fn, code, ns
        self.assertEqual(sys.getrefcount(held), before)


    async def test_stack_underrun(self):
        code, ns = build_expr([
            ["CONST", 1],
            ["BUILD_VALUES", (3, (), 0, 0)],
            ["RETURN", 1],
        ])
        with self.assertRaises(RuntimeError):
            await make_callable(code, ns)()


# The end.
