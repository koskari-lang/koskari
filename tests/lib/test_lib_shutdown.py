# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.


"""
Tests for the native types after the koskari.lib module object has died

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import os
import subprocess
import sys
import unittest

import pytest

from tests import needs_processes


pytestmark = pytest.mark.phase_lib


# The module object dies in interpreter shutdown, which only a process
# of its own can run to the end. The probes live in a directory of
# their own: a script's directory is first on its import path, and this
# one holds a package named opcode that would hide the standard one.
PROBE = os.path.join(
    os.path.dirname(__file__), "scripts", "lib_shutdown_probe.py")


OPS = (
    "symbol", "fresh_symbol", "gensym", "pair_repr", "pair_str",
    "values_repr", "ref")


@needs_processes
@unittest.skipIf(
    sys.version_info < (3, 10),
    "3.9 runs no collection after clearing thread contexts, so the"
    " probe's finalizer never runs")
class TestTypesOutliveModule(unittest.TestCase):
    """
    The static types and their instances hold no reference to the
    module object, so they stay usable after it is collected
    """

    def run_op(self, op):
        return subprocess.run(
            [sys.executable, PROBE, op],
            capture_output=True, text=True)

    def test_finalizer_after_module_collection(self):
        for op in OPS:
            with self.subTest(op=op):
                proc = self.run_op(op)
                self.assertEqual(proc.returncode, 0, proc.stderr)
                self.assertTrue(
                    proc.stderr.startswith("ok "), proc.stderr)


# The module dict of koskari.lib is emptied in interpreter shutdown; the
# probe's finalizer runs Koskari code after that.
EXCEPTION_PROBE = os.path.join(
    os.path.dirname(__file__), "scripts", "exception_shutdown_probe.py")


EXCEPTION_OPS = {
    "catch": "ok 'caught'",
    "apply": "ok 'beer'",
    "dead": "ok 'KoskariContinuationDead'",
    "sync": "ok 'KoskariSyncViolation'",
}


@needs_processes
@unittest.skipIf(
    sys.version_info < (3, 10),
    "3.9 runs no collection after clearing thread contexts, so the"
    " probe's finalizer never runs")
class TestExceptionClassesOutliveModuleDict(unittest.TestCase):
    """
    The extension holds its exception classes itself, so a finalizer
    that runs Koskari code after the module dict is emptied still
    raises and catches through them
    """

    def run_op(self, op):
        # the debug allocator fills freed memory, so a read through a
        # released class faults instead of passing by chance
        env = dict(os.environ, PYTHONMALLOC="debug")
        return subprocess.run(
            [sys.executable, EXCEPTION_PROBE, op],
            capture_output=True, text=True, env=env)

    def test_finalizer_after_module_dict_emptied(self):
        for op, expected in EXCEPTION_OPS.items():
            with self.subTest(op=op):
                proc = self.run_op(op)
                self.assertEqual(proc.returncode, 0, proc.stderr)
                self.assertEqual(proc.stderr, expected)


# The end.
