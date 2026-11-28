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
tests.compile.specials.test_for_each_close

A for-each that holds the only reference to its iterator closes it when
the loop is left early, by a break, a return or a raise, as part of
that exit: the iterator's cleanup has run before the code after the
loop does, with a loop running and without one, a cleanup that awaits
completes, and what a cleanup raises is raised from the exit. An
iterator something else holds is left open, an exhausted one is not
closed again, and a continuation transfer out of the loop closes
nothing

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import asyncio
import sys
import unittest

import pytest

from koskari.lib import KoskariSyncViolation, demand_call
from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_specials


SRC = """
(import-from asyncio sleep)

(def gen [log]
  (try
    (begin (yield 1) (yield 2) (yield 3))
    (finally: (log.append "finally"))))

(def gen_waits [log]
  (try
    (begin (yield 1) (yield 2))
    (finally:
      (await (sleep 0))
      (log.append "finally"))))

(def gen_waits_guarded [log]
  (try
    (begin (yield 1) (yield 2))
    (finally:
      (try
        (await (sleep 0))
        (finally: (log.append "rest"))))))

(def gen_raises [log]
  (try
    (begin (yield 1) (yield 2))
    (finally:
      (log.append "finally")
      (raise (ValueError "cleanup")))))

(def gen_yields [log]
  (try
    (begin (yield 1) (yield 2))
    (finally:
      (log.append "finally")
      (yield 99))))

(def gen_wound [log]
  (dyn-wind
    (before: (log.append "outer in"))
    (body:
      (dyn-wind
        (before: (log.append "inner in"))
        (body: (yield 1) (yield 2))
        (after: (log.append "inner out"))))
    (after: (log.append "outer out"))))

(def double [x] (* x 2))

(def break_fresh [make log]
  (for-each [x (make log)] (break))
  (log.append "after loop")
  log)

(def break_value [make log]
  (var r (for-each [x (make log)] (break (+ x 40))))
  (log.append "after loop")
  r)

(def return_fresh [make log]
  (for-each [x (make log)] (return "returned"))
  "fell through")

(def raise_fresh [make log]
  (for-each [x (make log)] (raise (KeyError "body")))
  "fell through")

(def tail_fresh [make log]
  (for-each [x (make log)] (return (double x)))
  "fell through")

(def reuse [make log]
  (var g (make log))
  (for-each [x g] (break))
  (log.append "after first")
  (var second (for-each [x g] (break x)))
  #(second g))

(def loop_over [it log]
  (for-each [x it] (break))
  (log.append "after loop")
  it)

(def exhaust [make log]
  (for-each [x (make log)]
    x
    (else: (log.append "else")))
  log)

(def raise_in_else [make log]
  (for-each [x (make log)]
    x
    (else: (raise (KeyError "else")))))

(def break_in_with [make log mgr]
  (for-each [x (make log)]
    (with [mgr] (break)))
  log)

(def break_in_finally [make log]
  (for-each [x (make log)]
    (try
      (break)
      (finally: (log.append "inner finally"))))
  log)

(def break_map [make log]
  (for-each [x (map str (make log))] (break))
  (log.append "after loop")
  log)

(def shift_out [make log]
  (var r (reset (for-each [x (make log)] (shift k "aborted"))))
  (log.append "after reset")
  r)

(def cc_out [make log]
  (var r (call/cc (lambda [escape]
    (for-each [x (make log)] (call escape "escaped")))))
  (log.append "after cc")
  r)

(def resumed_twice [make log]
  (reset
    (for-each [x (make log)]
      (shift k (begin (call k None) (call k None)))
      (break)))
  (log.append "after reset")
  log)

(def outer_gen [make log]
  (try
    (for-each [x (make log)] (yield x))
    (finally: (log.append "outer finally"))))
"""


def py_sync(log):
    try:
        yield 1
        yield 2
    finally:
        log.append("finally")


async def py_async(log):
    try:
        yield 1
        yield 2
    finally:
        await asyncio.sleep(0)
        log.append("finally")


class OnlyClose:
    """
    A plain iterator with a close method
    """

    def __init__(self, log):
        self.log = log

    def __iter__(self):
        return self

    def __next__(self):
        return 1

    def close(self):
        self.log.append("close")


class FailsToClose(OnlyClose):
    """
    A plain iterator whose close raises
    """

    def close(self):
        self.log.append("close")
        raise ValueError("close failed")


class Both(OnlyClose):
    """
    A plain iterator with both a close and an aclose
    """

    async def aclose(self):
        await asyncio.sleep(0)
        self.log.append("aclose")


class Neither:
    """
    A plain iterator with nothing to close it
    """

    def __init__(self, log):
        self.log = log

    def __iter__(self):
        return self

    def __next__(self):
        return 1


class Manager:
    """
    A context manager recording its exit
    """

    def __init__(self, log):
        self.log = log

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.log.append("exit")
        return False


class Unraisables:
    """
    Collects sys.unraisablehook reports for the extent of a block, each
    as the exception type and message
    """

    def __init__(self):
        self.seen = []

    def record(self, u):
        self.seen.append((type(u.exc_value), str(u.exc_value)))

    def __enter__(self):
        self.prior = sys.unraisablehook
        sys.unraisablehook = self.record
        return self

    def __exit__(self, *exc):
        sys.unraisablehook = self.prior
        return False


async def load():
    mod = new_module("for_each_close")
    vars(mod)["__file__"] = "<for_each_close>"
    await load_module_source_async(mod, SRC)
    return vars(mod)


class TestForEachCloseUnderALoop(unittest.IsolatedAsyncioTestCase):
    """
    The loop's own exit closes its iterator, with an event loop running
    """

    async def asyncSetUp(self):
        self.mod = await load()

    async def test_break_closes_before_the_code_after_the_loop(self):
        m = self.mod
        self.assertEqual(await m["break_fresh"](m["gen"], []),
                         ["finally", "after loop"])

    async def test_break_delivers_its_value(self):
        m = self.mod
        log = []
        self.assertEqual(await m["break_value"](m["gen"], log), 41)
        self.assertEqual(log, ["finally", "after loop"])

    async def test_return_closes_and_returns_its_value(self):
        m = self.mod
        log = []
        self.assertEqual(await m["return_fresh"](m["gen"], log), "returned")
        self.assertEqual(log, ["finally"])

    async def test_raise_closes_and_propagates(self):
        m = self.mod
        log = []
        with self.assertRaises(KeyError):
            await m["raise_fresh"](m["gen"], log)
        self.assertEqual(log, ["finally"])

    async def test_cleanup_that_awaits_completes_at_a_break(self):
        m = self.mod
        with Unraisables() as reports:
            self.assertEqual(await m["break_fresh"](m["gen_waits"], []),
                             ["finally", "after loop"])
        self.assertEqual(reports.seen, [])

    async def test_cleanup_that_awaits_completes_at_a_break_with_a_value(
            self):
        m = self.mod
        log = []
        self.assertEqual(await m["break_value"](m["gen_waits"], log), 41)
        self.assertEqual(log, ["finally", "after loop"])

    async def test_cleanup_that_awaits_completes_at_a_return(self):
        m = self.mod
        log = []
        with Unraisables() as reports:
            self.assertEqual(await m["return_fresh"](m["gen_waits"], log),
                             "returned")
        self.assertEqual(log, ["finally"])
        self.assertEqual(reports.seen, [])

    async def test_cleanup_that_awaits_completes_at_a_raise(self):
        m = self.mod
        log = []
        with Unraisables() as reports:
            with self.assertRaises(KeyError):
                await m["raise_fresh"](m["gen_waits"], log)
        self.assertEqual(log, ["finally"])
        self.assertEqual(reports.seen, [])

    async def test_break_winds_the_generator_in_and_out(self):
        # the generator's yield left its winds; the close enters them
        # again to raise at the yield, and leaves them as it unwinds
        m = self.mod
        self.assertEqual(
            await m["break_fresh"](m["gen_wound"], []),
            ["outer in", "inner in", "inner out", "outer out",
             "outer in", "inner in", "inner out", "outer out",
             "after loop"])

    async def test_cleanup_error_at_a_break_is_raised_from_the_exit(self):
        m = self.mod
        log = []
        with self.assertRaises(ValueError) as caught:
            await m["break_fresh"](m["gen_raises"], log)
        self.assertEqual(str(caught.exception), "cleanup")
        self.assertEqual(log, ["finally"])

    async def test_cleanup_error_at_a_return_is_raised_from_the_exit(self):
        m = self.mod
        log = []
        with self.assertRaises(ValueError) as caught:
            await m["return_fresh"](m["gen_raises"], log)
        self.assertEqual(str(caught.exception), "cleanup")
        self.assertEqual(log, ["finally"])

    async def test_cleanup_error_at_a_raise_supersedes_it(self):
        m = self.mod
        log = []
        with self.assertRaises(ValueError) as caught:
            await m["raise_fresh"](m["gen_raises"], log)
        self.assertEqual(str(caught.exception), "cleanup")
        # the cleanup raised while handling the close's GeneratorExit,
        # which was thrown while the body's KeyError was in flight
        closing = caught.exception.__context__
        self.assertIsInstance(closing, GeneratorExit)
        self.assertIsInstance(closing.__context__, KeyError)
        self.assertEqual(log, ["finally"])

    async def test_python_cleanup_error_at_a_raise_supersedes_it(self):
        m = self.mod
        log = []
        with self.assertRaises(ValueError) as caught:
            await m["raise_fresh"](FailsToClose, log)
        self.assertEqual(str(caught.exception), "close failed")
        self.assertIsInstance(caught.exception.__context__, KeyError)
        self.assertEqual(log, ["close"])

    async def test_cleanup_that_yields_is_an_error(self):
        m = self.mod
        log = []
        with self.assertRaises(RuntimeError) as caught:
            await m["break_fresh"](m["gen_yields"], log)
        self.assertIn("ignored GeneratorExit", str(caught.exception))
        self.assertEqual(log, ["finally"])

    async def test_reused_iterator_stays_usable(self):
        m = self.mod
        log = []
        second, g = await m["reuse"](m["gen"], log)
        self.assertEqual(second, 2)
        self.assertEqual(log, ["after first"])
        self.assertEqual(await g.__anext__(), 3)

    async def test_iterator_held_by_a_parameter_is_left_open(self):
        m = self.mod
        log = []
        it = await m["loop_over"](m["gen"](log), log)
        self.assertEqual(log, ["after loop"])
        self.assertEqual(await it.__anext__(), 2)

    async def test_exhausted_iterator_is_not_closed_again(self):
        m = self.mod
        with Unraisables() as reports:
            self.assertEqual(await m["exhaust"](m["gen"], []),
                             ["finally", "else"])
            self.assertEqual(await m["exhaust"](OnlyClose_once, []),
                             ["else"])
        self.assertEqual(reports.seen, [])

    async def test_raise_in_the_else_clause_closes_nothing(self):
        m = self.mod
        log = []
        with self.assertRaises(KeyError):
            await m["raise_in_else"](OnlyClose_once, log)
        self.assertEqual(log, [])

    async def test_break_across_a_with_exits_it_first(self):
        m = self.mod
        log = []
        self.assertEqual(
            await m["break_in_with"](m["gen"], log, Manager(log)),
            ["exit", "finally"])

    async def test_break_across_a_finally_runs_it_first(self):
        m = self.mod
        self.assertEqual(await m["break_in_finally"](m["gen"], []),
                         ["inner finally", "finally"])

    async def test_shift_abort_closes_nothing(self):
        m = self.mod
        log = []
        self.assertEqual(await m["shift_out"](m["gen"], log), "aborted")
        self.assertEqual(log, ["after reset"])

    async def test_call_cc_escape_closes_nothing(self):
        m = self.mod
        log = []
        self.assertEqual(await m["cc_out"](m["gen"], log), "escaped")
        self.assertEqual(log, ["after cc"])

    async def test_continuation_resumed_twice_closes_once(self):
        m = self.mod
        self.assertEqual(await m["resumed_twice"](m["gen"], []),
                         ["finally", "after reset"])

    async def test_close_of_a_generator_closes_the_loop_inside_it(self):
        m = self.mod
        log = []
        g = m["outer_gen"](m["gen"], log)
        self.assertEqual(await g.__anext__(), 1)
        self.assertIsNone(await g.aclose())
        self.assertEqual(log, ["finally", "outer finally"])

    async def test_python_sync_generator_is_closed(self):
        m = self.mod
        self.assertEqual(await m["break_fresh"](py_sync, []),
                         ["finally", "after loop"])

    async def test_python_async_generator_has_its_aclose_awaited(self):
        m = self.mod
        self.assertEqual(await m["break_fresh"](py_async, []),
                         ["finally", "after loop"])

    async def test_object_with_only_close_is_closed(self):
        m = self.mod
        self.assertEqual(await m["break_fresh"](OnlyClose, []),
                         ["close", "after loop"])

    async def test_object_with_both_has_its_aclose_awaited(self):
        m = self.mod
        self.assertEqual(await m["break_fresh"](Both, []),
                         ["aclose", "after loop"])

    async def test_iterator_with_neither_is_left_alone(self):
        m = self.mod
        self.assertEqual(await m["break_fresh"](Neither, []),
                         ["after loop"])

    async def test_loop_over_a_fresh_list_iterator(self):
        m = self.mod
        self.assertEqual(await m["break_fresh"](lambda log: [1, 2, 3], []),
                         ["after loop"])
        self.assertEqual(await m["break_value"](lambda log: range(5), []),
                         40)

    async def test_transform_over_a_fresh_generator_is_closed(self):
        m = self.mod
        self.assertEqual(await m["break_map"](m["gen"], []),
                         ["finally", "after loop"])

    async def test_transform_over_a_generator_whose_cleanup_awaits(self):
        m = self.mod
        with Unraisables() as reports:
            self.assertEqual(await m["break_map"](m["gen_waits"], []),
                             ["finally", "after loop"])
        self.assertEqual(reports.seen, [])

    async def test_call_in_return_position_returns_its_value(self):
        m = self.mod
        log = []
        self.assertEqual(await m["tail_fresh"](m["gen"], log), 2)
        self.assertEqual(log, ["finally"])


def OnlyClose_once(log):
    """
    An iterator with a close method that yields one element and ends
    """

    class Once(OnlyClose):

        def __init__(self, log):
            super().__init__(log)
            self.done = False

        def __next__(self):
            if self.done:
                raise StopIteration
            self.done = True
            return 1

    return Once(log)


class TestForEachCloseWithNoLoop(unittest.TestCase):
    """
    The loop's own exit closes its iterator when Python calls the
    function synchronously, with no event loop running
    """

    @classmethod
    def setUpClass(cls):
        cls.mod = asyncio.run(load())

    def test_break_closes_before_the_code_after_the_loop(self):
        m = self.mod
        self.assertEqual(demand_call(m["break_fresh"], m["gen"], []),
                         ["finally", "after loop"])

    def test_return_closes_and_returns_its_value(self):
        m = self.mod
        log = []
        self.assertEqual(demand_call(m["return_fresh"], m["gen"], log),
                         "returned")
        self.assertEqual(log, ["finally"])

    def test_raise_closes_and_propagates(self):
        m = self.mod
        log = []
        with self.assertRaises(KeyError):
            demand_call(m["raise_fresh"], m["gen"], log)
        self.assertEqual(log, ["finally"])

    def test_break_winds_the_generator_in_and_out(self):
        m = self.mod
        self.assertEqual(
            demand_call(m["break_fresh"], m["gen_wound"], []),
            ["outer in", "inner in", "inner out", "outer out",
             "outer in", "inner in", "inner out", "outer out",
             "after loop"])

    def test_cleanup_that_awaits_is_refused_and_the_rest_runs(self):
        m = self.mod
        log = []
        with self.assertRaises(KoskariSyncViolation):
            demand_call(m["break_fresh"], m["gen_waits_guarded"], log)
        self.assertEqual(log, ["rest"])

    def test_transform_over_a_fresh_generator_is_closed(self):
        m = self.mod
        self.assertEqual(demand_call(m["break_map"], m["gen"], []),
                         ["finally", "after loop"])

    def test_python_sync_generator_is_closed(self):
        m = self.mod
        self.assertEqual(demand_call(m["break_fresh"], py_sync, []),
                         ["finally", "after loop"])


# The end.
