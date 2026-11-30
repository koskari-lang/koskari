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
tests.reproducers.test_dyn_wind_handled_exception

A dyn-wind's after segment run because an exception is leaving the body
runs as a handler of that exception, as a Python finally block does:
sys.exc_info() shows it, a bare raise raises it again, and an exception
raised in its place carries it as context. When the segment is done the
handled exception is what it was before. A segment run by a normal
leave sees no exception of the body's

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import sys
import unittest

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
(import-from asyncio sleep)
(import sys)


(def seen []
  (repr (item (sys.exc_info) 1)))


(def leaves [log fail]
  (try
    (dyn-wind
      (before: (log.append #("before" (seen))))
      (body: (if fail (raise (ValueError "body")) "value"))
      (after: (log.append #("after" (seen)))))
    ([e ValueError] (log.append #("caught" (repr e) (seen)))))
  (log.append #("done" (seen)))
  log)


(def returns [log]
  (try
    (raise (KeyError "outer"))
    ([e KeyError]
      (dyn-wind
        (before: None)
        (body: (return log))
        (after: (log.append #("after" (seen))))))))


(def inside_handler [log]
  (try
    (raise (KeyError "outer"))
    ([e KeyError]
      (try
        (dyn-wind
          (before: None)
          (body: (raise (ValueError "body")))
          (after: (log.append #("after" (seen)))))
        ([e ValueError] (log.append #("caught" (seen)))))
      (log.append #("handler" (seen)))))
  (log.append #("done" (seen)))
  log)


(def reraises [log]
  (dyn-wind
    (before: None)
    (body: (raise (ValueError "body")))
    (after:
      (log.append "after")
      (raise))))


(def replaces [log]
  (dyn-wind
    (before: None)
    (body: (raise (ValueError "body")))
    (after: (raise (KeyError "after")))))


(def awaits [log]
  (try
    (dyn-wind
      (before: None)
      (body: (raise (ValueError "body")))
      (after:
        (log.append #("after" (seen)))
        (await (sleep 0))
        (log.append #("woken" (seen)))))
    ([e ValueError] (log.append #("caught" (seen)))))
  (log.append #("done" (seen)))
  log)


(def exits [log]
  (with [c (Reraiser)]
    (raise (ValueError "body"))))
"""


BODY = "ValueError('body')"


class Reraiser:
    """
    A context manager whose exit raises the exception it is given
    """

    def __enter__(self):
        return self


    def __exit__(self, exc_type, exc, tb):
        raise exc


async def load():
    """
    The module of functions under test, with its Python helper
    """

    module = new_module("dyn_wind_handled_exception")
    vars(module)["__file__"] = "<dyn_wind_handled_exception>"
    vars(module).update(Reraiser=Reraiser)
    await load_module_source_async(module, SRC)
    return module


class TestDynWindHandledException(unittest.IsolatedAsyncioTestCase):

    async def asyncSetUp(self):
        self.mod = await load()


    async def test_after_sees_the_exception_leaving_the_body(self):
        self.assertEqual(await self.mod.leaves([], [1]), [
            ("before", "None"), ("after", BODY),
            ("caught", BODY, BODY), ("done", "None")])
        self.assertIsNone(sys.exc_info()[1])


    async def test_after_sees_nothing_on_a_normal_leave(self):
        self.assertEqual(await self.mod.leaves([], []), [
            ("before", "None"), ("after", "None"), ("done", "None")])


    async def test_after_run_by_a_return_handles_nothing_of_its_own(self):
        """
        The return leaves a dyn-wind written inside a handler: its after
        segment sees the handler's exception, as any code there does
        """

        self.assertEqual(
            await self.mod.returns([]), [("after", "KeyError('outer')")])
        self.assertIsNone(sys.exc_info()[1])


    async def test_enclosing_handler_has_its_exception_back(self):
        outer = "KeyError('outer')"

        self.assertEqual(await self.mod.inside_handler([]), [
            ("after", BODY), ("caught", BODY),
            ("handler", outer), ("done", "None")])


    async def test_bare_raise_in_after_raises_it_again(self):
        log = []
        with self.assertRaises(ValueError) as raised:
            await self.mod.reraises(log)
        self.assertEqual(str(raised.exception), "body")
        self.assertIsNone(raised.exception.__context__)
        self.assertEqual(log, ["after"])
        self.assertIsNone(sys.exc_info()[1])


    async def test_exception_raised_in_after_carries_it_as_context(self):
        with self.assertRaises(KeyError) as raised:
            await self.mod.replaces([])
        self.assertEqual(repr(raised.exception.__context__), BODY)
        self.assertIsNone(sys.exc_info()[1])


    async def test_after_that_awaits_sees_it_when_it_wakes(self):
        self.assertEqual(await self.mod.awaits([]), [
            ("after", BODY), ("woken", BODY),
            ("caught", BODY), ("done", "None")])
        self.assertIsNone(sys.exc_info()[1])


    async def test_exit_raising_what_it_was_given_makes_no_cycle(self):
        with self.assertRaises(ValueError) as raised:
            await self.mod.exits([])
        self.assertEqual(str(raised.exception), "body")
        self.assertIsNone(raised.exception.__context__)


# The end.
