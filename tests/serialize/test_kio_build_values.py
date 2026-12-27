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
tests.serialize.test_kio_build_values

BUILD_VALUES and BUILD_VALUES_STAR through a .kio: the rows read back
as they were written and build the same values object.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import io
import unittest

import pytest

from koskari.lib import OpCode, demand_call, values
from koskari.serialize import dump_kio, load_kio

from .. import make_callable
from ..lib.opcode import build_expr


pytestmark = pytest.mark.phase_compile


def through_kio(code):
    buf = io.BytesIO()
    dump_kio(buf, [code])
    buf.seek(0)
    return load_kio(buf).codes[0]


class TestKioBuildValues(unittest.TestCase):

    def test_build_values_roundtrip(self):
        code, ns = build_expr([
            ["CONST", "pizza"],
            ["CONST", 2],
            ["BUILD_VALUES", (1, ("beer",), 0, 0)],
            ["RETURN", 1],
        ])
        loaded = through_kio(code)
        self.assertEqual(
            [row for row in loaded.soften()
             if row[0] == OpCode.BUILD_VALUES],
            [(OpCode.BUILD_VALUES, (1, ("beer",), 0, 0))])
        self.assertEqual(
            demand_call(make_callable(loaded, ns)), values("pizza", beer=2))


    def test_build_values_star_roundtrip(self):
        code, ns = build_expr([
            ["CONST", ("pizza",)],
            ["CONST", 3],
            ["BUILD_KWDS_NAMES", ("tacos",)],
            ["BUILD_VALUES_STAR", 3],
            ["RETURN", 1],
        ])
        loaded = through_kio(code)
        self.assertEqual(
            [row for row in loaded.soften()
             if row[0] == OpCode.BUILD_VALUES_STAR],
            [(OpCode.BUILD_VALUES_STAR, 3)])
        self.assertEqual(
            demand_call(make_callable(loaded, ns)), values("pizza", tacos=3))


# The end.
