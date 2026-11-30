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
tests.reproducers.test_unwind_await_under_demand

A step through the Python iterator over a generator is a demand step.
When an exception unwinds a dyn-with whose exit hands back an awaitable,
the await is refused: KoskariSyncViolation is raised in its place and
goes on unwinding, so the cleanup outside the dyn-with still runs. The
exception starts at the generator's re-entry, where a throw or a close
is raised once the extents around the yield are entered again, or where
an inner enter fails

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import asyncio
import unittest

import pytest

from koskari.lib import KoskariSyncViolation
from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
(def guarded [log]
  (try
    (dyn-with [c (SlowOnError log "ctx")]
      (yield 1)
      (yield 2))
    (finally: (log.append "outer finally"))))


(def nested [log fail]
  (try
    (dyn-with [o (SlowOnError log "outer")]
      (dyn-with [i (FailingEnter log fail)]
        (yield 1)
        (yield 2)))
    (finally: (log.append "outer finally"))))
"""


REFUSED = "async suspension is not allowed in demand_sync"


class Suspender:
    """
    A Python awaitable that suspends once and completes with False
    """

    def __await__(self):
        yield "suspended"
        return False


class SlowOnError:
    """
    A context manager that logs its enter and its exit, and whose exit
    hands back an awaitable when it is given an exception
    """

    def __init__(self, log, tag):
        self.log = log
        self.tag = tag


    def __enter__(self):
        self.log.append((self.tag, "enter"))
        return self


    def __exit__(self, exc_type, exc, tb):
        name = None if exc_type is None else exc_type.__name__
        self.log.append((self.tag, "exit", name))
        return False if exc_type is None else Suspender()


class FailingEnter:
    """
    A context manager whose enter raises once fail is non-empty
    """

    def __init__(self, log, fail):
        self.log = log
        self.fail = fail


    def __enter__(self):
        self.log.append(("inner", "enter"))
        if self.fail:
            raise ValueError("inner enter")
        return self


    def __exit__(self, exc_type, exc, tb):
        self.log.append(("inner", "exit"))
        return False


async def load():
    """
    The module of generators under test, with its Python helpers
    """

    module = new_module("unwind_await_under_demand")
    vars(module)["__file__"] = "<unwind_await_under_demand>"
    vars(module).update(SlowOnError=SlowOnError, FailingEnter=FailingEnter)
    await load_module_source_async(module, SRC)
    return module


class TestUnwindAwaitUnderDemand(unittest.TestCase):
    """
    An exit that suspends while an exception unwinds it, under a step
    from Python
    """

    def setUp(self):
        self.mod = asyncio.run(load())


    def test_throw_runs_the_cleanup_outside_the_refused_exit(self):
        log = []
        it = iter(self.mod.guarded(log))
        self.assertEqual(next(it), 1)
        del log[:]
        with self.assertRaises(KoskariSyncViolation) as raised:
            it.throw(ValueError("thrown"))
        self.assertEqual(str(raised.exception), REFUSED)
        self.assertEqual(log, [
            ("ctx", "enter"), ("ctx", "exit", "ValueError"),
            "outer finally"])
        with self.assertRaises(StopIteration):
            next(it)


    def test_close_runs_the_cleanup_outside_the_refused_exit(self):
        log = []
        it = iter(self.mod.guarded(log))
        self.assertEqual(next(it), 1)
        del log[:]
        with self.assertRaises(KoskariSyncViolation) as raised:
            it.close()
        self.assertEqual(str(raised.exception), REFUSED)
        self.assertEqual(log, [
            ("ctx", "enter"), ("ctx", "exit", "GeneratorExit"),
            "outer finally"])
        with self.assertRaises(StopIteration):
            next(it)


    def test_failed_enter_runs_the_cleanup_outside_the_refused_exit(self):
        log = []
        fail = []
        it = iter(self.mod.nested(log, fail))
        self.assertEqual(next(it), 1)
        fail.append("enter")
        del log[:]
        with self.assertRaises(KoskariSyncViolation) as raised:
            next(it)
        self.assertEqual(str(raised.exception), REFUSED)
        self.assertEqual(log, [
            ("outer", "enter"), ("inner", "enter"),
            ("outer", "exit", "ValueError"), "outer finally"])
        with self.assertRaises(StopIteration):
            next(it)


# The end.
