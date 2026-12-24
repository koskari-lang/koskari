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
tests.pyodide.test_first_use_in_task

Runs the first_use_in_task script in a Pyodide process of its own and
checks that it finished. This process has used Koskari on its main
thread state already, so it cannot be the one in which a task makes the
first use. Python cannot spawn a process on Emscripten; Node can, so
the child is started through Node's child_process module.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import json
import sys
import unittest
from pathlib import Path

import pytest


pytestmark = pytest.mark.phase_reproducers


SCRIPT = Path(__file__).with_name("first_use_in_task.py")

SPAWN = """
(program, args) => {
  const child_process = process.getBuiltinModule("node:child_process");
  const done = child_process.spawnSync(
    program, args.toJs(), {encoding: "utf8", maxBuffer: 1 << 26});
  return JSON.stringify({
    status: done.status,
    out: String(done.stdout),
    err: String(done.stderr),
    error: done.error ? String(done.error) : null});
}
"""


def run_python(*args):
    """
    Run this Pyodide python with args as a child process, to its end

    :return: a dict of its exit status, its output as out and err, and
      error, the reason it could not be started or None
    """

    from pyodide.code import run_js

    return json.loads(run_js(SPAWN)(sys.executable, list(args)))


class TestFirstUseInTask(unittest.TestCase):

    def test_later_tasks_run_after_the_first_has_ended(self):
        done = run_python("-BI", str(SCRIPT))
        self.assertIsNone(done['error'])
        # a memory fault's report runs to megabytes; its cause leads it
        self.assertEqual(
            (done['status'], done['out'].split()[-1:]), (0, ["DONE"]),
            done['err'][:2000])


# The end.
