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
tests.reproducers.test_wind_failure_at_yield

A generator's yield leaves the dyn-wind and dyn-with extents around it
and its next step enters them again. An action that raises while they
are left or entered is raised at the yield, as a throw is: a try, a
finally and a with inside the failing form take it as any raise, and a
generator resting in a yield-from hands it to its delegate. The failing
form's leaving action does not run for it, and the forms outside it are
left as the exception passes. When the step carried a throw or a close,
the action's exception is raised from the one the step carried

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import asyncio
import unittest

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
(def after_fails [log]
  (dyn-wind
    (before: (log.append "in"))
    (body:
      (try
        (begin (yield 1) (yield 2))
        (finally: (log.append "finally"))))
    (after:
      (log.append "out")
      (raise (ValueError "after")))))


(def before_fails [log fail]
  (dyn-wind
    (before:
      (log.append "in")
      (if fail (raise (ValueError "before")) None))
    (body:
      (try
        (begin (yield 1) (yield 2))
        (finally: (log.append "finally"))))
    (after: (log.append "out"))))


(def with_inside [log fail]
  (dyn-wind
    (before:
      (log.append "in")
      (if fail (raise (ValueError "before")) None))
    (body:
      (with [c (Ctx log)]
        (yield 1)
        (yield 2)))
    (after: (log.append "out"))))


(def outer_left [log fail]
  (dyn-wind
    (before: (log.append "a-in"))
    (body:
      (dyn-wind
        (before:
          (log.append "b-in")
          (if fail (raise (ValueError "before")) None))
        (body:
          (try
            (begin (yield 1) (yield 2))
            (finally: (log.append "finally"))))
        (after: (log.append "b-out"))))
    (after: (log.append "a-out"))))


(def caught_inside [log fail]
  (dyn-wind
    (before: (log.append "in"))
    (body:
      (try
        (begin (yield 1) (yield 2))
        ([e ValueError]
          (log.append (+ "caught:" (str e)))
          (yield "recovered"))))
    (after:
      (log.append "out")
      (if fail (raise (ValueError "after")) None))))


(def delegate [log]
  (try
    (begin (yield 1) (yield 2))
    (finally: (log.append "delegate finally"))))


(def delegate_catches [log]
  (try
    (begin (yield 1) (yield 2))
    ([e ValueError]
      (log.append (+ "delegate caught:" (str e)))
      (yield "from delegate"))))


(def delegating [inner log fail]
  (dyn-wind
    (before: (log.append "in"))
    (body: (yield-from inner))
    (after:
      (log.append "out")
      (if fail (raise (ValueError "after")) None))))
"""


class Ctx:
    """
    A context manager that logs its enter and its exit
    """

    def __init__(self, log):
        self.log = log


    def __enter__(self):
        self.log.append("enter")
        return self


    def __exit__(self, exc_type, exc, tb):
        self.log.append("exit")
        return False


async def load():
    """
    The module of generators under test, with its Python helper
    """

    module = new_module("wind_failure_at_yield")
    vars(module)["__file__"] = "<wind_failure_at_yield>"
    vars(module).update(Ctx=Ctx)
    await load_module_source_async(module, SRC)
    return module


class TestWindFailureAtYield(unittest.TestCase):
    """
    Stepped through the Python iterator, with no loop running
    """

    def setUp(self):
        self.mod = asyncio.run(load())


    def test_leaving_action_raising_runs_a_finally_inside(self):
        log = []
        it = iter(self.mod.after_fails(log))
        with self.assertRaises(ValueError) as raised:
            next(it)
        self.assertEqual(str(raised.exception), "after")
        self.assertEqual(log, ["in", "out", "finally"])
        with self.assertRaises(StopIteration):
            next(it)
        self.assertEqual(log, ["in", "out", "finally"])


    def test_entering_action_raising_runs_a_finally_inside(self):
        log = []
        fail = []
        it = iter(self.mod.before_fails(log, fail))
        self.assertEqual(next(it), 1)
        fail.append("before")
        with self.assertRaises(ValueError) as raised:
            next(it)
        self.assertEqual(str(raised.exception), "before")
        self.assertIsNone(raised.exception.__cause__)
        self.assertEqual(log, ["in", "out", "in", "finally"])
        with self.assertRaises(StopIteration):
            next(it)


    def test_entering_action_raising_at_a_close_runs_a_finally_inside(self):
        log = []
        fail = []
        it = iter(self.mod.before_fails(log, fail))
        self.assertEqual(next(it), 1)
        fail.append("before")
        with self.assertRaises(ValueError) as raised:
            it.close()
        self.assertEqual(str(raised.exception), "before")
        self.assertIsInstance(raised.exception.__cause__, GeneratorExit)
        self.assertEqual(log, ["in", "out", "in", "finally"])


    def test_entering_action_raising_at_a_throw_is_raised_from_it(self):
        log = []
        fail = []
        thrown = KeyError("thrown")
        it = iter(self.mod.before_fails(log, fail))
        self.assertEqual(next(it), 1)
        fail.append("before")
        with self.assertRaises(ValueError) as raised:
            it.throw(thrown)
        self.assertEqual(str(raised.exception), "before")
        self.assertIs(raised.exception.__cause__, thrown)
        self.assertEqual(log, ["in", "out", "in", "finally"])


    def test_entering_action_raising_exits_a_with_inside(self):
        log = []
        fail = []
        it = iter(self.mod.with_inside(log, fail))
        self.assertEqual(next(it), 1)
        fail.append("before")
        with self.assertRaises(ValueError):
            next(it)
        self.assertEqual(log, ["in", "enter", "out", "in", "exit"])


    def test_forms_outside_the_failing_one_are_left(self):
        log = []
        fail = []
        it = iter(self.mod.outer_left(log, fail))
        self.assertEqual(next(it), 1)
        fail.append("before")
        del log[:]
        with self.assertRaises(ValueError):
            next(it)
        self.assertEqual(log, ["a-in", "b-in", "finally", "a-out"])


    def test_leaving_action_raising_is_caught_inside_the_form(self):
        log = []
        fail = []
        it = iter(self.mod.caught_inside(log, fail))
        self.assertEqual(next(it), 1)
        fail.append("after")
        del log[:]
        self.assertEqual(next(it), "recovered")
        self.assertEqual(log, ["in", "out", "caught:after"])
        del fail[:]
        it.close()
        self.assertEqual(log, ["in", "out", "caught:after", "in", "out"])


    def test_leaving_action_raising_is_thrown_into_a_delegate(self):
        log = []
        fail = []
        it = iter(self.mod.delegating(
            self.mod.delegate(log), log, fail))
        self.assertEqual(next(it), 1)
        fail.append("after")
        del log[:]
        with self.assertRaises(ValueError) as raised:
            next(it)
        self.assertEqual(str(raised.exception), "after")
        self.assertEqual(log, ["in", "out", "delegate finally"])


    def test_a_delegate_may_catch_the_leaving_action_s_exception(self):
        log = []
        fail = []
        it = iter(self.mod.delegating(
            self.mod.delegate_catches(log), log, fail))
        self.assertEqual(next(it), 1)
        fail.append("after")
        del log[:]
        self.assertEqual(next(it), "from delegate")
        self.assertEqual(log, ["in", "out", "delegate caught:after"])
        del fail[:]
        it.close()
        self.assertEqual(
            log, ["in", "out", "delegate caught:after", "in", "out"])


# The end.
