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
tests.pyodide.conftest

The tests in this package cover behavior that exists only under
Pyodide. Every one of them is skipped on any other platform

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


from pathlib import Path

import pytest

from tests import EMSCRIPTEN


PACKAGE = Path(__file__).parent


def pytest_collection_modifyitems(items):
    """
    Mark every test of this package as skipped when not under Pyodide
    """

    if EMSCRIPTEN:
        return

    skip = pytest.mark.skip(reason="runs only under Pyodide")
    for item in items:
        if PACKAGE in item.path.parents:
            item.add_marker(skip)


# The end.
