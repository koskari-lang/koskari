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
tests.dis.test_dis_build_values

koskari.dis over BUILD_VALUES and BUILD_VALUES_STAR rows.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import io
import unittest

import pytest

from koskari.importer import install
from tests.lib.opcode import build_code


pytestmark = pytest.mark.phase_reproducers


async def dis_text(rows):
    install()
    import koskari.dis as dis

    buf = io.StringIO()
    await dis.dis(build_code(rows), file=buf)
    return buf.getvalue()


class TestDisBuildValues(unittest.IsolatedAsyncioTestCase):

    async def test_build_values_row(self):
        text = await dis_text([
            ["CONST", "pizza"],
            ["CONST", 2],
            ["BUILD_VALUES", (1, ("beer",), 0, 0)],
            ["RETURN", 1],
        ])
        self.assertRegex(
            text, r'BUILD_VALUES\s+\d+ \(1, c#\d+ \(#\("beer"\)\), 0, 0\)')


    async def test_build_values_star_row(self):
        text = await dis_text([
            ["CONST", ("pizza",)],
            ["BUILD_VALUES_STAR", 1],
            ["RETURN", 1],
        ])
        self.assertRegex(text, r"BUILD_VALUES_STAR\s+1\b")


# The end.
